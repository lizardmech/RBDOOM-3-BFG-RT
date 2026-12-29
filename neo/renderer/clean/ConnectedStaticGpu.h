// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "OrdinaryGlass.h"
#include "SpectrumWriting.h"
#include "ConnectedStaticRenderer.h"
#include "StaticWorldPrepare.h"
#include "CasingDiagnostic.h"
#include "DescriptorDiagnostics.h"
#include "EmissionDiagnostics.h"
#include "MaterialSurfaceClassifier.h"
#include "UnifiedRigidScene.h"
#include <map>
#include <string>
namespace renderer_clean {
class OwnedAreaPreparationReceipt;
class SceneInstancePreparation;
struct CompiledLightFrame;
struct UnifiedRigidArenaLimits;
struct UnifiedRigidFrameUpdate;
struct UnifiedSkinnedArenaLimits;
struct UnifiedSkinnedFrameUpdate;
struct UnifiedShadingAppend;
}
namespace renderer_clean::connected {
class PrivatePreparedFrame;
class NativeTakenFrame;
enum class WarmRecordDecline : uint8_t {
  None,Initial,Domain,Source,Sky,Emission,NoWritable,SlotState,
  UvUnsupported,Binding,MetadataCapacity,Md5,Command,Checkpoint,Allocation,Count
};
const char *WarmRecordDeclineName(WarmRecordDecline) noexcept;
// Optional warm recording of an already-owned previous frame. The private
// segment cannot escape until the actual command's Take supplies the same owner.
// Abort is legal only before Accept transfers the never-executed segment.
class WarmRecord96 {
  struct State;
  std::unique_ptr<State> state_;
  static State *quarantine_;
  explicit WarmRecord96(std::unique_ptr<State>);
public:
  ~WarmRecord96();
  WarmRecord96(const WarmRecord96&)=delete;
  WarmRecord96& operator=(const WarmRecord96&)=delete;
  static std::unique_ptr<WarmRecord96> Begin(
      std::shared_ptr<const OwnedNativeRoot>, nvrhi::IDevice *, uint32_t width,
      uint32_t height, const std::string &shaders, uint64_t gpuBudget,
      uint32_t flights, uint32_t lightCapacity, uint32_t gpuVersions,
      WarmRecordDecline *decline=nullptr) noexcept;
  // Any speculative error requests original recording after Take. No native
  // producer is repeated and no early rejection is published.
  AdmissionError StageRecord() noexcept;
  // False leaves result/segment empty and restores the never-executed attempt;
  // the coordinator runs the original GPU gate without replaying staged FP.
  bool Accept(const std::shared_ptr<const OwnedNativeRoot>& actualTakeOwner,
              DisplayResult&, nvrhi::CommandListHandle&) noexcept;
  void AbortNeverExecuted() noexcept;
  // Refused abandonment is terminal: retain the bounded quarantine and stop.
  // Check Terminal even when Begin returns null after optional list setup.
  bool AbortSafe() const noexcept;
  static bool Terminal() noexcept;
  bool Staged() const noexcept;
  bool RequiresSerialFallback() const noexcept;
  uint64_t FrozenRetainedPayload() const noexcept;
  uint32_t FrozenRetainedRoots() const noexcept;
  uint64_t Md5RollbackWorkspaceBytes() const noexcept;
  uint64_t Md5RollbackHighwaterBytes() const noexcept;
  uint32_t Md5RollbackRows() const noexcept;
};
// Offline, opt-in bridge. The command list and private CPU graph never escape.
// Completion confirmation is deliberately required before history promotion
// while the underlying backend has no reliable submission-failure receipt.
class PrivateGpuTransaction {
  struct State;
  std::unique_ptr<State> state_;
  // At most one pinned operation. Deliberately no static destructor that
  // could release unproved GPU readers during process teardown.
  static State *quarantine_;
  uint64_t metadataBytes_;
  uint32_t metadataEntries_;
public:
  enum class Fault { None, BeforeRecord, PartialRecord, BeforeExecute, AfterExecute, FailedDrain };
  PrivateGpuTransaction(uint64_t metadataBytes, uint32_t metadataEntries) noexcept;
  ~PrivateGpuTransaction();
  PrivateGpuTransaction(const PrivateGpuTransaction&)=delete;
  PrivateGpuTransaction& operator=(const PrivateGpuTransaction&)=delete;
  AdmissionError Record(std::shared_ptr<const PrivatePreparedFrame>,nvrhi::IDevice*,
      uint32_t width,uint32_t height,const std::string& shaders,uint64_t gpuBytes,
      uint32_t flights,uint32_t lights,uint32_t versions,Fault=Fault::None);
  AdmissionError Execute(Fault=Fault::None);
  AdmissionError Complete(bool wait,Fault=Fault::None);
  // Explicit reset drains successfully before releasing possibly executed
  // work. Failed/device-lost waits keep a bounded quarantine and block use.
  AdmissionError Reset(Fault=Fault::None);
  static AdmissionError DrainQuarantine();
  // Current prospective commit-container extent, including old+new backing
  // during growth. Zero means the supplied scope cannot be measured safely.
  static uint64_t RequiredMetadataBytes(const std::shared_ptr<const PrivatePreparedFrame>&,
      uint32_t flights,uint32_t metadataEntries) noexcept;
  nvrhi::BufferHandle SnapshotSceneInstances(uint64_t maxBytes);
  uint64_t Serial() const noexcept;
  bool Uncertain() const noexcept;
  bool NeedsReset() const noexcept;
};
struct CompiledDynamicAreaEmitter {
  uint32_t materialIndex = gpu::Absent;
  const idMaterial *material = nullptr;
  int emissiveStage = -1;
  std::array<float, 3> initialColor{0.0f, 0.0f, 0.0f};
  uint32_t artworkIndex = gpu::Absent;
  uint64_t materialRevision = 0;
};

struct CompiledLayeredAreaEmitter {
  int slot;
  const idRenderEntityLocal *entity;
  const idRenderModel *model;
  const idMaterial *material;
  uint64_t revision;
  LayeredEmissionRecipe recipe;
  gpu::RigidConditionalEmission binding, value;
  uint64_t inputRevision = 0;
  int clock = 0;
  bool artworkPower = false;
};

struct CompiledAnimatedAreaUv {
  int slot;
  const idRenderEntityLocal *entity;
  const idRenderModel *model;
  const idMaterial *material;
  uint64_t revision;
  AnimatedUvRecipe recipe;
  gpu::AreaAnimatedUv value;
  uint64_t inputRevision = 0;
  int clock = 0;
};

// Issued by the joined compiled-map producer after cold static preparation.
struct CompiledWorldPublication {
  std::shared_ptr<const OwnedNativeRoot> map;
  std::shared_ptr<const FixedMapSceneRows> rows;
  GlassOwners glass;
  std::map<uint32_t, SpectrumArea> spectrumAreas;
  CombinedEmissionLights emission;
  std::vector<CompiledDynamicAreaEmitter> dynamicAreaEmitters;
  std::vector<gpu::RigidConditionalEmission> initialAreaArtworkRows;
  std::vector<CompiledLayeredAreaEmitter> layeredAreaEmitters;
  std::vector<CompiledAnimatedAreaUv> animatedAreaUvs;
  struct DecalOwner {
    int slot;
    const idRenderEntityLocal *identity;
    const idRenderModel *model;
    const idMaterial *material;
    uint64_t revision;
    uint32_t ordinal, row;
    std::array<float,4> literal;
    std::array<int,4> parms;
    idVec3 origin;
    idMat3 axis;
    bool areaTint;
    int masterSlot = -1;
    int entity = -1, spawn = -1;
    ID_TIME_T modelTime = 0;
    bool looseRigid = false;
    bool fixedArea = false;
  };
  struct BoundDecalReceiver {
    struct Primitive {
      uint32_t ordinal, triangle, chart;
      uint64_t materialRevision;
      const idMaterial *material;
    };
    const idRenderModel *model = nullptr;
    ID_TIME_T modelTime = 0;
    int entity = -1, spawn = -1;
    uint32_t transformRow = 0;
    uint32_t primitiveRow = 0;
    gpu::Affine sealedTransform{};
    std::vector<Primitive> primitives;
  };
  std::map<int,BoundDecalReceiver> boundDecalReceivers;
  std::vector<DecalOwner> decalOwners;
  std::vector<gpu::Uint4> decalRows;
  std::vector<std::pair<uint32_t,uint32_t>> decalCharts;
  bool liquidPools = false;
  // Keyed by sealed chart. Bound-card extents are in receiver model space.
  std::map<uint32_t,idBounds> decalSpillBounds;
  std::vector<std::pair<uint32_t,uint32_t>> areaDecalSpill;
  std::vector<uint32_t> decalAreaBases;
  std::vector<uint8_t> decalReceiverMaterials;
  std::set<uint32_t> decalRadiancePrimitives;
  struct AreaDecalReceiver {
    const idRenderModel *model;
    std::vector<gpu::DecalReceiverRange> ranges;
  };
  std::map<int,AreaDecalReceiver> areaDecalReceivers;
  struct AreaVideoScreen {
    int slot;
    const idRenderEntityLocal *owner;
    const idRenderModel *model;
    WorldScreenSurface screen;
  };
  std::vector<AreaVideoScreen> areaVideoScreens;
  struct AreaCard {
    int slot, ordinal;
    const idRenderEntityLocal *owner;
    const idRenderModel *model;
    const idMaterial *material;
    uint64_t revision;
  };
  std::vector<AreaCard> areaCards;
  std::shared_ptr<const PreparedSky> visibleSky;
  uint64_t visibleSkyGpuBytes=0;
  uint64_t primitiveMapping = 0, lightPortalAdjacency = 0;
  uint32_t lightCapacity = 1;
  bool cutouts = false, cutoutWitness = false, propProbe = false, mergedRigid = false;
  bool unifiedRigid = false;
  bool unifiedSkinned = false;
  bool noShadowCutouts = false;
  bool frontCutouts = false;
  bool gunrackProbe = false, skinPropProbe = false;
  uint32_t width = 0, height = 0;
  uint32_t casingRow = UINT32_MAX;
  uint32_t firstFileDoor = 0, endFileDoors = 0;
  uint32_t firstSkinDoor = 0, endSkinDoors = 0;
};

AdmissionError BuildCompiledWorldGpuPlan(OwnedNativeRoot &,uint32_t,uint32_t,uint64_t,
    const UnifiedRigidArenaLimits *rigidLimits = nullptr,
    const UnifiedSkinnedArenaLimits *skinnedLimits = nullptr,
    const CompiledWorldPublication *decals = nullptr);

DisplayResult RecordCompiledWorld(std::shared_ptr<const CompiledWorldPublication>,
    RootStamp, const NativeCameraSnapshot &, const std::shared_ptr<const CompiledMoverState>&,
    const std::shared_ptr<const CompiledLightFrame>&, nvrhi::IDevice *, nvrhi::ICommandList *,
    uint32_t width, uint32_t height, const std::string &shaders,
    uint64_t budget, uint32_t flights, uint32_t versions,
    bool evidence = true,
    bool muzzleWitness = false,
    std::shared_ptr<const UnifiedRigidFrameUpdate> unifiedRigid = {},
    std::shared_ptr<const UnifiedSkinnedFrameUpdate> unifiedSkinned = {},
    std::shared_ptr<const UnifiedShadingAppend> unifiedShading = {},
    uint32_t totalMaterials = 0,
    uint32_t totalImages = 0);
DisplayResult RecordGpu(std::shared_ptr<const OwnedNativeRoot>,
                        nvrhi::IDevice *, nvrhi::ICommandList *, uint32_t,
                        uint32_t, const std::string &, uint64_t, uint32_t,
                        uint32_t lightCapacity = 0,
                        bool collectEvidence = false,
                        uint32_t gpuVersions = 0,
                        const OwnedAreaPreparationReceipt *area = nullptr,
                        std::unique_ptr<SceneInstancePreparation> instances = {}); // Zero preserves existing callers' root-capacity sizing.
DisplayResult RecordNativeTakenGpu(NativeTakenFrame,
                        nvrhi::IDevice *, nvrhi::ICommandList *, uint32_t,
                        uint32_t, const std::string &, uint64_t, uint32_t,
                        uint32_t lightCapacity, bool collectEvidence, uint32_t gpuVersions,
                        const OwnedAreaPreparationReceipt *area,
                        std::unique_ptr<SceneInstancePreparation> instances);
struct GpuSkyCertificateCounts {
  uint64_t nativeTaken=0, walked=0;
};
GpuSkyCertificateCounts ReadGpuSkyCertificateCounts() noexcept;
struct GpuFrameInfo {
  PtLightScales lightScales;
  bool lightScalesChanged = false;
  bool interactionResponseChanged = false;
  PublishedInstance compiledMover{};
  uint64_t compiledMoverBlas=0;
  PublishedInstance compiledCasing{};
  uint64_t compiledCasingBlas=0;
  uint8_t compiledCasingMask=0;
  struct CasingPoolEvent {
    uint32_t row=0,slot=0;
    uint64_t generation=0,blas=0;
    uint8_t mask=0;
  };
  std::array<CasingPoolEvent,4> casingPoolEvents{};
  uint32_t casingPoolEventCount=0, casingPoolActiveRows=0, casingPoolActiveSources=0;
  struct CompiledLightEvidence {
    NativeSphereLight row;
    uint32_t rows=0, eligible=0, missing=0, unsupported=0;
    uint32_t dense=UINT32_MAX, previous=UINT32_MAX;
    int viewTime=0;
  } compiledLight;
  uint32_t muzzleDense = UINT32_MAX, muzzlePrevious = UINT32_MAX;
  uint32_t muzzleRetired = UINT32_MAX;
  // CPU command preparation/encoding, never GPU durations or completion waits.
  struct RecordProfile {
    uint64_t validation=0,setup=0,publication=0,uploads=0,skin=0,tlasHot=0,passes=0;
    uint64_t membership=0,descriptors=0; // Nested CPU-only diagnostics, gated by capture profiling.
    uint64_t staticCertificate=0,lightCertificate=0,emissionCertificate=0,skyCertificate=0;
    uint64_t ownedAreaRows=0;
    uint64_t analyticRemap=0,sourceShading=0,emissionRemap=0,scenePrepare=0;
    // Nested CPU timings and logical work counts for one successful scene.
    // Snapshot bytes are the vector payload copied, not allocator/GPU bytes.
    uint64_t sceneSnapshotCopyUs=0,sceneSealUs=0,sceneSnapshotCopies=0,
             sceneSnapshotRows=0,sceneSnapshotBytes=0,sceneMeshCandidates=0,
             scenePreviousRows=0,scenePublishedRows=0,sceneDrawableRows=0;
    // Private borrowing avoids only the temporary snapshot copy. Validation
    // and dense owned publication rows are still performed and counted above.
    uint64_t sceneSnapshotBorrows=0,sceneSnapshotBorrowedRows=0;
    // Normal queued preparation, separate from the strict private frame route.
    uint64_t sceneInstanceSnapshotBorrows=0,sceneInstancePreparedRows=0,
             sceneInstanceSources=0,sceneInstanceWorkspaceBytes=0,
             sceneMeshWorkspaceBytes=0,scenePreviousIndexedRows=0;
    // Nested owner CPU microseconds; profiling only. Optional skin append and
    // surrounding bookkeeping remain in the original whole-phase counters.
    uint64_t skinInitialize=0,skinRecord=0,materialUvRecord=0,sceneUpdate=0,hotDispatch=0;
    // Extra logical CPU metadata for the one writable MD5 slot. Map entries
    // are estimates; these are neither allocator physical bytes nor GPU charge.
    uint64_t md5RollbackWorkspaceBytes=0,md5RollbackHighwaterBytes=0,
             md5RollbackVectorBytes=0,md5RollbackMapEstimateBytes=0,md5RollbackSceneRowBytes=0;
    uint64_t md5RollbackRows=0,md5RollbackJoints=0;
    // Existing pass lookup/Dispatch call envelopes, never GPU execution times.
    uint64_t primaryDispatch=0,emitterDispatch=0,neeDispatch=0,directDispatch=0,
             pathDispatch=0,bestDispatch=0,temporalDispatch=0,spatialDispatch=0;
  } recordProfile;
  casing_diag::GpuSample casingSample;
  RootStamp stamp;
  uint64_t serial = 0, predecessorSerial = 0, lightVersion = 0,
           lightUploadBytes = 0, nativeRadianceHash = 0, knownGpuBytes = 0,
           completedBeforeRecord = 0, tlasAddress = 0, geometryBufferHandle = 0,
           geometryUploadBytes=0, CPU_plan_payload_bytes=0;
  uint64_t rigidArenaHandle=0;
  uint64_t materialUvUploadBytes=0,materialUvGpuCopyBytes=0,materialUvGpuBytes=0,materialUvCpuBytes=0;
  uint64_t materialUvWorkerUs=0;
  uint32_t materialUvPlaneAllocations=0,materialUvPlaneReuse=0;
  uint32_t bank = 0, lightCount = 0, previousLightCount = 0,
           invalidatedCacheLights = 0, lightSlot = 0, blasBuilds = 0,
           tlasBuilds = 0, neeReset = 0, neeRemapCount = 0, neeLightCount = 0;
  uint32_t layeredChangedRows=0, layeredChangedTriangles=0, layeredNormalizedTriangles=0;
  uint32_t rootCapacity=0,gpuVersions=0;
  OwnedNativeRoot::Timings timings;
  OwnedNativeRoot::CopyCosts copies;
  uint32_t nativeMembers=0, rigidChildren=0, movingChildren=0, compiledMoverWrites=0;
  uint32_t movingFileDoors=0;
  uint32_t effectCardCount=0, effectCardDrops=0, effectCardUploadBytes=0;
  uint32_t arenaVertices=0,arenaIndices=0,arenaSources=0,newSourceBatches=0;
  uint32_t materialCount=0,imageCount=0;
  uint32_t descriptorSetsCreated=0,descriptorVersionsReused=0;
  // Uses this frame bundle's writable response (an unchanged immutable
  // response can instead be shared read-only).
  bool responsePoolUsed=false,responsePoolAllocated=false;
  DescriptorEvents descriptorEvents{}; // Profiling-only per-root decision and overlapping reasons.
  EmissionDifference emissionDifference{}; // Value-only comparison to last successful submission.
  uint64_t materialOverrideRevision = 0;
  uint64_t shadingVersion=0,materialUploadBytes=0,responseCopyBytes=0,shadingBufferAddress=0;
  uint32_t emissiveCount=0,emissiveDistributionCount=0,emissiveLookupCapacity=0;
  uint32_t staticEmissiveCount=0,rigidEmissiveCount=0;
  uint32_t skyRadianceEpoch=0,skyVisibilityEpoch=0,skyPolicy=0;
  std::vector<uint32_t> greenAlphaTextureSlots; // Diagnostic-only actual view mapping.
  uint32_t weaponContinuous=0, weaponMask=0;
  uint64_t weaponBlas=0;
  uint32_t skinChildren=0,skinVertices=0,skinPreviousChildren=0,skinChangedPoses=0,skinBuilds=0,skinUpdates=0,skinReleased=0;
  uint64_t skinDispatchVertices=0,skinDispatchGroups=0;
  bool skinBootRecorded=false;
  uint64_t skinMetadataUploadBytes=0;
  uint32_t skinActiveTriangles=0,skinMetadataTriangles=0;
  uint64_t skinSourceUploadBytes=0,skinOutputInitBytes=0,skinPoseUploadBytes=0,skinGpuBytes=0,skinOutputHandle=0;
  uint64_t skinBindHandle=0,skinIndexHandle=0;
  uint32_t skinBindVertices=0,skinBindIndices=0,skinAppendedSources=0;
  int32_t nativeTime = 0;
  int32_t nativeTimeFast = 0;
  float cameraOrigin[3]{};
};
// Event counters for profiled roots, including rejected/partial attempts. These
// are not GPU durations or allocation measurements. Requested extents describe
// the input before a copy; failed copies can have unknown partial work.
struct GpuAttemptStageProfile {
  uint64_t attempted=0,completed=0,failed=0,elapsedNs=0,failedNs=0,
           requestedRows=0,requestedBytes=0,completedRows=0,completedBytes=0;
};
struct GpuAttemptProfile {
  uint64_t recordAttempts=0,recordCompleted=0,recordRejected=0,
           recordRejectedAfterTimeline=0,recordRejectedNs=0,
           submitCommitted=0,submitPartial=0,submitInvalid=0;
  GpuAttemptStageProfile snapshotCopy,sceneSeal;
};
GpuAttemptProfile ReadGpuAttemptProfile();
void ResetGpuAttemptProfile();
GpuFrameInfo LastGpuFrame();
RootStamp LastUsableGpuSceneStamp() noexcept;
void ReportColdSetup(uint64_t serial);
// Optional immutable readback snapshot; recorded only in the currently pending
// command list and bounded by the caller. Never exposes a pooled response.
nvrhi::BufferHandle CopyPendingMaterialResponseForDiagnostic(nvrhi::ICommandList *,uint64_t maxBytes);
AdmissionError SubmitGpu(uint64_t, uint64_t submitMicroseconds=0);
void ResetGpuForWorldUnload();
void TrimCompletedUploadPools(nvrhi::ICommandList *cmd) noexcept;
void ReportCleanMemoryBreakdown(const char *phase) noexcept;
void ShutdownGpu();
uint64_t RetainedGpuPayload();
uint32_t RetainedGpuRoots();
void PollGpuRetirement();
uint64_t SubmittedGpuFrames();
uint32_t RetiredGpuMaterialVersions();
uint64_t ChargedGpuShadingBuffers(); // Allocation ledger, not version metadata.
uint64_t KnownGpuAllocationBytes();
} // namespace renderer_clean::connected
