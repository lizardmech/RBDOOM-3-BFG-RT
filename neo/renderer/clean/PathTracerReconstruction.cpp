// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "PathTracerReconstruction.h"

static idCVar r_PTdlssrr("r_PTdlssrr", "0",
    CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NOCHEAT, "Enable DLSS Ray Reconstruction for PT");
static idCVar r_PTdlssrrmode("r_PTdlssrrmode", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER | CVAR_NOCHEAT,
    "DLSS Ray Reconstruction mode: 0 full resolution, 1 Quality, 2 Balanced, 3 Performance", 0, 3);
static idCVar r_PTdlssfg("r_PTdlssfg", "0",
    CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NOCHEAT, "Enable experimental Vulkan PT 2x DLSS Frame Generation at startup");

#if defined(PT_STREAMLINE_SDK)
#include "../../framework/InventoryPaths.h"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <nvrhi/vulkan.h>
#include <sl.h>
#include <sl_dlss_d.h>
#include <sl_dlss_g.h>
#include <sl_pcl.h>
#include <sl_reflex.h>
#include <sl_matrix_helpers.h>
#include <sl_security.h>

static_assert(SL_VERSION_MAJOR == 2 && SL_VERSION_MINOR == 14 && SL_VERSION_PATCH == 16,
              "Use the matched Streamline 2.14.16 SDK");

namespace renderer_clean::reconstruction {
namespace {

constexpr float Near = 0.1f, Far = 100000.0f;
const sl::ViewportHandle viewport(0);

struct Provider {
    HMODULE module = nullptr;
    decltype(&slInit) init = nullptr;
    decltype(&slShutdown) shutdown = nullptr;
    decltype(&slIsFeatureSupported) support = nullptr;
    decltype(&slGetFeatureFunction) featureFunction = nullptr;
    decltype(&slGetNewFrameToken) token = nullptr;
    decltype(&slSetConstants) constants = nullptr;
    decltype(&slSetTagForFrame) tag = nullptr;
    decltype(&slEvaluateFeature) evaluate = nullptr;
    decltype(&slFreeResources) freeResources = nullptr;
    PFun_slDLSSDSetOptions* setOptions = nullptr;
    PFun_slDLSSDGetState* getState = nullptr;
    PFun_slDLSSDGetOptimalSettings* optimalSettings = nullptr;
    PFun_slDLSSGSetOptions* generationOptions = nullptr;
    PFun_slDLSSGGetState* generationState = nullptr;
    PFun_slReflexSetOptions* reflexOptions = nullptr;
    PFun_slReflexSleep* reflexSleep = nullptr;
    PFun_slPCLSetMarker* pcl = nullptr;
    sl::FrameToken* frame = nullptr;
    sl::FrameToken* submitted = nullptr;
    nvrhi::TextureHandle depth, motion;
    bool generationOptIn = false;
    bool generationRequested = false;
    bool reflexActive = false;
    bool tagged = false;
    bool submittedTags = false;
    bool generationOn = false;
    bool generationResourcesRetained = false;
    bool wantedThisFrame = false;
    bool swapchainCompatible = false;
    bool generationFault = false;
    bool reset = true;
    uint32_t minDimension = 0;
    uint32_t activePresents = 0, windowReal = 0, windowDisplayed = 0;
    uint64_t windowStart = 0;
    GenerationStatus reportedStatus = GenerationStatus::Unavailable;
    Mode optimalMode = Mode::Off;
    Configuration optimalExtent;
    bool initialized = false;
    bool evaluated = false;
    bool needsRelease = false;
    uint32_t frameIndex = 0;
} provider;

std::mutex generationStatsMutex;
GenerationStats generationStats{GenerationStatus::Unavailable};
std::atomic<uint64_t> lastSampleTime{0};

void PublishGenerationStats(GenerationStats stats)
{
    const std::lock_guard<std::mutex> lock(generationStatsMutex);
    generationStats = stats;
    provider.reportedStatus = stats.status;
}

void ResetGenerationStats(GenerationStatus status)
{
    provider.activePresents = provider.windowReal = provider.windowDisplayed = 0;
    provider.windowStart = 0;
    if (status != provider.reportedStatus)
        PublishGenerationStats({status});
}

GenerationStatus IdleGenerationStatus()
{
    if (!r_PTdlssfg.GetBool()) return GenerationStatus::Off;
    if (!provider.initialized) return GenerationStatus::Unavailable;
    if (!provider.generationOptIn) return GenerationStatus::RestartRequired;
    if (provider.generationFault) return GenerationStatus::Error;
    if (!provider.generationOptions || !provider.setOptions) return GenerationStatus::Unavailable;
    if (!r_PTdlssrr.GetBool()) return GenerationStatus::NeedsReconstruction;
    return GenerationStatus::Paused;
}

sl::DLSSMode SdkMode(Mode mode)
{
    switch (mode) {
        case Mode::Native: return sl::DLSSMode::eDLAA;
        case Mode::Quality: return sl::DLSSMode::eMaxQuality;
        case Mode::Balanced: return sl::DLSSMode::eBalanced;
        case Mode::Performance: return sl::DLSSMode::eMaxPerformance;
        case Mode::Off: return sl::DLSSMode::eOff;
    }
    return sl::DLSSMode::eOff;
}

template<class T> bool Import(T& target, const char* name)
{
    target = reinterpret_cast<T>(GetProcAddress(provider.module, name));
    return target != nullptr;
}

template<class T> bool FeatureFunction(sl::Feature feature, const char* name, T*& target)
{
    void* function = nullptr;
    if (provider.featureFunction(feature, name, function) != sl::Result::eOk)
        return false;
    target = reinterpret_cast<T*>(function);
    return target != nullptr;
}

void Marker(sl::PCLMarker marker, sl::FrameToken* frame)
{
    if (provider.reflexActive && frame)
        provider.pcl(marker, *frame);
}

bool SetGeneration(bool enabled, bool retainWhenOff = false)
{
    if (enabled == provider.generationOn) {
        if (!enabled && provider.generationResourcesRetained && !retainWhenOff) {
            const auto result = provider.freeResources(sl::kFeatureDLSS_G, viewport);
            if (result != sl::Result::eOk) {
                common->Warning("PT FG: cannot release retained resources (SL %d)", int(result));
                return false;
            }
            provider.generationResourcesRetained = false;
        }
        return true;
    }
    sl::DLSSGOptions options;
    options.mode = enabled ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
    options.numFramesToGenerate = 1;
    options.enableUserInterfaceRecomposition = sl::Boolean::eFalse;
    options.flags = sl::DLSSGFlags::eRequestVRAMEstimate;
    if (retainWhenOff)
        options.flags = options.flags | sl::DLSSGFlags::eRetainResourcesWhenOff;
    const auto result = provider.generationOptions(viewport, options);
    if (result != sl::Result::eOk) {
        common->Warning("PT FG: cannot set generation mode %d (SL %d)", enabled, int(result));
        return false;
    }
    provider.generationOn = enabled;
    provider.generationResourcesRetained = !enabled && retainWhenOff;
    common->Printf("PT FG: generation %s\n", enabled ? "on" : "off");
    return true;
}

sl::float3 Axis(const float (&axis)[3], float sign = 1.0f)
{
    return {sign * axis[0], sign * axis[1], sign * axis[2]};
}

sl::float4x4 WorldToView(const NativeCameraSnapshot& camera)
{
    const auto right = Axis(camera.axes[1], -1);
    const auto up = Axis(camera.axes[2]);
    const auto forward = Axis(camera.axes[0]);
    auto translation = [&](sl::float3 axis) {
        return -(axis.x * camera.origin[0] + axis.y * camera.origin[1] + axis.z * camera.origin[2]);
    };
    sl::float4x4 matrix;
    matrix[0] = {right.x, up.x, forward.x, 0};
    matrix[1] = {right.y, up.y, forward.y, 0};
    matrix[2] = {right.z, up.z, forward.z, 0};
    matrix[3] = {translation(right), translation(up), translation(forward), 1};
    return matrix;
}

float TanHalf(float degrees)
{
    return std::tan(degrees * (idMath::PI / 360.0f));
}

sl::float4x4 Projection(const NativeCameraSnapshot& camera)
{
    // Row vectors, +Z forward, NDC Y up and finite Vulkan [0,1] depth.
    const float a = Far / (Far - Near);
    sl::float4x4 matrix;
    matrix[0] = {1.0f / TanHalf(camera.fovX), 0, 0, 0};
    matrix[1] = {0, 1.0f / TanHalf(camera.fovY), 0, 0};
    matrix[2] = {0, 0, a, 1};
    matrix[3] = {0, 0, -a * Near, 0};
    return matrix;
}

sl::Resource Resource(nvrhi::ITexture* texture, VkImageLayout layout)
{
    const auto* info = static_cast<const VkImageCreateInfo*>(
        texture->getNativeObject(nvrhi::ObjectTypes::VK_ImageCreateInfo).pointer);
    sl::Resource res(sl::ResourceType::eTex2d,
        texture->getNativeObject(nvrhi::ObjectTypes::VK_Image).pointer,
        texture->getNativeObject(nvrhi::ObjectTypes::VK_DeviceMemory).pointer,
        texture->getNativeView(nvrhi::ObjectTypes::VK_ImageView, nvrhi::Format::UNKNOWN,
            nvrhi::AllSubresources, nvrhi::TextureDimension::Texture2D, false).pointer, layout);
    res.width = info->extent.width;
    res.height = info->extent.height;
    res.nativeFormat = info->format;
    res.flags = info->flags;
    res.usage = info->usage;
    res.arrayLayers = info->arrayLayers;
    res.mipLevels = info->mipLevels;
    return res;
}

bool Evaluate(nvrhi::ICommandList* command, nvrhi::ITexture* beauty,
              const std::array<nvrhi::TextureHandle, 7>& images, const Configuration& config, const Frame& frame)
{
    const auto& camera = frame.camera;
    const auto& previous = frame.reset ? camera : frame.previous;
    const auto width = beauty->getDesc().width, height = beauty->getDesc().height;
    sl::DLSSDOptions options;
    options.mode = SdkMode(config.mode);
    options.outputWidth = config.displayWidth;
    options.outputHeight = config.displayHeight;
    options.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;
    options.worldToCameraView = WorldToView(camera);
    sl::matrixOrthoNormalInvert(options.cameraViewToWorld, options.worldToCameraView);
    sl::Constants constants;
    constants.cameraViewToClip = Projection(camera);
    sl::matrixFullInvert(constants.clipToCameraView, constants.cameraViewToClip);
    sl::float4x4 currentToPreviousView, clipToPreviousView;
    sl::matrixMul(currentToPreviousView, options.cameraViewToWorld, WorldToView(previous));
    sl::matrixMul(clipToPreviousView, constants.clipToCameraView, currentToPreviousView);
    sl::matrixMul(constants.clipToPrevClip, clipToPreviousView, Projection(previous));
    sl::matrixFullInvert(constants.prevClipToClip, constants.clipToPrevClip);
    constants.cameraNear = Near;
    constants.cameraFar = Far;
    constants.cameraAspectRatio = TanHalf(camera.fovX) / TanHalf(camera.fovY);
    constants.cameraFOV = camera.fovY * idMath::PI / 180.0f;
    constants.cameraPos = Axis(camera.origin);
    constants.cameraFwd = Axis(camera.axes[0]);
    constants.cameraUp = Axis(camera.axes[2]);
    constants.cameraRight = Axis(camera.axes[1], -1);
    constants.cameraPinholeOffset = {0, 0};
    // The producer samples pixel + 0.5 - jitter, equivalent to shifting the projection +jitter.
    constants.jitterOffset = {frame.jitterX, frame.jitterY};
    constants.mvecScale = {1, 1}; // Guide stores unjittered normalized pixel delta.
    constants.motionVectorsInvalidValue = std::numeric_limits<float>::max();
    constants.depthInverted = sl::Boolean::eFalse;
    constants.cameraMotionIncluded = sl::Boolean::eTrue;
    constants.motionVectors3D = sl::Boolean::eFalse;
    constants.reset = frame.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;

    sl::FrameToken* token = provider.frame;
    auto result = sl::Result::eOk;
    // Auxiliary draws outside the regular engine frame may use RR independently.
    if (!token) {
        ++provider.frameIndex;
        result = provider.token(token, &provider.frameIndex);
    }
    if (result == sl::Result::eOk && token)
        result = provider.constants(constants, *token, viewport);
    if (result == sl::Result::eOk && token)
        result = provider.setOptions(viewport, options);
    if (result != sl::Result::eOk || !token) {
        common->Warning("PT RR could not set frame options/constants (SL %d)", int(result));
        return false;
    }

    constexpr auto read = nvrhi::ResourceStates::ShaderResource;
    constexpr auto write = nvrhi::ResourceStates::UnorderedAccess;
    command->setTextureState(beauty, nvrhi::AllSubresources, read);
    for (unsigned i = 0; i < images.size(); ++i)
        command->setTextureState(images[i], nvrhi::AllSubresources, i == 6 ? write : read);
    command->commitBarriers();

    std::array<sl::Resource, 8> resources;
    resources[0] = Resource(beauty, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    for (unsigned i = 0; i < images.size(); ++i)
        resources[i + 1] = Resource(images[i],
            i == 6 ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    const sl::BufferType types[] = {sl::kBufferTypeScalingInputColor, sl::kBufferTypeDepth,
        sl::kBufferTypeMotionVectors, sl::kBufferTypeAlbedo, sl::kBufferTypeSpecularAlbedo,
        sl::kBufferTypeNormalRoughness, sl::kBufferTypeSpecularHitDistance, sl::kBufferTypeScalingOutputColor};
    sl::Extent input{0, 0, width, height}, output{0, 0, config.displayWidth, config.displayHeight};
    std::array<sl::ResourceTag, 8> tags;
    for (unsigned i = 0; i < tags.size(); ++i)
        tags[i] = {&resources[i], types[i], sl::ResourceLifecycle::eValidUntilEvaluate, i == tags.size()-1 ? &output : &input};

    void* cb = command->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer).pointer;
    result = provider.tag(*token, viewport, tags.data(), uint32_t(tags.size()), cb);
    if (result == sl::Result::eOk) {
        const sl::BaseStructure* inputs[] = {&viewport};
        provider.needsRelease = true;
        result = provider.evaluate(sl::kFeatureDLSS_RR, *token, inputs, 1, cb);
        // Clear tracked bindings. The next draw installs its own full state.
        command->clearState();
    }
    if (result != sl::Result::eOk) {
        common->Warning("PT RR tag/evaluation failed (SL %d)", int(result));
        return false;
    }
    return true;
}

} // namespace

VulkanDispatch InitializeVulkan()
{
    // Never resolve plugins against the caller's working directory or a build
    // machine path. Only the isolated developer launcher can supply an SDK root.
    wchar_t exe[32768];
    const DWORD size = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
    if (!size || size >= std::size(exe)) return {};
    auto directory = std::filesystem::path(exe).parent_path() / L"streamline";
    if (inventory_paths::Enabled()) {
        const auto *root = _wgetenv(L"PT_STREAMLINE_ROOT");
        if (root && std::filesystem::path(root).is_absolute())
            directory = std::filesystem::path(root) / L"bin/x64";
    }
    const auto present = [&](const wchar_t *dll) {
        std::error_code ec;
        return std::filesystem::is_regular_file(directory / dll, ec);
    };
    const auto signedPlugin = [&](const wchar_t *dll) {
        return present(dll) && sl::security::verifyEmbeddedSignature((directory / dll).c_str());
    };
    if (!present(L"nvngx_dlss.dll") || !present(L"nvngx_dlssd.dll") ||
        !signedPlugin(L"sl.interposer.dll") || !signedPlugin(L"sl.common.dll") ||
        !signedPlugin(L"sl.dlss.dll") || !signedPlugin(L"sl.dlss_d.dll")) {
        common->Printf("PT RR: signed Streamline runtime unavailable, using native Vulkan\n");
        return {};
    }
    const auto plugins = directory.wstring();
    const auto interposer = (directory / L"sl.interposer.dll").wstring();
    provider.module = LoadLibraryExW(interposer.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    void* getProc = nullptr;
    if (!provider.module || !Import(getProc, "vkGetInstanceProcAddr") ||
        !Import(provider.init, "slInit") || !Import(provider.shutdown, "slShutdown") ||
        !Import(provider.support, "slIsFeatureSupported") ||
        !Import(provider.featureFunction, "slGetFeatureFunction") ||
        !Import(provider.token, "slGetNewFrameToken") || !Import(provider.constants, "slSetConstants") ||
        !Import(provider.tag, "slSetTagForFrame") || !Import(provider.evaluate, "slEvaluateFeature") ||
        !Import(provider.freeResources, "slFreeResources")) {
        ShutdownVulkan();
        common->Warning("PT RR: incomplete Streamline runtime");
        return {};
    }
    const sl::Feature features[] = {sl::kFeatureDLSS, sl::kFeatureDLSS_RR,
        sl::kFeatureDLSS_G, sl::kFeatureReflex, sl::kFeaturePCL};
    provider.generationOptIn = r_PTdlssfg.GetBool();
    provider.generationRequested = provider.generationOptIn;
    if (provider.generationRequested) {
        // NGX loads its own Authenticode-signed model DLL. Streamline's
        // additional private signature applies to the interposer and plugins.
        provider.generationRequested = present(L"nvngx_dlssg.dll");
        for (const wchar_t* dll : {L"sl.dlss_g.dll", L"sl.reflex.dll", L"sl.pcl.dll", L"NvLowLatencyVk.dll"}) {
            if (!signedPlugin(dll)) {
                common->Warning("PT FG: signature check failed for %ls", dll);
                provider.generationRequested = false;
                break;
            }
        }
    }
    if (provider.generationOptIn && !provider.generationRequested)
        common->Warning("PT FG: signed local runtime incomplete");
    const wchar_t* paths[] = {plugins.c_str()};
    sl::Preferences prefs;
    prefs.renderAPI = sl::RenderAPI::eVulkan;
    prefs.engine = sl::EngineType::eCustom;
    prefs.engineVersion = "RBDoom3BFG PT";
    // Streamline project identity for this integration. No NVIDIA application ID.
    prefs.projectId = "1ca0f4e7-e4ac-584f-9080-7717c752312c";
    prefs.logMessageCallback = [](sl::LogType type, const char* message) {
        if (type == sl::LogType::eError) common->Printf("PT RR SDK: %s\n", message);
    };
    prefs.pathsToPlugins = paths;
    prefs.numPathsToPlugins = 1;
    prefs.featuresToLoad = features;
    prefs.numFeaturesToLoad = provider.generationRequested ? uint32_t(std::size(features)) : 2;
    prefs.flags = sl::PreferenceFlags::eDisableCLStateTracking |
                  sl::PreferenceFlags::eDisableDebugText |
                  sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    const auto status = provider.init(prefs, sl::kSDKVersion);
    provider.initialized = status == sl::Result::eOk;
    if (!provider.initialized) {
        common->Warning("PT RR: Streamline initialization failed (SL %d)", int(status));
        ShutdownVulkan();
        return {};
    }
    return {getProc};
}

void SetVulkanAdapter(void* physicalDevice, bool samePresentQueue, bool asyncPresentMode)
{
    if (!provider.initialized) return;
    sl::AdapterInfo adapter;
    adapter.vkPhysicalDevice = physicalDevice;
    if (provider.generationRequested) {
        const auto fg = provider.support(sl::kFeatureDLSS_G, adapter);
        const auto reflex = provider.support(sl::kFeatureReflex, adapter);
        const auto pcl = provider.support(sl::kFeaturePCL, adapter);
        common->Printf("PT FG preflight: FG=%d Reflex=%d PCL=%d sharedQueue=%d asyncPresent=%d\n",
            int(fg), int(reflex), int(pcl), samePresentQueue, asyncPresentMode);
        if (fg == sl::Result::eOk && reflex == sl::Result::eOk && pcl == sl::Result::eOk &&
            samePresentQueue && asyncPresentMode &&
            FeatureFunction(sl::kFeatureDLSS_G, "slDLSSGGetState", provider.generationState) &&
            FeatureFunction(sl::kFeatureReflex, "slReflexSetOptions", provider.reflexOptions) &&
            FeatureFunction(sl::kFeatureReflex, "slReflexSleep", provider.reflexSleep) &&
            FeatureFunction(sl::kFeaturePCL, "slPCLSetMarker", provider.pcl)) {
            sl::DLSSGState state;
            sl::ReflexOptions options;
            options.mode = sl::ReflexMode::eLowLatency;
            if (provider.generationState(viewport, state, nullptr) == sl::Result::eOk &&
                state.numFramesToGenerateMax >= 1 && provider.reflexOptions(options) == sl::Result::eOk) {
                provider.reflexActive = true;
                provider.minDimension = state.minWidthOrHeight;
                if (FeatureFunction(sl::kFeatureDLSS_G, "slDLSSGSetOptions", provider.generationOptions))
                    common->Printf("PT FG: 2x available, minimum dimension %u\n", provider.minDimension);
                else
                    common->Warning("PT FG: slDLSSGSetOptions unavailable");
            }
        }
    }
    const auto status = provider.support(sl::kFeatureDLSS_RR, adapter);
    void* options = nullptr;
    if (status != sl::Result::eOk ||
        provider.featureFunction(sl::kFeatureDLSS_RR, "slDLSSDSetOptions", options) != sl::Result::eOk) {
        common->Printf("PT RR unavailable on selected adapter (SL %d)\n", int(status));
        return;
    }
    provider.setOptions = reinterpret_cast<PFun_slDLSSDSetOptions*>(options);
    void* state = nullptr;
    if (provider.featureFunction(sl::kFeatureDLSS_RR, "slDLSSDGetState", state) == sl::Result::eOk)
        provider.getState = reinterpret_cast<PFun_slDLSSDGetState*>(state);
    void* optimal = nullptr;
    if (provider.featureFunction(sl::kFeatureDLSS_RR, "slDLSSDGetOptimalSettings", optimal) == sl::Result::eOk)
        provider.optimalSettings = reinterpret_cast<PFun_slDLSSDGetOptimalSettings*>(optimal);
    common->Printf("PT RR: Streamline Vulkan RR available\n");
}

void BeginFrame(bool ptFrame, bool runningMap)
{
    provider.frame = nullptr;
    provider.depth = provider.motion = nullptr;
    provider.tagged = false;
    const bool requested = r_PTdlssfg.GetBool();
    if (!requested)
        provider.generationFault = false;
    provider.wantedThisFrame = ptFrame && runningMap && requested && r_PTdlssrr.GetBool() &&
        provider.generationOptions && provider.swapchainCompatible && !provider.generationFault;
    if (!provider.wantedThisFrame)
        ResetGenerationStats(IdleGenerationStatus());
    if (!ptFrame || !provider.token ||
        (!provider.reflexActive && (!provider.setOptions || !r_PTdlssrr.GetBool())))
        return;
    ++provider.frameIndex;
    if (provider.token(provider.frame, &provider.frameIndex) != sl::Result::eOk)
        provider.frame = nullptr;
    if (provider.frame && provider.reflexActive)
        provider.reflexSleep(*provider.frame);
}

void MarkFrame(FrameMarker marker)
{
    switch (marker) {
        case FrameMarker::SimulationStart: Marker(sl::PCLMarker::eSimulationStart, provider.frame); break;
        case FrameMarker::SimulationEnd: Marker(sl::PCLMarker::eSimulationEnd, provider.frame); break;
        case FrameMarker::SubmitStart: Marker(sl::PCLMarker::eRenderSubmitStart, provider.frame); break;
        case FrameMarker::SubmitEnd: Marker(sl::PCLMarker::eRenderSubmitEnd, provider.frame); break;
    }
}

bool GenerationInputsReady()
{
    return provider.wantedThisFrame && !provider.reset && provider.depth && provider.motion && provider.frame;
}

bool TagPresentation(nvrhi::ICommandList* command, nvrhi::ITexture* hudless, nvrhi::ITexture* ui)
{
    if (!GenerationInputsReady() || hudless->getDesc().width < provider.minDimension ||
        hudless->getDesc().height < provider.minDimension)
        return false;

    nvrhi::ITexture* textures[] = {provider.depth, provider.motion, hudless, ui};
    const sl::BufferType types[] = {sl::kBufferTypeDepth, sl::kBufferTypeMotionVectors,
                                  sl::kBufferTypeHUDLessColor, sl::kBufferTypeUIColorAndAlpha};
    std::array<sl::Resource, std::size(textures)> resources;
    std::array<sl::ResourceTag, std::size(textures)> tags;
    std::array<sl::Extent, std::size(textures)> extents;
    for (unsigned i = 0; i < resources.size(); ++i)
        command->setTextureState(textures[i], nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    command->commitBarriers();
    for (unsigned i = 0; i < resources.size(); ++i) {
        resources[i] = Resource(textures[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        extents[i] = {0, 0, resources[i].width, resources[i].height};
        tags[i] = {&resources[i], types[i], sl::ResourceLifecycle::eValidUntilPresent, &extents[i]};
    }
    auto* cb = command->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer).pointer;
    const auto status = provider.tag(*provider.frame, viewport, tags.data(), uint32_t(tags.size()), cb);
    if (status != sl::Result::eOk) {
        static bool logged = false;
        if (!logged) {
            common->Warning("PT FG: presentation tags failed (SL %d)", int(status));
            logged = true;
        }
    }
    if (status != sl::Result::eOk || !SetGeneration(true)) {
        provider.generationFault = true;
        return false;
    }
    provider.tagged = true;
    return true;
}

void SubmittedFrame(bool submitted)
{
    provider.submitted = submitted ? provider.frame : nullptr;
    // A synchronous save or loading screen can submit without BeginFrame.
    // Presentation tags belong to exactly one submitted real frame token.
    provider.submittedTags = provider.submitted && provider.tagged;
    provider.frame = nullptr;
    provider.tagged = false;
}

void BeforePresent()
{
    // RenderCommandBuffers and present are serialized on the same thread in
    // the PT profile. Do not reinterpret a live cvar after composing the HUD.
    if (provider.generationOptions && !provider.submittedTags) {
        // A gameplay effect can temporarily require the native composition.
        // Keep the SDK resources for the next eligible gameplay frame.
        const bool transient = provider.submitted && provider.wantedThisFrame && !provider.generationFault;
        if (!SetGeneration(false, transient))
            provider.generationFault = true;
    }
    Marker(sl::PCLMarker::ePresentStart, provider.submitted);
}

GenerationStats GetGenerationStats()
{
    if (!r_PTdlssfg.GetBool()) return {};
    const std::lock_guard<std::mutex> lock(generationStatsMutex);
    const auto stats = generationStats;
    if (stats.status == GenerationStatus::Off) return {GenerationStatus::Paused};
    if (stats.status == GenerationStatus::Measured || stats.status == GenerationStatus::Measuring) {
        if (!r_PTdlssrr.GetBool()) return {GenerationStatus::NeedsReconstruction};
        if (Sys_Microseconds() - lastSampleTime.load(std::memory_order_relaxed) > 2000000)
            return {GenerationStatus::Paused};
    }
    return stats;
}

void AfterPresent(bool accepted)
{
    Marker(sl::PCLMarker::ePresentEnd, provider.submitted);
    if (provider.generationOn && provider.submittedTags) {
        sl::DLSSGState state;
        const auto result = provider.generationState(viewport, state, nullptr);
        const unsigned status = unsigned(state.status);
        if (result != sl::Result::eOk || status != 0) {
            common->Warning("PT FG: presentation state rejected (SL %d, status %u)", int(result), status);
            provider.generationFault = true;
            ResetGenerationStats(GenerationStatus::Error);
        } else if (accepted) {
            const auto now = Sys_Microseconds();
            lastSampleTime.store(now, std::memory_order_relaxed);
            if (!provider.activePresents)
                PublishGenerationStats({GenerationStatus::Measuring});
            // Each GetState consumes the SDK count. Start immediately after
            // the warm-up read so the real and SDK totals share an interval.
            if (++provider.activePresents == 8) {
                provider.windowStart = now;
                common->Printf("PT FG: accepted active frame token=%u vendorBytes=%llu\n",
                    provider.frameIndex, (unsigned long long)state.estimatedVRAMUsageInBytes);
            } else if (provider.windowStart) {
                ++provider.windowReal;
                provider.windowDisplayed += state.numFramesActuallyPresented;
                if (provider.windowReal == 120) {
                    const double elapsed = double(now - provider.windowStart) / 1000000.0;
                    common->Printf("PT FG: settled window token=%u real=%u sdkPresented=%u seconds=%.3f\n",
                        provider.frameIndex, provider.windowReal, provider.windowDisplayed, elapsed);
                    if (elapsed > 0.0)
                        PublishGenerationStats({GenerationStatus::Measured,
                            provider.windowDisplayed / elapsed,
                            double(provider.windowDisplayed) / provider.windowReal});
                    provider.windowStart = now;
                    provider.windowReal = provider.windowDisplayed = 0;
                }
            }
        } else {
            ResetGenerationStats(GenerationStatus::Paused);
        }
    } else {
        ResetGenerationStats(IdleGenerationStatus());
    }
    provider.submitted = nullptr;
    provider.submittedTags = false;
}

void SuspendGeneration()
{
    if (provider.generationOptions)
        SetGeneration(false);
    ResetGenerationStats(IdleGenerationStatus());
    provider.swapchainCompatible = false;
    provider.generationFault = false;
    provider.submittedTags = false;
    provider.tagged = false;
    provider.depth = provider.motion = nullptr;
}

void SetGenerationSwapchainCompatible(bool compatible)
{
    provider.swapchainCompatible = compatible;
    if (!compatible)
        ResetGenerationStats(IdleGenerationStatus());
}

void ReleaseHistory()
{
    if (provider.needsRelease)
        provider.freeResources(sl::kFeatureDLSS_RR, viewport);
    provider.needsRelease = false;
    provider.evaluated = false;
    ResetGenerationStats(IdleGenerationStatus());
}

void ReleaseDevice()
{
    SuspendGeneration();
    ReleaseHistory();
    if (provider.initialized) {
        const auto status = provider.shutdown();
        if (status != sl::Result::eOk)
            common->Warning("PT RR: Streamline shutdown returned SL %d",int(status));
        provider.initialized = false;
    }
    provider.setOptions = nullptr;
}

void ShutdownVulkan()
{
    if (provider.initialized) provider.shutdown();
    if (provider.module) FreeLibrary(provider.module);
    ResetGenerationStats(GenerationStatus::Unavailable);
    provider = {};
}

Configuration Select(uint32_t width, uint32_t height, bool allowReducedExtent)
{
    const Configuration off{Mode::Off,width,height,width,height};
    if (!provider.setOptions || !r_PTdlssrr.GetBool()) return off;
    constexpr Mode modes[] = {Mode::Native, Mode::Quality, Mode::Balanced, Mode::Performance};
    const auto mode = modes[r_PTdlssrrmode.GetInteger()];
    if (mode == Mode::Native) return {mode,width,height,width,height};
    if (!allowReducedExtent || !provider.optimalSettings) return off;
    if (provider.optimalMode != mode || provider.optimalExtent.displayWidth != width ||
        provider.optimalExtent.displayHeight != height) {
        provider.optimalMode = mode;
        provider.optimalExtent = off;
        sl::DLSSDOptions options;
        options.mode = SdkMode(mode);
        options.outputWidth = width;
        options.outputHeight = height;
        options.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;
        sl::DLSSDOptimalSettings settings;
        const auto status = provider.optimalSettings(options,settings);
        if (status == sl::Result::eOk && settings.optimalRenderWidth && settings.optimalRenderHeight &&
            settings.optimalRenderWidth <= width && settings.optimalRenderHeight <= height)
            provider.optimalExtent = {mode,settings.optimalRenderWidth,settings.optimalRenderHeight,width,height};
        else
            common->Warning("PT RR mode %d unavailable at %ux%u (SL %d)", r_PTdlssrrmode.GetInteger(), width,height,int(status));
    }
    return provider.optimalExtent;
}

void Targets::ResetImages()
{
    sets = {};
    textures = {};
    active = {};
    bytes = 0;
}

bool Targets::Prepare(nvrhi::IDevice* device, const Configuration& config, const std::string& shaders,
                      uint64_t budget, nvrhi::IBindingLayout* materialLayout)
{
    if (config.mode == Mode::Off || FailedFor(config)) return false;
    if (pipeline && active == config) return true;
    ResetImages();
    // Six internal guides at 40 B/pixel and one display HDR target at 8 B/pixel.
    bool ready = uint64_t(config.width)*config.height*40 +
                 uint64_t(config.displayWidth)*config.displayHeight*8 <= budget;
    const nvrhi::Format formats[] = {nvrhi::Format::R32_FLOAT, nvrhi::Format::RG32_FLOAT,
        nvrhi::Format::RGBA16_FLOAT, nvrhi::Format::RGBA16_FLOAT, nvrhi::Format::RGBA16_FLOAT,
        nvrhi::Format::R32_FLOAT, nvrhi::Format::RGBA16_FLOAT};
    for (unsigned i = 0; ready && i < textures.size(); ++i) {
        nvrhi::TextureDesc desc;
        desc.width = i == 6 ? config.displayWidth : config.width;
        desc.height = i == 6 ? config.displayHeight : config.height;
        desc.format = formats[i];
        desc.debugName = i == 6 ? "Native PT reconstruction HDR" : "PT reconstruction guide";
        desc.isUAV = true;
        desc.initialState = nvrhi::ResourceStates::ShaderResource;
        desc.keepInitialState = true;
        textures[i] = device->createTexture(desc);
        ready = textures[i] != nullptr;
        if (ready) {
            bytes += device->getTextureMemoryRequirements(textures[i]).size;
            ready = bytes <= budget;
        }
    }
    if (ready && !pipeline) {
        const auto path = std::filesystem::path(shaders) / "reconstruction-guides.spv";
        std::ifstream file(path, std::ios::binary);
        const std::vector<char> code((std::istreambuf_iterator<char>(file)), {});
        auto shader = code.empty() ? nvrhi::ShaderHandle{} :
            device->createShader(nvrhi::ShaderDesc(nvrhi::ShaderType::Compute), code.data(), code.size());
        nvrhi::BindingLayoutDesc desc;
        desc.visibility = nvrhi::ShaderType::Compute;
        desc.bindingOffsets = {0, 0, 0, 0};
        desc.bindings = {nvrhi::BindingLayoutItem::PushConstants(0, 128),
            nvrhi::BindingLayoutItem::Texture_SRV(0), nvrhi::BindingLayoutItem::Texture_SRV(1)};
        for (unsigned i = 2; i < 8; ++i)
            desc.addItem(nvrhi::BindingLayoutItem::Texture_UAV(i));
        desc.addItem(nvrhi::BindingLayoutItem::Sampler(8));
        desc.addItem(nvrhi::BindingLayoutItem::RawBuffer_SRV(9));
    desc.addItem(nvrhi::BindingLayoutItem::RawBuffer_SRV(10));
        layout = device->createBindingLayout(desc);
        if (layout && shader)
            pipeline = device->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader)
                .addBindingLayout(layout).addBindingLayout(materialLayout));
    }
    if (!ready || !pipeline) {
        ResetImages();
        failed = config;
        common->Warning("PT RR: guide pipeline or targets unavailable");
        return false;
    }
    active = config;
    return true;
}

nvrhi::ITexture* Targets::Record(nvrhi::ICommandList* command, unsigned bank, nvrhi::ITexture* beauty,
    nvrhi::ITexture* receiver, nvrhi::ITexture* motion, nvrhi::IBuffer* currentPath, nvrhi::IBuffer* decalRows,
    nvrhi::ISampler* materialSampler, nvrhi::IDescriptorTable* materialTable,
    uint32_t textureCount, const Frame& frame)
{
    auto& bindings = sets.at(bank);
    if (!bindings.set || bindings.decalRows != decalRows || bindings.currentPath != currentPath) {
        nvrhi::BindingSetDesc desc;
        desc.bindings = {nvrhi::BindingSetItem::PushConstants(0, 128),
            nvrhi::BindingSetItem::Texture_SRV(0, receiver), nvrhi::BindingSetItem::Texture_SRV(1, motion)};
        for (unsigned i = 2; i < 8; ++i)
            desc.addItem(nvrhi::BindingSetItem::Texture_UAV(i, textures[i - 2]));
        desc.addItem(nvrhi::BindingSetItem::Sampler(8, materialSampler));
        desc.addItem(nvrhi::BindingSetItem::RawBuffer_SRV(9, decalRows));
        desc.addItem(nvrhi::BindingSetItem::RawBuffer_SRV(10, currentPath));
        bindings.set = command->getDevice()->createBindingSet(desc, layout);
        if (!bindings.set) {
            common->Warning("PT RR: guide binding set unavailable");
            failed = active;
            return nullptr;
        }
        bindings.decalRows = decalRows;
        bindings.currentPath = currentPath;
    }
    float cameras[2][4][4]{};
    auto storeView = [&](unsigned index, const NativeCameraSnapshot& view) {
        std::copy_n(view.origin, 3, cameras[index][0]);
        for (unsigned axis = 0; axis < 3; ++axis)
            std::copy_n(view.axes[axis], 3, cameras[index][axis + 1]);
        cameras[index][1][3] = TanHalf(view.fovX);
        cameras[index][2][3] = TanHalf(view.fovY);
        cameras[index][3][3] = Near;
    };
    storeView(0, frame.camera);
    storeView(1, frame.reset ? frame.camera : frame.previous);
    cameras[0][0][3] = Far;
    cameras[1][0][3] = frame.reset ? 0.0f : 1.0f;
    cameras[1][3][3] = float(textureCount);
    command->setComputeState(nvrhi::ComputeState().setPipeline(pipeline)
        .addBindingSet(bindings.set).addBindingSet(materialTable));
    command->setPushConstants(cameras, sizeof(cameras));
    command->dispatch((beauty->getDesc().width + 7) / 8, (beauty->getDesc().height + 7) / 8);
    if (!Evaluate(command, beauty, textures, active, frame)) {
        failed = active;
        return nullptr;
    }
    if (frame.reset || !provider.evaluated) {
        sl::DLSSDState state;
        if (provider.getState) provider.getState(viewport, state);
        common->Printf("PT RR: evaluated mode=%u root=%llu bank=%u render=%ux%u display=%ux%u reset=%d vendorBytes=%llu guideBytes=%llu\n",
            unsigned(active.mode), (unsigned long long)frame.serial, bank, active.width,active.height,
            active.displayWidth,active.displayHeight,frame.reset ? 1 : 0,
            (unsigned long long)state.estimatedVRAMUsageInBytes,(unsigned long long)bytes);
    }
    provider.evaluated = true;
    if (provider.frame && provider.wantedThisFrame) {
        provider.depth = textures[0];
        provider.motion = textures[1];
        provider.reset = frame.reset;
    }
    return textures[6];
}

} // namespace renderer_clean::reconstruction
#else
namespace renderer_clean::reconstruction {
#if defined(_WIN32) && defined(USE_VK)
VulkanDispatch InitializeVulkan() { return {}; }
void SetVulkanAdapter(void*, bool, bool) {}
void ReleaseDevice() {}
void ShutdownVulkan() {}
#endif
Configuration Select(uint32_t w, uint32_t h, bool) { return {Mode::Off,w,h,w,h}; }
void ReleaseHistory() {}
void BeginFrame(bool, bool) {}
void MarkFrame(FrameMarker) {}
void SubmittedFrame(bool) {}
void BeforePresent() {}
void AfterPresent(bool) {}
GenerationStats GetGenerationStats() {
    return {r_PTdlssfg.GetBool() ? GenerationStatus::Unavailable : GenerationStatus::Off};
}
void SuspendGeneration() {}
void SetGenerationSwapchainCompatible(bool) {}
bool GenerationInputsReady() { return false; }
bool TagPresentation(nvrhi::ICommandList*, nvrhi::ITexture*, nvrhi::ITexture*) { return false; }
void Targets::ResetImages() {}
bool Targets::Prepare(nvrhi::IDevice*, const Configuration&, const std::string&, uint64_t,
                      nvrhi::IBindingLayout*) { return false; }
nvrhi::ITexture* Targets::Record(nvrhi::ICommandList*, unsigned, nvrhi::ITexture*, nvrhi::ITexture*,
                                nvrhi::ITexture*, nvrhi::IBuffer*, nvrhi::IBuffer*, nvrhi::ISampler*,
                                nvrhi::IDescriptorTable*, uint32_t, const Frame&) { return nullptr; }
} // namespace renderer_clean::reconstruction
#endif

float renderer_clean::reconstruction::Jitter(uint64_t frame, unsigned base)
{
    float sample = 0.0f;
    float scale = 1.0f;
    for (auto digit = (frame % 32) + 1; digit; digit /= base) {
        scale /= float(base);
        sample += scale * float(digit % base);
    }
    return sample - 0.5f;
}
