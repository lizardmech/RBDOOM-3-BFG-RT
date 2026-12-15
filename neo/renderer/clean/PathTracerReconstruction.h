// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "NativeAdmission.h"
#include <nvrhi/nvrhi.h>
#include <string>

namespace renderer_clean::reconstruction {

enum class Mode { Off, Native, Quality, Balanced, Performance };
struct Configuration {
    Mode mode = Mode::Off;
    uint32_t width = 0, height = 0;
    uint32_t displayWidth = 0, displayHeight = 0;
    bool operator==(const Configuration& rhs) const {
        return mode == rhs.mode && width == rhs.width && height == rhs.height &&
               displayWidth == rhs.displayWidth && displayHeight == rhs.displayHeight;
    }
    bool operator!=(const Configuration& rhs) const { return !(*this == rhs); }
};

Configuration Select(uint32_t displayWidth, uint32_t displayHeight, bool allowReducedExtent);

enum class GenerationStatus { Off, NeedsReconstruction, RestartRequired, Unavailable, Paused, Measuring, Measured, Error };
struct GenerationStats {
    GenerationStatus status = GenerationStatus::Off;
    double sdkFps = 0;
    double ratio = 0;
};
GenerationStats GetGenerationStats();
enum class FrameMarker { SimulationStart, SimulationEnd, SubmitStart, SubmitEnd };
void BeginFrame(bool ptFrame, bool runningMap);
void MarkFrame(FrameMarker marker);
void SubmittedFrame(bool submitted);
void BeforePresent();
void AfterPresent(bool accepted);
void SuspendGeneration();
void SetGenerationSwapchainCompatible(bool compatible);
bool GenerationInputsReady();
bool TagPresentation(nvrhi::ICommandList*, nvrhi::ITexture* hudless, nvrhi::ITexture* ui);

void ReleaseHistory(); // At the graphics idle boundary, before changing extent.
float Jitter(uint64_t frame, unsigned base);

#if defined(_WIN32) && defined(USE_VK)
// Allows the existing Vulkan dispatcher to use the optional provider.
struct VulkanDispatch {
    void* instanceProcAddr = nullptr;
};
VulkanDispatch InitializeVulkan();
void SetVulkanAdapter(void* physicalDevice, bool samePresentQueue, bool asyncPresentMode);
void ReleaseDevice();
void ShutdownVulkan();
#endif

struct Frame {
    NativeCameraSnapshot camera, previous;
    uint64_t serial = 0;
    float jitterX = 0, jitterY = 0;
    bool reset = true;
};

class Targets {
public:
    // Prepare before jitter is enabled, so allocation failure uses ordinary PT.
    bool Prepare(nvrhi::IDevice*, const Configuration&, const std::string& shaderDirectory,
                 uint64_t budget, nvrhi::IBindingLayout* materialLayout);
    void ResetImages();
    bool FailedFor(const Configuration& request) const { return failed == request; }
    void ForgetFailure() { failed = {}; }
    uint64_t Bytes() const { return bytes; }
    nvrhi::ITexture* Record(nvrhi::ICommandList*, unsigned bank, nvrhi::ITexture* beauty,
                            nvrhi::ITexture* receiver, nvrhi::ITexture* motion,
                            nvrhi::IBuffer* currentPath, nvrhi::IBuffer* decalRows, nvrhi::ISampler* materialSampler,
                            nvrhi::IDescriptorTable* materialTable, uint32_t textureCount, const Frame&);

private:
    nvrhi::ComputePipelineHandle pipeline;
    nvrhi::BindingLayoutHandle layout;
    struct GuideBindings {
        nvrhi::BindingSetHandle set;
        nvrhi::IBuffer* currentPath = nullptr;
        nvrhi::IBuffer* decalRows = nullptr; // Kept alive by the set.
    };
    std::array<GuideBindings, 2> sets;
    std::array<nvrhi::TextureHandle, 7> textures;
    Configuration active, failed;
    uint64_t bytes = 0;
};

} // namespace renderer_clean::reconstruction
