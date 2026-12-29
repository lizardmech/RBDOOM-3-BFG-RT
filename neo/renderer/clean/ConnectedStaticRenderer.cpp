// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include <ctime>
#include "../../d3xp/Game_local.h"
#include "../../framework/InventoryPaths.h"
#include "../Model_local.h"
#include "../Framebuffer.h"
#include "../RenderBackend.h"
#include "../../ui/UserInterface.h"
#include "../BinaryImage.h"
#include "../DXT/DXTCodec.h"
#include "../../idlib/hashing/CRC32.h"
#include "../../libs/stb/stb_image.h"
#include "../../libs/stb/stb_image_write.h"
#include "ConnectedFramePreparation.h"
#include "PtFixtureCapture.h"
#include "PtDynamicLights.h"
#include "PtFixtureGeometry.h"
#include "PtFixturePresets.h"
#include "PtFixtureInspection.h"
#include "../../framework/KeyInput.h"
#include "../../framework/Console.h"
#include "../../tools/imgui/lighteditor/LightEditor.h"
#include <mutex>
#include "ConnectedStaticGpu.h"
#include "CompiledDecalGeometry.h"
#include <unordered_set>
#include "ConnectedMd5Preparation.h"
#include "MaterialSurfaceClassifier.h"
#include "UnifiedShadingCache.h"
#include "UnifiedRigidScene.h"
#include "WorldScreenPriority.h"
#include "TransientCards.h"
#include "TransientCardViewPolicy.h"
#include "WorldScreenLightSlots.h"
#include "UnifiedSkinnedScene.h"
#include "NativeAreaMaterialInputs.h"
#include "NativeSourceProvider.h"
#include "NativeCoverage.h"
#include "NativeOwnedAllocationPlans.h"
#include "NativeDeclEpoch121.h"
#include "NativeSkyGpu.h"
#include "NativeFrontendController.h"
#include "NativeBoundaryObserver.h"
#include "OwnedFrameHandoff.h"
#include "StaticDiagnosticSelection.h"
#include "WarmTiming127.h"
#include "AreaProof127.h"
#include "../../idlib/ParallelJobList.h"
#include "../../sys/DeviceManager.h"
#include <optional>
#include <cfenv>
#include <cstdio>
#include <cerrno>
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#endif
#include <chrono>
#include <map>
#include <tuple>
#include <iomanip>
#include <locale>
#include <utility>
#include <sstream>
#include "../../imgui/BFGimgui.h"
#include <set>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <thread>
#include <type_traits>

extern DeviceManager *deviceManager;

static idCVar r_cleanNativeCoverage("r_cleanNativeCoverage","0",
    CVAR_RENDERER|CVAR_INIT|CVAR_BOOL,"Private native cold coverage JSONL report");

static idCVar r_pt("r_pt", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_NOCHEAT,
    "Render the world with path tracing (1) or rasterization (0)");
static idCVar r_PTanalyticscale("r_PTanalyticscale", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NOCHEAT,
    "Path-traced analytic light intensity multiplier", 0.f, 100.f);
static idCVar r_PTemissivescale("r_PTemissivescale", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NOCHEAT,
    "Path-traced surface emission intensity multiplier", 0.f, 100.f);
static idCVar r_PTemissivemapcontrast("r_PTemissivemapcontrast", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NOCHEAT,
    "Reduce baked halos in path-traced native emissive textures", 0.f, 1.f);
static idCVar r_PTscreenbrightness("r_PTscreenbrightness", "1", CVAR_RENDERER | CVAR_FLOAT | CVAR_ARCHIVE | CVAR_NOCHEAT,
    "Linear brightness multiplier for live PT world screens", 0.f, 100.f);
static idCVar r_PTscreenviewclamp("r_PTscreenviewclamp", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NOCHEAT,
    "Maximum direct-view brightness multiplier for world screen artwork (0 disables the cap)", 0.f, 100.f);
static idCVar r_PTemissiveviewclamp("r_PTemissiveviewclamp", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NOCHEAT,
    "Maximum direct-view multiplier for ordinary PT material emission (0 disables the cap)", 0.f, 100.f);
static idCVar r_PTskyboxscale("r_PTskyboxscale", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NOCHEAT,
    "Path-traced sky and environment intensity multiplier", 0.f, 100.f);

static bool ptVulkanAvailable = false;
static bool ptEnabledForFrame = false;
static bool reportRasterWorld = false;
static renderer_clean::connected::PtLightScales ptLightScales;
static float ptScreenViewGain = 1.f;
static float ptEmissiveViewGain = 1.f;

static constexpr float DirectViewGain(float gain, float cap) {
  return cap > 0.f && cap < gain ? cap : gain;
}

static_assert(DirectViewGain(5.f, 0.f) == 5.f && DirectViewGain(5.f, 1.f) == 1.f &&
              DirectViewGain(0.5f, 1.f) == 0.5f && DirectViewGain(0.f, 1.f) == 0.f);
static idCVar r_cleanEventFedAuditRoots123("r_cleanEventFedAuditRoots123", "0",
    CVAR_RENDERER | CVAR_INTEGER, "Bound explicit event-fed audit to initial accepted CPU roots (0 unlimited, max16)");
static idCVar r_cleanWarmDeferEventReports127("r_cleanWarmDeferEventReports127", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Defer routine retained event reports with warm timing after the startup receipt");
static idCVar r_cleanEventFedStatic121("r_cleanEventFedStatic121", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Experimental writer-fed constant opaque rigid capture; default off");
static idCVar r_cleanEventFedAudit121("r_cleanEventFedAudit121", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Untimed legacy oracle for certified static records; default off");
static idCVar r_cleanStaticConfig(
    "r_cleanStaticConfig", "", CVAR_RENDERER | CVAR_INIT,
    "Owned static renderer configuration file, relative to native filesystem");
static idCVar r_cleanCompiledVisibleSky("r_cleanCompiledVisibleSky", "0",
    CVAR_RENDERER|CVAR_INIT|CVAR_BOOL, "Show fixed native sky apertures in compiled-world primary rays");
// Only the regular RT build may use packaged shaders without a developer
// inventory. Diagnostic and readback routes still require explicit isolation.
static bool InstalledPtRuntime() {
#if defined(PT_BASELINE)
  return !inventory_paths::Enabled();
#else
  return false;
#endif
}
bool renderer_clean::CompiledVisibleSkyEnabled() {
  return r_cleanCompiledVisibleSky.GetBool() && (InstalledPtRuntime() || inventory_paths::Enabled()) &&
      cvarSystem->GetCVarBool("r_cleanCompiledWorldOnly");
}
static idCVar r_cleanCompiledWorldOnly("r_cleanCompiledWorldOnly", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Render one immutable compiled map publication with fresh camera views");
static idCVar r_cleanCompiledMuzzleLight("r_cleanCompiledMuzzleLight", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL, "Admit the compiled local view weapon's native muzzle light");
static idCVar r_cleanCompiledAuthoredLights("r_cleanCompiledAuthoredLights", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Use current map-authored point lights in the compiled world diagnostic");
static idCVar r_cleanCompiledEmission("r_cleanCompiledEmission", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Restore fixed textured emission on opaque compiled world areas");
static idCVar r_cleanCorePreview("r_cleanCorePreview", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Opt-in ongoing supported-core preview with normal camera/HUD and explicit omissions; not complete gameplay");
static idCVar
    r_cleanStaticEnpro("r_cleanStaticEnpro", "0",
                       CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
                       "Explicit filtered Enpro first-image diagnostic, then "
                       "quit; never full-scene gameplay admission");
static idCVar
    r_cleanStaticEnproSceneOnly("r_cleanStaticEnproSceneOnly", "0",
                                CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
                                "Diagnostic only: display the RT scene without "
                                "native GUI/cinematic overlays");
static idCVar r_cleanStaticEnproFrames(
    "r_cleanStaticEnproFrames", "1", CVAR_RENDERER | CVAR_INIT | CVAR_INTEGER,
    "Finite current-native-frame diagnostic target before readback and quit", 1,
    64);
static idCVar r_cleanStaticEnproHistoryProbe(
    "r_cleanStaticEnproHistoryProbe", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Final diagnostic frame only: save raw HDR, path history and NEE cache");
static idCVar r_cleanStaticEnproPoolProfile(
    "r_cleanStaticEnproPoolProfile", "0", CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Isolated finite Enpro profile: omit raw response handles and exercise bundle reuse");
static idCVar r_cleanFramePipeline("r_cleanFramePipeline", "0",
                                   CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
                                   "Opt-in coherent one-frame CPU preparation "
                                   "and object-local rigid publication");
static idCVar r_cleanStaticEnproMembershipProbe(
    "r_cleanStaticEnproMembershipProbe", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Isolated filtered diagnostic only: add/free/reuse one preloaded rigid source");
static idCVar r_cleanStaticEnproAppendProbe(
    "r_cleanStaticEnproAppendProbe", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Isolated filtered diagnostic only: separately load/register a native rigid owner, then append its GPU source");
static idCVar r_cleanStaticEnproAppendImage(
    "r_cleanStaticEnproAppendImage","0",CVAR_RENDERER|CVAR_INIT|CVAR_BOOL,
    "Isolated append diagnostic only: native material and byte-identical packaged diffuse alias");
static idCVar r_cleanStaticEnproCutoutView("r_cleanStaticEnproCutoutView","0",CVAR_RENDERER|CVAR_INIT|CVAR_BOOL,
    "Isolated Enpro diagnostic only: fixed real native cutout-surface view; never a gameplay camera");
static idCVar r_cleanStaticEnproMd5Probe("r_cleanStaticEnproMd5Probe","0",CVAR_RENDERER|CVAR_INIT|CVAR_BOOL,
    "Isolated MD5 diagnostic only: cycle one existing supported native owner's authored animation and focus the camera");
static idCVar r_cleanStaticEnproMd5Late("r_cleanStaticEnproMd5Late","0",CVAR_RENDERER|CVAR_INIT|CVAR_BOOL,
    "Isolated MD5 diagnostic only: hide the real probe owner before initial registration, then show it after two GPU frames");
extern idCVar com_cleanCloseClockReceipt;

namespace renderer_clean::connected {
namespace {
void AbortCaptureOverlap96() noexcept;
uint64_t QueueRetainedGpuPayload96();

struct Frame {
  std::shared_ptr<const OwnedNativeRoot> root;
  AdmissionError error;
  bool dropWriterConflict = false;
  std::shared_ptr<const CompiledWorldPublication> compiled;
  std::shared_ptr<const CompiledMoverState> compiledMovers;
  std::shared_ptr<const UnifiedRigidFrameUpdate> unifiedRigid;
  std::shared_ptr<const UnifiedSkinnedFrameUpdate> unifiedSkinned;
  std::shared_ptr<const UnifiedShadingAppend> unifiedShading;
  uint32_t unifiedTotalMaterials = 0;
  uint32_t unifiedTotalImages = 0;
  std::shared_ptr<const CompiledLightFrame> compiledLights;
  bool nativeCinematic=false;
  uint64_t compiledCaptureUs=0;
  warm_timing::CaptureSlices slices;
  int muzzleSlot=-1, muzzleAge=-1, muzzleClip=-1;
  uint64_t moverRevision=0;
  RootStamp stamp{};
  NativeCameraSnapshot camera{};
};
OwnedFrameHandoff<Frame> frames;
std::unique_ptr<FramePreparation> preparation;
bool coldPreparation = true;
std::unique_ptr<NativeFrontendController> controller;
NativeFrontendConfig config;
UnifiedSkinnedArenaLimits configuredSkinnedLimits;
std::shared_ptr<const CompiledWorldPublication> compiledWorld;
std::vector<std::array<float, 3>> dynamicAreaEmitterColors;
std::shared_ptr<const std::vector<gpu::RigidConditionalEmission>> areaArtwork;
std::unordered_map<int,std::vector<size_t>> decalOwnerSlots;
std::map<size_t,gpu::Uint4> decalOwnerPending;
std::atomic<bool> areaDecalInputAlias{false};
std::shared_ptr<const std::vector<gpu::Uint4>> decalOwnerValues;
std::shared_ptr<const std::vector<gpu::Uint4>> projectedDecalRows;
std::shared_ptr<const std::map<uint32_t,gpu::Uint4>> boundDecalRows;
std::map<int,std::vector<size_t>> boundDecalSources;
std::map<int,std::set<int>> boundDecalEntities;
std::map<int,uint32_t> boundDecalInstances;
std::set<int> boundDecalDirty;
uint64_t boundDecalDeclEpoch=0;
std::shared_ptr<const std::vector<gpu::RigidConditionalEmission>> areaLayers;
std::array<float, MAX_GLOBAL_SHADER_PARMS> areaLayerGlobals{};
std::vector<CompiledLayeredAreaEmitter> areaLayerInputs;
std::shared_ptr<const std::vector<gpu::AreaAnimatedUv>> areaUvs;
std::shared_ptr<const GlassOwners> areaGlass;

void UpdateAreaGlass(const idRenderWorldLocal &world, int slot, const idRenderEntityLocal *def,
    const GlassOwner &sealed, const GlassOwners &sealedOwners) {
  const auto &before = areaGlass ? *areaGlass : sealedOwners;
  const bool current = def && def == sealed.areaOwner && world.CleanAreaDirectoryOwned() &&
      def->CleanOwnedAreaInputs() && def->ReadCleanParms().hModel == sealed.areaModel;
  const auto key = uint32_t(slot);
  if (current == (before.count(key) != 0)) return;
  auto after = std::make_shared<GlassOwners>(before);
  if (current) (*after)[key] = sealed;
  else after->erase(key);
  areaGlass = std::move(after);
}
std::vector<CompiledAnimatedAreaUv> areaUvInputs;
std::array<float, MAX_GLOBAL_SHADER_PARMS> areaUvGlobals{};
std::unique_ptr<UnifiedShadingCache> unifiedShading;
struct UnifiedRigidRuntime {
  RigidModelCache cache;
  SparseRigidEntityTable table;
  uint64_t worldEpoch = 0;
};
std::unique_ptr<UnifiedRigidRuntime> unifiedRigid;
struct UnifiedSkinnedRuntime {
  SkinnedModelCache cache;
  SparseSkinnedEntityTable table;
  uint64_t worldEpoch = 0;
};
std::unique_ptr<UnifiedSkinnedRuntime> unifiedSkinned;
nvrhi::StagingTextureHandle compiledFirstLdr, compiledAlbedoReadback, compiledClosedDoorIdentity;
nvrhi::StagingTextureHandle compiledClosedDoorPosition;
uint64_t compiledFirstCamera = 0;
uint32_t compiledAccepted = 0;
uint64_t compiledTimedCaptureUs=0;
warm_timing::CaptureSlices compiledSlices;

struct CompiledTimingTotals {
  struct LayerTiming {
    uint64_t frames=0, captureUs=0, recordUs=0, rows=0, triangles=0, normalized=0, lightBytes=0;
  } layered[2];
  struct UvTiming {
    uint64_t frames=0, captureUs=0, recordUs=0, uploadBytes=0;
  } animatedUv[2];
  uint32_t warmFrames=0,moving=0,tlas=0,blas=0;
  uint32_t skinBuilds=0,skinUpdates=0,skinReleased=0,skinAppendedSources=0,peakSkinChildren=0;
  uint64_t geometryBytes=0,materialBytes=0,skinSourceBytes=0;
  uint64_t peakKnownGpuBytes=0,coldPrepareUs=0,firstRecordUs=0;
} compiledTimingTotals;
struct CompiledPlayReceipt {
  NativeCameraSnapshot recordedCamera{};
  uint64_t serial=0,lastRoot=0,lastPresent=0;
  int lastTick=0,clip=-1;
  unsigned bankBits=0,presents=0,skinFrames=0,weaponFrames=0;
  unsigned muzzleFrames=0,clipDecreases=0;
  unsigned cinematicFrames=0,cinematicBanks=0;
  int firstCinematicTick=0,lastCinematicTick=0;
  bool sawCinematic=false;
  uint64_t handoffSerial=0;
  int recordedTime=0;
} compiledPlay;

bool ContinuousCompiledEnpro() {
  return r_cleanCompiledWorldOnly.GetBool() && !r_cleanStaticEnpro.GetBool();
}

bool CompiledWarmTiming() {
  return r_cleanCompiledWorldOnly.GetBool() && cvarSystem->GetCVarBool("r_cleanWarmTiming127");
}
bool CompiledMuzzleProbe() {
  return inventory_paths::Enabled() && r_cleanStaticEnpro.GetBool() &&
      cvarSystem->GetCVarInteger("g_cleanCompiledMuzzleShotTick") > 0;
}
struct CompiledMuzzleWitness {
  nvrhi::BufferHandle direct;
  nvrhi::StagingTextureHandle identity;
  RootStamp stamp;
  bool sampled=false, sawNative=false;
  unsigned samples=0;
  int nextSampleAge=33;
  uint32_t hits=0, retired=UINT32_MAX;
} compiledMuzzleWitness;
struct CompiledMovingTiming {
  struct Sample {
    uint64_t root=0,serial=0,view=0;
    int time=0,timeOne=0;
    unsigned skin=0,refits=0,builds=0,tlas=0,movers=0,weapon=0;
    int muzzleSlot=-1, muzzleAge=-1, muzzleClip=-1;
    uint32_t muzzleDense=UINT32_MAX, muzzleRetired=UINT32_MAX;
    uint64_t moverRevision=0;
    uint32_t rigidWrites=0,bank=0;
  };
  bool armed=false;
  int requestedMoveableTick=0, issuedMoveableTick=0;
  uint64_t heldMoveableAffine=0, firstMoveableSerial=0;
  size_t firstMoveableSample=0;
  size_t count=0;
  std::array<Sample,220> samples{};
  uint64_t recordedView=0;
  int recordedTimeOne=0;
  int muzzleSlot=-1, muzzleAge=-1, muzzleClip=-1;
  uint64_t moverRevision=0;
} compiledMovingTiming;
bool CompiledFileDoorProbe() { return false; }
bool CompiledSkinDoorProbe() { return false; }
const char* CompiledFileDoorProbeName(bool second) {
  if(CompiledSkinDoorProbe())return second ? "func_door_370" : "func_door_369";
  return second ? "func_door_1710" : "func_door_1709";
}
bool CompiledFileDoorTiming() {
  return CompiledWarmTiming() && inventory_paths::Enabled() && CompiledFileDoorProbe();
}
bool CompiledSkinDoorControl() {
  return CompiledFileDoorTiming() && CompiledSkinDoorProbe() && warm_timing::CompiledGpuPassConfigured();
}
constexpr unsigned CompiledSkinDoorOpenAfterRoot = 67;
constexpr size_t CompiledSkinDoorSamples = 144;
bool CompiledMoveableMotionTiming() {
  return CompiledWarmTiming() && inventory_paths::Enabled() &&
      (compiledMovingTiming.requestedMoveableTick || cvarSystem->GetCVarInteger("g_cleanCompiledMoveableTick")==-2);
}

std::array<float,10> compiledSkinViews{};
bool compiledSkinViewsReady = false;
std::shared_ptr<const CompiledMoverState> compiledSkinRecordedMovers;
struct CompiledSkinReadback {
  nvrhi::StagingTextureHandle identity, position, flags, albedo;
  std::shared_ptr<const CompiledMoverState> movers;
  RootStamp stamp{};
  uint64_t serial=0, camera=0;
};
CompiledSkinReadback compiledRedReadback;
bool SelectedSubset() { return config.filteredStaticDiagnostic || config.corePreview; }
bool DiagnosticRawEvidence() {
  return r_cleanStaticEnpro.GetBool() && !r_cleanStaticEnproPoolProfile.GetBool();
}
template<class T> const char *SelectedExclude(const T &v) {
  return StaticDiagnosticExclude(v, config.corePreview);
}
const char *SelectedSurfaceExclude(const idRenderEntityLocal &v, int ordinal) {
  return StaticDiagnosticSurfaceExclude(v, ordinal, config.corePreview);
}
std::vector<SupportedNativeSource> sources;
idRenderWorldLocal *registeredWorld = nullptr;
std::string registeredMap, shaderDirectory;
uint64_t epoch = 0, gpuBytes = 0;
uint32_t rootSlots = 0, gpuSceneVersions = 0;
bool configured = false, configureAttempted = false, opened = false,
     resetRequested = false, printed = false;
AdmissionError failure;
RootStamp droppedWriterRoot;
bool firstWriterDropRecorded = false;
bool writerDropReceiptOpen = false;

bool SameSceneEpoch(const RootStamp &left, const RootStamp &right) noexcept {
  return left.Valid() && right.Valid() && left.world == right.world &&
         left.config == right.config && left.history == right.history;
}
uint32_t startupPrepareMs=0;
uint64_t startupFrame=0;
bool startupReady=false,startupPublished=false;
std::chrono::steady_clock::time_point poseAcceptanceStart;
bool poseAcceptancePending=false;
std::chrono::steady_clock::time_point startupDeadline;
constexpr const char *StartupPendingReason="Initial preview source preparation is in progress";
bool StartupPending() {return config.corePreview && startupPrepareMs && startupFrame && !startupReady;}
void ClearStartup() {
  startupFrame=0;startupReady=startupPublished=false;startupDeadline={};
  poseAcceptancePending=false;poseAcceptanceStart={};
}
struct Exclusion {
  int slot;
  std::string kind, name, reason;
  uint64_t surfaces;
};
std::vector<Exclusion> exclusions;
bool previewReportRequested = true, previewReportDetails = false;
// Value-only diagnostics for sampled submitted roots. No resource/root owners,
// extra clock reads, per-frame printing or GPU/presentation durations.
struct CpuRecordOutlier105 {
  uint64_t world=0,config=0,history=0,root=0,serial=0,predecessor=0;
  uint64_t record=0,validation=0,setup=0,publication=0,uploads=0,
      skin=0,skinInitialize=0,skinRecord=0,tlas=0;
  uint32_t skinChildren=0,skinVertices=0,skinBuilds=0,skinUpdates=0,
      skinAppendedSources=0,newSourceBatches=0,blasBuilds=0,tlasBuilds=0;
};
struct CpuRecordOutliers105 {
  std::array<CpuRecordOutlier105,8> rows{};
  uint32_t used=0;
};
static_assert(sizeof(CpuRecordOutliers105)<=1280,"Fixed scalar diagnostic storage, outside charged scene payloads");
struct CpuProfileSummary {
  enum SetupOutcome { SetupSmp, SetupNoSerial, SetupBound, SetupLatched,
    SetupConfigureFailed, SetupBindFailed, SetupReady, SetupException, SetupCount };
  enum ConfigureOutcome { ConfigureOk, ConfigureFailed, ConfigureException, ConfigureCount };
  NativeFrontendFrameTiming::Bucket setup[SetupCount]{}, configure[ConfigureCount]{};
  NativeFrontendFrameTiming controller;
  struct BeginBucket {
    uint64_t count=0,totalUs=0,maxUs=0;
    void Add(uint64_t us) {++count;totalUs+=us;maxUs=std::max(maxUs,us);}
  } beginOk,beginPending,beginFailed, endCaptured,endRejected,endOther;
  struct CaptureAttemptBucket {
    uint64_t count=0,elapsedUs=0,assetBindingsUs=0,admissionValidateUs=0,
             admissionCopyUs=0,materialEvaluations=0;
    NativeRootCopyStats frontendCopies;
    NativeAdmissionCopyStats admissionCopies;
    void Add(const NativeFrontendAttemptProfile &a) {
      ++count;elapsedUs+=a.elapsedUs;assetBindingsUs+=a.capture.assetBindingsUs;
      admissionValidateUs+=a.capture.admissionValidateUs;admissionCopyUs+=a.capture.admissionCopyUs;
      materialEvaluations+=a.capture.materialEvaluations;
      frontendCopies.Add(a.capture.rootCopies[static_cast<size_t>(NativeRootCopyPhase::Frontend)]);
      admissionCopies.Add(a.capture.admissionCopies);
    }
  } captureAccepted,captureRejected;
  // Scalar evidence only: no native pointer, payload owner or GPU reader is kept.
  NativeRetainedProfile firstRetainedRejected;
  struct RetainedTrace {
    RootStamp stamp;uint64_t cpuVersion=0,reasons=0,rawFields=0,factoryFields=0;
    NativeRetainedReseedReason first=NativeRetainedReseedReason::None;
    InstanceHandle entity;NativeRetainedDependencyChange dependency;
    NativeRetainedEntityDiagnostic omittedChange,currentInput,membershipChange;
    uint64_t omittedInputReuses=0,omittedSkinInputReuses=0,omittedTrackedBoundsReuses=0,omittedAdds=0,omittedRemovals=0,omittedReplacements=0,ignoredReferenceSoundInputs=0;
    bool reseeded=false,cpuApplied=false;
  };
  std::array<RetainedTrace,8> retainedTrace{};
  uint32_t retainedTraceCount=0;
  RootStamp lastRetainedAttempt;
  uint64_t retainedAttempts=0,retainedReseeds=0,retainedCpuApplied=0,retainedIgnoredReferenceSoundInputs=0;
  // Every matching attempt contributes reason bits, even if its prospective
  // cold transaction later fails. Detail storage stays at its existing8 rows.
  std::array<uint64_t,10> retainedReseedReasons99{};
  uint64_t retainedProspectiveReseeds99=0,retainedReseedDetailOverflow99=0;
  struct MembershipTrace101 {
    RootStamp stamp;NativeRetainedEntityDiagnostic change;
    uint64_t candidates=0,reuses=0,projections=0,scratch=0,omittedProjections=0,omittedScratch=0;
    bool cpuApplied=false,reseeded=false;
  };
  std::array<MembershipTrace101,8> membershipTrace101{};
  uint32_t membershipTraceCount101=0;
  uint64_t membershipAttempts101=0,membershipCandidates101=0,membershipReuses101=0;
  uint64_t membershipProjections101=0,membershipScratchMax101=0,membershipDetailOverflow101=0;
  uint64_t omittedProjections101=0,omittedScratchMax101=0;
  uint64_t omittedPrunedSources101=0,omittedPrunedSkins101=0,omittedPrunedMaterials101=0,omittedPrunedImages101=0;
  uint64_t retainedRejectedMatched=0,retainedRejectedNotEntered=0;
  uint64_t captureSkipped=0; // Controller rejected before NativeGameFrontend::View.
  uint64_t samples=0,lastSerial=0;
  CpuRecordOutliers105 recordOutliers105;
  uint64_t responsePoolUsed=0,responsePoolAllocated=0,responseCopyBytes=0;
  std::array<uint64_t,73> total{},maximum{};
  std::array<uint64_t,42> work{};
  std::array<uint64_t,NativeBindingSampleCount> bindingEligible{},bindingCalls{},bindingNs{};
  std::array<NativeRootCopyStats,NativeRootCopyPhaseCount> rootCopies{};
  GpuFrameInfo::RecordProfile sceneWork{}; // Only scene* detail fields are accumulated here.
  std::array<uint64_t,DescriptorEventCount> descriptorEvents{};
  std::array<uint64_t,EmissionEventCount> emissionEvents{};
  EmissionDifference emissionExample{};
  uint64_t emissionExampleRoot=0;
} cpuProfile;
// Disabled scopes perform no clock reads or aggregate writes. Outcome defaults
// to exception so all enabled exits, including unwinding, are recorded once.
struct SetupProfileScope {
  NativeFrontendFrameTiming::Bucket *bucket=nullptr;
  std::chrono::steady_clock::time_point start{};
  SetupProfileScope(bool enabled,NativeFrontendFrameTiming::Bucket &initial) noexcept {
    if(enabled){bucket=&initial;start=std::chrono::steady_clock::now();}
  }
  void Outcome(NativeFrontendFrameTiming::Bucket &next) noexcept {if(bucket)bucket=&next;}
  ~SetupProfileScope() {
    if(bucket)bucket->Add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now()-start).count()));
  }
};
bool HasJoinedFrameProfile() noexcept {
  for(const auto &b:cpuProfile.setup)if(b.count)return true;
  for(const auto &b:cpuProfile.configure)if(b.count)return true;
  for(const auto &b:cpuProfile.controller.construct)if(b.count)return true;
  for(const auto &b:cpuProfile.controller.finish)if(b.count)return true;
  return false;
}
const std::array<const char*,NativeBindingSampleCount> bindingSampleNames={
  "owner_checks","vector_reserves","surface_filter","material_remap",
  "material_selection","uv_opacity_rules","dependencies","ordinary_membership_and_diffuse_append"};
const std::array<const char*,73> cpuProfileNames={
  "capture","source_worker","light_worker","cold_join","record","merge","submission",
  "owner_capture","asset_preflight","asset_bindings","native_preflight","portal","native_resolve","native_lights",
  "admission_validate","admission_copy","source_publish",
  "record_validation","record_setup_retirement","record_publication","record_uploads","record_skin","record_TLAS_hot","record_passes",
  "skin_initialize_record","skin_record","material_uv_record","scene_update_record","hot_dispatch",
  "primary_dispatch","emitter_dispatch","nee_dispatch","direct_dispatch","path_dispatch","best_dispatch","temporal_dispatch","spatial_dispatch",
  "source_registration","material_selection","primary_uv_evaluation","normal_uv_evaluation","material_uv_worker","material_selection_lookup",
  "record_membership","record_descriptors",
  "asset_surface_provider_bind","admission_entity_checks","admission_sampler_checks","admission_full_image_check",
  "record_static_certificate","record_light_certificate","record_emission_certificate","record_sky_certificate",
  "record_analytic_remap","record_source_shading","record_emission_remap","record_scene_prepare",
  "retained_guard_census","retained_guard_lifetimes","retained_guard_geometry","retained_guard_selection_inputs",
  "retained_lifetime","retained_geometry","retained_setup","retained_selection_inputs","retained_selection_scratch",
  "retained_census","retained_dependency_poll","retained_demand","retained_current","retained_validate","retained_copy","retained_finalize"};
const std::array<const char*,42> cpuWorkNames={"material_evaluations","material_payload_allocations","material_copy_bytes",
  "packed_image_checks","image_fact_reuses","model_lookup_slots","extra_image_lookup_slots","registered_sources","material_payload_reuses","material_declaration_allocations",
  "material_selection_builds","material_selection_hits","primary_uv_calls","normal_uv_calls","known_ready_source_reuses",
  "material_uv_plane_allocations","material_uv_plane_reuses","material_uv_CPU_bytes","material_uv_upload_bytes","material_uv_GPU_copy_bytes",
  "material_declaration_selection_checks","material_declaration_selection_reuses","diagnostic_selection_checks","diagnostic_selection_reuses",
  "descriptor_sets_created","descriptor_versions_reused","asset_surface_provider_bind_calls","admission_full_image_calls",
  "dependency_entity_visits","dependency_bind_vertex_span_bytes","dependency_bind_index_span_bytes","dependency_bind_snapshot_bytes",
  "source_owner_hint_checks","source_owner_hint_hits","source_owner_search_visits",
  "image_owner_hint_checks","image_owner_hint_hits","image_owner_scan_visits",
  "geometry_witness_certify_vertices","geometry_witness_hits","geometry_witness_requested_bytes","geometry_witness_fallback_vertices"};
void SampleRecordOutlier105(const GpuFrameInfo &f) noexcept {
  // Submitted's existing renderer-owner sampling interval also owns cpuProfile.
  // This fixed scalar extension shares that ordering; it adds no cross-thread
  // publication or independently callable sampler.
  auto &out=cpuProfile.recordOutliers105;const auto &r=f.recordProfile;
  if(out.used==out.rows.size() && f.timings.recordUs<=out.rows[out.used-1].record)return;
  CpuRecordOutlier105 row;
  row.world=f.stamp.world;row.config=f.stamp.config;row.history=f.stamp.history;row.root=f.stamp.root;
  row.serial=f.serial;row.predecessor=f.predecessorSerial;row.record=f.timings.recordUs;
  row.validation=r.validation;row.setup=r.setup;row.publication=r.publication;row.uploads=r.uploads;
  row.skin=r.skin;row.skinInitialize=r.skinInitialize;row.skinRecord=r.skinRecord;row.tlas=r.tlasHot;
  row.skinChildren=f.skinChildren;row.skinVertices=f.skinVertices;row.skinBuilds=f.skinBuilds;row.skinUpdates=f.skinUpdates;
  row.skinAppendedSources=f.skinAppendedSources;row.newSourceBatches=f.newSourceBatches;
  row.blasBuilds=f.blasBuilds;row.tlasBuilds=f.tlasBuilds;
  uint32_t at=out.used<out.rows.size()?out.used++:out.used-1;
  out.rows[at]=row;
  for(;at && out.rows[at].record>out.rows[at-1].record;--at)std::swap(out.rows[at],out.rows[at-1]);
}
void SampleCpuProfile(const GpuFrameInfo &f) {
  if(!f.timings.captureProfile.enabled || !f.serial || f.serial==cpuProfile.lastSerial)return;
  const auto &t=f.timings;const auto &p=t.captureProfile;const auto &r=f.recordProfile;
  const std::array<uint64_t,73> values={t.captureUs,t.sourcePrepareUs,t.lightPrepareUs,t.coldJoinUs,t.recordUs,t.mergeUs,t.submitUs,
    p.gameOwnersUs,p.assetPreflightUs,p.assetBindingsUs,p.nativePreflightUs,p.portalUs,p.nativeResolveUs,p.nativeLightsUs,
    p.admissionValidateUs,p.admissionCopyUs,p.sourcePublishUs,r.validation,r.setup,r.publication,r.uploads,r.skin,r.tlasHot,r.passes,
    r.skinInitialize,r.skinRecord,r.materialUvRecord,r.sceneUpdate,r.hotDispatch,
    r.primaryDispatch,r.emitterDispatch,r.neeDispatch,r.directDispatch,r.pathDispatch,r.bestDispatch,r.temporalDispatch,r.spatialDispatch,
    p.sourceRegistrationUs,p.selectionNs/1000,p.primaryUvNs/1000,p.normalUvNs/1000,f.materialUvWorkerUs,p.declarationSelectionNs/1000,r.membership,r.descriptors,
    p.assetProviderBindNs/1000,p.admissionEntityChecksUs,p.admissionSamplerChecksUs,p.admissionUniqueImageNs/1000,
    r.staticCertificate,r.lightCertificate,r.emissionCertificate,r.skyCertificate,r.analyticRemap,r.sourceShading,r.emissionRemap,r.scenePrepare,
    p.retainedGuardCensusUs,p.retainedGuardLifetimesUs,p.retainedGuardGeometryUs,p.retainedGuardSelectionInputsUs,
    p.retainedLifetimeUs,p.retainedGeometryUs,p.retainedSetupUs,p.retainedSelectionInputsUs,p.retainedSelectionScratchUs,
    p.retainedCensusUs,p.retainedDependencyPollUs,p.retainedDemandUs,p.retainedCurrentUs,p.retainedValidateUs,p.retainedCopyUs,p.retainedFinalizeUs};
  ++cpuProfile.samples;cpuProfile.lastSerial=f.serial;
  SampleRecordOutlier105(f);
  cpuProfile.responsePoolUsed+=f.responsePoolUsed?1u:0u;
  cpuProfile.responsePoolAllocated+=f.responsePoolAllocated?1u:0u;
  cpuProfile.responseCopyBytes+=f.responseCopyBytes;
  for(size_t i=0;i<values.size();++i){cpuProfile.total[i]+=values[i];cpuProfile.maximum[i]=std::max(cpuProfile.maximum[i],values[i]);}
  const std::array<uint64_t,42> work={p.materialEvaluations,f.copies.materialPayloadAllocations,f.copies.materialBytes,
    p.packedImageChecks,p.imageFactReuses,p.modelLookupSlots,p.extraImageLookupSlots,p.registeredSources,f.copies.materialPayloadReuses,f.copies.materialDeclarationAllocations,
    p.selectionBuilds,p.selectionCacheHits,p.primaryUvCalls,p.normalUvCalls,p.knownReadySources,f.materialUvPlaneAllocations,
    f.materialUvPlaneReuse,f.materialUvCpuBytes,f.materialUvUploadBytes,f.materialUvGpuCopyBytes,p.declarationSelectionChecks,p.declarationSelectionReuses,
    p.diagnosticSelectionChecks,p.diagnosticSelectionReuses,f.descriptorSetsCreated,f.descriptorVersionsReused,p.assetProviderBindCalls,p.admissionUniqueImageCalls,
    p.dependencyEntityVisits,p.dependencyBindVertexSpanBytes,p.dependencyBindIndexSpanBytes,p.dependencyBindSnapshotBytes,
    p.sourceOwnerHintChecks,p.sourceOwnerHintHits,p.sourceOwnerSearchVisits,p.imageOwnerHintChecks,p.imageOwnerHintHits,p.imageOwnerScanVisits,
    p.geometryWitnessCertifyVertices,p.geometryWitnessHits,p.geometryWitnessBytes,p.geometryWitnessFallbackVertices};
  for(size_t i=0;i<work.size();++i)cpuProfile.work[i]+=work[i];
  for(size_t i=0;i<NativeBindingSampleCount;++i) {
    cpuProfile.bindingEligible[i]+=p.bindingEligible[i];
    cpuProfile.bindingCalls[i]+=p.bindingSampleCalls[i];
    cpuProfile.bindingNs[i]+=p.bindingSampleNs[i];
  }
  for(size_t i=0;i<NativeRootCopyPhaseCount;++i)cpuProfile.rootCopies[i].Add(p.rootCopies[i]);
  auto &scene=cpuProfile.sceneWork;
  scene.sceneSnapshotCopyUs+=r.sceneSnapshotCopyUs;scene.sceneSealUs+=r.sceneSealUs;
  scene.sceneSnapshotCopies+=r.sceneSnapshotCopies;scene.sceneSnapshotRows+=r.sceneSnapshotRows;
  scene.sceneSnapshotBorrows+=r.sceneSnapshotBorrows;scene.sceneSnapshotBorrowedRows+=r.sceneSnapshotBorrowedRows;
  scene.sceneSnapshotBytes+=r.sceneSnapshotBytes;scene.sceneMeshCandidates+=r.sceneMeshCandidates;
  scene.scenePreviousRows+=r.scenePreviousRows;scene.scenePublishedRows+=r.scenePublishedRows;
  scene.sceneDrawableRows+=r.sceneDrawableRows;
  for(size_t i=0;i<f.descriptorEvents.size();++i)cpuProfile.descriptorEvents[i]+=f.descriptorEvents[i];
  for(size_t i=0;i<f.emissionDifference.events.size();++i)cpuProfile.emissionEvents[i]+=f.emissionDifference.events[i];
  if(!cpuProfile.emissionExample.hasExample && f.emissionDifference.hasExample) {
    cpuProfile.emissionExample=f.emissionDifference;cpuProfile.emissionExampleRoot=f.stamp.root;
  }
}
// Only value diagnostics travel to the post-window drain. The source registry
// and its Joined() evaluation stay with this View attempt.
using RegistrationJoin117 = decltype(NativeRegistrationCoverage117{}.Joined());
struct RegistrationReport117 {
  decltype(NativeRegistrationCoverage117::members) members{};
  decltype(NativeRegistrationCoverage117::proofs) proofs{};
  uint64_t censusVisited=0, selectionBindingsVisited=0, joinProbes=0, joinRefusals=0;
  bool censusComplete=false, membersComplete=false, joinComplete=false, auxComplete=false;
  uint32_t portalSelectiveCachedRows=UINT32_MAX;
};

template<class Output, class Coverage>
void ReportRegistration117(Output &out, uint64_t frame, uint64_t root, bool ok, bool retained,
    const Coverage &coverage117, const RegistrationJoin117 &joined117) noexcept {
  char scope[128]{};
  if (coverage117.portalSelectiveCachedRows != UINT32_MAX) {
    std::snprintf(scope, sizeof(scope), " coverage_scope=visited_only aux_complete=%d cached_rows=%u",
        coverage117.auxComplete, coverage117.portalSelectiveCachedRows);
  }
  out.Printf("  registration_extent117 frame=%llu root=%llu capture_ok=%d retained_capture_entered=%d census_complete=%d members_complete=%d join_complete=%d census_visits=%llu selection_visits=%llu join_probes=%llu join_refusals=%llu diagnostic_bytes=%llu writer_closure=unknown authority=none%s\n",
    frame,root,ok,retained,
    coverage117.censusComplete,coverage117.membersComplete,coverage117.joinComplete,
    coverage117.censusVisited,coverage117.selectionBindingsVisited,coverage117.joinProbes,coverage117.joinRefusals,uint64_t(sizeof(NativeRegistrationCoverage117)),scope);
  const char *origins117[]={"unknown","map_text","map_binary","file_text","file_binary"};
  for(size_t i117=0;i117<coverage117.members.size();++i117) {
    const auto &m117=coverage117.members[i117];const auto &g117=coverage117.proofs[0][i117],&c117=coverage117.proofs[1][i117];
    if(!m117.members && !g117.models && !c117.models)continue;
    out.Printf("  registration_coverage117 frame=%llu root=%llu capture_ok=%d census_complete=%d members_complete=%d writer_closure=unknown authority=none origin=%s members=%llu areas=%llu rigids=%llu empty=%llu MD5=%llu other=%llu potential_members=%llu potential_areas=%llu potential_rigids=%llu selected_bindings=%llu constant_bindings=%llu guard_models=%llu guard_vertices=%llu guard_bytes=%llu guard_direct=%llu guard_reused=%llu current_models=%llu current_vertices=%llu current_bytes=%llu current_direct=%llu current_reused=%llu census_visits=%llu selection_visits=%llu diagnostic_bytes=%llu\n",
      frame,root,ok,coverage117.censusComplete,coverage117.membersComplete,origins117[i117],
      m117.members,m117.areas,m117.rigids,m117.empty,m117.pose,m117.other,m117.potentialMembers,m117.potentialAreas,m117.potentialRigids,
      m117.selectedBindings,m117.constantBindings,g117.models,g117.canonicalVertices,g117.requestedBytes,g117.directVertices,g117.reusedModels,
      c117.models,c117.canonicalVertices,c117.requestedBytes,c117.directVertices,c117.reusedModels,
      coverage117.censusVisited,coverage117.selectionBindingsVisited,uint64_t(sizeof(NativeRegistrationCoverage117)));
    if(m117.members)out.Printf("  registration_exclusions117 root=%llu origin=%s first_reason_counts=%llu,%llu,%llu,%llu,%llu,%llu,%llu overlapping_reason_counts=%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
      root,origins117[i117],m117.firstReason[0],m117.firstReason[1],m117.firstReason[2],m117.firstReason[3],m117.firstReason[4],m117.firstReason[5],m117.firstReason[6],
      m117.orReasons[0],m117.orReasons[1],m117.orReasons[2],m117.orReasons[3],m117.orReasons[4],m117.orReasons[5],m117.orReasons[6]);
  }
  const char *joinedNames117[]={"all_potential","mixed","excluded","no_current_member"};
  for(size_t site117=0;site117<2;++site117)for(size_t class117=0;class117<4;++class117) {
    const auto &j117=joined117[site117][class117];if(!j117.models)continue;
    out.Printf("  registration_join117 root=%llu site=%s class=%s models=%llu vertices=%llu bytes=%llu capture_ok=%d members_complete=%d join_complete=%d probes=%llu refusals=%llu writer_closure=unknown authority=none\n",
      root,site117?"current":"guard",joinedNames117[class117],j117.models,j117.vertices,j117.bytes,ok,coverage117.membersComplete,coverage117.joinComplete,coverage117.joinProbes,coverage117.joinRefusals);
  }
}

template<class Output>
void ReportGeometryWitness(Output &out, uint64_t frame, uint64_t root, AdmissionCode result, bool retained,
    uint64_t elapsed, uint64_t guardUs, uint64_t currentUs,
    const NativeGeometryWitnessDiagnostic &d) noexcept {
  out.Printf("  geometry_witness_attempt frame=%llu root=%llu result=%s retained_capture_entered=%d diagnostic_bytes=%llu elapsed_us=%llu guard_geometry_us=%llu current_geometry_us=%llu cold_observed=%d\n",
      frame,root,AdmissionCodeName(result),retained,uint64_t(sizeof(d)),
      elapsed,guardUs,currentUs,d.cold.calls!=0);
  const char *sites[]={"guard","current"},*families[]={"static_exact","MD5","other"};
  for(size_t site=0;site<d.proofs.size();++site)for(size_t family=0;family<d.proofs[site].size();++family) {
    const auto &p=d.proofs[site][family];if(!p.models)continue;
    out.Printf("  geometry_witness_proof frame=%llu root=%llu site=%s family=%s models=%llu canonical_vertices=%llu certified_probes=%llu hit_models=%llu hit_vertices=%llu requested_bytes=%llu fallback_models=%llu fallback_projection_vertices=%llu direct_projection_vertices=%llu phase_us=%llu\n",
        frame,root,sites[site],families[family],p.models,p.vertices,p.probes,p.hitModels,p.hitVertices,
        p.requestedBytes,p.fallbackModels,p.fallbackVertices,p.directVertices,
        site?currentUs:guardUs);
  }
  for(size_t family=0;family<d.certificates.size();++family) {
    const auto &c=d.certificates[family];if(!c.models)continue;
    out.Printf("  geometry_witness_certificate frame=%llu root=%llu family=%s models=%llu projected_vertices=%llu certified_models=%llu certified_vertices=%llu\n",
        frame,root,families[family],c.models,c.projectedVertices,c.certifiedModels,c.certifiedVertices);
  }
  const auto &c=d.cold;if(!c.calls)return;
  const char *outcomes[]={"none","unavailable","unsupported_context","invalid_mandatory","already_prepared","no_selection","refused","abandoned","published"};
  out.Printf("  geometry_witness_cold frame=%llu root=%llu calls=%llu outcome=%s mandatory_observed=%d metadata_limit_bytes=%llu mandatory_M_bytes=%llu resident_metadata_bytes=%llu old_MD5_vertex_bytes=%llu selected_models=%llu selected_vertices=%llu copied_static_vertex_bytes=%llu copied_MD5_vertex_bytes=%llu allocation_requests=%llu actual_full_request_bytes=%llu actual_full_rounded_bytes=%llu native_allocation_attempts=%llu allocations=%llu published=%llu refused_requests=%llu abandoned_allocations=%llu elapsed_ns=%llu\n",
      frame,root,c.calls,outcomes[size_t(c.outcome)],size_t(c.outcome)>=size_t(NativeStaticWitnessColdOutcome::NoSelection),c.limitBytes,c.mandatoryBytes,c.residentBytes,c.oldVertexBytes,
      c.selectedModels,c.selectedVertices,c.copiedStaticVertexBytes,c.copiedMd5VertexBytes,c.allocationRequests,
      c.requestedBytes,c.roundedBytes,c.nativeAllocationAttempts,c.allocations,c.published,c.refusedRequests,c.abandonedAllocations,c.elapsedNs);
}

struct RetainedEventReport127 {
  uint64_t root;
  NativeProducerProfile121 producer;
  bool cpuApplied, reseeded, generationProjection, closedUseReady;
  uint64_t referenceCaptures, generationWitnessChecks, generationCandidateChecks, generationObligations,
      generationPermutationCycle, certifiedAbsentFacts, closedUseVisits, useProofWorkVisits, useCommitWorkVisits;

  template<class Output>
  void Emit(Output &out) const noexcept {
    if(producer.enabled) {
      const auto &d=producer;
      out.Printf("  event_fed121 root=%llu fast=%d audit=%d cpu_applied=%d reseeded=%d live=%llu selected_static_nonempty=%llu closed_members=%llu cached_recipe_rows=%llu guard_dirty=%llu guard_fallback=%llu census_dirty=%llu census_fallback=%llu guard_selection=%llu current_selection=%llu binding_visits=%llu guard_geometry_sources=%llu current_geometry_sources=%llu entity_events=%llu source_events=%llu recipe_hits=%llu recipe_misses=%llu packet_assembly_rows=%llu cached_assembly_bindings=%llu all_live_xray0=%llu all_live_xray1=%llu all_live_xray_other=%llu all_live_skin=%llu all_live_shader=%llu all_live_both=%llu reference_captures=%llu checked_cohort_reconciliation_visits=%llu; aggregates only, no ownership IDs or displayed FPS\n",
        root,d.fast,d.audit,cpuApplied,reseeded,d.liveMembers,d.staticMembers,d.closedMembers,d.cachedRecipes,
        d.guardDirty,d.guardFallback,d.censusDirty,d.censusFallback,d.guardSelection,d.currentSelection,d.bindingsVisited,
        d.guardGeometrySources,d.currentGeometrySources,d.entityEvents,d.sourceEvents,d.recipeHits,d.recipeMisses,
        d.assemblyRecords,d.assemblyBindings,d.xray0,d.xray1,d.xrayOther,d.skin,d.shader,d.skinAndShader,referenceCaptures,d.epochCold);
      if(d.registeredWarmRequested)
        out.Printf("  registered_census_warm root=%llu cpu_applied=%d ready=%d area_owners=%llu inline_owners=%llu "
            "file_owners=%llu other_owners=%llu area_skipped=%llu inline_skipped=%llu file_skipped=%llu other_skipped=%llu\n",
            root,cpuApplied,d.registeredWarmReady,d.registeredOwners[0],d.registeredOwners[1],d.registeredOwners[2],d.registeredOwners[3],
            d.registeredOrdinals[0],d.registeredOrdinals[1],d.registeredOrdinals[2],d.registeredOrdinals[3]);
      if(generationProjection || generationWitnessChecks)
        out.Printf("  generation_local123 root=%llu projected=%d witness_facts=%llu private_candidates=%llu obligations=%llu max_permutation_cycle=%llu cpu_applied=%d; private dependency records, not native census or displayed FPS\n",
            root,generationProjection,generationWitnessChecks,generationCandidateChecks,
            generationObligations,generationPermutationCycle,cpuApplied);
    }
    if(producer.enabled)
      out.Printf("  current_use124 root=%llu absent_facts=%llu closed_contributions=%llu proof_work_rows=%llu commit_work_rows=%llu ledger_ready=%d cpu_applied=%d; serial metadata, all native checks retained\n",
          root,certifiedAbsentFacts,closedUseVisits,useProofWorkVisits,useCommitWorkVisits,closedUseReady,cpuApplied);
  }
};

struct RoutineCaptureReport127 {
  uint64_t frame, root, elapsed, guardUs, currentUs;
  uint64_t censusUs;
  CensusMaterialCounts127 censusMaterial;
  bool retained, hasCoverage;
  RegistrationReport117 coverage;
  RegistrationJoin117 joined;
  NativeGeometryWitnessDiagnostic geometry;
  RetainedEventReport127 events{};

  template<class Output>
  void Emit(Output &out) const noexcept {
    if (hasCoverage) ReportRegistration117(out,frame,root,true,retained,coverage,joined);
    ReportGeometryWitness(out,frame,root,AdmissionCode::Ok,retained,elapsed,guardUs,currentUs,geometry);
    if (censusMaterial.measured)
      out.Printf("  census_material127 frame=%llu root=%llu reuse_requested=%d classified=%llu reused=%llu census_us=%llu\n",
          frame,root,censusMaterial.reuseRequested,censusMaterial.classified,censusMaterial.reused,censusUs);
    events.Emit(out);
  }
};
constexpr unsigned RoutineReportCapacity127 = 2048;
static_assert(std::is_trivially_copyable_v<RoutineCaptureReport127>);
static_assert(sizeof(RoutineCaptureReport127) * RoutineReportCapacity127 <= 6 * 1024 * 1024);
warm_timing::DeferredReports<RoutineCaptureReport127, RoutineReportCapacity127> routineReports127;
uint64_t synchronousExceptions127 = 0;

bool ReportGeometryWitnessAttempt(const NativeFrontendFrameStatus &s,
    const NativeFrontendAttemptProfile &attempt,const OwnedNativeRoot *root,
    bool defer, const RetainedEventReport127 *events = nullptr) noexcept {
  if(!attempt.capture.enabled)return false;
  const auto stamp=s.error?s.error.root:(root?root->snapshot.stamp:RootStamp{});
  const auto &coverage=attempt.registrationCoverage117;
  const bool hasCoverage=attempt.registrationCoverage117Enabled;
  const auto &geometry=attempt.geometryWitness;
  const bool ok=attempt.result==AdmissionCode::Ok;
  const bool retained=attempt.retainedCaptureEntered;
  const auto guardUs=attempt.capture.retainedGuardGeometryUs;
  const auto currentUs=attempt.capture.retainedGeometryUs;
  const bool completeCoverage = coverage.censusComplete && coverage.membersComplete &&
      coverage.joinComplete && coverage.auxComplete && !coverage.joinRefusals;
  if (defer && ok && retained && !geometry.cold.calls &&
      (!hasCoverage || completeCoverage || coverage.PortalSelectivePartial())) {
    // Compute the same registration join synchronously even on buffer overflow.
    const auto joined=hasCoverage ? coverage.Joined() : RegistrationJoin117{};
    if (auto *row=routineReports127.Reserve()) {
      row->frame=s.frame;
      row->root=stamp.root;
      row->elapsed=attempt.elapsedUs;
      row->guardUs=guardUs;
      row->currentUs=currentUs;
      row->censusUs=attempt.capture.retainedCensusUs;
      row->censusMaterial=LastCensusMaterialCounts127();
      row->retained=retained;
      row->hasCoverage=hasCoverage;
      if (hasCoverage) {
        row->coverage={coverage.members,coverage.proofs,coverage.censusVisited,
          coverage.selectionBindingsVisited,coverage.joinProbes,coverage.joinRefusals,
          coverage.censusComplete,coverage.membersComplete,coverage.joinComplete,coverage.auxComplete,
           coverage.portalSelectiveCachedRows};
        row->joined=joined;
      }
      row->geometry=geometry;
      if (events) row->events=*events;
    }
    return true; // Overflow is recorded by the same buffer and fails the sample.
  }
  if (defer) ++synchronousExceptions127;
  if (hasCoverage)
    ReportRegistration117(*common,s.frame,stamp.root,ok,retained,coverage,coverage.Joined());
  ReportGeometryWitness(*common,s.frame,stamp.root,attempt.result,retained,attempt.elapsedUs,guardUs,currentUs,geometry);
  return false;
}

void NoteRetainedCaptureTrace(const NativeFrontendFrameStatus &s,
    const NativeFrontendAttemptProfile &attempt,const NativeRetainedProfile &p,
    const OwnedNativeRoot *root, bool defer) noexcept {
  const auto &stamp=p.accounting.attemptedRoot;
  const auto current=s.error?s.error.root:(root?root->snapshot.stamp:RootStamp{});
  const bool newReport=attempt.capture.enabled && attempt.retainedCaptureEntered &&
      stamp.Valid() && stamp==current && !(cpuProfile.lastRetainedAttempt==stamp);
  if (!newReport) {
    ReportGeometryWitnessAttempt(s,attempt,root,defer);
    return;
  }
  const RetainedEventReport127 events{stamp.root,p.producer121,p.accounting.cpuApplied,p.reseeded,
      p.generationProjection123,p.closedUseReady124,p.referenceCaptures,p.generationWitnessChecks123,
      p.generationCandidateChecks123,p.generationObligations123,p.generationPermutationCycle123,
      p.certifiedAbsentFacts124,p.closedUseVisits124,p.useProofWorkVisits124,p.useCommitWorkVisits124};
  // The existing receipt checker sees the bootstrap root and every fresh
  // candidate until an actual matching main-scene submission. Errors, audits
  // and unusual retained attempts still emit their original live diagnostics.
  const bool deferEvents=defer && startupPublished && r_cleanWarmDeferEventReports127.GetBool() &&
      p.producer121.enabled && p.accounting.cpuApplied && !s.error && !p.producer121.audit &&
      !p.reseeded && !p.reseedReasons && !p.writerFence125.failed;
  const bool deferred=ReportGeometryWitnessAttempt(s,attempt,root,defer,deferEvents?&events:nullptr);
  cpuProfile.lastRetainedAttempt=stamp;++cpuProfile.retainedAttempts;
  if (!deferEvents || !deferred)
    events.Emit(*common);
  if(p.writerFence125.failed) {
    const auto &d=p.writerFence125;
    common->Printf("  writer_fence125 root=%llu phase=final_staging reason=%s evaluated_mask=%u inbox_present=%d guard_valid=%d expected_sequence=%llu guard_sequence=%llu expected_decl=%llu guard_decl=%llu post_valid=%d post_raw_sequence=%llu post_inbox_writers=%llu post_decl_version=%llu post_decl_writers=%u pending_found=%d pending_domain=%u pending_version=%llu pending_ack=%llu cpu_applied=%d pose_capture_calls=%llu pose_callback_calls=%llu pose_callback_true=%llu pose_callback_false=%llu pose_successes=%llu post_fields_racy=1 writer_thread=unknown pending_cause=unknown\n",
        stamp.root,NativeWriterFenceReasonName125(d.reason),unsigned(d.evaluatedMask),d.inboxPresent,d.guardValid,
        d.expectedSequence,d.guardSequence,d.expectedDecl,d.guardDecl,d.postValid,d.postRawSequence,d.postInboxWriters,
        d.postDeclVersion,d.postDeclWriters,d.pendingFound,d.pendingDomain,d.pendingVersion,d.pendingAcknowledged,p.accounting.cpuApplied,
        attempt.capture.poseCaptureCalls,attempt.capture.poseCallbackCalls,attempt.capture.poseCallbackTrue,
        attempt.capture.poseCallbackFalse,attempt.capture.poseCaptureSuccesses);
  }
  cpuProfile.retainedReseeds+=p.reseeded?1u:0u;cpuProfile.retainedCpuApplied+=p.accounting.cpuApplied?1u:0u;
  cpuProfile.retainedIgnoredReferenceSoundInputs+=p.ignoredReferenceSoundInputs;
  if(p.membershipReuseCandidates)++cpuProfile.membershipAttempts101;
  cpuProfile.membershipCandidates101+=p.membershipReuseCandidates;
  cpuProfile.membershipReuses101+=p.membershipReuses;
  cpuProfile.membershipProjections101+=p.membershipProjections;
  cpuProfile.membershipScratchMax101=std::max(cpuProfile.membershipScratchMax101,p.membershipProjectionScratchBytes);
  cpuProfile.omittedProjections101+=p.omittedDependencyProjections;
  cpuProfile.omittedScratchMax101=std::max(cpuProfile.omittedScratchMax101,p.omittedProjectionScratchBytes);
  cpuProfile.omittedPrunedSources101+=p.prunedDependencySources;cpuProfile.omittedPrunedSkins101+=p.prunedDependencySkins;
  cpuProfile.omittedPrunedMaterials101+=p.prunedDependencyMaterials;cpuProfile.omittedPrunedImages101+=p.prunedDependencyImages;
  if(p.firstMembershipChange.present) {
    if(cpuProfile.membershipTraceCount101<cpuProfile.membershipTrace101.size()) {
      auto &m=cpuProfile.membershipTrace101[cpuProfile.membershipTraceCount101++];
      m.stamp=stamp;m.change=p.firstMembershipChange;m.candidates=p.membershipReuseCandidates;
      m.reuses=p.membershipReuses;m.projections=p.membershipProjections;m.scratch=p.membershipProjectionScratchBytes;
      m.omittedProjections=p.omittedDependencyProjections;m.omittedScratch=p.omittedProjectionScratchBytes;
      m.cpuApplied=p.accounting.cpuApplied;m.reseeded=p.reseeded;
    } else ++cpuProfile.membershipDetailOverflow101;
  }
  if(!p.reseedReasons && !p.reseeded)return;
  ++cpuProfile.retainedProspectiveReseeds99;
  for(size_t bit=0;bit<cpuProfile.retainedReseedReasons99.size();++bit)
    if(p.reseedReasons&(uint64_t(1)<<bit))++cpuProfile.retainedReseedReasons99[bit];
  if(cpuProfile.retainedTraceCount>=cpuProfile.retainedTrace.size()) {
    ++cpuProfile.retainedReseedDetailOverflow99;return;
  }
  auto &row=cpuProfile.retainedTrace[cpuProfile.retainedTraceCount++];
  row.stamp=stamp;row.cpuVersion=p.cpuVersion;row.reasons=p.reseedReasons;
  row.first=p.reseedFirstReason;row.entity=p.reseedFirstEntity;
  row.rawFields=p.reseedFirstRawFields;row.factoryFields=p.reseedFirstFactoryFields;
  row.dependency=p.accounting.dependencyChange;row.reseeded=p.reseeded;row.cpuApplied=p.accounting.cpuApplied;
  row.omittedChange=p.firstOmittedChange;row.currentInput=p.firstCurrentEntityInput;row.membershipChange=p.firstMembershipChange;
  row.omittedInputReuses=p.omittedInputReuses;row.omittedAdds=p.omittedAdds;
  row.omittedSkinInputReuses=p.omittedSkinInputReuses;
  row.omittedTrackedBoundsReuses=p.omittedTrackedBoundsReuses;
  row.omittedRemovals=p.omittedRemovals;row.omittedReplacements=p.omittedReplacements;
  row.ignoredReferenceSoundInputs=p.ignoredReferenceSoundInputs;
}
void ReportRetainedEntityDiagnostic(const char *prefix,uint64_t root,const char *kind,
    const NativeRetainedEntityDiagnostic &d) {
  if(!d.present)return;
  common->Printf("  %s root=%llu kind=%s event=%s entity=%u generation=%llu raw_fields=%llu factory_fields=%llu model_kind=%s model_available=%d old_included=%d current_included=%d old_tracked=%d current_tracked=%d old_custom_skin=%d current_custom_skin=%d bypassed=%d skin_fact_matched=%d model='%s' name_truncated=%d omission='%s' reason_truncated=%d\n",
      prefix,root,kind,NativeRetainedEntityEventName(d.event),d.entity.slot,d.entity.generation,
      d.rawFields,d.factoryFields,NativeRetainedDiagnosticModelKindName(d.modelKind),d.modelAvailable,
      d.oldIncluded,d.currentIncluded,d.oldTracked,d.currentTracked,d.oldCustomSkin,d.currentCustomSkin,
      d.bypassed,d.skinFactMatched,d.modelName,d.nameTruncated,d.omissionReason,d.reasonTruncated);
}
void ReportRetainedCaptureTrace() {
  common->Printf("  retained_omitted_projection101 committed=%llu scratch_max_bytes=%llu pruned_sources=%llu pruned_skins=%llu pruned_materials=%llu pruned_images=%llu; CPU dependency retirement only, no released backing or GPU receipt inference\n",
      cpuProfile.omittedProjections101,cpuProfile.omittedScratchMax101,cpuProfile.omittedPrunedSources101,
      cpuProfile.omittedPrunedSkins101,cpuProfile.omittedPrunedMaterials101,cpuProfile.omittedPrunedImages101);
  common->Printf("  retained_membership101 candidate_attempts=%llu candidate_owners=%llu reused_owners=%llu committed_projections=%llu scratch_max_bytes=%llu detail_count=%u detail_capacity=8 detail_overflow=%llu; exact matching profiled attempts, unchanged full backing charges, no GPU-acceptance inference\n",
      cpuProfile.membershipAttempts101,cpuProfile.membershipCandidates101,cpuProfile.membershipReuses101,
      cpuProfile.membershipProjections101,cpuProfile.membershipScratchMax101,cpuProfile.membershipTraceCount101,cpuProfile.membershipDetailOverflow101);
  for(uint32_t i=0;i<cpuProfile.membershipTraceCount101;++i) {
    const auto &m=cpuProfile.membershipTrace101[i];
    common->Printf("  retained_membership_attempt root=%llu candidates=%llu reuses=%llu projections=%llu scratch_bytes=%llu omitted_projections=%llu omitted_scratch_bytes=%llu cpu_applied=%d reseeded=%d\n",
        m.stamp.root,m.candidates,m.reuses,m.projections,m.scratch,m.omittedProjections,m.omittedScratch,m.cpuApplied,m.reseeded);
    ReportRetainedEntityDiagnostic("retained_membership_entity",m.stamp.root,"first_membership_change",m.change);
  }
  common->Printf("  retained_capture_totals attempts=%llu reseeded=%llu cpu_applied=%llu ignored_reference_sound_inputs=%llu; matching profiled capture attempts, independent of first-eight trace and GPU submissions\n",
      cpuProfile.retainedAttempts,cpuProfile.retainedReseeds,cpuProfile.retainedCpuApplied,cpuProfile.retainedIgnoredReferenceSoundInputs);
  common->Printf("  retained_capture_reseed_attempts count=%llu detail_overflow=%llu; prospective reason-bearing attempts, not necessarily completed reseeds; reason bits overlap\n",
      cpuProfile.retainedProspectiveReseeds99,cpuProfile.retainedReseedDetailOverflow99);
  for(size_t bit=0;bit<cpuProfile.retainedReseedReasons99.size();++bit)
    common->Printf("  retained_capture_reason name=%s attempts=%llu\n",
        NativeRetainedReseedReasonName(static_cast<NativeRetainedReseedReason>(uint64_t(1)<<bit)),cpuProfile.retainedReseedReasons99[bit]);
  common->Printf("  retained_capture_trace count=%u capacity=8; first matching reseed attempts only, bounded copied text/scalars, no native owners\n",cpuProfile.retainedTraceCount);
  for(uint32_t i=0;i<cpuProfile.retainedTraceCount;++i) {
    const auto &r=cpuProfile.retainedTrace[i];const auto &d=r.dependency;
    common->Printf("  retained_capture_trace root=%llu cpu_version=%llu cpu_applied=%d reseeded=%d reasons=%llu first=%s entity=%u generation=%llu raw_fields=%llu factory_fields=%llu dependency=%s index=%llu ordinal=%u name=%s name_truncated=%d\n",
        r.stamp.root,r.cpuVersion,r.cpuApplied,r.reseeded,r.reasons,NativeRetainedReseedReasonName(r.first),
        r.entity.slot,r.entity.generation,r.rawFields,r.factoryFields,NativeRetainedDependencyChangeName(d.kind),d.index,d.ordinal,d.name,d.nameTruncated);
    common->Printf("  retained_capture_omitted_reuse root=%llu inputs=%llu skin_inputs=%llu tracked_bounds=%llu adds=%llu removals=%llu replacements=%llu ignored_reference_sound_inputs=%llu\n",
        r.stamp.root,r.omittedInputReuses,r.omittedSkinInputReuses,r.omittedTrackedBoundsReuses,r.omittedAdds,r.omittedRemovals,r.omittedReplacements,r.ignoredReferenceSoundInputs);
    ReportRetainedEntityDiagnostic("retained_capture_entity",r.stamp.root,"first_omitted_change",r.omittedChange);
    ReportRetainedEntityDiagnostic("retained_capture_entity",r.stamp.root,"first_current_input",r.currentInput);
    ReportRetainedEntityDiagnostic("retained_capture_entity",r.stamp.root,"first_membership_change",r.membershipChange);
  }
}
void NoteRejectedRetainedProfile(const NativeFrontendFrameStatus &s,
    const NativeFrontendAttemptProfile &attempt,const NativeRetainedProfile &retained) noexcept {
  if(!s.error || !attempt.capture.enabled)return;
  const auto &a=retained.accounting;
  // View can reject before entering Capture. Never attach a previous attempt's
  // complete graph or accepted CPU state to that current rejection.
  if(!attempt.retainedCaptureEntered || !a.attemptedRoot.Valid() || !(a.attemptedRoot==s.error.root)) {
    ++cpuProfile.retainedRejectedNotEntered;return;
  }
  ++cpuProfile.retainedRejectedMatched;
  if(!cpuProfile.firstRetainedRejected.accounting.attemptedRoot.Valid())
    cpuProfile.firstRetainedRejected=retained;
}
void ReportRejectedRetainedProfile() {
  common->Printf("  retained_rejected_attempts matched=%llu not_entered_or_stale=%llu; first matching attempt only, logical bytes not heap or VRAM\n",
      cpuProfile.retainedRejectedMatched,cpuProfile.retainedRejectedNotEntered);
  const auto &p=cpuProfile.firstRetainedRejected;const auto &a=p.accounting;
  if(!a.attemptedRoot.Valid())return;
  const auto &r=a.attemptedRoot;
  const auto &f=p.reservationFailure;const auto &d=a.dependencyChange;
  common->Printf("  retained_rejected_reservation kind=%s site=%s before_bytes=%llu requested_bytes=%llu limit_bytes=%llu before_versions=%u limit_versions=%u frame=%d other_bad_alloc=%d; failed-counter observation, not post-unwind usage or process memory\n",
      NativeRetainedReservationRefusalName(f.kind),NativeRetainedReservationSiteName(f.site),f.beforeBytes,f.requestedBytes,f.limitBytes,
      f.beforeVersions,f.limitVersions,f.frame,p.allocationFailure);
  common->Printf("  retained_rejected_reseed reasons=%llu first=%s entity=%u generation=%llu raw_fields=%llu factory_fields=%llu dependency=%s index=%llu ordinal=%u name=%s name_truncated=%d\n",
      p.reseedReasons,NativeRetainedReseedReasonName(p.reseedFirstReason),p.reseedFirstEntity.slot,p.reseedFirstEntity.generation,
      p.reseedFirstRawFields,p.reseedFirstFactoryFields,NativeRetainedDependencyChangeName(d.kind),d.index,d.ordinal,d.name,d.nameTruncated);
  common->Printf("  retained_rejected_omitted_reuse root=%llu inputs=%llu skin_inputs=%llu tracked_bounds=%llu adds=%llu removals=%llu replacements=%llu ignored_reference_sound_inputs=%llu\n",
      r.root,p.omittedInputReuses,p.omittedSkinInputReuses,p.omittedTrackedBoundsReuses,p.omittedAdds,p.omittedRemovals,p.omittedReplacements,p.ignoredReferenceSoundInputs);
  ReportRetainedEntityDiagnostic("retained_rejected_entity",r.root,"first_omitted_change",p.firstOmittedChange);
  ReportRetainedEntityDiagnostic("retained_rejected_entity",r.root,"first_current_input",p.firstCurrentEntityInput);
  common->Printf("  retained_rejected_graph world=%llu config=%llu history=%llu root=%llu membership=%llu factory_complete=%d factory_detail_complete=%d graph_complete=%d cpu_applied=%d candidate_bytes=%llu caller_retained_bytes=%llu owned_limit_bytes=%llu staged_private_bytes=%llu staged_private_versions=%llu post_unwind_private_bytes=%llu post_unwind_private_versions=%llu cpu_version=%llu\n",
      r.world,r.config,r.history,r.root,r.membership,a.factoryComplete,a.factoryDetailComplete,a.graphComplete,a.cpuApplied,
      a.candidateOwnedBytes,a.callerRetainedBytes,a.ownedLimitBytes,a.stagedLogicalBytes,a.stagedLiveVersions,
      p.logicalBytes,p.liveVersions,p.cpuVersion);
  common->Printf("  retained_rejected_factory charge_bytes=%llu output_bytes=%llu dependency_allowance_bytes=%llu header_table_bytes=%llu recipe_product_binding_bytes=%llu geometry_receipt_bytes=%llu canonical_geometry_bytes=%llu material_bytes=%llu image_header_bytes=%llu image_dynamic_bytes=%llu\n",
      a.factoryChargeBytes,a.factoryOutputBytes,a.factoryMetadataBytes,a.factoryHeaderTableBytes,a.factoryRecipeBytes,
      a.factoryGeometryReceiptBytes,a.factoryCanonicalGeometryBytes,a.factoryMaterialBytes,a.factoryImageHeaderBytes,a.factoryImagePayloadBytes);
  common->Printf("  retained_rejected_current dense_bytes=%llu product_bytes=%llu pose_bytes=%llu value_bytes=%llu sky_cube_CPU_bytes=%llu sky_stage_bytes=%llu\n",
      a.denseBytes,a.productBytes,a.poseBytes,a.valueBytes,a.skyCubeBytes,a.skyStageBytes);
  common->Printf("  retained_rejected_owners input_image_owners=%llu input_image_payload_bytes=%llu role_image_owners=%llu completed_image_seals=%llu completed_image_seal_bytes=%llu copied_image_field_bytes=%llu shared_image_field_bytes=%llu image_seal_ns=%llu geometry_payloads=%llu recipes=%llu current_products=%llu dynamic_owners=%llu dynamic_surfaces=%llu pose_owners=%llu\n",
      a.imageInputOwners,a.imageInputPayloadBytes,a.imageRoleOwners,p.frozenImagePayloads,p.frozenImageBytes,
      p.imageCopiedPayloadBytes,p.imageSharedPayloadBytes,p.imageSealNs,
      p.geometryPayloads,p.selectedRecipes,p.instanceProducts,p.dynamicOwners,p.dynamicSurfaces,p.includedPoseOwners);
  const char *names[]={"primary","normal","specular","coverage","emission"};
  for(size_t i=0;i<5;++i) {
    const auto &role=a.roles[i];
    common->Printf("  retained_rejected_image_role role=%s occurrences=%llu role_owners=%llu completed_seals=%llu packed_bytes=%llu rgba_bytes=%llu mip_record_bytes=%llu string_bytes=%llu\n",
        names[i],role.occurrences,role.roleOwners,role.sealedOwners,role.packedBytes,role.rgbaBytes,role.mipBytes,role.stringBytes);
  }
}
void ReportCpuProfile() {
  ReportCaptureOverlap99();
  common->Printf("Clean CPU profile: %llu submitted samples; CPU microseconds, nested/parallel phases are not additive; enable r_cleanCaptureProfile at startup\n",cpuProfile.samples);
  if(cpuProfile.samples) {
    const auto &out=cpuProfile.recordOutliers105;
    common->Printf("  record_outliers105 count=%u capacity=8 storage_bytes=%llu omitted_samples=%llu; largest sampled submitted CPU record intervals, startup included, nested phases nonadditive, not all attempts or GPU/present durations\n",
        out.used,uint64_t(sizeof(out)),cpuProfile.samples-out.used);
    for(uint32_t i=0;i<out.used;++i) {
      const auto &r=out.rows[i];
      common->Printf("  record_outlier105 rank=%u world=%llu config=%llu history=%llu root=%llu serial=%llu predecessor=%llu record_us=%llu validation_us=%llu setup_retirement_us=%llu publication_us=%llu uploads_us=%llu skin_us=%llu skin_initialize_us=%llu skin_record_us=%llu tlas_us=%llu skin_children=%u skin_vertices=%u skin_builds=%u skin_updates=%u skin_appended_sources=%u new_source_batches=%u blas_builds=%u tlas_builds=%u\n",
          i+1,r.world,r.config,r.history,r.root,r.serial,r.predecessor,r.record,r.validation,r.setup,r.publication,r.uploads,
          r.skin,r.skinInitialize,r.skinRecord,r.tlas,r.skinChildren,r.skinVertices,r.skinBuilds,r.skinUpdates,
          r.skinAppendedSources,r.newSourceBatches,r.blasBuilds,r.tlasBuilds);
    }
  }
  common->Printf("  geometry witness domain is canonical source geometry at reached proofs, not whole-map/scene coverage; absent proof families have zero calls. phase_us is the existing complete site span repeated by family, never additive. cold_observed=0 means optional static metadata preparation was unobserved; mandatory_observed=0 leaves M/old prefix unobserved. Requested spans/copies and M/resident/full replacement are logical allocation quantities, not RAM or physical traffic; construction overlaps M plus the full rounded replacement. Cold elapsed includes optional storage and static certification only; the 648-byte attempt diagnostic and scoped TLS are outside charged roots\n");
  common->Printf("  Setup and controller frame timings are inclusive CPU wall intervals in ns, nested with Begin/End callback timing; joined foreground call sites only, not game Run() or background workers; reset can split a frame pair\n");
  const char *setupNames[]={"smp_rejected","no_serial","already_bound","latched","configure_failed","bind_failed","ready","exception"};
  for(size_t i=0;i<CpuProfileSummary::SetupCount;++i) {
    const auto &b=cpuProfile.setup[i];common->Printf("  joined_setup_%s count=%llu total_ns=%llu max_ns=%llu\n",setupNames[i],b.count,b.totalNs,b.maxNs);
  }
  const char *configureNames[]={"ok","failed","exception"};
  for(size_t i=0;i<CpuProfileSummary::ConfigureCount;++i) {
    const auto &b=cpuProfile.configure[i];common->Printf("  joined_configure_%s count=%llu total_ns=%llu max_ns=%llu\n",configureNames[i],b.count,b.totalNs,b.maxNs);
  }
  const char *constructNames[]={"unbound","refused","opened","opened_error"};
  for(size_t i=0;i<NativeFrontendFrameTiming::ConstructCount;++i) {
    const auto &b=cpuProfile.controller.construct[i];common->Printf("  controller_construct_%s count=%llu total_ns=%llu max_ns=%llu\n",constructNames[i],b.count,b.totalNs,b.maxNs);
  }
  const char *finishNames[]={"ok","rejected"};
  for(size_t i=0;i<NativeFrontendFrameTiming::EndCount;++i) {
    const auto &b=cpuProfile.controller.finish[i];common->Printf("  controller_end_%s count=%llu total_ns=%llu max_ns=%llu\n",finishNames[i],b.count,b.totalNs,b.maxNs);
  }
  auto begin=[](const char *name,const CpuProfileSummary::BeginBucket &b) {
    common->Printf("  connected_begin_%s count=%llu total_us=%llu max_us=%llu\n",name,b.count,b.totalUs,b.maxUs);
  };
  common->Printf("  Connected Begin callback only: runs before game start timestamp; not the entire controller or overlay idle interval\n");
  begin("ok",cpuProfile.beginOk);begin("startup_pending",cpuProfile.beginPending);begin("failed",cpuProfile.beginFailed);
  common->Printf("  Connected EndImpl wall time by incoming capture status; excludes callback parameter destruction, includes queue work and may overlap workers; not additive or publication outcome\n");
  auto end=[](const char *name,const CpuProfileSummary::BeginBucket &b) {
    common->Printf("  connected_end_impl_input_%s count=%llu total_us=%llu max_us=%llu\n",name,b.count,b.totalUs,b.maxUs);
  };
  end("captured_root",cpuProfile.endCaptured);end("rejected",cpuProfile.endRejected);end("other",cpuProfile.endOther);
  if(config.assets.sky) {
    const auto p=config.assets.sky->SnapshotProfile();
    common->Printf("  sky snapshot CPU calls for current pool only; recorded face calls and submission receipts do not prove GPU completion; replacement loses earlier pool counters\n");
    common->Printf("  sky_snapshot attempts=%llu succeeded=%llu failed=%llu unknown=%llu elapsed_us_total=%llu cache_hits=%llu cache_misses=%llu batches=%llu face_attempts=%llu face_returned=%llu logical_bytes_attempted=%llu logical_bytes_returned=%llu logical_bytes_unknown_events=%llu execute_attempts=%llu execute_receipts=%llu execute_no_receipt=%llu execute_uncertain=%llu last_serial=%llu\n",
      p.attempts,p.succeeded,p.failed,p.unknownOutcomes,p.elapsedUs,p.cacheHits,p.cacheMisses,p.batches,p.faceAttempts,p.faceReturned,
      p.logicalBytesAttempted,p.logicalBytesReturned,p.logicalBytesUnknown,p.executeAttempts,p.executeReceipts,p.executeNoReceipt,p.executeUncertain,p.lastSerial);
  }
  auto attempts=[](const char *name,const CpuProfileSummary::CaptureAttemptBucket &a) {
    common->Printf("  capture_attempt_%s count=%llu elapsed_us_total=%llu asset_bindings_us_total=%llu admission_validate_us_total=%llu admission_copy_us_total=%llu material_evaluations=%llu frontend_root_copies=%llu frontend_root_instance_bytes=%llu frontend_root_product_ref_bytes=%llu frontend_root_light_bytes=%llu\n",
      name,a.count,a.elapsedUs,a.assetBindingsUs,a.admissionValidateUs,a.admissionCopyUs,a.materialEvaluations,
      a.frontendCopies.copies,a.frontendCopies.instanceBytes,a.frontendCopies.productRefBytes,a.frontendCopies.lightBytes);
    const auto &c=a.admissionCopies;
    common->Printf("  admission_copy_%s attempts=%llu entered=%llu complete=%llu incomplete=%llu requested_logical_bytes=%llu requested_entities=%llu requested_surface_bindings=%llu root_construction_started=%llu root_construction_completed=%llu observed_roots=%llu observed_snapshot_rows=%llu observed_product_refs=%llu unknown_partial_attempts=%llu\n",
      name,c.attempts,c.copyPhaseEntered,c.copyPhaseCompleted,c.copyPhaseIncomplete,c.requestedLogicalBytes,c.requestedEntities,
      c.requestedSurfaceBindings,c.rootConstructionStarted,c.rootConstructionCompleted,c.rootsObserved,c.observedSnapshotRows,
      c.observedProductRefs,c.unknownPartialAttempts);
    common->Printf("  admission_legacy_%s geometry_bytes=%llu image_bytes=%llu material_bytes=%llu surface_reserve_bytes=%llu ordinary_reserve_bytes=%llu light_bytes=%llu geometry_allocations=%llu image_allocations=%llu material_allocations=%llu surface_reserve_calls=%llu ordinary_reserve_calls=%llu light_allocations=%llu source_reuses=%llu validated_geometry_reuses=%llu material_reuses=%llu declaration_allocations=%llu\n",
      name,c.legacyGeometryBytes,c.legacyImageBytes,c.legacyMaterialBytes,c.legacySurfaceReserveBytes,c.legacyOrdinaryReserveBytes,
      c.legacyLightBytes,c.legacyGeometryAllocations,c.legacyImageAllocations,c.legacyMaterialAllocations,c.legacySurfaceReserveCalls,
      c.legacyOrdinaryReserveCalls,c.legacyLightAllocations,c.legacySourceReuses,c.legacyValidatedGeometryReuses,c.legacyMaterialReuses,
      c.legacyMaterialDeclarationAllocations);
  };
  attempts("accepted",cpuProfile.captureAccepted);attempts("rejected",cpuProfile.captureRejected);
  common->Printf("  admission copy accounting covers returned controller view attempts; requested bytes are conservative logical preflight, legacy bytes mix completed copies and reserve extents; incomplete attempts have unknown partial work; escaping exceptions may not reach controller aggregation\n");
  common->Printf("  capture_skipped_before_view=%llu (controller-rejected frames, no native View attempt)\n",cpuProfile.captureSkipped);
  ReportRetainedCaptureTrace();
  ReportRejectedRetainedProfile();
  for(unsigned site=0;site<2;++site) {
    const auto &counts = nativeAreaInputCounts[site];
    common->Printf("  area_material_inputs127 site=%s calls=%llu owners=%llu ordinals_avoided=%llu materials=%llu fallback_owners=%llu replayed_ranges=%llu\n",
        site==0?"guard":"current",counts.calls,counts.owners,counts.ordinals,counts.materials,counts.fallbackOwners,counts.replayedRanges);
  }
  const auto gpu=ReadGpuAttemptProfile();
  common->Printf("  gpu_record_attempts started=%llu complete=%llu rejected=%llu rejected_after_timeline=%llu rejected_ns=%llu; receipt_calls committed=%llu partial=%llu invalid=%llu (profiled roots only; before-timeline rejection can still have recorded GPU commands; reset can split events)\n",
      gpu.recordAttempts,gpu.recordCompleted,gpu.recordRejected,gpu.recordRejectedAfterTimeline,gpu.recordRejectedNs,
      gpu.submitCommitted,gpu.submitPartial,gpu.submitInvalid);
  auto gpuStage=[](const char *name,const GpuAttemptStageProfile &s) {
    common->Printf("  gpu_attempt_%s attempted=%llu complete=%llu failed=%llu elapsed_ns=%llu failed_ns=%llu requested_rows=%llu requested_bytes=%llu completed_rows=%llu completed_bytes=%llu (logical requested extents; failed partial bytes unknown)\n",
        name,s.attempted,s.completed,s.failed,s.elapsedNs,s.failedNs,s.requestedRows,s.requestedBytes,s.completedRows,s.completedBytes);
  };
  gpuStage("snapshot_copy",gpu.snapshotCopy);gpuStage("scene_seal",gpu.sceneSeal);
  if(preparation) {
    const auto &p=preparation->AttemptProfile();
    common->Printf("  preparation attempts: queued=%llu queue_rejected=%llu not_ready_polls=%llu accepted=%llu rejected=%llu discarded=%llu cancelled=%llu source_failures=%llu light_failures=%llu post_join_capacity_failures=%llu source_us_total=%llu light_us_total=%llu rejected_source_us_total=%llu rejected_light_us_total=%llu queue_root_copies=%llu queue_instance_bytes=%llu queue_product_ref_bytes=%llu queue_light_bytes=%llu (current preparation owner since reset; completed jobs only; times can overlap; in-flight work can cross reset and is not yet harvested)\n",
      p.queued,p.queueRejected,p.notReadyPolls,p.accepted,p.rejected,p.discarded,p.cancelled,
      p.sourceFailures,p.lightFailures,p.postJoinCapacityFailures,p.sourceUs,p.lightUs,
      p.rejectedSourceUs,p.rejectedLightUs,p.queueCopies.copies,p.queueCopies.instanceBytes,p.queueCopies.productRefBytes,p.queueCopies.lightBytes);
  }
  if(cpuProfile.samples)for(size_t i=0;i<cpuProfileNames.size();++i)
    common->Printf("  %s mean=%llu max=%llu us\n",cpuProfileNames[i],cpuProfile.total[i]/cpuProfile.samples,cpuProfile.maximum[i]);
  const auto skyChecks=ReadGpuSkyCertificateCounts();
  if(skyChecks.nativeTaken || skyChecks.walked)
    common->Printf("  gpu_sky_certificate reached_native_take=%llu walked=%llu (profiled record attempts)\n",
        skyChecks.nativeTaken,skyChecks.walked);
  if(cpuProfile.samples)for(size_t i=0;i<cpuWorkNames.size();++i)
    common->Printf("  %s mean=%llu per submitted root\n",cpuWorkNames[i],cpuProfile.work[i]/cpuProfile.samples);
  if(cpuProfile.samples) {
    common->Printf("  Root copies: logical element extents per submitted root; shared product payloads and allocator overhead excluded\n");
    const char *names[]={"frontend","queue"};
    for(size_t i=0;i<NativeRootCopyPhaseCount;++i) {
      const auto &c=cpuProfile.rootCopies[i];const auto n=cpuProfile.samples;
      common->Printf("  root_copy_%s calls=%llu total_ns=%llu object_extent_bytes_mean=%llu instance_rows_mean=%llu instance_bytes_mean=%llu product_refs_mean=%llu product_ref_bytes_mean=%llu light_rows_mean=%llu light_bytes_mean=%llu\n",
        names[i],c.copies,c.ns,c.objectBytes/n,c.instanceRecords/n,c.instanceBytes/n,c.productRefs/n,c.productRefBytes/n,c.lightRecords/n,c.lightBytes/n);
    }
    const auto &s=cpuProfile.sceneWork;const auto n=cpuProfile.samples;
    common->Printf("  scene_work snapshot_copies=%llu snapshot_copy_us_total=%llu seal_us_total=%llu snapshot_rows_mean=%llu snapshot_bytes_mean=%llu mesh_candidates_mean=%llu previous_rows_mean=%llu published_rows_mean=%llu drawable_rows_mean=%llu snapshot_borrows=%llu borrowed_snapshot_rows_mean=%llu\n",
      s.sceneSnapshotCopies,s.sceneSnapshotCopyUs,s.sceneSealUs,s.sceneSnapshotRows/n,s.sceneSnapshotBytes/n,
      s.sceneMeshCandidates/n,s.scenePreviousRows/n,s.scenePublishedRows/n,s.sceneDrawableRows/n,
      s.sceneSnapshotBorrows,s.sceneSnapshotBorrowedRows/n);
  }
  if(cpuProfile.samples) {
    common->Printf("  Binding samples: rotating 1 in 32 entities/surfaces; ns per sampled call, not per-root totals; deterministic samples may be biased\n");
    for(size_t i=0;i<bindingSampleNames.size();++i)
      common->Printf("  binding_sample_%s eligible=%llu calls=%llu total_ns=%llu mean_ns=%llu\n",bindingSampleNames[i],
        cpuProfile.bindingEligible[i],cpuProfile.bindingCalls[i],cpuProfile.bindingNs[i],cpuProfile.bindingCalls[i]?cpuProfile.bindingNs[i]/cpuProfile.bindingCalls[i]:0);
  }
  if(cpuProfile.samples) {
    common->Printf("  Descriptor decisions and overlapping reasons: total profiled submitted roots=%llu\n",cpuProfile.samples);
    common->Printf("  response_pool_used roots=%llu\n  response_pool_allocated roots=%llu\n  response_copy_bytes_total=%llu\n",
      cpuProfile.responsePoolUsed,cpuProfile.responsePoolAllocated,cpuProfile.responseCopyBytes);
    for(size_t i=0;i<DescriptorEventCount;++i)
      common->Printf("  descriptor_%s roots=%llu\n",DescriptorEventNames[i],cpuProfile.descriptorEvents[i]);
    common->Printf("  Emissive-signature comparisons against the last submitted root; reasons overlap\n");
    for(size_t i=0;i<EmissionEventCount;++i)
      common->Printf("  emission_signature_%s roots=%llu\n",EmissionEventNames[i],cpuProfile.emissionEvents[i]);
    const auto &e=cpuProfile.emissionExample;
    if(e.hasExample)common->Printf("  emission_signature_example root=%llu slot=%u generation=%llu surface=%u old_row=%u new_row=%u mask=%u old_rgb=%.9g,%.9g,%.9g new_rgb=%.9g,%.9g,%.9g\n",
      static_cast<unsigned long long>(cpuProfile.emissionExampleRoot),e.slot,static_cast<unsigned long long>(e.generation),e.surface,e.oldRow,e.newRow,e.reasonMask,
      double(e.oldRgb[0]),double(e.oldRgb[1]),double(e.oldRgb[2]),double(e.newRgb[0]),double(e.newRgb[1]),double(e.newRgb[2]));
  }
}
void CasingReportCommand(const idCmdArgs &) {
  if(cvarSystem->GetCVarBool("com_smp")){common->Printf("Casing diagnostic requires joined com_smp=0\n");return;}
  const auto report=casing_diag::Report();
  const int written=fileSystem->WriteFile("clean-casing-profile.json",report.data(),int(report.size()),"fs_savepath");
  common->Printf("Clean casing diagnostic report: %d bytes in fs_savepath/clean-casing-profile.json\n",written);
}
void CasingPhaseCommand(const idCmdArgs &args) {
  if(cvarSystem->GetCVarBool("com_smp")){common->Printf("Casing diagnostic requires joined com_smp=0\n");return;}
  common->Printf("Clean casing phase: %s (passive marker; com_smp=0 required)\n",
    args.Argc()==2 && casing_diag::Phase(args.Argv(1))?"recorded":"inactive/invalid/full");
}
void CpuProfileCommand(const idCmdArgs &args) {
  ReportCpuProfile();if(args.Argc()>1 && !idStr::Icmp(args.Argv(1),"reset")){
    cpuProfile={};ResetCaptureOverlap99();ResetGpuAttemptProfile();if(preparation)preparation->ResetAttemptProfile();
    if(config.assets.sky)config.assets.sky->ResetSnapshotProfile();
  }
}
uint64_t previewReports = 0, previewExamplesTruncated = 0;
std::map<std::pair<std::string,std::string>,uint64_t> previewReasons;
uint64_t ignoredMaterialShadowSurfaces=0,ignoredEntityShadowMembers=0;
uint64_t selectedEntities = 0, selectedSurfaces = 0, selectedLights = 0,
         omittedSurfaces = 0, geometryHits = 0;
bool diagnosticSaved = false, diagnosticQuit = false,
     diagnosticUnloaded = false, diagnosticCopy = false;
bool diagnosticCensusFrozen = false;
bool diagnosticAwaitPresent = false, diagnosticPresentReturned = false;
uint64_t diagnosticSubmitted = 0;
AdmissionError diagnosticFailure;
std::string diagnosticOutcome = "pending", diagnosticReadbackError;
std::shared_ptr<const OwnedNativeRoot> diagnosticRoot;
nvrhi::TextureHandle diagnosticReceiver;
nvrhi::TextureHandle diagnosticScene;
bool diagnosticOverlayOmitted = false;
nvrhi::StagingTextureHandle diagnosticLdr, diagnosticFlags, diagnosticDisplayed;
nvrhi::TextureHandle diagnosticHdr;
nvrhi::StagingTextureHandle diagnosticHdrReadback;
nvrhi::BufferHandle diagnosticHistory, diagnosticNee;
nvrhi::BufferHandle diagnosticHistoryReadback, diagnosticNeeReadback;
nvrhi::BufferHandle diagnosticResponse,diagnosticCoverage,diagnosticResponseReadback,diagnosticCoverageReadback;
std::array<nvrhi::BufferHandle,5> diagnosticSkin,diagnosticSkinReadback;
nvrhi::TextureHandle diagnosticIdentity,compiledEmissionOutput;
nvrhi::StagingTextureHandle compiledEmissionReadback;
nvrhi::StagingTextureHandle diagnosticIdentityReadback,diagnosticPositionReadback;
nvrhi::DeviceHandle diagnosticDevice;
std::vector<GpuFrameInfo> diagnosticFrames;
uint64_t probeCaptures = 0;
uint64_t lastProbeCapture = UINT64_MAX;
int probeSlot = -1;
renderEntity_t probeEntity{};
std::string probeModel;
bool probeSourceReady = false;
idRenderModel *probeTemplateModel=nullptr,*probeAppendModel=nullptr;
std::string appendInput;
const idMaterial *probeMaterial=nullptr;
std::string appendImageFrom,appendImageTo;
uint64_t appendImageBytes=0;
bool cutoutViewReady=false;
idVec3 cutoutViewOrigin;idMat3 cutoutViewAxis;std::string cutoutViewMaterial;
int md5ProbeSlot=-1,md5ProbeRecordedSlot=-1,md5ProbeOwner=-1,md5ProbeSpawn=-1;
bool md5LateHidden=false,md5LateShown=false;uint64_t md5LateAfterFrames=0;std::string md5ProbeModel,md5ProbeAnimation;
// Use the exact native static type: subclass completion is intentionally not
// admitted. A second cache owner of the same named/file content is diagnostic
// only; source identity is the native lifetime receipt, never this name.
bool LoadAppendProbe(idRenderModelStatic &model,const char *input) {
    idStr generated="generated/rendermodels/";generated.AppendPath(input);
    idStr extension;generated.ExtractFileExtension(extension);
    generated.SetFileExtension(va("b%s",extension.c_str()));
    idFileLocal binary(fileSystem->OpenFileReadMemory(generated));
    return model.LoadBinaryModel(binary,fileSystem->GetTimestamp(input),0);
}
struct MembershipEvent {
  uint64_t capture;
  int slot;
  const char *action;
};
std::vector<MembershipEvent> membershipEvents;
struct MembershipReadback {
  uint64_t root;
  nvrhi::BufferHandle instances, rigid;
  std::vector<uint64_t> identities;
  std::vector<InstanceHandle> parents;
  std::vector<uint32_t> surfaces;
};
std::vector<MembershipReadback> membershipReadbacks;
AdmissionError CreateAppendOwner();
void MembershipProbe(idRenderWorldLocal &world) {
  if (!r_cleanStaticEnproMembershipProbe.GetBool() ||
      !r_cleanStaticEnpro.GetBool() || !inventory_paths::Enabled() ||
      !r_cleanFramePipeline.GetBool() || !probeSourceReady ||
      lastProbeCapture == probeCaptures)
    return;
  const bool remove =
      probeCaptures == 5 || probeCaptures == 11 || probeCaptures == 14;
  const bool add =
      probeCaptures == 2 || probeCaptures == 8 || probeCaptures == 11;
  if (!remove && !add) return;
  lastProbeCapture=probeCaptures;
  if (remove && probeSlot >= 0) {
    membershipEvents.push_back({probeCaptures, probeSlot, "free"});
    world.FreeEntityDef(probeSlot);
    probeSlot = -1;
  }
  if (add && probeSlot < 0) {
    if(r_cleanStaticEnproAppendProbe.GetBool() && !probeAppendModel) {
      failure=CreateAppendOwner();
      if(failure)return;
      probeEntity.hModel=probeAppendModel;
      if(probeMaterial)probeEntity.customShader=probeMaterial;
    }
    probeSlot = world.AddEntityDef(&probeEntity);
    membershipEvents.push_back({probeCaptures, probeSlot, "add"});
  }
}
void SaveDiagnostic() {
  if (!r_cleanStaticEnpro.GetBool() || !inventory_paths::Enabled() ||
      !fileSystem->IsInitialized())
    return;
  rapidjson::StringBuffer b;
  rapidjson::Writer<rapidjson::StringBuffer> w(b);
  auto n = [&](const char *key, uint64_t value) {
    w.Key(key);
    w.Uint64(value);
  };
  auto s = [&](const char *key, const char *value) {
    w.Key(key);
    w.String(value);
  };
  w.StartObject();
  s("outcome", diagnosticOutcome.c_str());
  s("scope", "explicit filtered static-surface Enpro diagnostic; not "
             "gameplay or full-scene support");
  n("selected_entities", selectedEntities);
  n("selected_surfaces", selectedSurfaces);
  n("selected_lights", selectedLights);
  n("ignored_material_shadow_surfaces",ignoredMaterialShadowSurfaces);
  n("ignored_entity_shadow_members",ignoredEntityShadowMembers);
  uint64_t flatNormals=0,absentSpecular=0;
  if(diagnosticRoot)for(const auto &p:diagnosticRoot->products)for(const auto &surface:p->opaqueSurfaces) {
    flatNormals+=!surface.normal;absentSpecular+=!surface.specular;
  }
  n("selected_native_flat_normal_surfaces",flatNormals);
  n("selected_native_absent_specular_surfaces",absentSpecular);
  n("omitted_surfaces_with_excluded_members", omittedSurfaces);
  n("submitted_clean_frames",
    diagnosticSaved ? diagnosticSubmitted : SubmittedGpuFrames());
  n("visible_geometry_pixels", geometryHits);
  s("membership_probe_model", probeModel.c_str());
  s("append_probe_input",appendInput.c_str());
  s("append_image_source",appendImageFrom.c_str());s("append_image_cache",appendImageTo.c_str());
  n("append_image_bytes",appendImageBytes);
  w.Key("cutout_view_probe");w.Bool(cutoutViewReady);s("cutout_view_material",cutoutViewMaterial.c_str());
  w.Key("md5_late_hidden_before_registration");w.Bool(md5LateHidden);w.Key("md5_late_shown");w.Bool(md5LateShown);n("md5_late_after_submitted_frames",md5LateAfterFrames);
  w.Key("md5_animation_probe_slot");w.Int(md5ProbeRecordedSlot);s("md5_animation_probe_model",md5ProbeModel.c_str());s("md5_animation_probe_clip",md5ProbeAnimation.c_str());
  w.Key("cutout_surfaces");w.StartArray();
  if(diagnosticRoot && diagnosticRoot->preparedStatic)for(size_t parent=0;parent<diagnosticRoot->products.size();++parent) {
    const auto &product=*diagnosticRoot->products[parent];const auto &geometry=product.GeometryData();
    for(const auto &surface:product.opaqueSurfaces)if(surface.coverage) {
      w.StartObject();n("native_slot",product.instance.handle.slot);n("surface",surface.ordinal);
      for(const auto &draw:diagnosticRoot->preparedStatic->draws)if(draw.parent==parent) {
        if(draw.surface==surface.ordinal)n("GPU_material",draw.material);
        else if(product.nativeStaticArea) {
          const auto &catalogue=diagnosticRoot->preparedStatic->catalogue?diagnosticRoot->preparedStatic->catalogue:diagnosticRoot->preparedStatic;
          const auto &base=catalogue->baseStorage?catalogue->baseStorage:catalogue;
          uint32_t offset=0;
          for(uint32_t ordinal=0;ordinal<surface.ordinal;++ordinal)
            if(!product.surfaceMaterials.at(ordinal).diagnosticOmitted)offset+=geometry.surfaces.at(ordinal).indexCount/3;
          if(uint64_t(draw.firstTriangle)+offset<base->facts.size())n("GPU_material",base->facts[draw.firstTriangle+offset].materialIndex);
        }
      }
      s("program",surface.coverage->program.c_str());s("binary",surface.coverage->binaryName.c_str());
      n("width",surface.coverage->width);n("height",surface.coverage->height);
      w.Key("cutoff");w.Double(surface.alphaCutoff);
      w.Key("triangles");w.StartArray();const auto &range=geometry.surfaces.at(surface.ordinal);
      const float *transform[]={product.instance.transform.row0,product.instance.transform.row1,product.instance.transform.row2};
      for(uint32_t k=0;k<range.indexCount;k+=3) {
        w.StartArray();
        for(uint32_t corner=0;corner<3;++corner) {
          const auto &v=geometry.vertices.at(geometry.indices.at(range.firstIndex+k+corner));w.StartArray();
          for(unsigned axis=0;axis<3;++axis)w.Double(transform[axis][3]+transform[axis][0]*v.position[0]+transform[axis][1]*v.position[1]+transform[axis][2]*v.position[2]);
          w.Double(v.uv[0]);w.Double(v.uv[1]);w.EndArray();
        }w.EndArray();
      }w.EndArray();w.EndObject();
    }
  }w.EndArray();
  w.Key("md5_members");w.StartArray();
  uint32_t skinOutputBase=0,skinJointBase=0;
  if(diagnosticRoot)for(const auto &owned:diagnosticRoot->products)if(owned->skinPose) {
    const auto &p=*owned;const auto &g=p.GeometryData();const auto &pose=*p.skinPose;
    w.StartObject();n("native_slot",p.instance.handle.slot);n("generation",p.instance.handle.generation);
    n("source_asset",p.instance.source.asset);n("source_reload",p.instance.source.reload);
    n("output_base",skinOutputBase);n("joint_base",skinJointBase);n("vertices",g.vertices.size());
    n("joint_count",pose.jointCount);w.Key("actual_game_owner");w.Bool(pose.gameOwner);
    w.Key("owner_spawn");w.Int(pose.nativeOwnerSpawn);
    auto matrix=[&](const gpu::Affine &m){w.StartArray();for(const auto *row:{m.row0,m.row1,m.row2})for(int k=0;k<4;++k)w.Double(row[k]);w.EndArray();};
    w.Key("object_transform");matrix(p.instance.transform);
    w.Key("current_joints");w.StartArray();for(const auto &joint:pose.joints)matrix(joint);w.EndArray();
    w.Key("bind_samples");w.StartArray();
    for(const auto &surface:p.opaqueSurfaces) {
      const auto &range=g.surfaces.at(surface.ordinal);
      const uint32_t samples=std::min(8u,range.vertexCount);
      for(uint32_t sample=0;sample<samples;++sample) {
        const uint32_t index=range.firstVertex+(samples>1?sample*(range.vertexCount-1)/(samples-1):0);
        const auto &v=g.vertices.at(index);const auto &influence=g.skinInfluences.at(index);
        w.StartObject();n("vertex",index);w.Key("position");w.StartArray();for(float x:v.position)w.Double(x);w.EndArray();
        w.Key("joints");w.StartArray();for(uint32_t x:influence.joints)w.Uint(x);w.EndArray();
        w.Key("weights");w.StartArray();for(float x:influence.weights)w.Double(x);w.EndArray();w.EndObject();
      }
    }w.EndArray();w.EndObject();skinOutputBase+=uint32_t(g.vertices.size());skinJointBase+=uint32_t(pose.joints.size());
  }w.EndArray();
  s("append_probe_scope","separate native owner; append image/material details are recorded in the adjacent fields and frame counters");
  w.Key("membership_probe_events");
  w.StartArray();
  for (const auto &e : membershipEvents) {
    w.StartObject();
    n("after_capture", e.capture);
    n("native_slot", uint64_t(e.slot));
    s("action", e.action);
    w.EndObject();
  }
  w.EndArray();
  w.Key("membership_gpu_tables");
  w.StartArray();
  for (const auto &read : membershipReadbacks) {
    w.StartObject();
    n("root", read.root);
    w.Key("children");
    w.StartArray();
    for (size_t i = 0; i < read.parents.size(); ++i) {
      w.StartObject();
      n("native_slot", read.parents[i].slot);
      n("generation", read.parents[i].generation);
      n("surface", read.surfaces[i]);
      n("stable_id", read.identities[i]);
      w.EndObject();
    }
    w.EndArray();
    w.EndObject();
  }
  w.EndArray();
  n("native_world", diagnosticRoot ? diagnosticRoot->snapshot.stamp.world : 0);
  n("native_root",
    diagnosticFrames.empty()
        ? (diagnosticRoot ? diagnosticRoot->snapshot.stamp.root : 0)
        : diagnosticFrames.back().stamp.root);
  s("first_error", diagnosticFailure ? diagnosticFailure.reason : "");
  s("error_code", AdmissionCodeName(diagnosticFailure.code));
  s("readback_error", diagnosticReadbackError.c_str());
  s("later_frame_status", failure ? failure.reason : "");
  w.Key("unload_observed");
  w.Bool(diagnosticUnloaded);
  w.Key("quit_queued");
  w.Bool(diagnosticQuit);
  s("image", "clean-static-first-image.png");
  s("capture_stage", "actual engine tonemapped RT scene before GUI overlays");
  w.Key("diagnostic_native_overlays_omitted");
  w.Bool(diagnosticOverlayOmitted);
  s("displayed_image", "clean-static-displayed.png");
  w.Key("regular_present_returned");
  w.Bool(diagnosticPresentReturned);
  n("requested_native_frames", uint64_t(r_cleanStaticEnproFrames.GetInteger()));
  w.Key("pooled_response_profile");w.Bool(r_cleanStaticEnproPoolProfile.GetBool());
  w.Key("raw_response_evidence_available");w.Bool(!r_cleanStaticEnproPoolProfile.GetBool());
  w.Key("detailed_gpu_evidence_available");w.Bool(!r_cleanStaticEnproPoolProfile.GetBool());
  w.Key("submitted_frame_evidence");
  w.StartArray();
  for (const auto &frame : diagnosticFrames) {
    w.StartObject();
    n("root", frame.stamp.root);
    n("membership_revision", frame.stamp.membership);
    n("native_members", frame.nativeMembers);
    n("rigid_children", frame.rigidChildren);
    n("moving_rigid_children", frame.movingChildren);
    n("skin_children",frame.skinChildren);n("skin_vertices",frame.skinVertices);
    n("skin_previous_children",frame.skinPreviousChildren);n("skin_changed_poses",frame.skinChangedPoses);
    n("skin_BLAS_builds",frame.skinBuilds);n("skin_BLAS_updates",frame.skinUpdates);n("skin_AS_released",frame.skinReleased);
    n("skin_source_upload_bytes",frame.skinSourceUploadBytes);n("skin_output_init_bytes",frame.skinOutputInitBytes);
    n("skin_active_triangles",frame.skinActiveTriangles);n("skin_metadata_triangles",frame.skinMetadataTriangles);
    n("skin_metadata_upload_bytes",frame.skinMetadataUploadBytes);
    n("skin_pose_upload_bytes",frame.skinPoseUploadBytes);n("skin_GPU_bytes",frame.skinGpuBytes);n("skin_output_handle",frame.skinOutputHandle);
    n("skin_bind_handle",frame.skinBindHandle);n("skin_index_handle",frame.skinIndexHandle);
    n("skin_bind_vertices",frame.skinBindVertices);n("skin_bind_indices",frame.skinBindIndices);n("skin_appended_sources",frame.skinAppendedSources);
    n("rigid_arena_vertices",frame.arenaVertices);
    n("rigid_arena_indices",frame.arenaIndices);
    n("rigid_arena_sources",frame.arenaSources);
    n("new_source_batches",frame.newSourceBatches);
    n("rigid_arena_handle",frame.rigidArenaHandle);
    n("material_count",frame.materialCount);n("image_count",frame.imageCount);
    w.Key("green_alpha_texture_slots");w.StartArray();for(auto slot:frame.greenAlphaTextureSlots)w.Uint(slot);w.EndArray();
    n("material_upload_bytes",frame.materialUploadBytes);n("response_copy_bytes",frame.responseCopyBytes);
    w.Key("response_pool_used");w.Bool(frame.responsePoolUsed);
    w.Key("response_pool_allocated");w.Bool(frame.responsePoolAllocated);
    n("shading_version",frame.shadingVersion);
    n("material_buffer_address",frame.shadingBufferAddress);
    n("CPU_capture_us", frame.timings.captureUs);
    if (frame.timings.captureProfile.enabled) {
      const auto &p = frame.timings.captureProfile;
      w.Key("native_capture_phases");
      w.StartObject();
      n("game_owners_us", p.gameOwnersUs);
      n("asset_preflight_us", p.assetPreflightUs);
      n("asset_bindings_us", p.assetBindingsUs);
      n("native_preflight_us", p.nativePreflightUs);
      n("portal_us", p.portalUs);
      n("native_resolve_us", p.nativeResolveUs);
      n("native_lights_us", p.nativeLightsUs);
      n("admission_validate_us", p.admissionValidateUs);
      n("admission_copy_us", p.admissionCopyUs);
      n("source_publish_us", p.sourcePublishUs);
      n("source_registration_us", p.sourceRegistrationUs);
      n("registered_sources", p.registeredSources);
      n("loaded_source_images", p.loadedSourceImages);
      n("register_scratch_allocations", p.registerScratchAllocations);
      n("register_scratch_bytes", p.registerScratchBytes);
      n("material_evaluations", p.materialEvaluations);
      n("constant_material_copies", p.constantMaterialCopies);
      n("constant_material_borrows", p.constantMaterialBorrows);
      n("packed_image_checks", p.packedImageChecks);
      n("packed_mip_records", p.packedMipRecords);
      n("rgba_image_checks", p.rgbaImageChecks);
      n("rgba_alpha_pixels", p.rgbaAlphaPixels);
      n("image_fact_reuses", p.imageFactReuses);
      n("geometry_publications", p.geometryPublications);
      n("geometry_publication_reuses", p.geometryPublicationReuses);
      n("geometry_witness_certify_vertices", p.geometryWitnessCertifyVertices);
      n("geometry_witness_hits", p.geometryWitnessHits);
      n("geometry_witness_requested_bytes", p.geometryWitnessBytes);
      n("geometry_witness_fallback_vertices", p.geometryWitnessFallbackVertices);
      n("extra_image_lookup_calls", p.extraImageLookupCalls);
      n("extra_image_lookup_slots", p.extraImageLookupSlots);
      n("binding_scratch_allocations", p.bindingScratchAllocations);
      n("binding_scratch_bytes", p.bindingScratchBytes);
      n("model_lookup_calls", p.modelLookupCalls);
      n("model_lookup_slots", p.modelLookupSlots);
      n("diffuse_lookup_calls", p.diffuseLookupCalls);
      n("diffuse_lookup_slots", p.diffuseLookupSlots);
      w.EndObject();
    }
    n("validated_native_geometry_reuses", frame.copies.validatedGeometryReuses);
    n("CPU_geometry_copy_bytes", frame.copies.geometryBytes);
    n("CPU_material_copy_bytes", frame.copies.materialBytes);
    if (frame.timings.captureProfile.enabled) {
      n("CPU_image_copy_bytes", frame.copies.imageBytes);
      n("CPU_surface_binding_copy_bytes", frame.copies.surfaceBindingBytes);
      n("CPU_ordinary_binding_copy_bytes", frame.copies.ordinaryBindingBytes);
      n("CPU_light_copy_bytes", frame.copies.lightBytes);
      n("CPU_geometry_payload_allocations", frame.copies.geometryPayloadAllocations);
      n("CPU_image_payload_allocations", frame.copies.imagePayloadAllocations);
      n("CPU_material_payload_allocations", frame.copies.materialPayloadAllocations);
      n("CPU_surface_binding_allocations", frame.copies.surfaceBindingAllocations);
      n("CPU_ordinary_binding_allocations", frame.copies.ordinaryBindingAllocations);
      n("CPU_light_payload_allocations", frame.copies.lightPayloadAllocations);
    }
    n("CPU_source_prepare_us", frame.timings.sourcePrepareUs);
    n("CPU_light_prepare_us", frame.timings.lightPrepareUs);
    n("CPU_cold_join_us", frame.timings.coldJoinUs);
    n("CPU_record_us", frame.timings.recordUs);
    n("CPU_merge_us", frame.timings.mergeUs);
    n("CPU_submission_us", frame.timings.submitUs);
    w.Key("source_job_off_main");
    w.Bool(frame.timings.sourceWorker);
    w.Key("light_job_off_main");
    w.Bool(frame.timings.lightWorker);
    w.Key("geometry_material_source_reused");
    w.Bool(frame.timings.sourceReused);
    n("serial", frame.serial);
    n("predecessor_serial", frame.predecessorSerial);
    n("bank", frame.bank);
    n("light_version", frame.lightVersion);
    n("active_lights", frame.lightCount);
    n("previous_active_lights", frame.previousLightCount);
    n("invalidated_cache_lights", frame.invalidatedCacheLights);
    n("native_radiance_hash", frame.nativeRadianceHash);
    n("light_upload_bytes", frame.lightUploadBytes);
    n("effect_card_lights", frame.effectCardCount);
    n("effect_card_drops", frame.effectCardDrops);
    n("effect_card_upload_bytes", frame.effectCardUploadBytes);
    n("light_slot", frame.lightSlot);
    n("nee_reset", frame.neeReset);
    n("nee_remap_count", frame.neeRemapCount);
    n("nee_light_count", frame.neeLightCount);
    n("completed_before_record", frame.completedBeforeRecord);
    n("known_GPU_resource_bytes", frame.knownGpuBytes);
    n("geometry_upload_bytes", frame.geometryUploadBytes);
    n("CPU_plan_vector_payload_bytes", frame.CPU_plan_payload_bytes);
    n("scene_BLAS_builds", frame.blasBuilds);
    n("scene_TLAS_builds", frame.tlasBuilds);
    n("TLAS_address", frame.tlasAddress);
    n("geometry_buffer_handle", frame.geometryBufferHandle);
    w.Key("native_time_ms");
    w.Int(frame.nativeTime);
    w.Key("camera_origin");
    w.StartArray();
    for (float f : frame.cameraOrigin)
      w.Double(f);
    w.EndArray();
    w.EndObject();
  }
  w.EndArray();
  w.Key("exclusions");
  w.StartArray();
  for (const auto &e : exclusions) {
    w.StartObject();
    n("native_slot", e.slot);
    s("kind", e.kind.c_str());
    s("name", e.name.c_str());
    s("reason", e.reason.c_str());
    n("surfaces", e.surfaces);
    w.EndObject();
  }
  w.EndArray();
  w.EndObject();
  if (auto *f = fileSystem->OpenFileWrite("clean-static-first-image.json")) {
    f->Write(b.GetString(), int(b.GetSize()));
    fileSystem->CloseFile(f);
  }
}
void DiagnosticStop(const char *outcome) {
  if (!r_cleanStaticEnpro.GetBool() || diagnosticQuit)
    return;
  diagnosticCensusFrozen = true;
  diagnosticOutcome = outcome;
  diagnosticSubmitted = SubmittedGpuFrames();
  diagnosticSaved = true;
  diagnosticAwaitPresent = diagnosticCopy && diagnosticReadbackError.empty() &&
                           strcmp(outcome, "first_error") != 0;
  diagnosticQuit = !diagnosticAwaitPresent;
  SaveDiagnostic();
  if (diagnosticQuit)
    cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
}
void Census(idRenderWorldLocal &world) {
  const bool preview = config.corePreview;
  if (preview) {
    if (!previewReportRequested) return;
    previewReportRequested = false;
  } else if (!r_cleanStaticEnpro.GetBool() || diagnosticCensusFrozen) return;
  exclusions.clear();
  previewReasons.clear();previewExamplesTruncated=0;
  auto omit = [&](Exclusion e) {
    if (preview) ++previewReasons[{e.kind,e.reason}];
    // A preview summary remains complete; only example storage is capped.
    if (!preview || exclusions.size()<64) exclusions.push_back(std::move(e));
    else ++previewExamplesTruncated;
  };
  selectedEntities = selectedSurfaces = selectedLights = omittedSurfaces = 0;
  uint64_t selectedMd5=0,omittedMd5=0;
  std::array<const idRenderEntityLocal*,8> md5Examples{};size_t md5ExampleCount=0;
  ignoredMaterialShadowSurfaces=ignoredEntityShadowMembers=0;
  for (int slot=0;slot<world.CleanEntityDefCount();++slot)
    if (auto *e=world.ReadCleanEntityDef(slot)) {
      auto *m = e->ReadCleanParms().hModel;
      const uint64_t count = m ? uint64_t(std::max(0, NativeSurfaceCount(m))) : 0;
      if (const auto *reason = SelectedExclude(*e)) {
        if(NativeMd5Model(m)) {++omittedMd5;if(md5ExampleCount<md5Examples.size())md5Examples[md5ExampleCount++]=e;}
        omit(
            {e->index, "entity", m ? m->Name() : "<missing>", reason, count});
        omittedSurfaces += count;
      } else {
        ++selectedEntities;
        selectedMd5+=NativeMd5Model(m);
        // These native attachments are additive layers over the same base
        // source/pose. Preview omits the layer, never the owning area/model.
        if(preview && e->decals)omit({e->index,"decal owner",m?m->Name():"<missing>","deferred decal layer omitted; base geometry retained",0});
        if(preview && e->overlays)omit({e->index,"overlay owner",m?m->Name():"<missing>","deferred overlay layer omitted; base geometry retained",0});
        if(preview)for(auto *gui:e->ReadCleanParms().gui)if(gui)
          omit({e->index,"GUI layer",m?m->Name():"<missing>","native GUI layer omitted; supported base geometry retained",0});
        ignoredEntityShadowMembers+=e->ReadCleanParms().noShadow || e->ReadCleanParms().noSelfShadow;
        for (int ordinal = 0; ordinal < int(count); ++ordinal)
          if (const auto *reason =
                  SelectedSurfaceExclude(*e, ordinal)) {
            omit(
                {e->index, "surface",
                 std::string(m->Name()) + "[" + std::to_string(ordinal) + "]",
                 reason, 1});
            ++omittedSurfaces;
          } else {
            ++selectedSurfaces;
            const auto surface=NativeSurface(m,ordinal);
            const auto *material=NativeEffectiveMaterial(e->ReadCleanParms(),surface?surface.Shader():nullptr);
            ignoredMaterialShadowSurfaces+=material &&
              material->TestMaterialFlag(MF_NOSHADOWS|MF_NOSELFSHADOW);
          }
      }
    }
  for (auto *l : world.lightDefs)
    if (l) {
      if (const auto *reason = SelectedExclude(*l))
        omit(
            {l->index, "light",
             l->lightShader ? l->lightShader->GetName() : "<missing>", reason,
             0});
      else
        ++selectedLights;
    }
  for (auto *e : gameLocal.entities)
    if (e && e->IsType(idLight::Type) &&
        static_cast<const idLight *>(e)->GetLightDefHandle() < 0)
      omit({e->entityNumber, "unpresented light owner",
                            "idLight", "no current renderer light handle", 0});
  for (int i = 0; i < world.envprobeDefs.Num(); ++i)
    if (world.envprobeDefs[i])
      omit({i, "probe", "native environment probe",
                            "unsupported environment probe explicitly omitted",
                            0});
  for (int i = 0; i < world.numPortalAreas; ++i)
    if (world.portalAreas[i].lightGrid.irradianceImage)
      omit({i, "baked-lighting", "native area light grid",
                            "unsupported baked irradiance explicitly omitted",
                            0});
  if (preview) {
    ++previewReports;
    common->Printf("Core preview MD5: enabled=%d selected=%llu omitted=%llu (as-of this view)\n",NativeMd5CaptureEnabled()?1:0,
        static_cast<unsigned long long>(selectedMd5),static_cast<unsigned long long>(omittedMd5));
    for(size_t i=0;i<md5ExampleCount;++i) {
      const auto &def=*md5Examples[i];const auto &e=def.ReadCleanParms();
      common->Printf("  MD5 slot=%d model='%s': %s\n",def.index,e.hModel->Name(),SelectedExclude(def));
      common->Printf("    native flags weapon=%d modelDepth=%g allowView=%d suppressView=%d shadowView=%d shadowLight=%d timeGroup=%d xray=%d noInteractions=%d remoteView=%d portalSky=%d\n",
          e.weaponDepthHack?1:0,e.modelDepthHack,e.allowSurfaceInViewID,e.suppressSurfaceInViewID,
          e.suppressShadowInViewID,e.suppressShadowInLightID,e.timeGroup,e.xrayIndex,e.noDynamicInteractions?1:0,
          e.remoteRenderView?1:0,def.needsPortalSky?1:0);
    }
    common->Printf("Core preview (incomplete gameplay): selected entities=%llu surfaces=%llu lights=%llu; known unsupported content omitted. Report is as-of this view; use cleanCorePreviewReport after changes.\n",
        static_cast<unsigned long long>(selectedEntities),static_cast<unsigned long long>(selectedSurfaces),static_cast<unsigned long long>(selectedLights));
    for (const auto &reason:previewReasons)
      common->Printf("  omitted %s=%llu: %s\n",reason.first.first.c_str(),
          static_cast<unsigned long long>(reason.second),reason.first.second.c_str());
    if (previewReportDetails) {
      for (const auto &e:exclusions)
        common->Printf("  slot=%d kind=%s name='%s': %s\n",e.slot,e.kind.c_str(),e.name.c_str(),e.reason.c_str());
      if(previewExamplesTruncated)common->Printf("  %llu further examples not stored; reason counts above are complete.\n",static_cast<unsigned long long>(previewExamplesTruncated));
    }
    previewReportDetails=false;
  }
}
AdmissionError Error(AdmissionCode code, const char *why, uint64_t observed = 0,
                     uint64_t limit = 0) {
  return {code,
          {},
          {},
          observed,
          limit,
          why,
          "Supply complete supported static content and explicit capacities; "
          "use cleanStaticReset after correcting the cause"};
}
AdmissionError StartupStatus() {
  auto e=Error(AdmissionCode::SourceRevisionUnready,StartupPendingReason,0,startupPrepareMs);
  e.action="One-time nonblocking startup preparation; no scene is published. Completion requires fresh current capture; timeout is an error";
  return e;
}
AdmissionError StartupExpired() {
  auto e=Error(AdmissionCode::SourceRevisionUnready,
      "Initial preview source preparation exceeded its configured deadline",startupPrepareMs,startupPrepareMs);
  e.action="Review the explicit startup bound (restart to change it) or correct the preparation problem; cleanStaticReset explicitly retries with current limits";
  return e;
}
idFile *OpenPrivateErrorReceipt() {
  if ((!r_cleanCorePreview.GetBool() && !ContinuousCompiledEnpro()) || !inventory_paths::Enabled())
    return nullptr;
  auto *file = fileSystem->OpenFileAppend("clean-first-renderer-error.log", true, "fs_savepath");
  // The Windows append open can leave the file position at the start.
  if (file && file->Seek(0, FS_SEEK_END) != 0) {
    fileSystem->CloseFile(file);
    return nullptr;
  }
  return file;
}

long long ErrorReceiptTime() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
}

void WriteFenceComparison(idFile &file, uint64_t root, const NativeWriterFenceDiagnostic125 &fence) {
  file.Printf(" fence=%s evaluated_mask=%u inbox_present=%d guard_valid=%d expected_sequence=%llu guard_sequence=%llu expected_decl=%llu guard_decl=%llu",
      NativeWriterFenceReasonName125(fence.reason), unsigned(fence.evaluatedMask),
      fence.inboxPresent, fence.guardValid, fence.expectedSequence, fence.guardSequence,
      fence.expectedDecl, fence.guardDecl);
  if (fence.reason == NativeWriterFenceReason125::SequenceChanged) {
    const auto writer = RefusedWriterEndpoint121(root, fence.guardSequence);
    if (writer.sequence) {
      const bool singleAdvance = fence.guardSequence == fence.expectedSequence + 1;
      file.Printf(" writer_match=%s writer_sequence=%llu writer_call=%s writer_domain=%s writer_slot=%u writer_incarnation=%llu writer_thread=%llu writer_capture_root=%llu writer_game_entity=%d writer_cell_published=%d",
          singleAdvance ? "single_advance" : "endpoint_only", writer.sequence, WriterCallName121(writer.call),
          writer.domain == NativeWriterInboxDomain121::Entity ? "entity" : "source",
          writer.slot, writer.incarnation, writer.thread, writer.writerCaptureRoot, writer.gameEntity,
          writer.cellPublished);
    } else
      file.Printf(" writer_match=unavailable");
  }
}

void FinishWriterDrop(const char *outcome, uint64_t acceptedRoot = 0, uint64_t serial = 0) {
  if (writerDropReceiptOpen) {
    if (auto *file = OpenPrivateErrorReceipt()) {
      file->Printf("unix_ms=%lld root=%llu event=writer_fence_recovery recovery=%s resumed_root=%llu serial=%llu\n",
          ErrorReceiptTime(), droppedWriterRoot.root, outcome, acceptedRoot, serial);
      fileSystem->CloseFile(file);
    }
    writerDropReceiptOpen = false;
  }
  droppedWriterRoot = {};
}

void Status(const NativeWriterFenceDiagnostic125 *fence = nullptr,
            const NativeRetainedProfile *retained = nullptr) {
  static bool errorReceiptWritten = false;
  if (!failure) {
    errorReceiptWritten = false;
    return;
  }
  if (printed)
    return;
  char text[1024];
  FormatAdmissionError(failure, text, sizeof(text));
  common->Printf("Clean static renderer unavailable: %s\n", text);
  if (!errorReceiptWritten) {
    errorReceiptWritten = true;
    if (auto *file = OpenPrivateErrorReceipt()) {
      file->Printf("unix_ms=%lld root=%llu reason=%s details=%s", ErrorReceiptTime(),
                   failure.root.root, failure.reason ? failure.reason : "", text);
      if (fence) {
        WriteFenceComparison(*file, failure.root.root, *fence);
        file->Printf(" recovery=latched");
      }
      if (failure.code == AdmissionCode::AllocationExhausted) {
        if (retained && failure.root.Valid() && retained->accounting.attemptedRoot == failure.root &&
            !retained->accounting.cpuApplied &&
            retained->reservationFailure.kind != NativeRetainedReservationRefusal::None) {
          const auto &r = retained->reservationFailure;
          file->Printf(" reservation_kind=%s reservation_site=%s before_bytes=%llu requested_bytes=%llu"
                       " limit_bytes=%llu before_versions=%u limit_versions=%u"
                       " reseed_first=%s reseed_slot=%u reseed_generation=%llu",
              NativeRetainedReservationRefusalName(r.kind), NativeRetainedReservationSiteName(r.site),
              (unsigned long long)r.beforeBytes, (unsigned long long)r.requestedBytes,
              (unsigned long long)r.limitBytes, r.beforeVersions, r.limitVersions,
              NativeRetainedReseedReasonName(retained->reseedFirstReason), retained->reseedFirstEntity.slot,
              (unsigned long long)retained->reseedFirstEntity.generation);
        } else {
          file->Printf(" reservation=unavailable");
        }
      }
      file->Printf("\n");
      fileSystem->CloseFile(file);
    }
  }
  if (droppedWriterRoot.Valid())
    FinishWriterDrop("hard_failure");
  if (r_cleanStaticEnpro.GetBool() && registeredWorld &&
      failure.entity.slot < uint32_t(registeredWorld->CleanEntityDefCount())) {
    const auto *def = registeredWorld->ReadCleanEntityDef(failure.entity.slot);
    const auto *model = def ? def->ReadCleanParms().hModel : nullptr;
    if (model) {
      common->Printf("Clean static rejected model: nativeSlot=%u name='%s' "
                     "surfaces=%d\n",
                     failure.entity.slot, model->Name(), NativeSurfaceCount(model));
      for (int i = 0; i < std::min(NativeSurfaceCount(model), 16); ++i) {
        const auto s = NativeSurface(model,i);
        const auto tri = s ? s.Geometry() : nullptr;
        const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
        const auto *triVertices=tri.Vertices();
        const auto *triIndices=tri.Indices();

        const char *excluded = SelectedSurfaceExclude(*def, i);
        common->Printf("  surface=%d vertices=%d indices=%d vertexData=%d "
                       "indexData=%d diagnosticExclusion='%s'\n",
                       i, tri ? triVertexCount : -1, tri ? triIndexCount : -1,
                       tri && triVertices, tri && triIndices,
                       excluded ? excluded : "none");
      }
    }
  }
  printed = true;
}
void ResetCommand(const idCmdArgs &) { resetRequested = true; }
void PreviewReportCommand(const idCmdArgs &args) {
  previewReportRequested=true;
  previewReportDetails=args.Argc()>1 && !idStr::Icmp(args.Argv(1),"details");
}
void StatusCommand(const idCmdArgs &) {
  if(config.corePreview)previewReportRequested=true; // Read native state only at the next joined view.
  if (failure) {
    printed = false;
    Status();
    return;
  }
  if(StartupPending()) {
    common->Printf("Core preview preparing initial sources: deadline=%u ms; no current scene published\n",startupPrepareMs);
    return;
  }
  common->Printf(
      "Clean static renderer: enabled=%d loaded=%d queued=%u submitted=%llu "
      "retained-owned-payload=%llu scoped-GPU-limit=%llu\n",
      Enabled(), registeredWorld != nullptr, unsigned(frames.Size()),
      static_cast<unsigned long long>(SubmittedGpuFrames()),
      static_cast<unsigned long long>(RetainedGpuPayload()),
      static_cast<unsigned long long>(gpuBytes));
}
AdmissionError Configure() {
  if (configured)
    return {};
  if (cvarSystem->GetCVarBool("com_smp"))
    return Error(
        AdmissionCode::InvalidRoot,
        "Connected static capture requires joined com_smp=0 ownership");
  const bool preview=r_cleanCorePreview.GetBool();
  if(r_cleanCompiledAuthoredLights.GetBool() && !r_cleanCompiledWorldOnly.GetBool())
    return Error(AdmissionCode::InvalidRoot,"Authored point lights require the compiled world route");
  if(r_cleanCompiledEmission.GetBool() &&
     (!r_cleanCompiledWorldOnly.GetBool() || !r_cleanCompiledAuthoredLights.GetBool()))
    return Error(AdmissionCode::InvalidRoot,"Fixed emission requires the compiled world with authored point lights");
  if(r_cleanCompiledWorldOnly.GetBool() &&
     ((!inventory_paths::Enabled() && !InstalledPtRuntime()) || preview || r_cleanFramePipeline.GetBool() ||
      NativeMd5CaptureEnabled() || NativeSkyEnabled() || NativeEmissionEnabled() ||
      cvarSystem->GetCVarBool("r_cleanCompactWarmValues") ||
      cvarSystem->GetCVarBool("r_cleanRegisteredStaticCensus") ||
      r_cleanStaticEnproMembershipProbe.GetBool() || r_cleanStaticEnproAppendProbe.GetBool() ||
      r_cleanStaticEnproAppendImage.GetBool() || r_cleanStaticEnproCutoutView.GetBool() ||
      r_cleanStaticEnproMd5Probe.GetBool() || r_cleanStaticEnproMd5Late.GetBool()))
    return Error(AdmissionCode::InvalidRoot,"Compiled world requires isolated fixed-map settings");
  if(ContinuousCompiledEnpro() &&
     (r_cleanStaticEnproSceneOnly.GetBool() || r_cleanStaticEnproHistoryProbe.GetBool() ||
      r_cleanStaticEnproPoolProfile.GetBool() ||
      cvarSystem->GetCVarBool("r_inventoryEnpro") || cvarSystem->GetCVarBool("r_cleanCaptureEnpro") ||
      cvarSystem->GetCVarBool("g_cleanCompiledImpCheckTick") ||
      cvarSystem->GetCVarBool("g_cleanCompiledMoveableTick") ||
      cvarSystem->GetCVarBool("g_cleanCompiledMuzzleShotTick")))
    return Error(AdmissionCode::InvalidRoot,"Continuous compiled Enpro requires ordinary simulation and no finite probes");
  if(r_cleanStaticEnproPoolProfile.GetBool() &&
     (!Enabled() || !r_cleanStaticEnpro.GetBool() || preview ||
      !r_cleanFramePipeline.GetBool() || !inventory_paths::Enabled() ||
      !cvarSystem->GetCVarBool("r_cleanCaptureProfile") || !NativeEmissionEnabled() ||
      r_cleanStaticEnproSceneOnly.GetBool() || r_cleanStaticEnproHistoryProbe.GetBool() ||
      r_cleanStaticEnproMembershipProbe.GetBool() || r_cleanStaticEnproAppendProbe.GetBool() ||
      r_cleanStaticEnproAppendImage.GetBool() || r_cleanStaticEnproCutoutView.GetBool() ||
      r_cleanStaticEnproMd5Probe.GetBool() || r_cleanStaticEnproMd5Late.GetBool() ||
      cvarSystem->GetCVarBool("r_inventoryEnpro") || cvarSystem->GetCVarBool("r_cleanCaptureEnpro")))
    return Error(AdmissionCode::InvalidRoot,
      "Pooled Enpro profiling requires the isolated profiled finite mode, emission, and no auxiliary probes");
  if(preview && (r_cleanStaticEnpro.GetBool() || r_cleanStaticEnproSceneOnly.GetBool() ||
      r_cleanStaticEnproHistoryProbe.GetBool() || r_cleanStaticEnproMembershipProbe.GetBool() ||
      r_cleanStaticEnproAppendProbe.GetBool() || r_cleanStaticEnproAppendImage.GetBool() ||
      r_cleanStaticEnproCutoutView.GetBool() || r_cleanStaticEnproMd5Probe.GetBool() ||
      r_cleanStaticEnproMd5Late.GetBool() || cvarSystem->GetCVarBool("r_inventoryEnpro") ||
      cvarSystem->GetCVarBool("r_cleanCaptureEnpro")))
    return Error(AdmissionCode::InvalidRoot,"Core preview cannot use finite diagnostics, forced probes, scene-only overlays or readback/quit controls; set those controls to 0");
  if(preview && (!r_cleanFramePipeline.GetBool() || !inventory_paths::Enabled()))
    return Error(AdmissionCode::InvalidRoot,"Core preview requires the one-frame pipeline and explicit isolated read-only asset/write paths");
  if (r_cleanStaticEnpro.GetBool() && !inventory_paths::Enabled())
    return Error(AdmissionCode::InvalidRoot,
                 "Filtered Enpro diagnostic requires proven isolated read-only "
                 "asset/write routing");
  std::string json;
#if defined(PT_BASELINE)
  if (InstalledPtRuntime()) {
#include "PtDefaults.inc"
    json = installedPtProfile;
  } else
#endif
  {
    void *bytes = nullptr;
    const int length = fileSystem->ReadFile(r_cleanStaticConfig.GetString(), &bytes);
    if (length <= 0 || !bytes)
      return Error(AdmissionCode::CapacityUnconfigured,
                   "Missing explicit clean static JSON configuration");
    json.assign(static_cast<const char *>(bytes), size_t(length));
    fileSystem->FreeFile(bytes);
  }
  rapidjson::Document d;
  d.Parse(json.c_str());
  if (d.HasParseError() || !d.IsObject())
    return Error(AdmissionCode::CapacityUnconfigured,
                 "Invalid clean static JSON object");
  if(preview && (!d.HasMember("content_policy") || !d["content_policy"].IsString() ||
      std::string(d["content_policy"].GetString())!="supported_core_preview"))
    return Error(AdmissionCode::InvalidRoot,"Core preview requires explicit content_policy=supported_core_preview in its capacity profile");
  startupPrepareMs=0;
  if(d.HasMember("startup_prepare_timeout_ms")) {
    const auto &v=d["startup_prepare_timeout_ms"];
    if(!v.IsUint() || v.GetUint()>30000 || (!preview && v.GetUint()))
      return Error(AdmissionCode::CapacityUnconfigured,"startup_prepare_timeout_ms must be 0 (disabled) or an explicit core-preview startup bound of 1..30000 ms");
    startupPrepareMs=v.GetUint();
  }
  auto number = [&](const char *name, uint64_t &value) {
    if (!d.HasMember(name) || !d[name].IsUint64() || !d[name].GetUint64())
      return false;
    value = d[name].GetUint64();
    return true;
  };
  auto field32 = [&](const char *name, uint32_t &value) {
    uint64_t v = 0;
    if (!number(name, v) || v > UINT32_MAX)
      return false;
    value = uint32_t(v);
    return true;
  };
  config.assets.admission.maxNativeTableSamples=0;
  if(d.HasMember("native_table_samples")) {
    const auto &v=d["native_table_samples"];
    if(!v.IsUint64() || (v.GetUint64() && (v.GetUint64()<2 || v.GetUint64()>uint64_t(INT_MAX))))
      return Error(AdmissionCode::CapacityUnconfigured,
          "native_table_samples must be zero (disabled) or an explicit stored-float bound from 2 through INT_MAX including the wrap endpoint");
    config.assets.admission.maxNativeTableSamples=v.GetUint64();
  }
  // Retained capture is an explicit complete-scene policy. Existing profiles
  // keep reference capture; selection never clears the preview/append policy.
  config.retainedConstantRigid=false;
  config.retainedMinLiveEntities=0;
  config.retained={};
  if(d.HasMember("native_capture")) {
    const auto &route=d["native_capture"];
    if(!route.IsString() || (std::string(route.GetString())!="reference" &&
        std::string(route.GetString())!="retained_scene"))
      return Error(AdmissionCode::CapacityUnconfigured,
          "native_capture must be reference or retained_scene");
    config.retainedConstantRigid=std::string(route.GetString())=="retained_scene";
  }
  config.eventFedStatic121=config.retainedConstantRigid && r_cleanEventFedStatic121.GetBool();
  config.auditEventFed121=config.eventFedStatic121 && r_cleanEventFedAudit121.GetBool();
  const int auditRoots123=r_cleanEventFedAuditRoots123.GetInteger();
  if(auditRoots123<0 || auditRoots123>16)
    return Error(AdmissionCode::CapacityUnconfigured,"Event-fed diagnostic audit root count must be 0 through16");
  config.auditEventFedRoots123=uint32_t(auditRoots123);
  const char *retainedFields[]={"retained_journal_metadata_bytes","retained_metadata_bytes",
      "retained_logical_bytes","retained_max_versions","retained_min_live_entities"};
  if(config.retainedConstantRigid) {
    if(!number(retainedFields[0],config.retained.journalMetadataBytes) ||
       !number(retainedFields[1],config.retained.metadataBytes) ||
       !number(retainedFields[2],config.retained.logicalBytes) ||
       !field32(retainedFields[3],config.retained.maxVersions))
      return Error(AdmissionCode::CapacityUnconfigured,
          "Retained scene capture requires explicit positive journal, metadata, logical byte and version capacities");
    if(d.HasMember(retainedFields[4])) {
      if(!d[retainedFields[4]].IsUint())
        return Error(AdmissionCode::CapacityUnconfigured,
            "retained_min_live_entities must be an unsigned 32-bit activation threshold");
      config.retainedMinLiveEntities=d[retainedFields[4]].GetUint();
    }
  } else for(const auto *field:retainedFields)
    if(d.HasMember(field))
      return Error(AdmissionCode::CapacityUnconfigured,
          "Retained capacity/threshold fields require native_capture=retained_scene");
  bool valid =
      field32("native_slots", config.nativeSlots) &&
      number("light_owners", config.ownerCapacity) &&
      field32("sources", config.assets.maxSources) &&
      field32("image_slots", config.assets.imageSlots) &&
      number("metadata_bytes", config.assets.metadataBytes) &&
      number("model_file_bytes", config.assets.modelFileBytes) &&
      number("image_pixels", config.assets.imagePixels) &&
      number("image_bytes", config.assets.imageBytes) &&
      number("capture_scratch_bytes", config.assets.captureScratchBytes) &&
      number("root_entities", config.assets.admission.maxEntities) &&
      number("entity_vertices", config.assets.admission.maxVertices) &&
      number("entity_indices", config.assets.admission.maxIndices) &&
      number("entity_image_pixels", config.assets.admission.maxImagePixels) &&
      number("entity_registers", config.assets.admission.maxRegisters) &&
      number("owned_payload_bytes",
             config.assets.admission.ownedPayloadLimitBytes) &&
      number("surface_bindings", config.assets.admission.maxSurfaceBindings) &&
      number("native_lights", config.assets.admission.maxNativeLights) &&
      number("portal_areas", config.portal.areaCapacity) &&
      number("portal_adjacencies", config.portal.adjacencyCapacity) &&
      number("portal_scratch_bytes", config.portal.scratchBytes) &&
      number("prepared_members", config.staticLimits.members) &&
      number("prepared_vertices", config.staticLimits.vertices) &&
      number("prepared_indices", config.staticLimits.indices) &&
      number("prepared_surfaces", config.staticLimits.surfaces) &&
      number("prepared_materials", config.staticLimits.materials) &&
      number("prepared_textures", config.staticLimits.textures) &&
      number("prepared_image_pixels", config.staticLimits.imagePixels) &&
      number("prepared_payload_bytes", config.staticLimits.payloadBytes) &&
      number("gpu_scope_bytes", gpuBytes) && field32("root_slots", rootSlots);
  // Metadata/admission retention is independent of physical publication bundles.
  // Missing field preserves old explicit profiles and all existing callers.
  gpuSceneVersions=rootSlots;
  if(d.HasMember("gpu_scene_versions"))valid=valid && field32("gpu_scene_versions",gpuSceneVersions);
  // Immutable current RGBA responses have a separate live-version ceiling.
  // Omission/zero retains resident-only preparation; enabled capacity must
  // allow accepted, predecessor and candidate versions to coexist.
  config.staticLimits.rgbaMaterialVersions=0;
  if(d.HasMember("prepared_rgba_material_versions")) {
    const auto &v=d["prepared_rgba_material_versions"];
    if(!v.IsUint() || (v.GetUint()!=0 && v.GetUint()<3))
      return Error(AdmissionCode::CapacityUnconfigured,
          "prepared_rgba_material_versions must be 0 (disabled) or at least 3");
    config.staticLimits.rgbaMaterialVersions=v.GetUint();
  }
  const bool arenaFields=d.HasMember("gpu_rigid_vertices") || d.HasMember("gpu_rigid_indices") ||
                         d.HasMember("gpu_rigid_sources") || d.HasMember("gpu_rigid_bytes");
  if(arenaFields)valid=valid && field32("gpu_rigid_vertices",config.staticLimits.rigidArena.vertices) &&
      field32("gpu_rigid_indices",config.staticLimits.rigidArena.indices) &&
      field32("gpu_rigid_sources",config.staticLimits.rigidArena.sources) &&
      number("gpu_rigid_bytes",config.staticLimits.rigidArena.bytes);
  if(NativeMd5CaptureEnabled() || r_cleanCompiledWorldOnly.GetBool())
    valid=valid && number("md5_joints",config.assets.admission.maxSkinJoints) &&
      field32("gpu_md5_vertices",config.staticLimits.skin.vertices) &&
      field32("gpu_md5_indices",config.staticLimits.skin.indices) &&
      field32("gpu_md5_surfaces",config.staticLimits.skin.surfaces) &&
      field32("gpu_md5_joints",config.staticLimits.skin.joints) &&
      number("gpu_md5_bytes",config.staticLimits.skin.bytes);
  // Preserve the compiled defaults for older profiles. Enlarged profiles
  // must declare the complete set, including their own physical byte budget.
  configuredSkinnedLimits = {};
  if (d.HasMember("gpu_md5_bind_vertices") || d.HasMember("gpu_md5_active_triangles") ||
      d.HasMember("gpu_md5_metadata_triangles")) {
    auto &hd = configuredSkinnedLimits;
    if (!field32("gpu_md5_bind_vertices", hd.maxBindVertices) ||
        !field32("gpu_md5_active_triangles", hd.maxActiveTriangles) ||
        !field32("gpu_md5_metadata_triangles", hd.maxMetadataTriangles) ||
        !field32("gpu_md5_vertices", hd.maxOutputVertices) ||
        !field32("gpu_md5_indices", hd.maxBindIndices) ||
        !number("gpu_md5_bytes", hd.maxGpuBytes) ||
        hd.maxBindVertices > UINT32_MAX / sizeof(gpu::SkinBindVertex112) ||
        hd.maxOutputVertices > UINT32_MAX / 116u || hd.maxBindIndices > UINT32_MAX / 4u ||
        hd.maxMetadataTriangles > UINT32_MAX / 36u || hd.maxMetadataTriangles > hd.maxActiveTriangles ||
        hd.maxGpuBytes > gpuBytes)
      return Error(AdmissionCode::CapacityUnconfigured, "Invalid unified MD5 arena profile");
  }
  if (!valid || rootSlots < 2 || gpuSceneVersions<2 || gpuSceneVersions>rootSlots || !d.HasMember("shader_directory") ||
      !d["shader_directory"].IsString() || !d.HasMember("environment") ||
      !d["environment"].IsString() ||
      std::string(d["environment"].GetString()) != "none")
    return Error(AdmissionCode::CapacityUnconfigured,
                 "Every capacity, at least two root slots, 2<=gpu_scene_versions<=root_slots, shader_directory "
                 "and explicit environment=none are required");
  if (InstalledPtRuntime()) {
    idStr root(Sys_EXEPath());
    root.StripFilename();
    root.AppendPath("base/renderprogs2/rt/pt");
    shaderDirectory = root.c_str();
  } else {
    shaderDirectory = d["shader_directory"].GetString();
  }
  if (shaderDirectory.empty())
    return Error(AdmissionCode::CapacityUnconfigured,
                 "Retained shader package path is empty");
  config.prepareStatic = true;
  config.deferPreparation = r_cleanFramePipeline.GetBool();
  if(NativeMd5CaptureEnabled() && !config.deferPreparation)
    return Error(AdmissionCode::CapacityUnconfigured,"MD5 deformation requires the joined bounded frame pipeline");
  config.incrementalRigidOwners = config.deferPreparation && config.staticLimits.rigidArena.Enabled();
  if(arenaFields && (!config.deferPreparation || !config.staticLimits.rigidArena.vertices ||
     !config.staticLimits.rigidArena.indices || !config.staticLimits.rigidArena.sources || !config.staticLimits.rigidArena.bytes))
    return Error(AdmissionCode::CapacityUnconfigured,"Rigid arena needs the frame pipeline and all four explicit positive GPU capacities");
  if(preview && !arenaFields)
    return Error(AdmissionCode::CapacityUnconfigured,"Core preview requires explicit append-only rigid arena capacities");
  config.filteredStaticDiagnostic = r_cleanStaticEnpro.GetBool();
  config.corePreview = preview;
  config.config = config.history = 1;
  config.assets.admission.availableRootSlots = rootSlots;
  config.assets.admission.allowOrdinaryOpaque = true;
  if(NativeSkyEnabled()) {
    auto &sky=config.assets.admission.sky;
    if(!field32("sky_sources",sky.sources) || !field32("sky_versions",sky.versions) ||
       !d.HasMember("sky_gpu_bytes") || !d["sky_gpu_bytes"].IsUint64())
      return Error(AdmissionCode::CapacityUnconfigured,"Native sky requires explicit source, version and GPU byte capacities");
    sky.gpuBytes=d["sky_gpu_bytes"].GetUint64();sky=CaptureNativeSkyControls(sky);
    if(!sky.Valid())return Error(AdmissionCode::CapacityUnconfigured,"Invalid native sky controls/capacities");
    config.assets.admission.allowNativeSky=true;
    config.assets.sky=std::make_shared<NativeSkyPool>();
  }
  if(NativeEmissionEnabled() || r_cleanCompiledEmission.GetBool()) {
    auto real=[&](const char *key,float &value){
      if(!d.HasMember(key) || !d[key].IsNumber())return false;
      const double v=d[key].GetDouble();
      if(!std::isfinite(v) || v<0 || v>32)return false;
      value=float(v);return true;
    };
    auto &emission=config.assets.admission.emission;
    if(!field32("emissive_triangles",emission.triangles) ||
       !field32("combined_lights",emission.combinedLights) ||
       !real("emissive_scale",emission.scale) || !real("emissive_black_floor",emission.blackFloor) ||
       !real("emissive_uniform_mixture",emission.uniformMixture) || !emission.Valid())
      return Error(AdmissionCode::CapacityUnconfigured,"Emissive mode requires explicit triangle/combined-light capacities, scale, black floor and proposal mixture");
    config.assets.admission.allowOrdinaryEmission=NativeEmissionEnabled();
  }
  config.assets.admission.previousSphere = {4, .08f, 4, 64, 4, true, false};
  config.portal.portalSteps = 4;
  config.portal.fullMap = 0;
  if (config.assets.admission.maxNativeLights > UINT32_MAX)
    return Error(AdmissionCode::CapacityExceeded,
                 "Native light addressing capacity exceeds uint32");
  if(config.retainedConstantRigid && (!config.deferPreparation ||
      !NativeRetainedScene::ConfigurationSupported(config)))
    return Error(AdmissionCode::UnsupportedEntity,
        "Retained scene capture requires the joined complete-scene or supported-core-preview pipeline and supported native asset policies without finite diagnostic overlays");
  if (config.deferPreparation)
    preparation = std::make_unique<FramePreparation>();
  if (r_cleanStaticEnpro.GetBool())
    diagnosticFrames.reserve(size_t(r_cleanStaticEnproFrames.GetInteger()));
  if(preview)common->Printf("Core preview enabled: normal camera/HUD, known omissions, fail-closed required data/capacity. Not a complete gameplay renderer.\n");
  configured = true;
  return {};
}
AdmissionError PrepareAppendImage(SupportedNativeSource &source,const idMaterial &original) {
  const shaderStage_t *diffuse=nullptr;
  for(int s=0;s<original.GetNumStages();++s)if(original.GetStage(s)->lighting==SL_DIFFUSE)diffuse=original.GetStage(s);
  if(!diffuse || !diffuse->texture.image)return Error(AdmissionCode::MissingImage,"Append image probe has no native diffuse source");
  constexpr const char *alias="textures/clean_diagnostic/append_diffuse";
  idStr generated=diffuse->texture.image->GetName(),from,to,aliasGenerated=alias;
  idImage::GetGeneratedName(generated,TD_DIFFUSE,CF_2D);idBinaryImage::GetGeneratedFileName(from,generated);
  idImage::GetGeneratedName(aliasGenerated,TD_DIFFUSE,CF_2D);idBinaryImage::GetGeneratedFileName(to,aliasGenerated);
  idFileLocal input(fileSystem->OpenFileReadMemory(from));
  if(!input || input->Length()<=0 || input->Length()>4*1024*1024 || fileSystem->GetFileLength(to)>=0)
    return Error(AdmissionCode::SourceRevisionUnready,"Bounded native image alias input is absent/too large or destination already exists");
  std::vector<byte> bytes(size_t(input->Length()));
  if(input->Read(bytes.data(),int(bytes.size()))!=int(bytes.size()) ||
     fileSystem->WriteFile(to,bytes.data(),int(bytes.size()),"fs_basepath")!=int(bytes.size()))
    return Error(AdmissionCode::SourceRevisionUnready,"Native image diagnostic copy did not complete inside isolated write routing");
  appendImageFrom=from.c_str();appendImageTo=to.c_str();appendImageBytes=bytes.size();
  // An explicitly authored diagnostic declaration, using only the admitted
  // three native lighting stages. Not a general material text rewriter.
  std::string body="{\n";
  for(int stage=0;stage<original.GetNumStages();++stage) {
    const auto &v=*original.GetStage(stage);const char *blend=nullptr;
    if(v.lighting==SL_DIFFUSE)blend="diffusemap";
    else if(v.lighting==SL_BUMP)blend="bumpmap";
    else if(v.lighting==SL_SPECULAR)blend="specularmap";
    if(!blend || !v.texture.image)return Error(AdmissionCode::UnsupportedMaterial,"Diagnostic source stage is outside the three-stage subset");
    const std::string name=v.lighting==SL_DIFFUSE?alias:v.texture.image->GetName();
    if(name.find_first_of("\"\r\n")!=std::string::npos)return Error(AdmissionCode::UnsupportedMaterial,"Diagnostic native image name cannot be quoted safely");
    body+="{ blend ";body+=blend;body+="\nmap \""+name+"\"\n";
    if(v.texture.image->GetDeclaredFilter()==TF_LINEAR)body+="linear\n";
    body+="}\n";
  }
  body+="}\n";
  auto *material=static_cast<idMaterial*>(declManager->CreateNewDecl(DECL_MATERIAL,"clean_diagnostic/append_material","materials/clean_append_diagnostic.mtr"));
  if(!material)return Error(AdmissionCode::MissingMaterial,"Native diagnostic declaration allocation failed");
  material->FreeData();material->SetText(body.c_str());
  if(!material->Parse(body.c_str(),int(body.size()),false) || material->TestMaterialFlag(MF_DEFAULTED))
    return Error(AdmissionCode::UnsupportedMaterial,"Native image-alias material failed actual native parsing");
  idImage *image=nullptr;
  for(int s=0;s<material->GetNumStages();++s)if(material->GetStage(s)->lighting==SL_DIFFUSE)image=material->GetStage(s)->texture.image;
  if(!image || idStr::Icmp(image->GetName(),alias) || image->IsDefaulted())
    return Error(AdmissionCode::MissingImage,"Native image alias is unready/defaulted; no fallback allowed");
  source.image=image;source.materialImages.push_back(image);source.packagedImages.push_back(image);
  probeMaterial=material;appendImageFrom=from.c_str();appendImageTo=to.c_str();appendImageBytes=bytes.size();
  return {};
}
AdmissionError Manifest(idRenderWorldLocal &world) {
  Census(world);
  sources.clear();
  if (uint64_t(world.CleanEntityDefCount()) > config.nativeSlots)
    return Error(AdmissionCode::CapacityExceeded,
                 "Complete native slot extent exceeds configured capacity",
                 world.CleanEntityDefCount(), config.nativeSlots);
  std::map<const idRenderModel *, uint32_t> seen;
  for (int slot=0;slot<world.CleanEntityDefCount();++slot)
    if (auto *def=world.ReadCleanEntityDef(slot)) {
      if (SelectedSubset() && SelectedExclude(*def))
        continue;
      auto *model = dynamic_cast<idRenderModelStatic *>(def->ReadCleanParms().hModel);
      if ((!NativeMd5Model(model) && def->ReadCleanParms().callback) || !model ||
          (!NativeMd5Model(model) && model->IsDynamicModel() != DM_STATIC))
        return Error(AdmissionCode::UnsupportedGeometry,
                     "Required callback/dynamic/missing native model is "
                     "outside connected static support");
      auto found = seen.find(model);
      uint32_t index;
      if (found == seen.end()) {
        if (sources.size() >= config.assets.maxSources)
          return Error(AdmissionCode::CapacityExceeded,
                       "Complete source manifest exceeds configured capacity",
                       sources.size() + 1, config.assets.maxSources);
        index = uint32_t(sources.size());
        seen.emplace(model, index);
        SupportedNativeSource source;
        source.model = model;
        source.admittedModelName = model->Name();
        sources.push_back(std::move(source));
      } else
        index = found->second;
      auto &source = sources[index];
      if (model->IsCompletedCleanEmptyStaticArea())
        continue;
      for (int ordinal = 0; ordinal < NativeSurfaceCount(model); ++ordinal) {
        if (SelectedSubset() &&
            SelectedSurfaceExclude(*def, ordinal))
          continue;
        const auto surface = NativeSurface(model,ordinal);
        if (!surface || !surface.Geometry())
          return Error(AdmissionCode::MissingGeometry,
                       "Required native static surface is incomplete");
        auto *material = NativeEffectiveMaterial(def->ReadCleanParms(),surface.Shader());
        if (!material || material->GetState()!=DS_PARSED || material->TestMaterialFlag(MF_DEFAULTED))
          return Error(AdmissionCode::MissingMaterial,
                       "Required native static material is missing");
        const auto selection=SelectPrototypeMaterial(material);
        const auto dependencies=NativeSelectedMaterialImages(def->ReadCleanParms(),material,selection,
            config.assets.admission.allowOrdinaryOpaque,config.assets.admission.allowOrdinaryEmission,config.assets.admission.allowNativeSky);
        for (unsigned role=0;role<dependencies.size();++role) {
          auto *image=const_cast<idImage *>(dependencies[role]); // Native preload API; ownership is checked on attachment.
          if (!image)
            continue;
          if(role==unsigned(NativeImageRole::Sky)) {
            if(!source.image)source.image=image;
            if(std::find(source.skyImages.begin(),source.skyImages.end(),image)==source.skyImages.end())source.skyImages.push_back(image);
          }
          if (role==unsigned(NativeImageRole::Diffuse) && !source.image)
            source.image = image;
          if (std::find(source.materialImages.begin(),
                        source.materialImages.end(),
                        image) == source.materialImages.end()) {
            if (source.materialImages.size() >= config.assets.imageSlots)
              return Error(
                  AdmissionCode::CapacityExceeded,
                  "Source image dependencies exceed configured capacity");
            source.materialImages.push_back(image);
          }
          if (role!=unsigned(NativeImageRole::Sky) &&
              image->GetName()[0] != '_' &&
              std::find(source.packagedImages.begin(),
                        source.packagedImages.end(),
                        image) == source.packagedImages.end())
            source.packagedImages.push_back(image);
        }
      }
      if (!source.image) {
        if (r_cleanStaticEnpro.GetBool())
          common->Printf("Clean static source missing diffuse: nativeSlot=%d "
                         "model='%s' surfaces=%d\n",
                         def->index, model->Name(), NativeSurfaceCount(model));
        return Error(AdmissionCode::MissingImage,
                     "Required static source has no explicit diffuse image");
      }
    }
  if(r_cleanStaticEnproAppendProbe.GetBool()) {
    if(!config.filteredStaticDiagnostic || !inventory_paths::Enabled() ||
       !r_cleanFramePipeline.GetBool() || !r_cleanStaticEnproMembershipProbe.GetBool() ||
       !config.staticLimits.rigidArena.Enabled())
      return Error(AdmissionCode::CapacityUnconfigured,"Append diagnostic requires isolated filtered membership probe and explicit arena capacities");
    for(const auto &source:sources) {
      auto *model=source.model;
      if(model->IsStaticWorldModel() || NativeSurfaceCount(model)==0)continue;
      // Select the already-proven small native mesh; the content-equality
      // limitation is explicit. Headless coverage uses distinct source bytes.
      if(idStr::Icmp(model->Name(),"models/mapobjects/machineroom/machineclaw4.lwo"))continue;
      if(sources.size()>=config.assets.maxSources)
        return Error(AdmissionCode::CapacityExceeded,"Append diagnostic source registration capacity is full");
      // Deliberately do not create/track/preload this owner during attachment.
      // The probe's actual native load happens after two accepted current roots.
      appendInput=model->Name();probeTemplateModel=model;
      return {};
    }
    return Error(AdmissionCode::SourceRevisionUnready,"Known native append diagnostic source is absent from this level");
  }
  return {};
}
AdmissionError CreateAppendOwner() {
  auto added=std::make_unique<idRenderModelStatic>();
  if(!probeTemplateModel || !LoadAppendProbe(*added,appendInput.c_str()) ||
     added->IsDefaultModel() || !added->IsLoaded() || added->IsDynamicModel()!=DM_STATIC)
    return Error(AdmissionCode::SourceRevisionUnready,"Late native append model load did not complete");
  if(r_cleanStaticEnproAppendImage.GetBool()) {
    SupportedNativeSource product;
    auto e=PrepareAppendImage(product,*probeTemplateModel->Surface(0)->shader);if(e)return e;
  }
  probeAppendModel=added.get();renderModelManager->AddModel(added.release());
  return {};
}
AdmissionError PrepareMd5Diagnostic(idRenderWorldLocal &world) {
  if(!r_cleanStaticEnpro.GetBool() || !r_cleanStaticEnproMd5Probe.GetBool() || md5ProbeOwner>=0 || !config.filteredStaticDiagnostic ||
     !inventory_paths::Enabled() || !NativeMd5CaptureEnabled())return {};
      for(int slot=0;slot<world.CleanEntityDefCount();++slot) {
        auto *def=world.ReadCleanEntityDef(slot);
        if(!def || !NativeMd5Model(def->ReadCleanParms().hModel) || SelectedExclude(*def))continue;
        const int entity=def->ReadCleanParms().entityNum;
        auto *owner=entity>=0 && entity<MAX_GENTITIES?gameLocal.entities[entity]:nullptr;
        auto *animator=owner?owner->GetAnimator():nullptr;
        if(!animator || owner->GetModelDefHandle()!=def->index || def->ReadCleanParms().callback!=idEntity::ModelCallback)continue;
        for(int index=1;index<animator->NumAnims();++index) {
          const auto *animation=animator->GetAnim(index);
          if(!animation || animation->NumAnims()!=1 || animation->NumFrames()<3 || animation->Length()<100 || animation->HasFrameCommands())continue;
          const auto *clip=animation->MD5Anim(0);
          if(!clip || clip->NumJoints()!=def->ReadCleanParms().numJoints || uint64_t(clip->NumJoints())>config.assets.admission.maxSkinJoints)continue;
          std::vector<int> indices(size_t(clip->NumJoints()));
          std::vector<idJointQuat> a(indices.size()),b(indices.size());
          for(size_t joint=0;joint<indices.size();++joint)indices[joint]=int(joint);
          int phase=-1;
          for(int sample=1;sample<=32 && phase<0;++sample) {
            const int frame=std::max(1,sample*(clip->NumFrames()-1)/32);
            clip->GetSingleFrame(frame-1,a.data(),indices.data(),int(indices.size()));
            clip->GetSingleFrame(frame,b.data(),indices.data(),int(indices.size()));
            for(size_t joint=0;joint<indices.size();++joint)
              if(!a[joint].q.Compare(b[joint].q,1e-4f) || !a[joint].t.Compare(b[joint].t,1e-4f)){phase=frame-1;break;}
          }
          if(phase<0)continue; // A multi-frame af_pose can still be constant.
          // Change real native animator state once, before this frame's joined
          // capture. No test palette or alternate skinning path is supplied.
          animator->ClearAllAnims(gameLocal.time,0);
          animator->CycleAnim(ANIMCHANNEL_ALL,index,gameLocal.time-animation->Length()*phase/(clip->NumFrames()-1),0);
          owner->UpdateVisuals();md5ProbeSlot=md5ProbeRecordedSlot=def->index;
          md5ProbeOwner=entity;md5ProbeSpawn=gameLocal.spawnIds[entity];
          md5ProbeModel=def->ReadCleanParms().hModel->Name();md5ProbeAnimation=animation->Name();break;
        }
        if(md5ProbeSlot>=0)break;
      }
      if(md5ProbeSlot<0)return Error(AdmissionCode::SourceRevisionUnready,"Diagnostic needs an existing admitted native MD5 owner with a nontrivial authored animation");
  return {};
}
#include "CompiledWorldDecals.inl"
#include "CompiledProjectedDecals.inl"
#include "SpectrumWritingCapture.inl"
#include "ConnectedCompiledWorld.inl"

AdmissionError BeginImpl(NativeFrontendController &c, void *) noexcept {
  AbortCaptureOverlap96(); // A skipped backend must not retain a private draft.
  opened = true;
  try {
    if (resetRequested) {
      // An explicitly requested cold retry can reuse completed immutable source
      // work before this epoch has ever published. Fresh native capture still
      // validates every revision/material. No wait, auto retry or stale frame.
      const bool coldRetry=config.corePreview && preparation && registeredWorld &&
          registeredWorld==gameRenderWorld && failure.code==AdmissionCode::SourceRevisionUnready &&
          (!idStr::Cmp(failure.reason,FramePreparation::NotReadyReason) ||
           !idStr::Cmp(failure.reason,"CPU preparation is still pending; request cleanStaticReset after it completes")) &&
          LastGpuFrame().stamp.world!=config.epoch;
      if(coldRetry) {
        if(!preparation->DiscardCompletedFrames()) {
          printed=false;resetRequested=false;
          return failure=Error(AdmissionCode::SourceRevisionUnready,
              "CPU preparation is still pending; request cleanStaticReset after it completes");
        }
        frames.Clear();coldPreparation=true;
      } else {
        c.Deactivate();
        WorldUnloading();
      }
      failure = {};
      Status(); // Allow one receipt in the next explicit renderer attempt.
      firstWriterDropRecorded = false;
      printed = false;
      resetRequested = false;
    }
    if (failure)
      return failure;
    auto *world = dynamic_cast<idRenderWorldLocal *>(gameRenderWorld);
    if (!world || world->mapName.IsEmpty())
      return Error(AdmissionCode::InvalidRoot,
                   "No complete loaded native world is available");
    if(r_cleanCompiledWorldOnly.GetBool()) {
      if(registeredWorld && registeredWorld!=world)WorldUnloading();
      return {};
    }
    if (r_cleanStaticEnpro.GetBool() &&
        world->mapName.Find("game/enpro") == -1)
      return failure = Error(
                 AdmissionCode::InvalidRoot,
                 "Filtered first-image diagnostic is restricted to game/enpro");
    if(r_cleanStaticEnpro.GetBool() && r_cleanStaticEnproMd5Late.GetBool()) {
      if(!config.filteredStaticDiagnostic || !inventory_paths::Enabled() || !r_cleanStaticEnproMd5Probe.GetBool())
        return failure=Error(AdmissionCode::InvalidRoot,"Late MD5 probe requires isolated filtered native animation diagnostic");
      if(auto e=PrepareMd5Diagnostic(*world))return failure=e;
      auto *owner=md5ProbeOwner>=0 && md5ProbeOwner<MAX_GENTITIES?gameLocal.entities[md5ProbeOwner]:nullptr;
      if(!owner || gameLocal.spawnIds[md5ProbeOwner]!=md5ProbeSpawn)
        return failure=Error(AdmissionCode::InvalidIdentity,"Late diagnostic native owner no longer exists");
      if(!md5LateShown) {
        if(SubmittedGpuFrames()<2) {owner->Hide();md5ProbeSlot=-1;md5LateHidden=true;}
        else {owner->Show();owner->UpdateVisuals();owner->Present();md5ProbeSlot=md5ProbeRecordedSlot=owner->GetModelDefHandle();
          md5LateShown=true;md5LateAfterFrames=SubmittedGpuFrames();}
      }
    }
    if (world != registeredWorld || registeredMap != world->mapName.c_str()) {
      if(registeredWorld)WorldUnloading();
      if(config.corePreview)previewReportRequested=true;
      auto e = Manifest(*world);
      if (e)
        return failure = e;
      if (epoch == UINT64_MAX)
        return failure = Error(AdmissionCode::InvalidIdentity,
                               "Connected world epoch exhausted");
      config.epoch = ++epoch;
      e = c.Activate(world, config, sources.data(), sources.size());
      if (e)
        return failure = e;
      if(config.retainedConstantRigid) {
        const auto &selection=c.SelectionProfile();
        common->Printf("Clean scene native capture requested=retained_scene selected=%s content=%s source_catalogue=%s activation_min_live_entities=%u live_entities=%llu visited_slots=%llu (census omitted when threshold=0); current supported domain required, no runtime fallback\n",
            selection.selected==NativeFrontendCaptureRoute::Retained?"retained_scene":"reference",
            config.corePreview?"supported_core_preview":"complete",
            config.staticLimits.rigidArena.Enabled()?"append_arena":"fixed_initial",
            selection.retainedMinLiveEntities,selection.liveEntities,selection.visitedSlots);
      }
      for (uint32_t i = 0; i < sources.size(); ++i)
        if (!sources[i].model->IsCompletedCleanEmptyStaticArea()) {
          e = c.Preload(i);
          if (e)
            return failure = e;
        }
      registeredWorld = world;
      registeredMap = world->mapName.c_str();
    }
    if(StartupPending()) {
      if(std::chrono::steady_clock::now()>=startupDeadline)
        return failure=StartupExpired();
      return StartupStatus(); // No further frame capture or queue while prewarming.
    }
    MembershipProbe(*world);
    if(auto e=PrepareMd5Diagnostic(*world))return failure=e;
    if(failure)return failure;
    uint64_t retained =
        RetainedGpuPayload() + (preparation ? preparation->RetainedBytes() : 0);
    bool retainedOverflow=false;
    frames.ForEach([&](uint64_t,const Frame &f) {
      if(!f.root || retainedOverflow)return;
      if(f.root->ownedPayloadBytes>UINT64_MAX-retained)retainedOverflow=true;
      else retained+=f.root->ownedPayloadBytes;
    });
    if(retainedOverflow)return failure=Error(AdmissionCode::ByteOverflow,
                                            "Retained capture accounting overflow");
    const uint64_t retainedRoots =
        uint64_t(RetainedGpuRoots()) + frames.Size() +
        (preparation ? preparation->RetainedRoots() : 0);
    if (retainedRoots >= rootSlots)
      return failure = Error(AdmissionCode::CapacityExhausted,
                             "Unconsumed frontend frame capacity exhausted");
    return c.SetFrameCapacity({retained, uint32_t(rootSlots - retainedRoots)},
                              1);
  } catch (const std::exception &) {
    return failure = Error(AdmissionCode::AllocationExhausted,
                           "Complete native static preparation failed; "
                           "explicit reset required");
  }
}
void NoteBeginSample(const AdmissionError &result,uint64_t us) noexcept {
  auto &bucket=!result ? cpuProfile.beginOk :
      result.code==AdmissionCode::SourceRevisionUnready && result.reason && !idStr::Cmp(result.reason,StartupPendingReason)
        ? cpuProfile.beginPending : cpuProfile.beginFailed;
  bucket.Add(us);
}
AdmissionError Begin(NativeFrontendController &c, void *context) noexcept {
  if(auto* area=area_proof127::active)area->Begin(c.Status().frame);
  if(!cvarSystem->GetCVarBool("r_cleanCaptureProfile"))return BeginImpl(c,context);
  const auto start=std::chrono::steady_clock::now();
  auto result=BeginImpl(c,context);
  const auto us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now()-start).count());
  NoteBeginSample(result,us);
  return result;
}
warm_timing::Root TimingRoot(const RootStamp &stamp) noexcept {
  return {stamp.world, stamp.config, stamp.history, stamp.root, stamp.membership};
}
void EndImpl(const NativeFrontendFrameStatus &s,
             std::shared_ptr<const OwnedNativeRoot> &root,
             warm_timing::Front *timing = nullptr) noexcept {
  opened = false;
  if(s.captureAttempt && controller) {
    const auto &attempt=controller->LastAttemptProfile();
    if(attempt.capture.enabled) {
      auto &bucket=attempt.result==AdmissionCode::Ok ? cpuProfile.captureAccepted : cpuProfile.captureRejected;
      bucket.Add(attempt);
      {
        warm_timing::FrontSpan span(timing ? &timing->reporting : nullptr);
        NoteRetainedCaptureTrace(s,attempt,controller->LastRetainedProfile(),root.get(),
                                 timing && warm_timing::DeferRoutineReports());
      }
      if(s.error)NoteRejectedRetainedProfile(s,attempt,controller->LastRetainedProfile());
    } else if (config.corePreview && startupPrepareMs && !startupPublished && !s.error && root) {
      // Keep the existing offline receipt checker usable with warm profiling off.
      const auto &p = controller->LastRetainedProfile();
      if (p.accounting.cpuApplied && p.accounting.attemptedRoot == root->snapshot.stamp)
        common->Printf("  event_fed121 root=%llu fast=%d audit=%d cpu_applied=1 reseeded=%d\n",
            p.accounting.attemptedRoot.root, p.producer121.fast, p.producer121.audit, p.reseeded);
    }
  } else if(s.error && cvarSystem->GetCVarBool("r_cleanCaptureProfile"))++cpuProfile.captureSkipped;
  if (r_cleanStaticEnpro.GetBool() && s.views && !diagnosticSaved) {
    if (!preparation)
      diagnosticRoot = root;
    diagnosticFailure = s.error;
  }
  auto *found = frames.Find(s.frame);
  if(r_cleanCompiledWorldOnly.GetBool()) {
    if(found && s.error)found->error=s.error;
    return;
  }
  if (!found)
    return;
  if(StartupPending() && s.error.code==AdmissionCode::SourceRevisionUnready &&
      !idStr::Cmp(s.error.reason,StartupPendingReason)) {
    frames.Erase(s.frame); // Expected initialization status is not a failed current root.
    return;
  }
  found->error = s.error;
  if (!s.error && root) {
    if (r_cleanStaticEnproMembershipProbe.GetBool() &&
        r_cleanStaticEnpro.GetBool() && inventory_paths::Enabled()) {
      ++probeCaptures;
      if (!probeSourceReady && registeredWorld && root->camera.valid) {
        for (const auto &p : root->products) {
          if (p->nativeStaticArea || p->completedEmptyStaticArea ||
              p->GeometryData().vertices.empty())
            continue;
          const auto slot = p->instance.handle.slot;
          const auto *definition = registeredWorld->ReadCleanEntityDef(int(slot));
          const auto *entity = definition ? &definition->ReadCleanParms() : nullptr;
          if (!entity || !entity->hModel)
            continue;
          if(r_cleanStaticEnproAppendProbe.GetBool() && entity->hModel!=probeTemplateModel)
            continue;
          const auto bounds = entity->hModel->Bounds(entity);
          const auto extent = bounds[1] - bounds[0];
          if (extent.Length() < 8 || extent.Length() > 96)
            continue;
          probeEntity = *entity;
          if(probeAppendModel)probeEntity.hModel=probeAppendModel;
          if(probeMaterial)probeEntity.customShader=probeMaterial;
          const auto center = (bounds[0] + bounds[1]) * .5f;
          const auto &camera = root->camera;
          for (unsigned k = 0; k < 3; ++k)
            probeEntity.origin[k]=camera.origin[k]+camera.axes[0][k]*96-
                (center*probeEntity.axis)[k];
          probeModel=entity->hModel->Name();probeSourceReady=true;
          break;
        }
      }
    }
    if (preparation) {
      try {
        {
          warm_timing::FrontSpan span(timing ? &timing->queue : nullptr);
          found->error = preparation->QueueNative(
              s.frame, std::move(root), config.staticLimits,
              uint32_t(renderSystem->GetWidth()),
              uint32_t(renderSystem->GetHeight()),
              config.assets.admission.ownedPayloadLimitBytes,
              QueueRetainedGpuPayload96() + preparation->RetainedBytes(),gpuSceneVersions);
        }
        if (found->error)
          failure = found->error;
        else if(config.corePreview && startupPrepareMs && !startupReady && !startupFrame) {
          startupFrame=s.frame;
          startupDeadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(startupPrepareMs);
          frames.Erase(s.frame); // Work owns this warmup snapshot; never send it to the GPU.
          common->Printf("Core preview preparing initial sources (deadline %u ms); no scene published, simulation continues\n",startupPrepareMs);
          return;
        }
      } catch (const std::exception &) {
        failure = found->error =
            Error(AdmissionCode::AllocationExhausted,
                  "Immutable frame preparation queue failed");
      }
    } else
      found->root = std::move(root);
  } else {
    if (!s.error)
      found->error =
          Error(AdmissionCode::IncompleteScene,
                "No complete current static root was captured");
    if (s.captureAttempt && controller && s.error.code == AdmissionCode::StaleCurrentRoot &&
        s.error.root.Valid()) {
      const auto profile = controller->LastRetainedProfile();
      const auto &fence = profile.writerFence125;
      if (fence.failed && !profile.accounting.cpuApplied &&
          profile.accounting.attemptedRoot == s.error.root) {
        const auto accepted = LastUsableGpuSceneStamp();
        const bool completedChange = fence.reason == NativeWriterFenceReason125::SequenceChanged ||
                                     fence.reason == NativeWriterFenceReason125::DeclChanged;
        if (completedChange && !failure && !droppedWriterRoot.Valid() &&
            config.corePreview && !r_cleanStaticEnpro.GetBool() && s.views == 1 &&
            registeredWorld && registeredWorld == gameRenderWorld &&
            SameSceneEpoch(accepted, s.error.root) && accepted.root < s.error.root.root) {
          // The fence is before CPU apply. Keep the cell so the delayed
          // consumer still visits it in order, without taking a prepared root.
          found->dropWriterConflict = true;
          droppedWriterRoot = s.error.root;
          if (!firstWriterDropRecorded) {
            firstWriterDropRecorded = true;
            if (auto *file = OpenPrivateErrorReceipt()) {
              file->Printf("unix_ms=%lld root=%llu event=writer_fence reason=%s recovery=retry_pending",
                  ErrorReceiptTime(), droppedWriterRoot.root, s.error.reason);
              WriteFenceComparison(*file, s.error.root.root, fence);
              file->Printf("\n");
              fileSystem->CloseFile(file);
              writerDropReceiptOpen = true;
            }
          }
          return;
        }
        failure = found->error;
        Status(&fence);
        return;
      }
    }
    failure = found->error;
    if (s.captureAttempt && controller && s.error.code == AdmissionCode::AllocationExhausted) {
      const auto retained = controller->LastRetainedProfile();
      Status(nullptr, &retained);
      return;
    }
  }
  Status();
}
void End(const NativeFrontendFrameStatus &s,
         std::shared_ptr<const OwnedNativeRoot> root, void *) noexcept {
  if (!cvarSystem->GetCVarBool("r_cleanCaptureProfile")) {
    EndImpl(s, root);
    return;
  }
  // This is the incoming result, not the outcome of Queue or publication.
  auto &bucket = s.error ? cpuProfile.endRejected :
      s.captureAttempt && root ? cpuProfile.endCaptured : cpuProfile.endOther;
  warm_timing::Front timing;
  const bool timed = !s.error && s.captureAttempt && root &&
      warm_timing::BeginFront(timing, TimingRoot(root->snapshot.stamp), s.frame);
  if(auto* area=area_proof127::active)
    area->Close(s.frame,timed?&timing:nullptr,s.error && warm_timing::AreaFailureInWindow());
  const auto start = std::chrono::steady_clock::now();
  EndImpl(s, root, timed ? &timing : nullptr);
  const auto us = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now() - start).count());
  if (timed) {
    timing.end = warm_timing::Clock();
    timing.endImplUs = us;
    warm_timing::EndFront(timing);
  }
  bucket.Add(us);
}
} // namespace

void NoteCompiledMoveableImpulse(int tick) {
  if(compiledMovingTiming.requestedMoveableTick)
    compiledMovingTiming.issuedMoveableTick=tick;
}

#include "ConnectedCaptureOverlap96.inl"
bool Enabled() { return ptEnabledForFrame; }

void SetVulkanPathTracingAvailable(bool available) {
  ptVulkanAvailable = available;
  if (!available) {
    ptEnabledForFrame = false;
    reportRasterWorld = false;
  }
}

void RasterWorldRendered() {
  if (reportRasterWorld) {
    common->Printf("r_pt 0: raster world drawn\n");
    reportRasterWorld = false;
  }
}

const PtLightScales &CurrentPtLightScales() { return ptLightScales; }
float CurrentPtEmissiveViewGain() { return ptEmissiveViewGain; }
NativeFrontendFrameTiming *JoinedFrameTiming() {
  // Only common_frame's joined foreground call opts into the sink. Other
  // controller users retain the null/default path and do not touch it.
  return Enabled() && NativeFrontendHasSerialOwner() &&
      cvarSystem->GetCVarBool("r_cleanCaptureProfile") ? &cpuProfile.controller : nullptr;
}
bool DiagnosticCutoutView(idRenderWorldLocal &world,const renderView_s *input,renderView_s &out) {
  if(input && r_cleanStaticEnproMd5Probe.GetBool() && r_cleanStaticEnpro.GetBool() && inventory_paths::Enabled() &&
     NativeFrontendHasSerialOwner() && md5ProbeSlot>=0 && md5ProbeSlot<world.CleanEntityDefCount() && world.ReadCleanEntityDef(md5ProbeSlot)) {
    const auto &e=world.ReadCleanEntityDef(md5ProbeSlot)->ReadCleanParms();
    const auto center=e.bounds.GetCenter()*e.axis+e.origin;
    const float distance=std::max(48.f,e.bounds.GetRadius()*2.f);
    for(int axis=0;axis<3;++axis)for(float sign:{1.f,-1.f}) {
      const auto origin=center+e.axis[axis]*(sign*distance);if(world.PointInArea(origin)<0)continue;
      auto forward=center-origin;forward.Normalize();auto up=idVec3(0,0,1);auto left=up.Cross(forward);
      if(left.Normalize()<.01f){up.Set(0,1,0);left=up.Cross(forward);left.Normalize();}up=forward.Cross(left);
      out=*input;out.vieworg=origin;out.viewaxis[0]=forward;out.viewaxis[1]=left;out.viewaxis[2]=up;out.fov_x=70;out.fov_y=45;return true;
    }
  }
  if(!input || !r_cleanStaticEnproCutoutView.GetBool() || !r_cleanStaticEnpro.GetBool() ||
     !inventory_paths::Enabled() || !NativeFrontendHasSerialOwner())return false;
  if(!cutoutViewReady) {
    float largest=0;
    for(int slot=0;slot<world.CleanEntityDefCount();++slot)if(auto *entity=world.ReadCleanEntityDef(slot);entity && !SelectedExclude(*entity)) {
      const auto &e=entity->ReadCleanParms();
      for(int ordinal=0;ordinal<NativeSurfaceCount(e.hModel);++ordinal) {
        if(SelectedSurfaceExclude(*entity,ordinal))continue;
        const auto surface=NativeSurface(e.hModel,ordinal);const auto *material=NativeEffectiveMaterial(e,surface.Shader());
        if(!material || material->Coverage()!=MC_PERFORATED)continue;
        const auto tri=surface.Geometry();
        const int triIndexCount=tri.NumIndexes();
        const auto *triVertices=tri.Vertices();
        const auto *triIndices=tri.Indices();

        for(int k=0;k<triIndexCount;k+=3) {
          idVec3 points[3];for(int corner=0;corner<3;++corner)points[corner]=triVertices[triIndices[k+corner]].xyz*e.axis+e.origin;
          auto normal=(points[1]-points[0]).Cross(points[2]-points[0]);const float area=normal.Normalize();
          if(area<=largest)continue;
          const auto center=(points[0]+points[1]+points[2])/3.f;
          // Pick a real native free-space side; no geometry, shader or game owner is changed.
          auto origin=center+normal*32.f;
          if(world.PointInArea(origin)<0){normal=-normal;origin=center+normal*32.f;}
          if(world.PointInArea(origin)<0)continue;
          auto forward=-normal;auto up=idVec3(0,0,1);auto left=up.Cross(forward);
          if(left.Normalize()<.01f){up.Set(0,1,0);left=up.Cross(forward);left.Normalize();}
          up=forward.Cross(left);cutoutViewAxis[0]=forward;cutoutViewAxis[1]=left;cutoutViewAxis[2]=up;
          cutoutViewOrigin=origin;cutoutViewMaterial=material->GetName();largest=area;cutoutViewReady=true;
        }
      }
    }
  }
  if(!cutoutViewReady)return false;
  out=*input;out.vieworg=cutoutViewOrigin;out.viewaxis=cutoutViewAxis;out.fov_x=70;out.fov_y=45;
  return true;
}
void BeforeJoinedFrame(bool foregroundJoined) {
  // The game and backend share this decision until the next joined frame.
  bool requested = r_pt.GetBool();
  if (requested && (!ptVulkanAvailable || !foregroundJoined ||
                    cvarSystem->GetCVarBool("com_smp"))) {
    common->Printf("r_pt requires a ray-tracing capable Vulkan device and com_smp 0\n");
    r_pt.SetBool(false);
    requested = false;
  }
  if (requested != ptEnabledForFrame) {
    if (!requested) {
      if (controller) {
        controller->Unbind();
        controller.reset();
      }
      WorldUnloading();
      frames.Clear();
      reportRasterWorld = true;
    }
    ptEnabledForFrame = requested;
  }
  if (!Enabled()) return;

  const auto scale = [](const idCVar &value) {
    const float n = value.GetFloat();
    return std::isfinite(n) ? std::clamp(n, 0.f, 100.f) : 1.f;
  };
  const float contrast = r_PTemissivemapcontrast.GetFloat();
  ptLightScales = {scale(r_PTanalyticscale), scale(r_PTemissivescale), scale(r_PTskyboxscale),
      std::isfinite(contrast) ? std::clamp(contrast, 0.f, 1.f) : 1.f, scale(r_PTscreenbrightness)};
  ptScreenViewGain = DirectViewGain(ptLightScales.screen, r_PTscreenviewclamp.GetFloat());
  ptEmissiveViewGain = DirectViewGain(ptLightScales.emissive, r_PTemissiveviewclamp.GetFloat());
  const bool profile=cvarSystem->GetCVarBool("r_cleanCaptureProfile") &&
      (NativeFrontendHasSerialOwner() || (foregroundJoined && idLib::IsMainThread()));
  SetupProfileScope timing(profile,cpuProfile.setup[CpuProfileSummary::SetupException]);
  try {
    if (cvarSystem->GetCVarBool("com_smp")) {
      failure = Error(AdmissionCode::InvalidRoot,
                      "Connected static mode requires com_smp=0; parallel "
                      "capture is unavailable");
      frames.ForEach([&](uint64_t,Frame &f) {f.root.reset();f.error=failure;});
      Status();
      timing.Outcome(cpuProfile.setup[CpuProfileSummary::SetupSmp]);
      return;
    }
    if (!NativeFrontendHasSerialOwner()) {
      timing.Outcome(cpuProfile.setup[CpuProfileSummary::SetupNoSerial]);return;
    }
    if (controller) {timing.Outcome(cpuProfile.setup[CpuProfileSummary::SetupBound]);return;}
    if (configureAttempted && !configured && !resetRequested) {
      timing.Outcome(cpuProfile.setup[CpuProfileSummary::SetupLatched]);return;
    }
    if (!configureAttempted) {
      cmdSystem->AddCommand(
          "cleanStaticReset", ResetCommand, CMD_FL_RENDERER,
          "Explicitly retry corrected complete static content");
      cmdSystem->AddCommand(
          "cleanStaticStatus", StatusCommand, CMD_FL_RENDERER,
          "Report static capture/publication status and first error");
      cmdSystem->AddCommand("cleanCorePreviewReport",PreviewReportCommand,CMD_FL_RENDERER,
          "Report current core-preview omissions on the next joined view; optional details (64 examples)");
      cmdSystem->AddCommand("cleanCasingPhase",CasingPhaseCommand,CMD_FL_RENDERER,"Passive casing diagnostic marker: idle/plasma/machinegun/brassoff/rest");
      cmdSystem->AddCommand("cleanCasingReport",CasingReportCommand,CMD_FL_RENDERER,"Save bounded casing diagnostic JSON to fs_savepath");
      cmdSystem->AddCommand("cleanStaticProfile",CpuProfileCommand,CMD_FL_RENDERER,
          "Report bounded aggregate CPU preparation/encoding timings; optional reset; requires r_cleanCaptureProfile at startup");
      cmdSystem->AddCommand("cleanRigidStats",
          [](const idCmdArgs &args) {
            if (!unifiedRigid) {
              common->Printf("Unified rigid stats: inactive\n");
              return;
            }
            const auto &st = unifiedRigid->cache.Stats();
            const auto sh = unifiedShading ? unifiedShading->Stats() : UnifiedShadingStats{};
            common->Printf("Unified rigid stats: models=%llu/%llu cache_hits=%llu misses=%llu lazy_appends=%llu "
                "active=%u peak=%u dirty_obs=%llu mats_added=%llu imgs_added=%llu arena_v=%u arena_i=%u arena_f=%u\n",
                (unsigned long long)st.modelsDrawable, (unsigned long long)st.modelsCached,
                (unsigned long long)st.cacheHits, (unsigned long long)st.cacheMisses,
                (unsigned long long)st.lazyAppends, unifiedRigid->table.ActiveCount(),
                unifiedRigid->table.PeakActiveCount(),
                (unsigned long long)unifiedRigid->table.DirtyObservations(),
                (unsigned long long)sh.totalMaterialsAdded, (unsigned long long)sh.totalImagesAdded,
                unifiedRigid->cache.VertexHighwater(), unifiedRigid->cache.IndexHighwater(),
                unifiedRigid->cache.FactHighwater());
            if (args.Argc() > 1 && !idStr::Icmp(args.Argv(1), "list")) {
              const char *filter = args.Argc() > 2 ? args.Argv(2) : "";
              for (const auto &e : unifiedRigid->cache.Entries()) {
                if (!e.hasDrawables) continue;
                if (*filter && idStr::FindText(e.debugName.c_str(), filter, false) < 0) continue;
                common->Printf("  rigid_model[%u]: '%s' verts=%u tris=%u merged=%u noncast=%u\n",
                    e.modelId, e.debugName.c_str(), e.vertexCount, e.primitiveCount,
                    unsigned(e.mergedMultiSurface), unsigned(e.allNonCasting));
              }
            }
          },
          CMD_FL_RENDERER, "Report unified rigid cache stats; optional 'list [substr]'");
      cmdSystem->AddCommand("cleanSkinnedStats",
          [](const idCmdArgs &) {
            if (!unifiedSkinned) {
              common->Printf("Unified skinned stats: inactive\n");
              return;
            }
            const auto &st = unifiedSkinned->cache.Stats();
            const auto &last = LastGpuFrame();
            const auto &limits = unifiedSkinned->cache.Limits();
            common->Printf("MD5 last GPU receipt: active_triangles=%u/%u metadata_triangles=%u/%u "
                           "metadata_upload_bytes=%llu output_limit=%u bind_limit=%u\n",
                           last.skinActiveTriangles, limits.maxActiveTriangles,
                           last.skinMetadataTriangles, limits.maxMetadataTriangles,
                           (unsigned long long)last.skinMetadataUploadBytes,
                           limits.maxOutputVertices, limits.maxBindVertices);
            common->Printf("Unified skinned stats: binds=%llu/%llu variants=%llu/%llu hits=%llu misses=%llu "
                "bind_appends=%llu idx_appends=%llu active=%u peak=%u live_candidates=%u out_v=%u peak_out_v=%u "
                "retired=%llu dirty_obs=%llu bind_v=%u bind_i=%u\n",
                (unsigned long long)st.bindModelsValid, (unsigned long long)st.bindModelsCached,
                (unsigned long long)st.variantsDrawable, (unsigned long long)st.variantsCached,
                (unsigned long long)st.variantCacheHits, (unsigned long long)st.variantCacheMisses,
                (unsigned long long)st.bindAppends, (unsigned long long)st.indexAppends,
                unifiedSkinned->table.ActiveCount(), unifiedSkinned->table.PeakActiveCount(),
                unifiedSkinned->table.LiveCandidateCount(),
                unifiedSkinned->table.OutputHighwater(), unifiedSkinned->table.PeakOutputHighwater(),
                (unsigned long long)unifiedSkinned->table.SlotsRetired(),
                (unsigned long long)unifiedSkinned->table.DirtyObservations(),
                unifiedSkinned->cache.BindVertexHighwater(),
                unifiedSkinned->cache.BindIndexHighwater());
          },
          CMD_FL_RENDERER, "Report unified MD5 skinned cache and pool stats");
      cmdSystem->AddCommand("cleanMemoryReport",
          [](const idCmdArgs &args) {
            ReportCleanMemoryBreakdown(args.Argc() > 1 ? args.Argv(1) : "console");
          },
          CMD_FL_RENDERER, "Report process commit, Vulkan heap usage, and clean renderer GPU/CPU memory breakdown");
    }
    configureAttempted = true;
    resetRequested = false;
    {
      SetupProfileScope configureTiming(profile,cpuProfile.configure[CpuProfileSummary::ConfigureException]);
      failure = Configure();
      configureTiming.Outcome(cpuProfile.configure[failure ? CpuProfileSummary::ConfigureFailed : CpuProfileSummary::ConfigureOk]);
    }
    if (failure) {
      Status();
      timing.Outcome(cpuProfile.setup[CpuProfileSummary::SetupConfigureFailed]);
      return;
    }
    controller = std::make_unique<NativeFrontendController>();
    auto e = controller->Bind(Begin, End, nullptr);
    if (e) {
      controller.reset();
      failure = e;
      Status();
      timing.Outcome(cpuProfile.setup[CpuProfileSummary::SetupBindFailed]);
      return;
    }
    timing.Outcome(cpuProfile.setup[CpuProfileSummary::SetupReady]);
  } catch (const std::exception &) {
    failure = Error(AdmissionCode::AllocationExhausted,
                    "Connected owner/configuration allocation failed; explicit "
                    "reset required");
    Status();
  }
}
uint64_t FrameCommandGeneration(uint64_t frame) {
  return frames.TokenFor(frame).generation;
}
const char* WorldScreenShaderDirectory() { return shaderDirectory.c_str(); }

#include "WorldScreenCapture.inl"

static idCVar r_PTtransientcards("r_PTtransientcards","1",CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
    "Composite supported native flash and smoke cards in path tracing");

#include "TransientCardCapture.inl"

bool MarkView(idRenderWorldLocal &world, const renderView_s *view) {
  if (!Enabled())
    return false;
  // A worker must not mutate the joined owner's mailbox/status or frame queue.
  // The joined caller reports a changed com_smp setting; backend clears LDR.
  if (!NativeFrontendHasSerialOwner())
    return true;
  if(!r_cleanCompiledWorldOnly.GetBool())Census(world);
  if (!controller || !opened) {
    if (!failure)
      failure = Error(AdmissionCode::InvalidRoot,
                      "Static render attempt has no joined serial frame owner");
    Status();
    QueueCommand(0);
    return true;
  }
  const auto id = controller->Status().frame;
  const bool queue = !frames.Find(id);
  if (queue) {
    if (frames.Size() >= rootSlots || frames.Exhausted()) {
      failure = Error(AdmissionCode::CapacityExhausted,
                      "Unconsumed static command capacity exhausted");
      QueueCommand(0);
      Status();
      return true;
    }
    try {
      if(!frames.Reserve(id,rootSlots)) {
        failure=Error(AdmissionCode::CapacityExhausted,"Unconsumed static command capacity exhausted");
        QueueCommand(0);Status();return true;
      }
    } catch (const std::bad_alloc &) {
      failure = Error(AdmissionCode::AllocationExhausted,
                      "Current owned-frame mailbox allocation failed");
      QueueCommand(0);
      Status();
      return true;
    }
  }
  if(r_cleanCompiledWorldOnly.GetBool()) {
    auto &packet=*frames.Find(id);
    if(!failure && !compiledWorld && view) {
      const auto prepStart=CompiledWarmTiming()?std::chrono::steady_clock::now():
          std::chrono::steady_clock::time_point{};
      if(!native_coverage::Active(&world))
        native_coverage::Begin(&world,world.mapName.c_str(),-1);
      try { failure=BeginCompiledWorld(world,*view); }
      catch(const std::length_error &) {
        failure=Error(AdmissionCode::CapacityExceeded,"Compiled world cold payload exceeds scope");
      } catch(const std::bad_alloc &) {
        failure=Error(AdmissionCode::AllocationExhausted,"Compiled world cold allocation failed");
      } catch(const AdmissionError &status) {
        failure=status;
      } catch(const std::exception &error) {
        common->Printf("Compiled world cold preparation: %s\n",error.what());
        failure=Error(AdmissionCode::InvalidRoot,"Compiled world cold GPU plan validation failed");
      }
      if(native_coverage::Active(&world))
        native_coverage::Finish(failure?"declined":"sealed_cpu",failure?failure.reason:nullptr);
      if(prepStart!=std::chrono::steady_clock::time_point{})
        compiledTimingTotals.coldPrepareUs=std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-prepStart).count();
      if(failure) {packet.error=failure;Status();DiagnosticStop("first_error");}
    }
    const auto timed=CompiledWarmTiming();
    const auto start=timed?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    if(packet.compiled || packet.error || !view || !compiledWorld || registeredWorld!=&world ||
       !CompiledCamera(*view,packet.camera)) {
      packet.error=failure?failure:Error(AdmissionCode::InvalidEvaluation,"Compiled world needs one finite current main camera");
    } else {
      packet.compiled=compiledWorld;
      world.AdvanceCleanProjectedDecals(view->time[0]);
      std::shared_ptr<UnifiedShadingAppend> shadingAppend;
      if (unifiedShading) {
        shadingAppend = std::make_shared<UnifiedShadingAppend>();
        shadingAppend->materialBase = unifiedShading->TotalMaterials();
        shadingAppend->imageBase = unifiedShading->TotalImages();
      }
      if (unifiedRigid && unifiedShading && shadingAppend) {
        auto rigidUpdate = std::const_pointer_cast<UnifiedRigidFrameUpdate>(
            unifiedRigid->table.BuildFrameUpdate(
                view, unifiedRigid->cache, *unifiedShading, *shadingAppend));
        if (rigidUpdate && compiledWorld && !compiledWorld->dynamicAreaEmitters.empty()) {
          if (dynamicAreaEmitterColors.size() != compiledWorld->dynamicAreaEmitters.size()) {
            dynamicAreaEmitterColors.resize(compiledWorld->dynamicAreaEmitters.size());
            for (size_t i = 0; i < compiledWorld->dynamicAreaEmitters.size(); ++i) {
              dynamicAreaEmitterColors[i] = compiledWorld->dynamicAreaEmitters[i].initialColor;
            }
          }
          if (!areaArtwork && !compiledWorld->initialAreaArtworkRows.empty()) {
            areaArtwork = std::make_shared<const std::vector<gpu::RigidConditionalEmission>>(
                compiledWorld->initialAreaArtworkRows);
          }
          std::shared_ptr<std::vector<gpu::RigidConditionalEmission>> changedArtwork;
          const float timeSec = float(view->time[0]) * 0.001f;
          for (size_t i = 0; i < compiledWorld->dynamicAreaEmitters.size(); ++i) {
            const auto &entry = compiledWorld->dynamicAreaEmitters[i];
            std::array<float, 3> rgb{};
            const bool evaluated = EvaluateEmissiveStageRgb(entry.material, entry.emissiveStage,
                nullptr, view->shaderParms, timeSec, nullptr, rgb);
            if (areaArtwork && entry.artworkIndex < areaArtwork->size()) {
              const bool powered = evaluated && entry.material->CleanMutationVersion() == entry.materialRevision &&
                  gpu::PositiveEmissionRgb(rgb);
              if ((*areaArtwork)[entry.artworkIndex].ArtworkPowered() != powered) {
                if (!changedArtwork)
                  changedArtwork = std::make_shared<std::vector<gpu::RigidConditionalEmission>>(*areaArtwork);
                (*changedArtwork)[entry.artworkIndex].SetArtworkPower(powered);
              }
            }
            if (!evaluated) continue;
            const auto &prev = dynamicAreaEmitterColors[i];
            if (std::abs(rgb[0] - prev[0]) > 1e-4f ||
                std::abs(rgb[1] - prev[1]) > 1e-4f ||
                std::abs(rgb[2] - prev[2]) > 1e-4f) {
              dynamicAreaEmitterColors[i] = rgb;
              rigidUpdate->areaEmissionOverrides.push_back({entry.materialIndex, rgb});
            }
          }
          if (changedArtwork) areaArtwork = std::move(changedArtwork);
          rigidUpdate->areaArtwork = areaArtwork;
        }
        if (rigidUpdate && areaDecalInputAlias.load(std::memory_order_relaxed) &&
            areaDecalInputAlias.exchange(false,std::memory_order_acq_rel)) {
          // Alias events are rare. Revoke only certified area tint rows whose
          // owner can no longer be read, without checking owners on held frames.
          if (compiledWorld) for (const auto &[slot, sealed] : compiledWorld->glass)
            UpdateAreaGlass(world,int(slot),world.ReadCleanEntityDef(int(slot)),sealed,compiledWorld->glass);
          if (compiledWorld) for (size_t i=0;i<compiledWorld->decalOwners.size();++i) {
            const auto &owner=compiledWorld->decalOwners[i];
            if (owner.fixedArea) {
              boundDecalDirty.insert(owner.masterSlot);
              continue;
            }
            if (!owner.areaTint) continue;
            const auto *def=world.ReadCleanEntityDef(owner.slot);
            if (!world.CleanAreaDirectoryOwned() || def!=owner.identity || !def->CleanOwnedAreaDecalTint())
              decalOwnerPending[i]={};
          }
        }
        if (rigidUpdate && compiledWorld && !compiledWorld->boundDecalReceivers.empty()) {
          PrepareBoundDecals(world,*compiledWorld,*unifiedRigid,*rigidUpdate);
          rigidUpdate->rigidDecalRows=boundDecalRows;
        }
        if (rigidUpdate) {
          rigidUpdate->areaGlass = areaGlass;
        }
        if (rigidUpdate && !decalOwnerPending.empty()) {
          auto values=std::make_shared<std::vector<gpu::Uint4>>();
          if (decalOwnerValues) *values=*decalOwnerValues;
          else for (const auto &entry : compiledWorld->decalOwners)
            values->push_back(compiledWorld->decalRows[entry.row]);
          bool changed=false;
          for (const auto &[index,value] : decalOwnerPending) {
            auto &before=values->at(index);
            if (std::memcmp(&before,&value,sizeof(value))!=0) {
              before=value;
              changed=true;
            }
          }
          if (changed) decalOwnerValues=std::move(values);
          decalOwnerPending.clear();
        }
        if (rigidUpdate) rigidUpdate->decalValues=decalOwnerValues;
        if (rigidUpdate && !compiledWorld->layeredAreaEmitters.empty()) {
          if (!areaLayers) areaLayerInputs = compiledWorld->layeredAreaEmitters;
          const bool globalsChanged = !areaLayers ||
              !std::equal(areaLayerGlobals.begin(), areaLayerGlobals.end(), view->shaderParms);
          std::copy_n(view->shaderParms, areaLayerGlobals.size(), areaLayerGlobals.data());
          bool changed = !areaLayers;
          for (auto &entry : areaLayerInputs) {
            const auto *def = world.ReadCleanEntityDef(entry.slot);
            const auto *parms = def && def == entry.entity ? &def->ReadCleanParms() : nullptr;
            const bool current = parms && def->CleanOwnedAreaInputs() && parms->hModel == entry.model &&
                parms->timeGroup >= 0 && parms->timeGroup < 2 &&
                entry.material->CleanMutationVersion() == entry.revision;
            const uint64_t revision = current ? def->CleanAreaInputRevision() : 0;
            const int clock = current ? view->time[parms->timeGroup] : 0;
            if (areaLayers && revision == entry.inputRevision &&
                (!entry.recipe.dynamic || (!globalsChanged &&
                 (!entry.recipe.readsClock || clock == entry.clock)))) continue;
            auto row = entry.binding;
            if (current) row = EvaluateLayeredEmission(*entry.material, entry.recipe, row,
                parms->shaderParms, view->shaderParms, float(clock) * .001f,
                nullptr, -1, gpu::Absent, entry.artworkPower);
            changed |= !(row == entry.value);
            entry.value = row;
            entry.inputRevision = revision;
            entry.clock = clock;
          }
          if (changed) {
            auto rows = std::make_shared<std::vector<gpu::RigidConditionalEmission>>();
            rows->reserve(areaLayerInputs.size());
            for (const auto &entry : areaLayerInputs) rows->push_back(entry.value);
            areaLayers = std::move(rows);
          }
          rigidUpdate->areaLayers = areaLayers;
        }
        if (rigidUpdate && unifiedShading)
          unifiedShading->EvaluateFlows(view->shaderParms, float(view->time[0]) * .001f, rigidUpdate->flowRows);
        if (rigidUpdate && !compiledWorld->animatedAreaUvs.empty()) {
          if (!areaUvs) areaUvInputs = compiledWorld->animatedAreaUvs;
          const bool globalsChanged = !areaUvs ||
              !std::equal(areaUvGlobals.begin(), areaUvGlobals.end(), view->shaderParms);
          std::copy_n(view->shaderParms, areaUvGlobals.size(), areaUvGlobals.begin());
          bool changed = !areaUvs;
          for (auto &entry : areaUvInputs) {
            const auto *def = world.ReadCleanEntityDef(entry.slot);
            const auto *parms = def && def == entry.entity ? &def->ReadCleanParms() : nullptr;
            const bool current = parms && def->CleanOwnedAreaInputs() && parms->hModel == entry.model &&
                parms->timeGroup >= 0 && parms->timeGroup < 2 &&
                entry.material->CleanMutationVersion() == entry.revision;
            const uint64_t revision = current ? def->CleanAreaInputRevision() : 0;
            const int clock = current ? view->time[parms->timeGroup] : 0;
            if (areaUvs && revision == entry.inputRevision && !globalsChanged &&
                (!entry.recipe.readsClock || clock == entry.clock)) continue;
            auto value = entry.value;
            value.head.valid = value.tail.valid = 0;
            if (current) EvaluateAnimatedUv(*entry.material, entry.recipe, value,
                parms->shaderParms, view->shaderParms, float(clock) * .001f);
            changed |= !(value == entry.value);
            entry.value = value;
            entry.inputRevision = revision;
            entry.clock = clock;
          }
          if (changed) {
            auto rows = std::make_shared<std::vector<gpu::AreaAnimatedUv>>();
            rows->reserve(areaUvInputs.size());
            for (const auto &entry : areaUvInputs) rows->push_back(entry.value);
            areaUvs = std::move(rows);
          }
          rigidUpdate->areaUvs = areaUvs;
        }
        packet.unifiedRigid = std::move(rigidUpdate);
        // A first-use report can synchronously flush the console log. Keep
        // model publication unconditional and match skinned coverage reporting.
        if (packet.unifiedRigid && compiledAccepted > 0 && !packet.unifiedRigid->modelAppends.empty() &&
            r_cleanNativeCoverage.GetBool()) {
          const auto &st = unifiedRigid->cache.Stats();
          for (const auto &app : packet.unifiedRigid->modelAppends) {
            common->Printf("Unified rigid lazy append: root=%llu model=%u '%s' verts=%u indices=%u tris=%u active_slots=%u total_models=%llu total_mats=%u total_imgs=%u\n",
                (unsigned long long)id, app.modelId, app.debugName.c_str(),
                app.vertexCount, app.indexCount, app.primitiveCount,
                packet.unifiedRigid->activeSlots, (unsigned long long)st.modelsDrawable,
                unifiedShading->TotalMaterials(), unifiedShading->TotalImages());
          }
        }
      }
      // Only sample the accepted frame's producer costs during an explicit breakdown.
      const bool split=timed && warm_timing::CompiledGpuPassConfigured();
      auto boundary=split ? std::chrono::steady_clock::now() : start;
      const auto finishSlice=[&](uint64_t &duration) {
        if (!split) return;
        const auto now=std::chrono::steady_clock::now();
        duration=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now-boundary).count());
        boundary=now;
      };
      if (unifiedSkinned && unifiedShading && shadingAppend) {
        // Match the optical pass's sparse owner selection. With no world
        // optics there is no reason to pose the first-person world body.
        const auto *rigid = packet.unifiedRigid.get();
        const bool hasOptics = (rigid && rigid->glass && !rigid->glass->empty()) ||
            (rigid && rigid->areaGlass ? !rigid->areaGlass->empty() :
             compiledWorld && !compiledWorld->glass.empty());
        packet.unifiedSkinned = unifiedSkinned->table.BuildFrameUpdate(
            world, *view, unifiedSkinned->cache, *unifiedShading, *shadingAppend,
            hasOptics && view->viewID > 0 && cvarSystem->GetCVarBool("r_PTglass"));
        // Each model report can synchronously flush the console log on first use.
        if (packet.unifiedSkinned && compiledAccepted > 0 && !packet.unifiedSkinned->bindAppends.empty() &&
            r_cleanNativeCoverage.GetBool()) {
          const auto &st = unifiedSkinned->cache.Stats();
          for (const auto &ba : packet.unifiedSkinned->bindAppends) {
            common->Printf("Unified skinned lazy bind: root=%llu model=%u '%s' verts=%u active_slots=%u total_binds=%llu total_variants=%llu total_mats=%u total_imgs=%u\n",
                (unsigned long long)id, ba.bindModelId, ba.debugName.c_str(), ba.vertexCount,
                unsigned(packet.unifiedSkinned->activeSlots.size()),
                (unsigned long long)st.bindModelsValid, (unsigned long long)st.variantsDrawable,
                unifiedShading->TotalMaterials(), unifiedShading->TotalImages());
          }
        }
      }
      finishSlice(packet.slices.posed);
      std::shared_ptr<TransientCardFrame> cards;
      if (packet.unifiedRigid && compiledWorld) {
        auto update = std::const_pointer_cast<UnifiedRigidFrameUpdate>(packet.unifiedRigid);
        // Wounds consume this frame's accepted pose and dense MD5 instance
        // order. Never instantiate a second dynamic model or rerun its callback.
        auto current=PrepareProjectedDecals(world,*view,*compiledWorld,*unifiedRigid,
            *unifiedShading,*shadingAppend,boundDecalRows.get(),
            std::const_pointer_cast<UnifiedSkinnedFrameUpdate>(packet.unifiedSkinned).get());
        if (cvarSystem->GetCVarBool("r_cleanNativeCoverage")) {
          const auto before=projectedDecalRows ? projectedDecalRows->front().x : 0;
          const auto after=current ? current->front().x : 0;
          if (before!=after)
            common->Printf("Compiled projected decal charts: time_ms=%d receivers=%u rows=%u\n",
                view->time[0],after,unsigned(current ? current->size() : 0));
        }
        if (!current || !projectedDecalRows || current->size()!=projectedDecalRows->size() ||
            std::memcmp(current->data(),projectedDecalRows->data(),current->size()*sizeof(gpu::Uint4))!=0)
          projectedDecalRows=std::move(current);
        update->projectedDecals=projectedDecalRows;
        finishSlice(packet.slices.projected);
        PrepareWorldScreens(world, *view, packet.camera, *compiledWorld, *update, packet.unifiedSkinned.get());
        finishSlice(packet.slices.screens);
        if (shadingAppend && r_PTtransientcards.GetBool()) {
          cards = PrepareTransientCards(world,*compiledWorld,*view,packet.camera,packet.unifiedSkinned.get(),
              *unifiedShading,*shadingAppend);
          update->cards = cards;
          finishSlice(packet.slices.cards);
        }
      }
      packet.stamp=compiledWorld->map->snapshot.stamp;
      packet.stamp.root=id;
      packet.nativeCinematic=gameLocal.inCinematic;
      const bool chairMotion=CompiledMoveableMotionTiming();
      if(timed && (chairMotion || cvarSystem->GetCVarInteger("g_cleanCompiledMoveableTick")>0)) {
        auto *chair=gameLocal.FindEntity("moveable_chair5_1");
        const auto *def=chair?world.ReadCleanEntityDef(chair->GetModelDefHandle()):nullptr;
        if(def) {
          const auto &parms=def->ReadCleanParms();
          packet.moverRevision=CompiledHash(CompiledHash(1469598103934665603ull,
              parms.origin.ToFloatPtr(),3*sizeof(float)),parms.axis.ToFloatPtr(),9*sizeof(float));
        }
      }
      if(CompiledFileDoorTiming()) {
        uint64_t affine=1469598103934665603ull;
        for(const auto* name:{CompiledFileDoorProbeName(false),CompiledFileDoorProbeName(true)}) {
          auto* door=gameLocal.FindEntity(name);
          const auto* def=door?world.ReadCleanEntityDef(door->GetModelDefHandle()):nullptr;
          if(!def) { affine=0; break; }
          const auto &p=def->ReadCleanParms();
          affine=CompiledHash(CompiledHash(affine,p.origin.ToFloatPtr(),3*sizeof(float)),
              p.axis.ToFloatPtr(),9*sizeof(float));
        }
        packet.moverRevision=affine;
      }
      if (r_cleanCompiledAuthoredLights.GetBool()) {
        const bool muzzleProbe = CompiledMuzzleProbe();
        const idWeapon *muzzleWeapon = nullptr;
        if (r_cleanCompiledMuzzleLight.GetBool() || muzzleProbe) {
          auto *player = gameLocal.GetLocalPlayer();
          auto *weapon = player ? player->weapon.GetEntity() : nullptr;
          if (weapon && weapon->GetOwner() == player && !weapon->IsHidden() && !gameLocal.inCinematic &&
              player->CanShowWeaponViewmodel() && view->viewID == player->entityNumber+1) {
            muzzleWeapon = weapon;
            if (muzzleProbe || ContinuousCompiledEnpro()) {
              packet.muzzleClip = weapon->AmmoInClip();
              packet.muzzleSlot = weapon->CleanMuzzleLightHandle(false);
              const auto *light = packet.muzzleSlot >= 0 && packet.muzzleSlot < world.lightDefs.Num()
                  ? world.lightDefs[packet.muzzleSlot] : nullptr;
              if (light)
                packet.muzzleAge = view->time[0] + int(std::lround(1000.f*light->parms.shaderParms[SHADERPARM_TIMEOFFSET]));
            }
          }
          if (muzzleProbe && timed) {
            packet.moverRevision = packet.unifiedRigid ? packet.unifiedRigid->revision : 0;
          }
        }
        auto lightView = *view;
        for (unsigned i=0; i<3; ++i) {
          lightView.vieworg[i] = packet.camera.origin[i];
          for (unsigned j=0; j<3; ++j) lightView.viewaxis[i][j] = packet.camera.axes[i][j];
        }
        auto portal = config.portal;
        portal.stamp = packet.stamp;
        portal.viewArea = world.PointInArea(lightView.vieworg);
        for (unsigned i=0; i<3; ++i) portal.initialViewOrigin[i] = lightView.vieworg[i];
        if (split) boundary=std::chrono::steady_clock::now();
        packet.error = CaptureCompiledLights(world,lightView,config.assets.admission,
            portal,compiledWorld->lightPortalAdjacency,packet.compiledLights,
            r_cleanCompiledMuzzleLight.GetBool() && muzzleWeapon && muzzleWeapon->CleanMuzzleLightHandle(false) >= 0
                ? muzzleWeapon : nullptr,
            unifiedShading.get(), shadingAppend.get(), cards.get(), compiledWorld.get(),
            unifiedRigid ? &unifiedRigid->table : nullptr, unifiedRigid ? &unifiedRigid->cache : nullptr,
            packet.unifiedSkinned.get(), split ? &packet.slices.effectLights : nullptr);
        finishSlice(packet.slices.lights);
        if (split) {
          packet.slices.cardDraws=cards ? uint32_t(cards->draws.size()) : 0;
          if (packet.compiledLights && !packet.compiledLights->effectCardRows.empty())
            packet.slices.effectCount=packet.compiledLights->effectCardRows.front().x;
        }
        if (packet.compiledLights && packet.unifiedRigid && unifiedRigid && shadingAppend) {
          auto update = std::const_pointer_cast<UnifiedRigidFrameUpdate>(packet.unifiedRigid);
          update->spectrum = PrepareSpectrumWriting(world, *view, *compiledWorld, *unifiedRigid,
              packet.compiledLights->spectrum, *unifiedShading, *shadingAppend);
        }
      }
      if (unifiedShading) {
        if (shadingAppend && !shadingAppend->Empty())
          packet.unifiedShading = std::move(shadingAppend);
        packet.unifiedTotalMaterials = unifiedShading->TotalMaterials();
        packet.unifiedTotalImages = unifiedShading->TotalImages();
      }
    }
    if(queue) QueueCommand(id);
    if(timed)packet.compiledCaptureUs=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now()-start).count());
    return true;
  }
  if(queue) QueueCommand(id);
  return false; // Existing controller performs complete admission, including
                // errors.
}

#include "ComposedCapture.inl"

#include "PtMaterialEditor.inl"

void WorldUnloading(idRenderWorldLocal *world) {
  CancelComposedCapture();
  if(native_coverage::Active(world))native_coverage::Finish("unloaded_before_seal");
  if (world && world != registeredWorld)
    return;
  CloseMaterialEditor();
  if (com_editors & EDITOR_LIGHT) {
    auto &editor = ImGuiTools::LightEditor::Instance();
    editor.ShowFinder(false);
    if (editor.IsShown()) editor.ShowIt(false);
  }
  ResetPtFixtures();
  residentWorldScreens={};
  worldScreenLights.Clear();
  publishedWorldScreenLights.reset();
  ReleaseScreenScratch();
  if(config.corePreview && startupPublished && cvarSystem->GetCVarBool("r_cleanWriterPoseReceipt127") &&
      poseAcceptanceStart!=std::chrono::steady_clock::time_point{}) {
    const auto frame=LastGpuFrame();
    if(frame.serial && frame.stamp.Valid() && frame.stamp.world==config.epoch) {
      const auto acceptedFor=std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now()-poseAcceptanceStart).count();
      common->Printf("Clean final accepted main scene: root=%llu serial=%llu elapsed_since_first_ms=%lld clock_ms=%d\n",
          (unsigned long long)frame.stamp.root,(unsigned long long)frame.serial,(long long)acceptedFor,Sys_Milliseconds());
    }
  }
  AbortCaptureOverlap96();
  FinishWriterDrop("world_unloaded");
  if (diagnosticSaved) {
    diagnosticUnloaded = true;
    SaveDiagnostic();
  }
  if (preparation)
    preparation->Cancel();
  frames.ResetSelection();
  coldPreparation = true;
  if(compiledWorld && CompiledWarmTiming()) {
    const auto &totals=compiledTimingTotals;
    common->Printf("Compiled quiet totals: accepted=%u warm=%u moving=%u tlas=%u blas=%u geometry=%llu materials=%llu "
        "width=%u height=%u peak_known_gpu=%llu gpu_scope=%llu cold_prepare_us=%llu first_record_us=%llu\n",
        compiledAccepted,totals.warmFrames,totals.moving,totals.tlas,totals.blas,
        (unsigned long long)totals.geometryBytes,(unsigned long long)totals.materialBytes,
        compiledWorld->width,compiledWorld->height,(unsigned long long)totals.peakKnownGpuBytes,
        (unsigned long long)gpuBytes,(unsigned long long)totals.coldPrepareUs,
        (unsigned long long)totals.firstRecordUs);
    if (!compiledWorld->animatedAreaUvs.empty()) {
      for (unsigned uploaded = 0; uploaded < 2; ++uploaded) {
        const auto &t = totals.animatedUv[uploaded];
        common->Printf("Compiled animated UV timing: upload=%u frames=%llu capture_us=%llu record_us=%llu bytes=%llu\n",
            uploaded, (unsigned long long)t.frames, (unsigned long long)t.captureUs,
            (unsigned long long)t.recordUs, (unsigned long long)t.uploadBytes);
      }
    }
    if (!compiledWorld->layeredAreaEmitters.empty()) {
      for (unsigned changed = 0; changed < 2; ++changed) {
        const auto &t = totals.layered[changed];
        common->Printf("Compiled layer timing: changed=%u frames=%llu capture_us=%llu record_us=%llu "
            "rows=%llu triangles=%llu normalized=%llu light_bytes=%llu\n", changed,
            (unsigned long long)t.frames, (unsigned long long)t.captureUs, (unsigned long long)t.recordUs,
            (unsigned long long)t.rows, (unsigned long long)t.triangles, (unsigned long long)t.normalized,
            (unsigned long long)t.lightBytes);
      }
    }
  }
  if(compiledWorld && ContinuousCompiledEnpro()) {
    const auto &t=compiledTimingTotals;
    const auto &v=compiledPlay.recordedCamera;
    common->Printf("Compiled Enpro play ended: accepted=%u presents=%u root=%llu serial=%llu present_serial=%llu tick=%d banks=%u"
        " width=%u height=%u mapping=%016llx movers=%u tlas=%u blas=%u geometry=%llu materials=%llu"
        " skin_frames=%u peak_skin=%u skin_builds=%u skin_refits=%u skin_released=%u skin_appends=%u skin_src_bytes=%llu"
        " weapon_frames=%u muzzle_frames=%u clip_decreases=%u"
        " cinematic_frames=%u cinematic_banks=%u cinematic_first_tick=%d cinematic_last_tick=%d"
        " eye=%.3f/%.3f/%.3f\n",
        compiledAccepted,compiledPlay.presents,(unsigned long long)compiledPlay.lastRoot,
        (unsigned long long)compiledPlay.serial,(unsigned long long)compiledPlay.lastPresent,
        compiledPlay.lastTick,compiledPlay.bankBits,compiledWorld->width,compiledWorld->height,
        (unsigned long long)compiledWorld->primitiveMapping,t.moving,t.tlas,t.blas,
        (unsigned long long)t.geometryBytes,(unsigned long long)t.materialBytes,
        compiledPlay.skinFrames,t.peakSkinChildren,t.skinBuilds,t.skinUpdates,t.skinReleased,
        t.skinAppendedSources,(unsigned long long)t.skinSourceBytes,
        compiledPlay.weaponFrames,compiledPlay.muzzleFrames,compiledPlay.clipDecreases,
        compiledPlay.cinematicFrames,compiledPlay.cinematicBanks,compiledPlay.firstCinematicTick,
        compiledPlay.lastCinematicTick,v.origin[0],v.origin[1],v.origin[2]);
  }
  compiledTimingTotals={};
  compiledPlay={};
  if(compiledMovingTiming.requestedMoveableTick)
    common->Printf("Compiled moveable motion: scheduled=%d issued=%d first_serial=%llu\n",
        compiledMovingTiming.requestedMoveableTick,compiledMovingTiming.issuedMoveableTick,
        (unsigned long long)compiledMovingTiming.firstMoveableSerial);
  for(size_t i=0;i<compiledMovingTiming.count;++i) {
    const auto &r=compiledMovingTiming.samples[i];
    if (CompiledMuzzleProbe())
      common->Printf("Compiled muzzle timing: serial=%llu slot=%d age=%d clip=%d dense=%u retired=%u mover_revision=%llu\n",
          (unsigned long long)r.serial,r.muzzleSlot,r.muzzleAge,r.muzzleClip,r.muzzleDense,r.muzzleRetired,
          (unsigned long long)r.moverRevision);
    if(cvarSystem->GetCVarInteger("g_cleanCompiledMoveableTick")>0)
      common->Printf("Compiled moveable timing: serial=%llu affine=%016llx writes=%u\n",
          (unsigned long long)r.serial,(unsigned long long)r.moverRevision,r.rigidWrites);
    if (CompiledFileDoorTiming())
      common->Printf("Compiled file door timing: serial=%llu affine=%016llx writes=%u bank=%u\n",
          (unsigned long long)r.serial,(unsigned long long)r.moverRevision,r.rigidWrites,r.bank);
  }
  compiledMovingTiming={};
  compiledWorld.reset();
  dynamicAreaEmitterColors.clear();
  areaArtwork.reset();
  areaLayers.reset();
  areaLayerInputs.clear();
  areaUvs.reset();
  areaGlass.reset();
  areaUvInputs.clear();
  decalOwnerSlots.clear();
  projectedMarks={};
  projectedGroups={};
  animatedDecalOwners.clear();
  animatedDecalDirty.clear();
  decalOwnerPending.clear();
  decalOwnerValues.reset();
  projectedDecalRows.reset();
  boundDecalRows.reset();
  boundDecalSources.clear();
  boundDecalEntities.clear();
  boundDecalInstances.clear();
  boundDecalDirty.clear();
  boundDecalDeclEpoch=0;
  if (unifiedSkinned) {
    const auto &st = unifiedSkinned->cache.Stats();
    common->Printf("Unified skinned unloaded: binds=%llu/%llu variants=%llu/%llu hits=%llu misses=%llu "
        "bind_appends=%llu idx_appends=%llu active=%u peak=%u out_v=%u peak_out_v=%u "
        "retired=%llu dirty_obs=%llu bind_v=%u bind_i=%u\n",
        (unsigned long long)st.bindModelsValid, (unsigned long long)st.bindModelsCached,
        (unsigned long long)st.variantsDrawable, (unsigned long long)st.variantsCached,
        (unsigned long long)st.variantCacheHits, (unsigned long long)st.variantCacheMisses,
        (unsigned long long)st.bindAppends, (unsigned long long)st.indexAppends,
        unifiedSkinned->table.ActiveCount(), unifiedSkinned->table.PeakActiveCount(),
        unifiedSkinned->table.OutputHighwater(), unifiedSkinned->table.PeakOutputHighwater(),
        (unsigned long long)unifiedSkinned->table.SlotsRetired(),
        (unsigned long long)unifiedSkinned->table.DirtyObservations(),
        unifiedSkinned->cache.BindVertexHighwater(),
        unifiedSkinned->cache.BindIndexHighwater());
    unifiedSkinned.reset();
  }
  if (unifiedRigid) {
    const auto &st = unifiedRigid->cache.Stats();
    const auto sh = unifiedShading ? unifiedShading->Stats() : UnifiedShadingStats{};
    common->Printf("Unified rigid unloaded: models=%llu/%llu cache_hits=%llu misses=%llu lazy_appends=%llu "
        "active=%u peak=%u dirty_obs=%llu mats_added=%llu imgs_added=%llu arena_v=%u arena_i=%u arena_f=%u\n",
        (unsigned long long)st.modelsDrawable, (unsigned long long)st.modelsCached,
        (unsigned long long)st.cacheHits, (unsigned long long)st.cacheMisses,
        (unsigned long long)st.lazyAppends, unifiedRigid->table.ActiveCount(),
        unifiedRigid->table.PeakActiveCount(),
        (unsigned long long)unifiedRigid->table.DirtyObservations(),
        (unsigned long long)sh.totalMaterialsAdded, (unsigned long long)sh.totalImagesAdded,
        unifiedRigid->cache.VertexHighwater(), unifiedRigid->cache.IndexHighwater(),
        unifiedRigid->cache.FactHighwater());
    unifiedRigid.reset();
  }
  unifiedShading.reset();
  GlobalMaterialSurfaceClassifier().Clear();
  ResetGpuForWorldUnload();
  config.assets.sky.reset();
  if (configured && ContinuousCompiledEnpro())
    failure = {};
  compiledMuzzleWitness={};
  compiledFirstLdr=nullptr;
  compiledAlbedoReadback=nullptr;
  compiledClosedDoorIdentity=nullptr;
  compiledClosedDoorPosition=nullptr;
  compiledFirstCamera=0;
  compiledAccepted=0;
  compiledSkinViewsReady=false;
  compiledSkinRecordedMovers.reset();
  compiledRedReadback={};
  ClearStartup();
  registeredWorld = nullptr;
  if(config.corePreview)previewReportRequested=true;
  cutoutViewReady=false;cutoutViewMaterial.clear();
  md5ProbeSlot=-1;md5ProbeOwner=-1;md5ProbeSpawn=-1;
  probeSlot = -1;
  probeSourceReady = false;
  probeTemplateModel=probeAppendModel=nullptr;
  probeMaterial=nullptr;
  registeredMap.clear();
  sources.clear();
  frames.ForEach([&](uint64_t,Frame &f) {
    f.root.reset();
    f.dropWriterConflict = false;
    f.error =
        Error(AdmissionCode::StaleCurrentRoot,
              "Native world unloaded before static command consumption");
  });
}
DisplayResult Record(uint64_t frame, uint64_t generation, nvrhi::IDevice *device,
                     nvrhi::ICommandList *commands, uint32_t width,
                     uint32_t height) {
  DisplayResult result;
  const uint64_t requestFrame=frame;
  auto capacityReport=[width,height](const FrameCapacityReport &r) {
    const auto &o=r.owned;
    if(o.measured && o.rejected) {
      const char *term="none";
      switch(o.firstRejected) {
        case PreparationCapacityTerm::PreparedOwners:term="prepared_owners";break;
        case PreparationCapacityTerm::Plan:term="plan";break;
        case PreparationCapacityTerm::Input:term="input";break;
        case PreparationCapacityTerm::Retained:term="retained";break;
        default:break;
      }
      common->Printf("Clean CPU preparation rejected root=%llu first_term=%s total_bytes=%llu total_overflow=%d limit_bytes=%llu prepared_bytes=%llu plan_bytes=%llu input_bytes=%llu retained_bytes=%llu light_reservation_bytes=%llu (exact pre-light guard operands; descendant-inclusive logical charges, not physical RAM)\n",
          o.stamp.root,term,o.totalBytes,o.totalOverflow,o.ownedLimit,o.preparedBytes,o.planBytes,o.inputBytes,o.retainedBytes,o.lightReservation);
      common->Printf("Clean CPU preparation owners root=%llu base_bytes=%llu catalogue_bytes=%llu membership_bytes=%llu rgba_registry_bytes=%llu old_rgba_payload_bytes=%llu old_rgba_catalogue_bytes=%llu live_rgba_payloads=%llu old_rgba_catalogues=%llu catalogue_batches=%llu catalogue_is_base=%d membership_is_base=%d catalogue_changed=%d membership_changed=%d\n",
          o.stamp.root,o.basePreparedBytes,o.catalogueBytes,o.membershipBytes,o.rgbaRegistryBytes,o.oldRgbaPayloadBytes,o.oldRgbaCatalogueBytes,
          o.liveRgbaPayloads,o.oldRgbaCatalogues,o.catalogueBatches,o.catalogueIsBase,o.membershipIsBase,o.catalogueChanged,o.membershipChanged);
      common->Printf("Clean CPU preparation queue root=%llu source_bytes=%llu slot_bytes=%llu source_owner_bytes_before=%llu (copied provenance only; may overlap exact operands, no deduction or physical-memory interpretation)\n",
          o.stamp.root,o.queueSourceBytes,o.queueSlotBytes,o.sourceOwnerBytesBefore);
    }
    if(o.measured && (o.rejected || r.scene.stamp.Valid())) {
      using F=PreparedStaticWorld::CertificateFallback;
      const char *fallback="unknown";
      switch(o.certificates.fallbackReason) {
        case F::None:fallback="none";break;
        case F::Disabled:fallback="disabled";break;
        case F::FixedGraph:fallback="fixed_graph";break;
        case F::NativeShape:fallback="native_shape";break;
        case F::Geometry:fallback="geometry";break;
        case F::ImageValue:fallback="image_value";break;
        case F::MaterialSource:fallback="material_source";break;
        case F::UnsupportedShading:fallback="unsupported_shading";break;
        case F::Capacity:fallback="capacity";break;
      }
      common->Printf("Clean CPU preparation certificates root=%llu source_remapped=%u original_current=%u detached=%u source_witness=%u fallback_reason=%s fallback_world=%llu fallback_entity=%u fallback_generation=%llu (copied builder diagnostics; no accounting deduction)\n",
          o.stamp.root,o.certificates.sourceRemapped,o.certificates.originalCurrent,o.certificates.detached,o.certificates.sourceWitness,fallback,
          o.certificates.firstFallback.world,o.certificates.firstFallback.slot,o.certificates.firstFallback.generation);
    }
    const auto &scene=r.scene;
    if(scene.stamp.Valid()) {
      common->Printf("Clean scene consolidated demand root=%llu complete=%u status=%s members=%llu empty=%llu static=%llu rigid=%llu MD5=%llu sources=%llu shared_vertices=%llu selected_indices=%llu native_indices=%llu native_surfaces=%llu selected_surfaces=%llu omitted_surfaces=%llu GPU_instances=%llu GPU_geometries=%llu material_upper=%llu texture_cohorts=%llu image_pixels_sum=%llu image_payload_bytes=%llu rgba_conversion_bytes=%llu native_lights=%llu active_analytic=%llu portal_eligible=%llu emissive_materials=%llu emissive_triangle_upper=%llu sky_sources=%llu sky_current_bytes=%llu\n",
        scene.stamp.root,unsigned(scene.complete),AdmissionCodeName(r.sceneError.code),scene.members,scene.emptyMembers,
        scene.staticMembers,scene.rigidMembers,scene.md5Owners,scene.sourceRevisions,scene.vertices,scene.indices,
        scene.nativeIndices,scene.nativeSurfaces,scene.selectedSurfaces,scene.omittedSurfaces,scene.instances,scene.geometries,
        scene.materialsUpper,scene.textures,scene.imagePixels,scene.imageBytes,scene.rgbaConversionBytes,scene.nativeLights,
        scene.activeAnalyticLights,scene.eligibleAnalyticLights,scene.emissiveMaterials,scene.emissiveTrianglesUpper,scene.skySources,scene.skyBytes);
      for(const auto &limit:scene.limits) {
        auto allowed=limit.allowed;
        if(!idStr::Cmp(limit.name,"captured_max_entity_vertices"))allowed=config.assets.admission.maxVertices;
        if(!idStr::Cmp(limit.name,"captured_max_entity_indices"))allowed=config.assets.admission.maxIndices;
        if(!idStr::Cmp(limit.name,"captured_max_registers"))allowed=config.assets.admission.maxRegisters;
        if(!idStr::Cmp(limit.name,"captured_max_skin_joints"))allowed=config.assets.admission.maxSkinJoints;
        common->Printf("Clean scene demand %s required=%llu allowed=%llu upper_bound=%u exceeds=%u\n",
          limit.name,limit.required,allowed,unsigned(limit.upperBound),unsigned(limit.required>allowed));
      }
      const uint64_t configuredLights=config.assets.admission.emission.Enabled()?
        config.assets.admission.emission.combinedLights:config.assets.admission.maxNativeLights;
      common->Printf("Clean scene native demand sources=%llu/%u members=%llu/%llu lights=%llu/%llu surface_bindings=%llu/%llu captured_CPU_bytes=%llu/%llu image_slots=%u metadata_bytes=%llu capture_scratch_bytes=%llu (native service occupancy before capture and retained bytes reported separately; root alone cannot measure them)\n",
        scene.sourceRevisions,config.assets.maxSources,scene.members,config.assets.admission.maxEntities,
        scene.nativeLights,config.assets.admission.maxNativeLights,scene.nativeSurfaces,config.assets.admission.maxSurfaceBindings,
        r.capturedPayloadBytes,config.assets.admission.ownedPayloadLimitBytes,config.assets.imageSlots,config.assets.metadataBytes,config.assets.captureScratchBytes);
      common->Printf("Clean scene native image/portal demand image_revisions=%llu/%u owned_image_payload=%llu max_image_payload=%llu/%llu max_image_pixels=%llu/%llu portal_areas=%llu/%llu portal_adjacencies=%llu/%llu target=%ux%u target_history_preflight_guard_bytes=%llu (guard is conservative, not actual GPU allocation; image/registry figures cover current root only)\n",
        scene.nativeImageRevisions,config.assets.imageSlots,scene.sourceImagePayloadBytes,scene.maxSourceImagePayloadBytes,config.assets.imageBytes,
        scene.maxImagePixels,config.assets.imagePixels,scene.portalAreas,config.portal.areaCapacity,scene.portalAdjacencies,config.portal.adjacencyCapacity,
        width,height,uint64_t(width)*height>UINT64_MAX/512?UINT64_MAX:uint64_t(width)*height*512);
      common->Printf("Clean scene requested scopes rigid_reserved=%llu rigid_current_minimum=%llu cold_raw_index_fact_policy_bytes=%llu light_current_minimum=%llu light_configured=%llu emitter_version_buffers=%llu scene_version_buffers=%llu (separate scopes; excludes other buffers, AS, driver alignment, render targets/history, staging, native assets and retired owners; no allocation or submission by measurement)\n",
        scene.rigidReservedBytes,scene.rigidMinimumBytes,scene.geometryUploadBytes,scene.lightMinimumBytes,
        (configuredLights*228+sizeof(gpu::SceneCounts))*scene.gpuSlots,scene.emissionReservedBytes,scene.sceneVersionBytes);
    }
    if(!r.md5.complete)return;
    const auto &d=r.md5;const auto &a=r.allowed;const auto &b=r.buffers;
    common->Printf("Clean scene MD5 demand root=%llu owners=%llu sources=%llu current vertices=%llu/%u indices=%llu/%u surfaces=%llu/%u joints=%llu/%u bind vertices=%llu indices=%llu\n",
        d.stamp.root,d.owners,d.sources,d.current.vertices,a.vertices,d.current.indices,a.indices,
        d.current.surfaces,a.surfaces,d.current.joints,a.joints,d.bind.vertices,d.bind.indices);
    common->Printf("Clean scene MD5 configured buffer plan slots=%u allocations=%llu shared_bind_bytes=%llu shared_index_bytes=%llu per_slot_bytes=%llu total_bytes=%llu allowed_bytes=%llu largest_buffer_bytes=%llu captured_CPU_payload_bytes=%llu (requested buffers only; excludes AS, driver alignment, staging and other scopes)\n",
        b.slots,b.allocations,b.bindBytes,b.indexBytes,b.perSlotBytes,b.totalBytes,a.bytes,b.largestBufferBytes,r.capturedPayloadBytes);
    if(d.owners)common->Printf("Clean scene MD5 minimum current-root buffer plan status=%s slots=%u allocations=%llu per_slot_bytes=%llu total_bytes=%llu (excludes resident retired-source prefix, AS, alignment and staging; no automatic growth)\n",
        AdmissionCodeName(r.minimumBufferError.code),r.minimumBuffers.slots,r.minimumBuffers.allocations,r.minimumBuffers.perSlotBytes,r.minimumBuffers.totalBytes);
  };
  if (failure) {
    AbortCaptureOverlap96();
    // A required failure latches the whole publication stream. A second CPU
    // frame may have been queued before the backend observed the first miss;
    // completing it cannot authorize rendering/history promotion after the
    // latch. Jobs retain their inputs until explicit reset or teardown.
    frames.Clear();
    result.error = failure;
    return result;
  }
  if(!generation || generation!=frames.Generation() || frames.Exhausted()) {
    AbortCaptureOverlap96();
    failure=result.error=Error(AdmissionCode::StaleCurrentRoot,
        "Static command belongs to a revoked frame handoff namespace");
    diagnosticFailure=result.error;Status();DiagnosticStop("first_error");
    return result;
  }
  if(StartupPending()) {
    if(std::chrono::steady_clock::now()>=startupDeadline)
      result.error=StartupExpired();
    else {
      std::shared_ptr<const OwnedNativeRoot> warmup;
      FrameCapacityReport capacity;
      result.error=preparation->Take(startupFrame,false,warmup,&capacity);
      capacityReport(capacity);
      if(result.error.code==AdmissionCode::SourceRevisionUnready &&
          !idStr::Cmp(result.error.reason,FramePreparation::NotReadyReason)) {
        result.preparing=true;result.error=StartupStatus();return result;
      }
      if(!result.error) {
        warmup.reset(); // Retain completed source products, never this view/pose/light snapshot.
        startupReady=true;startupFrame=0;frames.Clear();
        result.preparing=true;
        common->Printf("Core preview initial sources ready; fresh current capture required before publication\n");
        return result;
      }
    }
    failure=result.error;Status();return result; // Real failure/timeout latches, no automatic retry.
  }
  // Resolve exactly once on the existing consumer owner. Skipped commands do
  // not advance the delayed selection, and old namespaces cannot consume a
  // newly published same-number frame after reset/controller recreation.
  auto selected=frames.Consume({generation,frame},bool(preparation));
  using Selection=OwnedFrameHandoff<Frame>::Result;
  if(selected.kind==Selection::Priming){AbortCaptureOverlap96();return result;}
  frame=selected.selectedFrame;
  if (selected.kind!=Selection::Ready)
    result.error =
        failure ? failure
                : Error(AdmissionCode::StaleCurrentRoot,
                        "Static frame handoff token is stale, missing or already consumed");
  else {
    auto packet = std::move(selected.payload);
    if (packet.dropWriterConflict) {
      AbortCaptureOverlap96();
      const auto accepted = LastUsableGpuSceneStamp();
      if (packet.error.root == droppedWriterRoot && SameSceneEpoch(accepted, droppedWriterRoot) &&
          accepted.root < droppedWriterRoot.root &&
          !WarmRecord96::Terminal() && !quarantinedBatch96)
        return result; // No HDR and no scene submission for this cell.
      packet.error = Error(AdmissionCode::InvalidRoot,
                           "Skipped writer-conflict frame has no safe current backend owner");
    }
    NativeTakenFrame nativeTaken;
    std::shared_ptr<const OwnedAreaPreparationReceipt> ownedAreas;
    std::unique_ptr<SceneInstancePreparation> instancePublication;
    if (!packet.error && preparation) {
      // Only the explicitly selected finite diagnostic may synchronously
      // warm cold CPU packing. Ordinary admission remains error-first.
      FrameCapacityReport capacity;
      packet.error = preparation->Take(frame, coldPreparation && r_cleanStaticEnpro.GetBool(), packet.root,
          &capacity,&ownedAreas,nullptr,&instancePublication,&nativeTaken);
      // One cold-root report, never per-frame streaming diagnostics.
      if(config.corePreview || r_cleanStaticEnpro.GetBool())capacityReport(capacity);
      if (config.corePreview && packet.error.code == AdmissionCode::SourceRevisionUnready &&
          !idStr::Cmp(packet.error.reason, FramePreparation::NotReadyReason))
        packet.error.action = "Let CPU preparation finish, then issue cleanStaticReset; fresh capture is required and no automatic retry is performed";
      coldPreparation = false;
    }
    if (packet.error) {
      AbortCaptureOverlap96();
      result.error = packet.error;
    } else if(packet.compiled) {
      if(r_cleanStaticEnpro.GetBool())diagnosticRoot=packet.compiled->map;
      const bool muzzleWitness = CompiledMuzzleProbe() && !CompiledWarmTiming() &&
          !compiledMuzzleWitness.sampled && packet.muzzleSlot >= 0 &&
          packet.muzzleAge >= compiledMuzzleWitness.nextSampleAge;
      if (muzzleWitness && !compiledMuzzleWitness.sawNative) {
        compiledMuzzleWitness.sawNative = true;
        const auto &lights = *packet.compiledLights;
        common->Printf("Compiled muzzle capture: root=%llu view=%d native_slot=%d age=%d on=%d dense=%u unsupported=%u\n",
            (unsigned long long)packet.stamp.root,packet.camera.viewId,packet.muzzleSlot,packet.muzzleAge,
            r_cleanCompiledMuzzleLight.GetBool(),lights.muzzleDense,lights.unsupported);
      }
      if (packet.unifiedRigid) {
        uint32_t written=packet.unifiedRigid->worldScreenRows[0].x;
        for (uint32_t tile=0;tile<gpu::WorldScreenTiles;++tile) {
          if ((written&(1u<<tile)) && packet.unifiedRigid->worldScreenLeases[tile]!=backEnd.WorldScreenLease(tile))
            written &= ~(1u<<tile);
        }
        uint32_t incomplete=0u;
        const auto &screenRows=packet.unifiedRigid->worldScreenRows;
        for (uint32_t tile=0;tile<gpu::WorldScreenTiles;++tile) {
          if ((written & screenRows[0].w & (1u<<tile)) && screenRows[1+tile*gpu::WorldScreenRowsPerTile+5].w &&
              packet.unifiedRigid->worldScreenLeases[tile]!=backEnd.WeaponScreenLightLease(tile))
            incomplete |= 1u<<tile;
        }
        if (compiledAccepted<2 && CompiledWarmTiming() && screenRows[0].x)
          common->Printf("World screen leases: root=%llu requested=%04x completed=%04x missing_weapon_light=%04x\n",
              (unsigned long long)packet.stamp.root,screenRows[0].x,written,incomplete);
        if (written!=screenRows[0].x || incomplete) {
          auto available=std::make_shared<UnifiedRigidFrameUpdate>(*packet.unifiedRigid);
          for (uint32_t tile=0;tile<gpu::WorldScreenTiles;++tile) {
            if (incomplete & (1u<<tile)) available->worldScreenRows[1+tile*gpu::WorldScreenRowsPerTile+5].w=0u;
          }
          available->worldScreenRows[0].x=written;
          available->worldScreenRows[0].y&=written;
          available->worldScreenRows[0].w&=written;
          packet.unifiedRigid=std::move(available);
        }
      }
      result = RecordCompiledWorld(
          packet.compiled, packet.stamp, packet.camera, packet.compiledMovers, packet.compiledLights,
          device, commands, width, height, shaderDirectory, gpuBytes, rootSlots, gpuSceneVersions,
          (r_cleanStaticEnpro.GetBool() && !CompiledWarmTiming()),
          muzzleWitness,
          packet.unifiedRigid, packet.unifiedSkinned, packet.unifiedShading,
          packet.unifiedTotalMaterials, packet.unifiedTotalImages);
      if(!result.error) {
        const uint64_t camera=CompiledCameraHash(packet.camera);
        compiledMovingTiming.recordedView=CompiledHash(
            CompiledHash(camera,&packet.camera.fovX,sizeof(float)),&packet.camera.fovY,sizeof(float));
        compiledMovingTiming.recordedTimeOne=packet.camera.time[1];
        if(compiledAccepted==0)compiledFirstCamera=camera;
        compiledRecordedStamp=packet.stamp;
        if(composedCapture.phase == ComposedCapture::Phase::Queued) {
          composedCapture.stamp=packet.stamp;
          composedCapture.camera=packet.camera;
        }
        compiledRecordedCamera=camera;
        compiledTimedCaptureUs=packet.compiledCaptureUs;
        compiledSlices=packet.slices;
        compiledMovingTiming.muzzleSlot=packet.muzzleSlot;
        compiledMovingTiming.muzzleAge=packet.muzzleAge;
        compiledMovingTiming.muzzleClip=packet.muzzleClip;
        compiledMovingTiming.moverRevision=packet.moverRevision;
        if (result.muzzleDirectReadback) {
          auto &witness = compiledMuzzleWitness;
          witness.direct = result.muzzleDirectReadback;
          witness.stamp = packet.stamp;
          const auto &v = packet.camera;
          if (!witness.samples)
            common->Printf("Compiled muzzle camera: %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n",
              v.origin[0],v.origin[1],v.origin[2],v.axes[0][0],v.axes[0][1],v.axes[0][2],
              v.axes[1][0],v.axes[1][1],v.axes[1][2],v.axes[2][0],v.axes[2][1],v.axes[2][2],v.fovX,v.fovY);
        }
        if(compiledSkinViewsReady)compiledSkinRecordedMovers=packet.compiledMovers;
        compiledPlay.recordedCamera=packet.camera;
        compiledPlay.recordedTime=packet.camera.time[0];
        if (compiledPlay.sawCinematic && !packet.nativeCinematic && !compiledPlay.handoffSerial) {
          compiledPlay.handoffSerial = 1; // Armed; stamped with actual serial in Submitted.
        }
        compiledPlay.sawCinematic |= packet.nativeCinematic;
      }
    } else if (!packet.root)
      result.error = Error(AdmissionCode::IncompleteScene,
                           "Static command has no complete owned root");
    else {
      if (r_cleanStaticEnpro.GetBool() && !diagnosticSaved)
        diagnosticRoot = packet.root;
      if(WarmRecord96::Terminal() || quarantinedBatch96)result.error=Error(AdmissionCode::InvalidRoot,
          "Private scene abandonment is unverified; GPU owners remain protected");
      else if(!AcceptCaptureOverlap96(requestFrame,frame,generation,packet.root,device,width,height,result)) {
        if(WarmRecord96::Terminal() || quarantinedBatch96)result.error=Error(AdmissionCode::InvalidRoot,
            "Private scene abandonment is unverified; GPU owners remain protected");
        else {
          const uint32_t lights=config.assets.admission.allowOrdinaryEmission
              ? config.assets.admission.emission.combinedLights
              : uint32_t(config.assets.admission.maxNativeLights);
          if(nativeTaken)
            result = RecordNativeTakenGpu(std::move(nativeTaken),device,commands,width,
                height,shaderDirectory,gpuBytes,rootSlots,lights,
                DiagnosticRawEvidence(),gpuSceneVersions,ownedAreas.get(),std::move(instancePublication));
          else
            result = RecordGpu(std::move(packet.root),device,commands,width,
                height,shaderDirectory,gpuBytes,rootSlots,lights,
                DiagnosticRawEvidence(),gpuSceneVersions,ownedAreas.get(),std::move(instancePublication));
        }
      }
      if (!diagnosticSaved && !result.error && r_cleanStaticEnproMembershipProbe.GetBool() &&
          r_cleanStaticEnpro.GetBool() && inventory_paths::Enabled() &&
          diagnosticRoot && membershipReadbacks.size() < 64) {
        try {
          MembershipReadback read;
          read.root = diagnosticRoot->snapshot.stamp.root;
          auto copy = [&](nvrhi::IBuffer *src, uint64_t bytes) {
            nvrhi::BufferDesc d;
            d.byteSize = std::max(uint64_t(16), bytes);
            d.cpuAccess = nvrhi::CpuAccessMode::Read;
            d.initialState = nvrhi::ResourceStates::CopyDest;
            d.keepInitialState = true;
            d.debugName = "finite native membership probe";
            auto b = device->createBuffer(d);
            if (!b)
              throw std::runtime_error("Membership probe allocation failed");
            if (bytes)
              commands->copyBuffer(b, 0, src, 0, bytes);
            return b;
          };
          read.instances = copy(result.sceneInstances,
                                uint64_t(result.sceneInstanceCount) * 64);
          if (result.rigidHeaders && result.rigidHeaderCount)
            read.rigid = copy(result.rigidHeaders,
                              uint64_t(result.rigidHeaderCount) * 144);
          const auto &p = *diagnosticRoot->preparedStatic;
          for (size_t i = 0; i < p.draws.size(); ++i) {
            read.parents.push_back(
                diagnosticRoot->snapshot.instances.at(p.draws[i].parent)
                    .handle);
            read.surfaces.push_back(p.draws[i].surface);
            read.identities.push_back(
                uint64_t(p.instances[i].stableInstanceIdLo) |
                (uint64_t(p.instances[i].stableInstanceIdHi) << 32));
          }
          membershipReadbacks.push_back(std::move(read));
        } catch (const std::exception &e) {
          diagnosticReadbackError = e.what();
          result.error = Error(AdmissionCode::AllocationExhausted,
                               "Bounded membership readback allocation failed");
        }
      }
    }
  }
  if (result.error) {
    AbortCaptureOverlap96();
    failure = result.error;
    diagnosticFailure = result.error;
    Status();
    DiagnosticStop("first_error");
  } else if (r_cleanStaticEnpro.GetBool()) {
    diagnosticReceiver = result.receiver;
    if(r_cleanCompiledWorldOnly.GetBool())diagnosticIdentity=result.identity;
    if(r_cleanCompiledEmission.GetBool())compiledEmissionOutput=result.primaryEmission;
    if(r_cleanCompiledAuthoredLights.GetBool())diagnosticHdr=result.hdr;
    diagnosticSkin={result.skinOutput,result.skinLayout,result.skinDispatch,result.skinJoints,result.skinPreviousJoints};
    if (r_cleanStaticEnproHistoryProbe.GetBool()) {
      diagnosticHdr = result.hdr;
      diagnosticHistory = result.pathHistory;
      diagnosticNee = result.neeCandidates;
      diagnosticResponse=result.materialResponses;diagnosticCoverage=result.materialCoverage;diagnosticIdentity=result.identity;
    }
  }
  if (!result.error && result.hdr && result.materialPickSource)
    RecordMaterialPick(device, commands, result.materialPickSource, config.epoch);
  return result;
}
#include "FrameDiagnostics.inl"

void Submitted(uint64_t serial, uint64_t submitMicroseconds) {
  auto e = SubmitGpu(serial, submitMicroseconds);
  if (materialEditor.readback && !materialEditor.pickSubmitted)
    AcceptMaterialPick(!e && LastUsableGpuSceneStamp().world == config.epoch &&
        LastGpuFrame().serial == serial);
  if(composedCapture.phase == ComposedCapture::Phase::Recorded)
    AcceptComposedCapture(e ? 0 : serial);
  if (e) {
    failure = e;
    diagnosticFailure = e;
    Status();
    DiagnosticStop("first_error");
    PollGpuRetirement();
    return;
  }
  CaptureBatchSubmitted96(serial);
  if(LastGpuFrame().serial==serial) {
    const auto frame = LastGpuFrame();
    if (serial && frame.stamp.Valid()) {
      if(r_cleanCompiledWorldOnly.GetBool() && compiledWorld && frame.stamp==compiledRecordedStamp) {
        ++compiledAccepted;
        if (unifiedSkinned) unifiedSkinned->table.RetireCompleted(compiledAccepted);
        if (compiledAccepted == 1 || frame.lightScalesChanged ||
            (CompiledWarmTiming() && frame.interactionResponseChanged)) {
          common->Printf("PT lighting accepted: serial=%llu bank=%u analytic=%.7g emissive=%.7g sky=%.7g "
              "analytic_lights=%u emissive_triangles=%u static_emissive=%u rigid_emissive=%u history_reset=%u interaction_switch=%u geometry_upload=%llu material_upload=%llu emissive_map_contrast=%.7g\n",
              (unsigned long long)serial, frame.bank, frame.lightScales.analytic,
              frame.lightScales.emissive, frame.lightScales.sky, frame.lightCount - frame.emissiveCount,
              frame.emissiveCount, frame.staticEmissiveCount, frame.rigidEmissiveCount, frame.neeReset,
              unsigned(frame.interactionResponseChanged), (unsigned long long)frame.geometryUploadBytes,
              (unsigned long long)frame.materialUploadBytes, frame.lightScales.emissiveMapContrast);
        }
        if (compiledPlay.handoffSerial == 1) {
          compiledPlay.handoffSerial = serial;
          if (ContinuousCompiledEnpro()) {
            const auto &v = compiledPlay.recordedCamera;
            common->Printf("Compiled Enpro player handoff: root=%llu serial=%llu tick=%d view=%d eye=%.3f/%.3f/%.3f forward=%.4f/%.4f/%.4f fov=%.3f/%.3f\n",
                (unsigned long long)frame.stamp.root, (unsigned long long)serial, frame.nativeTime, v.viewId,
                v.origin[0], v.origin[1], v.origin[2], v.axes[0][0], v.axes[0][1], v.axes[0][2], v.fovX, v.fovY);
          }
        }
        if(ContinuousCompiledEnpro()) {
          auto &totals=compiledTimingTotals;
          compiledPlay.serial=serial;
          compiledPlay.lastRoot=frame.stamp.root;
          compiledPlay.lastTick=frame.nativeTime;
          compiledPlay.bankBits|=1u<<frame.bank;
          compiledPlay.skinFrames+=frame.skinChildren!=0;
          compiledPlay.weaponFrames+=frame.weaponMask!=0;
          compiledPlay.muzzleFrames+=frame.muzzleDense!=UINT32_MAX;
          const int clip=compiledMovingTiming.muzzleClip;
          if(clip>=0 && compiledPlay.clip>=0 && clip<compiledPlay.clip)
            ++compiledPlay.clipDecreases;
          compiledPlay.clip=clip;
          totals.peakSkinChildren=std::max(totals.peakSkinChildren,frame.skinChildren);
          if(compiledAccepted>1) {
            totals.moving+=frame.movingChildren;
            totals.tlas+=frame.tlasBuilds;
            totals.blas+=frame.blasBuilds;
            totals.geometryBytes+=frame.geometryUploadBytes;
            totals.materialBytes+=frame.materialUploadBytes;
            totals.skinBuilds+=frame.skinBuilds;
            totals.skinUpdates+=frame.skinUpdates;
            totals.skinReleased+=frame.skinReleased;
            totals.skinAppendedSources+=frame.skinAppendedSources;
            totals.skinSourceBytes+=frame.skinSourceUploadBytes;
          }
        }
        if(CompiledWarmTiming()) {
          auto &totals=compiledTimingTotals;
          totals.peakKnownGpuBytes=std::max(totals.peakKnownGpuBytes,frame.knownGpuBytes);
          if(compiledAccepted==1)totals.firstRecordUs=frame.timings.recordUs;
          if(CompiledFileDoorTiming()) {
            auto &timing=compiledMovingTiming;
            const size_t sampleLimit = CompiledSkinDoorControl() ? CompiledSkinDoorSamples : 96;
            if(!timing.armed && compiledAccepted==3) {
              timing.armed=true;
              warm_timing::Arm(TimingRoot(frame.stamp),serial,true);
            } else if(timing.armed && timing.count<sampleLimit) {
              timing.samples[timing.count++]={frame.stamp.root,serial,timing.recordedView,
                  frame.nativeTime,timing.recordedTimeOne,unsigned(frame.skinChildren!=0),frame.skinUpdates,
                  frame.skinBuilds,frame.tlasBuilds,frame.movingChildren,unsigned(frame.weaponMask!=0),
                  timing.muzzleSlot,timing.muzzleAge,timing.muzzleClip,frame.muzzleDense,frame.muzzleRetired,
                  timing.moverRevision,frame.compiledMoverWrites,frame.bank};
              if(timing.count==sampleLimit)
                cmdSystem->BufferCommandText(CMD_EXEC_APPEND,"quit\n");
            }
          } else if(CompiledMoveableMotionTiming()) {
            auto &timing=compiledMovingTiming;
            if(!timing.armed && compiledAccepted>=2 && timing.moverRevision &&
               gameLocal.GetTimeGroupTime(1)>0) {
              timing.heldMoveableAffine=timing.moverRevision;
              timing.requestedMoveableTick=gameLocal.GetTimeGroupTime(1)+50;
              cvarSystem->SetCVarInteger("g_cleanCompiledMoveableTick",timing.requestedMoveableTick);
              timing.armed=true;
              warm_timing::Arm(TimingRoot(frame.stamp),serial,true);
            } else if(timing.armed && timing.count<timing.samples.size() && timing.moverRevision) {
              if(timing.issuedMoveableTick && !timing.firstMoveableSerial &&
                 timing.moverRevision!=timing.heldMoveableAffine) {
                timing.firstMoveableSerial=serial;
                timing.firstMoveableSample=timing.count;
              }
              timing.samples[timing.count++]={frame.stamp.root,serial,timing.recordedView,
                  frame.nativeTime,timing.recordedTimeOne,unsigned(frame.skinChildren!=0),frame.skinUpdates,
                  frame.skinBuilds,frame.tlasBuilds,frame.movingChildren,unsigned(frame.weaponMask!=0),
                  timing.muzzleSlot,timing.muzzleAge,timing.muzzleClip,frame.muzzleDense,frame.muzzleRetired,
                  timing.moverRevision,frame.compiledMoverWrites,frame.bank};
              if(timing.count==timing.samples.size() ||
                 (timing.firstMoveableSerial && timing.count>=timing.firstMoveableSample+104))
                cmdSystem->BufferCommandText(CMD_EXEC_APPEND,"quit\n");
            }
          }
          if(!CompiledFileDoorTiming() && compiledAccepted==1)
            warm_timing::Arm(TimingRoot(frame.stamp),serial,false);
          if(compiledAccepted>1) {
            ++compiledTimingTotals.warmFrames;
            if (compiledPlay.handoffSerial) {
              auto &layers = totals.layered[frame.layeredChangedRows != 0];
              ++layers.frames;
              layers.captureUs += compiledTimedCaptureUs;
              layers.recordUs += frame.timings.recordUs;
              layers.rows += frame.layeredChangedRows;
              layers.triangles += frame.layeredChangedTriangles;
              layers.normalized += frame.layeredNormalizedTriangles;
              layers.lightBytes += frame.lightUploadBytes;
              if (!compiledWorld->animatedAreaUvs.empty()) {
                auto &uv = totals.animatedUv[frame.materialUvUploadBytes != 0];
                ++uv.frames;
                uv.captureUs += compiledTimedCaptureUs;
                uv.recordUs += frame.timings.recordUs;
                uv.uploadBytes += frame.materialUvUploadBytes;
              }
            }
            compiledTimingTotals.moving+=frame.movingChildren;
            compiledTimingTotals.tlas+=frame.tlasBuilds;
            compiledTimingTotals.blas+=frame.blasBuilds;
            compiledTimingTotals.geometryBytes+=frame.geometryUploadBytes;
            compiledTimingTotals.materialBytes+=frame.materialUploadBytes;
          }
        }
        if (r_cleanCompiledAuthoredLights.GetBool() &&
            (compiledAccepted<=2 || (!CompiledWarmTiming() &&
              compiledAccepted==uint32_t(r_cleanStaticEnproFrames.GetInteger())))) {
          const auto &light = frame.compiledLight;
          const auto &sample = light.row;
          common->Printf("Compiled lights accepted: root=%llu serial=%llu previous_serial=%llu bank=%u physical=%u time=%d rows=%u active=%u eligible=%u missing=%u unsupported=%u slot=%u entity=%u generation=%llu revision=%llu dense=%u previous=%u x=%.7g y=%.7g z=%.7g r=%.7g g=%.7g b=%.7g\n",
            (unsigned long long)frame.stamp.root,(unsigned long long)frame.serial,
            (unsigned long long)frame.predecessorSerial,frame.bank,frame.lightSlot,light.viewTime,
            light.rows,frame.lightCount-frame.emissiveCount,light.eligible,light.missing,light.unsupported,
            sample.identity.slot,sample.entityNumber,(unsigned long long)sample.identity.generation,
            (unsigned long long)sample.revision,light.dense,light.previous,
            sample.origin[0],sample.origin[1],sample.origin[2],
            sample.radiance[0],sample.radiance[1],sample.radiance[2]);
        }
        if(compiledAccepted<=2 || (r_cleanStaticEnpro.GetBool() && !CompiledWarmTiming() &&
            compiledAccepted==uint32_t(r_cleanStaticEnproFrames.GetInteger())))
          common->Printf("Compiled world accepted: root=%llu serial=%llu bank=%u camera=%016llx mapping=%016llx BLAS=%u TLAS=%u skin=%u(build=%u,refit=%u,src=%llu) geometry_upload=%llu warm_area_walks=0 warm_selectors=0 warm_material_evaluations=0 warm_map_copies=0 warm_mover_scans=0\n",
              (unsigned long long)frame.stamp.root,(unsigned long long)serial,frame.bank,
              (unsigned long long)compiledRecordedCamera,(unsigned long long)compiledWorld->primitiveMapping,
              frame.blasBuilds,frame.tlasBuilds,frame.skinChildren,frame.skinBuilds,frame.skinUpdates,
              (unsigned long long)frame.skinSourceUploadBytes,(unsigned long long)frame.geometryUploadBytes);
        if (!CompiledWarmTiming() && (compiledAccepted == 1 || compiledAccepted == 120))
          ReportCleanMemoryBreakdown(compiledAccepted == 1 ? "first_frame" : "steady_120");
      }
      if (poseAcceptancePending && frame.stamp.world==config.epoch) {
        const auto acceptedFor=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now()-poseAcceptanceStart).count();
        if(acceptedFor>=25000) {
          poseAcceptancePending=false;
          common->Printf("Clean escaped MD5 acceptance: root=%llu serial=%llu accepted_for_ms=%lld\n",
              (unsigned long long)frame.stamp.root,(unsigned long long)serial,(long long)acceptedFor);
        }
      }
      if (SameSceneEpoch(frame.stamp, droppedWriterRoot) &&
          frame.stamp.root > droppedWriterRoot.root)
        FinishWriterDrop("accepted", frame.stamp.root, serial);
      if (config.corePreview && startupPrepareMs && startupReady && !startupPublished &&
          frame.stamp.world == config.epoch)
        warm_timing::Arm(TimingRoot(frame.stamp), serial);
      warm_timing::Commit(TimingRoot(frame.stamp), serial,
                         CompiledWarmTiming()?compiledTimedCaptureUs:frame.timings.captureUs,
                         frame.timings.recordUs, frame.timings.submitUs,
                         frame.timings.captureProfile.enabled,
                         CompiledWarmTiming()?compiledSlices:warm_timing::CaptureSlices{});
    }
    SampleCpuProfile(frame);
  }
  if(config.corePreview && startupPrepareMs && startupReady && !startupPublished &&
      LastGpuFrame().serial==serial && LastGpuFrame().stamp.world==config.epoch) {
    startupPublished=true;
    poseAcceptancePending=cvarSystem->GetCVarBool("r_cleanWriterPoseReceipt127");
    if(poseAcceptancePending)poseAcceptanceStart=std::chrono::steady_clock::now();
    common->Printf("Core preview first GPU scene submitted: root=%llu serial=%llu bank=%u; skin_children=%u skin_vertices=%u; presentation not confirmed\n",
        static_cast<unsigned long long>(LastGpuFrame().stamp.root),
        static_cast<unsigned long long>(serial),LastGpuFrame().bank,LastGpuFrame().skinChildren,LastGpuFrame().skinVertices);
    const auto &f=LastGpuFrame();
    common->Printf("Core preview first publication costs: root_capacity=%u gpu_versions=%u MD5_buffers_and_AS_bytes=%llu existing_renderer_accounted_bytes=%llu CPU_plan_payload_bytes=%llu materials=%u images=%u emissive_triangles=%u static_emissive=%u rigid_emissive=%u (separate sky/native assets and untracked driver overhead excluded; not whole-game VRAM)\n",
        f.rootCapacity,f.gpuVersions,f.skinGpuBytes,f.knownGpuBytes,f.CPU_plan_payload_bytes,f.materialCount,f.imageCount,f.emissiveCount,f.staticEmissiveCount,f.rigidEmissiveCount);
    ReportColdSetup(serial);
  }
  if (r_cleanStaticEnpro.GetBool() && !diagnosticSaved && !e && !CompiledWarmTiming() &&
      LastGpuFrame().serial == serial && diagnosticFrames.size() < 64)
    diagnosticFrames.push_back(LastGpuFrame());
  PollGpuRetirement(); // Backend retires during rejected and GUI-only frames
                       // too.
  if (CompiledMuzzleProbe() && !CompiledWarmTiming() && compiledMuzzleWitness.samples && !diagnosticSaved &&
      serial && LastGpuFrame().serial == serial && LastGpuFrame().stamp == compiledRecordedStamp) {
    auto &witness = compiledMuzzleWitness;
    const auto &frame = LastGpuFrame();
    if (frame.muzzleRetired != UINT32_MAX)
      witness.retired = frame.muzzleRetired;
    if (witness.retired != UINT32_MAX && compiledMovingTiming.muzzleSlot < 0 && frame.muzzleDense == UINT32_MAX) {
      common->Printf("Compiled muzzle retired: root=%llu serial=%llu time=%d old_index=%u current=%u remap=%u slot=%d clip=%d\n",
          (unsigned long long)frame.stamp.root,(unsigned long long)serial,frame.nativeTime,
          witness.retired,frame.muzzleDense,UINT32_MAX,compiledMovingTiming.muzzleSlot,compiledMovingTiming.muzzleClip);
      diagnosticCopy = true; // Wait for this accepted frame's ordinary Present.
      DiagnosticStop("muzzle_retired");
    }
  }
  if (diagnosticCopy && !diagnosticSaved) {
    try {
      auto query = diagnosticDevice->createEventQuery();
      diagnosticDevice->setEventQuery(query, nvrhi::CommandQueue::Graphics);
      const auto deadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(20);
      // Deliberate one-shot diagnostic readback, never production scheduling.
      while (!diagnosticDevice->pollEventQuery(query)) {
        if (std::chrono::steady_clock::now() >= deadline)
          throw std::runtime_error(
              "First-image GPU readback exceeded 20-second diagnostic bound");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      if (compiledMuzzleWitness.direct && compiledMuzzleWitness.identity) {
        auto &witness = compiledMuzzleWitness;
        const auto &frame = LastGpuFrame();
        if (frame.serial != serial || !(frame.stamp == witness.stamp) || frame.muzzleDense == UINT32_MAX)
          throw std::runtime_error("Muzzle evidence does not match the accepted main submission");
        const auto desc = witness.identity->getDesc();
        const auto *direct = static_cast<const float*>(diagnosticDevice->mapBuffer(witness.direct,nvrhi::CpuAccessMode::Read));
        if (!direct) throw std::runtime_error("Muzzle Direct witness map failed");
        size_t pitch=0;
        const auto *keys = static_cast<const uint8_t*>(diagnosticDevice->mapStagingTexture(
            witness.identity,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&pitch));
        if (!keys) {
          diagnosticDevice->unmapBuffer(witness.direct);
          throw std::runtime_error("Muzzle receiver witness map failed");
        }
        // Areas use heterogeneous triangle facts. A draw-level material is
        // only meaningful for uniform draws such as the pistol and arms.
        const auto &prepared = *compiledWorld->map->preparedStatic;
        const size_t areaCount = compiledWorld->rows->first.size();
        uint32_t xHit=0,yHit=0, stable=0, material=0, positive=0, selected=0;
        size_t hitArea=SIZE_MAX;
        float rgb[3]{};
        for (uint32_t y=0; y<desc.height && !witness.hits; ++y) for (uint32_t x=0; x<desc.width; ++x) {
          const float *v = direct+4*(size_t(y)*desc.width+x);
          const auto id = frame.muzzleDense;
          const float hint = std::ldexp(1.f+float(id%1024u)/1024.f,int((id%30720u)/1024u)-14);
          const bool lit = std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) &&
              std::min({v[0],v[1],v[2]}) >= 0 && std::max({v[0],v[1],v[2]}) > 0;
          if (!lit)
            continue;
          ++positive;
          if (id>=61440u || v[3]!=(id>=30720u?-hint:hint))
            continue;
          ++selected;
          uint32_t key[2];
          std::memcpy(key,keys+size_t(y)*pitch+16*x,sizeof(key));
          for (size_t area=0; area<areaCount; ++area) {
            const auto &member = prepared.members.at(area);
            const auto begin = prepared.facts.begin()+member.firstTriangle;
            const auto end = begin+member.triangleCount;
            if (std::any_of(begin,end,[&](const auto &fact) {
                return fact.stableMaterialId == key[0] && fact.materialIndex == key[1];
              })) {
              hitArea=area;
              break;
            }
          }
          if (hitArea == SIZE_MAX)
            continue;
          ++witness.hits;
          xHit=x; yHit=y; stable=key[0]; material=key[1];
          std::copy(v,v+3,rgb);
          break;
        }
        diagnosticDevice->unmapStagingTexture(witness.identity);
        diagnosticDevice->unmapBuffer(witness.direct);
        witness.direct=nullptr;
        witness.identity=nullptr;
        ++witness.samples;
        witness.nextSampleAge=compiledMovingTiming.muzzleAge+50;
        witness.sampled=witness.hits>0 || witness.samples==4;
        diagnosticCopy=false;
        common->Printf("Compiled muzzle witness: root=%llu serial=%llu time=%d age=%d slot=%d clip=%d index=%u previous=%u world_hits=%u positive=%u selected=%u pixel=%u/%u receiver=%u/%u area=%zu rgb=%.9g/%.9g/%.9g\n",
            (unsigned long long)frame.stamp.root,(unsigned long long)serial,frame.nativeTime,
            compiledMovingTiming.muzzleAge,compiledMovingTiming.muzzleSlot,compiledMovingTiming.muzzleClip,
            frame.muzzleDense,frame.muzzlePrevious,witness.hits,positive,selected,xHit,yHit,stable,material,hitArea,rgb[0],rgb[1],rgb[2]);
        return;
      }
      const auto &desc = diagnosticLdr->getDesc();
      size_t pitch = 0;
      auto *mapped =
          static_cast<const byte *>(diagnosticDevice->mapStagingTexture(
              diagnosticLdr, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read,
              &pitch));
      if (!mapped)
        throw std::runtime_error("First-image LDR mapping failed");
      std::vector<byte> pixels(size_t(desc.width) * desc.height * 4);
      for (uint32_t y = 0; y < desc.height; ++y)
        std::memcpy(pixels.data() + size_t(y) * desc.width * 4,
                    mapped + size_t(y) * pitch, size_t(desc.width) * 4);
      diagnosticDevice->unmapStagingTexture(diagnosticLdr);
      if(compiledFirstLdr) {
        uint64_t first=1469598103934665603ull,last=first;
        auto *initial=static_cast<const byte *>(diagnosticDevice->mapStagingTexture(
            compiledFirstLdr,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&pitch));
        if(initial) {
          for(uint32_t y=0;y<desc.height;++y) {
            first=CompiledHash(first,initial+size_t(y)*pitch,size_t(desc.width)*4);
            last=CompiledHash(last,pixels.data()+size_t(y)*desc.width*4,size_t(desc.width)*4);
          }
          diagnosticDevice->unmapStagingTexture(compiledFirstLdr);
          common->Printf("Compiled world LDR: first=%016llx last=%016llx changed=%u camera_changed=%u\n",
              (unsigned long long)first,(unsigned long long)last,first!=last,
              compiledFirstCamera!=compiledRecordedCamera);
        }
        compiledFirstLdr=nullptr;
      }
      if (desc.format == nvrhi::Format::BGRA8_UNORM ||
          desc.format == nvrhi::Format::SBGRA8_UNORM)
        for (size_t i = 0; i < pixels.size(); i += 4)
          std::swap(pixels[i], pixels[i + 2]);
      R_WritePNG("clean-static-first-image.png", pixels.data(), 4,
                 int(desc.width), int(desc.height));
      if (diagnosticDisplayed) {
        auto *display =
            static_cast<const byte *>(diagnosticDevice->mapStagingTexture(
                diagnosticDisplayed, nvrhi::TextureSlice(),
                nvrhi::CpuAccessMode::Read, &pitch));
        if (!display)
          throw std::runtime_error("Displayed image mapping failed");
        for (uint32_t y = 0; y < desc.height; ++y)
          std::memcpy(pixels.data() + size_t(y) * desc.width * 4,
                      display + size_t(y) * pitch, size_t(desc.width) * 4);
        diagnosticDevice->unmapStagingTexture(diagnosticDisplayed);
        if (desc.format == nvrhi::Format::BGRA8_UNORM ||
            desc.format == nvrhi::Format::SBGRA8_UNORM)
          for (size_t i = 0; i < pixels.size(); i += 4)
            std::swap(pixels[i], pixels[i + 2]);
        R_WritePNG("clean-static-displayed.png", pixels.data(), 4,
                   int(desc.width), int(desc.height));
      }
      auto *flagData =
          static_cast<const byte *>(diagnosticDevice->mapStagingTexture(
              diagnosticFlags, nvrhi::TextureSlice(),
              nvrhi::CpuAccessMode::Read, &pitch));
      if (!flagData)
        throw std::runtime_error("First-image receiver mapping failed");
      geometryHits = 0;
      std::vector<byte> flagBytes(size_t(desc.width)*desc.height*16);
      for (uint32_t y = 0; y < desc.height; ++y) {
        const auto *row =
            reinterpret_cast<const uint32_t *>(flagData + size_t(y) * pitch);
        std::memcpy(flagBytes.data()+size_t(y)*desc.width*16,row,size_t(desc.width)*16);
        for (uint32_t x = 0; x < desc.width; ++x)
          geometryHits += (row[x * 4 + 3] & 1u) != 0;
      }
      diagnosticDevice->unmapStagingTexture(diagnosticFlags);
      fileSystem->WriteFile("clean-static-receiver-flags.bin",flagBytes.data(),int(flagBytes.size()));
      if(r_cleanCompiledWorldOnly.GetBool()) {
        if(compiledWorld && compiledWorld->propProbe) {
          if(compiledSkinViewsReady) {
            const auto& final=LastGpuFrame();
            const auto& red=compiledRedReadback;
            if(!red.serial || red.serial!=final.predecessorSerial || red.stamp==final.stamp ||
               !(final.stamp==compiledRecordedStamp) || final.serial!=serial ||
               red.camera==compiledRecordedCamera || !compiledSkinRecordedMovers ||
               !red.identity || !red.position || !red.flags || !red.albedo)
              throw std::runtime_error("Skin witnesses do not match consecutive accepted scenes");
            ReportCompiledPropHits(*diagnosticDevice,*red.identity,{},red.position,red.flags,red.albedo,
                                   red.movers.get(),1,red.serial,red.camera);
            ReportCompiledPropHits(*diagnosticDevice,*diagnosticIdentityReadback,flagBytes,
                                   diagnosticPositionReadback,nullptr,compiledAlbedoReadback,
                                   compiledSkinRecordedMovers.get(),2,final.serial,compiledRecordedCamera);
            compiledRedReadback={};
          } else {
            ReportCompiledPropHits(*diagnosticDevice,*diagnosticIdentityReadback,flagBytes,
                                   diagnosticPositionReadback);
          }
          diagnosticPositionReadback=nullptr;
        } else {
          ReportCompiledPaint(diagnosticDevice,diagnosticIdentityReadback,desc.width,desc.height,flagBytes,pixels);
        }
        if(compiledWorld && compiledWorld->cutoutWitness)
          ReportCompiledCutout(*diagnosticDevice,*diagnosticIdentityReadback,flagBytes);
        diagnosticIdentityReadback=nullptr;
        compiledAlbedoReadback=nullptr;
      }
      if (diagnosticHdrReadback && r_cleanStaticEnproHistoryProbe.GetBool()) {
        auto *data =
            static_cast<const byte *>(diagnosticDevice->mapStagingTexture(
                diagnosticHdrReadback, nvrhi::TextureSlice(),
                nvrhi::CpuAccessMode::Read, &pitch));
        if (!data)
          throw std::runtime_error("HDR probe mapping failed");
        std::vector<byte> raw(size_t(desc.width) * desc.height * 16);
        for (uint32_t y = 0; y < desc.height; ++y)
          std::memcpy(raw.data() + size_t(y) * desc.width * 16,
                      data + size_t(y) * pitch, size_t(desc.width) * 16);
        diagnosticDevice->unmapStagingTexture(diagnosticHdrReadback);
        fileSystem->WriteFile("clean-static-hdr.rgba32f.bin", raw.data(),
                              int(raw.size()));
      }
      auto saveBuffer = [&](nvrhi::IBuffer *buffer, const char *name) {
        if (!buffer)
          return;
        const void *data =
            diagnosticDevice->mapBuffer(buffer, nvrhi::CpuAccessMode::Read);
        if (!data)
          throw std::runtime_error("History probe mapping failed");
        const int bytes = int(buffer->getDesc().byteSize);
        const int written = fileSystem->WriteFile(name, data, bytes);
        diagnosticDevice->unmapBuffer(buffer);
        if (written != bytes)
          throw std::runtime_error("History probe output write failed");
      };
      saveBuffer(diagnosticHistoryReadback, "clean-static-path-history.bin");
      saveBuffer(diagnosticNeeReadback, "clean-static-nee-cache.bin");
      saveBuffer(diagnosticResponseReadback,"clean-static-response.bin");saveBuffer(diagnosticCoverageReadback,"clean-static-coverage.bin");
      const char *skinNames[]={"clean-md5-raw.bin","clean-md5-layout.bin","clean-md5-dispatch.bin","clean-md5-joints.bin","clean-md5-previous-joints.bin"};
      for(size_t i=0;i<diagnosticSkinReadback.size();++i)saveBuffer(diagnosticSkinReadback[i],skinNames[i]);
      auto saveSlice=[&](nvrhi::IStagingTexture *texture,const char *name) {
        if(!texture)return;size_t rowPitch=0;
        const auto *data=static_cast<const byte*>(diagnosticDevice->mapStagingTexture(texture,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&rowPitch));
        if(!data)throw std::runtime_error("Cutout receiver map failed");
        std::vector<byte> raw(size_t(desc.width)*desc.height*16);
        for(uint32_t y=0;y<desc.height;++y)std::memcpy(raw.data()+size_t(y)*desc.width*16,data+size_t(y)*rowPitch,size_t(desc.width)*16);
        diagnosticDevice->unmapStagingTexture(texture);fileSystem->WriteFile(name,raw.data(),int(raw.size()));
      };
      saveSlice(diagnosticPositionReadback,"clean-static-position.bin");saveSlice(diagnosticIdentityReadback,"clean-static-material-identity.bin");
      for (const auto &read : membershipReadbacks) {
        const auto name = "clean-members-" + std::to_string(read.root);
        saveBuffer(read.instances, (name + ".instances.bin").c_str());
        saveBuffer(read.rigid, (name + ".rigid.bin").c_str());
      }
      common->Printf("Clean static diagnostic saved first image: %llu geometry "
                     "pixels; stopping\n",
                     static_cast<unsigned long long>(geometryHits));
      DiagnosticStop(geometryHits
                         ? "first_image_saved"
                         : "image_saved_without_visible_admitted_geometry");
    } catch (const std::exception &e) {
      diagnosticReadbackError = e.what();
      DiagnosticStop("first_error");
    }
  }
}
void DiagnosticPresented() {
  if(r_cleanComposedCaptureSmoke.GetBool() && cvarSystem->GetCVarBool("com_cleanOwnedReloadSmoke") &&
     ComposedCaptureAvailable() && compiledPlay.handoffSerial > 1 &&
     compiledPlay.lastTick >= compiledPlay.recordedTime &&
     compiledPlay.lastTick >= 42300 &&
     composedCapture.phase == ComposedCapture::Phase::Idle) {
    static unsigned requests = 0;
    if(composedCaptureCount==2) {
      if(requests==2) {
        ++requests;
        cmdSystem->BufferCommandText(CMD_EXEC_APPEND,"quit\n");
      }
    } else if(requests==composedCaptureCount &&
              (!lastComposedCaptureSerial || compiledPlay.serial>=lastComposedCaptureSerial+6)) {
      ++requests;
      cmdSystem->BufferCommandText(CMD_EXEC_APPEND,"cleanCaptureComposed\n");
    }
  }
  if(ContinuousCompiledEnpro() && !failure && compiledPlay.serial!=compiledPlay.lastPresent) {
    compiledPlay.lastPresent=compiledPlay.serial;
    ++compiledPlay.presents;
  }
  if(!r_cleanStaticEnpro.GetBool())return;
  if (!diagnosticAwaitPresent || diagnosticQuit)
    return;
  diagnosticAwaitPresent = false;
  diagnosticPresentReturned = true;
  diagnosticQuit = true;
  SaveDiagnostic();
  cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
}
void Shutdown() {
  ReleaseScreenScratch();
  CloseMaterialEditor();
  CancelComposedCapture();
  CleanupCaptureOverlap96();
  if(casing_diag::Active()){idCmdArgs args;CasingReportCommand(args);}
  // This is the same shutdown join previously performed by the preparation
  // destructor, moved before reporting so pending attempts are harvested.
  if(preparation)preparation->Cancel();
  if(HasJoinedFrameProfile() || cpuProfile.samples || cpuProfile.beginOk.count || cpuProfile.beginPending.count || cpuProfile.beginFailed.count ||
     cpuProfile.endCaptured.count || cpuProfile.endRejected.count || cpuProfile.endOther.count ||
     (config.assets.sky && config.assets.sky->SnapshotProfile().attempts) ||
     cpuProfile.captureAccepted.count || cpuProfile.captureRejected.count || cpuProfile.captureSkipped || ReadGpuAttemptProfile().recordAttempts ||
     (preparation && (preparation->AttemptProfile().queued || preparation->AttemptProfile().queueRejected))) {
    ReportCpuProfile();cpuProfile={};ResetCaptureOverlap99();
  }
  preparation.reset(); // Jobs already joined above; destructor cancellation is idempotent.
  FinishWriterDrop("shutdown");
  firstWriterDropRecorded = false;
  ClearStartup();
  ShutdownGpu();
  unifiedSkinned.reset();
  unifiedRigid.reset();
  unifiedShading.reset();
  GlobalMaterialSurfaceClassifier().Clear();
  compiledWorld.reset();
  dynamicAreaEmitterColors.clear();
  areaArtwork.reset();
  areaLayers.reset();
  areaLayerInputs.clear();
  areaUvs.reset();
  areaGlass.reset();
  areaUvInputs.clear();
  decalOwnerSlots.clear();
  projectedMarks={};
  projectedGroups={};
  animatedDecalOwners.clear();
  animatedDecalDirty.clear();
  decalOwnerPending.clear();
  decalOwnerValues.reset();
  projectedDecalRows.reset();
  boundDecalRows.reset();
  boundDecalSources.clear();
  boundDecalEntities.clear();
  boundDecalInstances.clear();
  boundDecalDirty.clear();
  boundDecalDeclEpoch=0;
  compiledMuzzleWitness={};
  compiledFirstLdr=nullptr;
  compiledAlbedoReadback=nullptr;
  compiledClosedDoorIdentity=nullptr;
  compiledClosedDoorPosition=nullptr;
  compiledSkinViewsReady=false;
  compiledSkinRecordedMovers.reset();
  compiledRedReadback={};
  // Finite diagnostics retain the last captured root for their report, and
  // queued frontend frames may own additional sky snapshots. GPU work has
  // drained above; release these owners before destroying the sky pool/device.
  diagnosticRoot.reset();
  frames.Clear();
  config.assets.sky.reset();
  NativeSkyDiscardUploads();
  NativeFrontendSerialScope serial;
  if (controller) {
    controller->Unbind();
    controller.reset();
  }
  sources.clear();
  registeredWorld = nullptr;
  diagnosticReceiver = nullptr;
  diagnosticScene = nullptr;
  diagnosticLdr = nullptr;
  diagnosticFlags = nullptr;
  diagnosticDisplayed = nullptr;
  diagnosticDevice = nullptr;
  diagnosticHdr = nullptr;
  diagnosticHdrReadback = nullptr;
  diagnosticHistory = nullptr;
  diagnosticNee = nullptr;
  diagnosticHistoryReadback = nullptr;
  diagnosticNeeReadback = nullptr;
  diagnosticResponse=nullptr;diagnosticCoverage=nullptr;diagnosticResponseReadback=nullptr;diagnosticCoverageReadback=nullptr;
  diagnosticSkin={};diagnosticSkinReadback={};
  diagnosticIdentity=nullptr;diagnosticIdentityReadback=nullptr;diagnosticPositionReadback=nullptr;
  compiledEmissionOutput=nullptr;compiledEmissionReadback=nullptr;
  membershipReadbacks.clear();
}
void NoteAreaDecalInputAlias() noexcept {
  areaDecalInputAlias.store(true,std::memory_order_release);
}
void NoteDecalBindChanged(const idEntity &entity) {
  if (registeredWorld!=gameRenderWorld) return;
  if (const auto found=boundDecalEntities.find(entity.entityNumber); found!=boundDecalEntities.end())
    boundDecalDirty.insert(found->second.begin(),found->second.end());
}

void ObserveUnifiedEntity(idRenderWorldLocal &world, int slot, const idRenderEntityLocal *def, int freedEntity) {
  if (registeredWorld != &world) return;
  if (compiledWorld) ObserveAnimatedDecalOwner(slot,def,compiledWorld->liquidPools);
  if (!boundDecalEntities.empty()) {
    const int entity=def ? def->ReadCleanParms().entityNum : freedEntity;
    if (const auto found=boundDecalEntities.find(entity); found!=boundDecalEntities.end())
      boundDecalDirty.insert(found->second.begin(),found->second.end());
  }
  if (const auto found=decalOwnerSlots.find(slot); found!=decalOwnerSlots.end()) {
    for (const size_t i : found->second) {
      const auto &entry=compiledWorld->decalOwners[i];
      if (entry.fixedArea) {
        boundDecalDirty.insert(entry.masterSlot);
        continue;
      }
      if (entry.masterSlot>=0) continue;
      gpu::Uint4 value{};
      if (def && def==entry.identity) {
        const auto &owner=def->ReadCleanParms();
        if ((!entry.areaTint || (world.CleanAreaDirectoryOwned() && def->CleanOwnedAreaDecalTint())) &&
            CardOwnerAvailable(owner) && owner.hModel==entry.model &&
            owner.origin==entry.origin && owner.axis==entry.axis &&
            NativeSurface(owner.hModel,entry.ordinal).Shader()==entry.material &&
            entry.material->CleanMutationVersion()==entry.revision) {
          CardStage stage;
          stage.literal=entry.literal;
          stage.parms=entry.parms;
          value=CardStageValue(stage,&owner);
        }
      }
      decalOwnerPending[i]=value;
    }
    if (!def) decalOwnerSlots.erase(found);
  }
  if (compiledWorld) {
    const auto pane = compiledWorld->glass.find(uint32_t(slot));
    if (pane != compiledWorld->glass.end())
      UpdateAreaGlass(world,slot,def,pane->second,compiledWorld->glass);
  }
  if (unifiedRigid) unifiedRigid->table.ObserveEntity(slot, def);
  if (unifiedSkinned) unifiedSkinned->table.ObserveEntity(slot, def);
}
} // namespace renderer_clean::connected

#include "PtDynamicLights.inl"
#include "PtFixture.inl"

void renderer_clean::NativeWeaponCasingLaunched(idWeapon &, idDebris &,
    const idDeclEntityDef *) {
  // Unified rigid pipeline observes all brass/debris automatically via UpdateEntityDef.
}

void renderer_clean::NativeWeaponCasingLifetime(const idDebris &, bool) {
  // Unified rigid pipeline retires debris automatically via FreeEntityDef.
}

namespace {
struct DeferredReportOutput127 {
  idFile &file;
  char buffer[64 * 1024];
  unsigned used = 0;
  bool ok = true;

  void Flush() {
    if (ok && used) ok = file.Write(buffer, used) == int(used);
    used = 0;
  }

  template <class... Args>
  void Printf(const char *format, Args... args) {
    if (!ok) return;
    // Each original routine line fits the engine's 2 KiB line framing.
    if (sizeof(buffer) - used < 2048) Flush();
    if (!ok) return;
    const int bytes = std::snprintf(buffer + used, 2048, format, args...);
    if (bytes <= 0 || bytes >= 2048) ok = false;
    else used += unsigned(bytes);
  }
};
}

renderer_clean::warm_timing::ReportDrain renderer_clean::warm_timing::DrainRoutineReports(bool elapsed) noexcept {
  using namespace renderer_clean::connected;
  ReportDrain result{RoutineReportCapacity127, routineReports127.Size(), routineReports127.Overflow(),
                     synchronousExceptions127, 0};
  if (!elapsed || !result.scheduled) return result;
  // The normal console log flushes each Printf. Preserve the deferred lines
  // together in the isolated save root without repeating that cost at close.
  idFile *file = fileSystem->OpenFileWrite("clean-warm-reporting127.log", "fs_savepath");
  if (file) {
    DeferredReportOutput127 output{*file};
    const auto emitted = routineReports127.Drain([&output](const auto &row) { row.Emit(output); });
    output.Printf("Deferred routine reporting complete: snapshots=%u\n",emitted);
    output.Flush();
    fileSystem->CloseFile(file);
    if (output.ok) result.emitted=emitted;
  }
  if (result.emitted != result.scheduled)
    common->Printf("Warm Stage127 deferred routine reporting dump did not finish writing\n");
  return result;
}
