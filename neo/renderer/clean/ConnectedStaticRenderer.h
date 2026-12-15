// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeAdmission.h"
#include <nvrhi/nvrhi.h>
struct renderView_s;
class idRenderWorldLocal;
class idRenderEntityLocal;
class idEntity;
namespace renderer_clean { struct NativeFrontendFrameTiming; class NativeFrontendViewBorrow96; }
namespace renderer_clean::connected {
bool Enabled();
const char* WorldScreenShaderDirectory();
void ToggleMaterialEditor(const idCmdArgs &);
bool MaterialEditorOpen();
void DrawMaterialEditor();
void PrepareMaterialOverrideProfile();
uint64_t MaterialOverrideRevision();
void RecordMaterialOverrideChanges(nvrhi::ICommandList *, nvrhi::IBuffer *, uint64_t since);
void SetVulkanPathTracingAvailable(bool available);
void RasterWorldRendered();

struct PtLightScales {
  float analytic = 1.f;
  float emissive = 1.f;
  float sky = 1.f;
  float emissiveMapContrast = 1.f;
  float screen = 1.f;

  bool operator==(const PtLightScales &other) const {
    return analytic == other.analytic && emissive == other.emissive && sky == other.sky &&
           emissiveMapContrast == other.emissiveMapContrast && screen == other.screen;
  }
};
const PtLightScales &CurrentPtLightScales();
float CurrentPtEmissiveViewGain();
void NoteDecalBindChanged(const idEntity &);
void NoteAreaDecalInputAlias() noexcept;
void ObserveUnifiedEntity(idRenderWorldLocal &, int slot, const idRenderEntityLocal *, int freedEntity = -1);
void NoteCompiledMoveableImpulse(int tick);
bool CanTryBorrowView96() noexcept;
void DeclineBorrowView96() noexcept;
bool TryBorrowNativeView96(NativeFrontendViewBorrow96 &);
void NoteBorrowFinish96(const NativeFrontendViewBorrow96 &) noexcept;
// Scheduling diagnostics only. No reason grants ownership or alters fallback.
enum class CaptureOverlapDecline99 : uint8_t {
  None,FpContext,Terminal,NoWorkers,Busy,Controller,Startup,Diagnostic,
  BackendSkipped,Device,NativeOwner,View,Selection,JobCapacity,PacketMissing,
  Preparation,GpuWarm,Exception,NativeCohort,NativeSetup,WorkerPreflight,
  RecordStage,Checkpoint,ContextMismatch,AcceptFailed,AbandonedDraft,FpFeedback107,Count
};
// Observed entry state only. These facts neither relax the FP guard nor change
// a thread's environment; distinct samples are bounded independently of roots.
struct CaptureFpSnapshot101 {
  uint64_t frame=0,generation=0,observations=0;
  uint32_t csr=0;uint16_t control=0,status=0;uint8_t tag=0,rejected=0;
  bool valid=false;
};
struct CaptureFpDiagnostics101 {
  uint64_t attempts=0,unrecordedAttempts=0;
  std::array<uint64_t,5> reasons{};
  std::array<CaptureFpSnapshot101,4> samples{};
  uint32_t count=0;
};
CaptureFpDiagnostics101 ReadCaptureFp101() noexcept;
struct CaptureOverlap99Summary {
  uint64_t calls=0,keyedAttempts=0,unkeyedCalls=0,duplicateCalls=0;
  uint64_t gpuReady=0,nativeEligible=0,workerStarted=0,recordStaged=0;
  uint64_t acceptedDrafts=0,abortedDrafts=0,fpFallbacks=0;
  std::array<uint64_t,static_cast<size_t>(CaptureOverlapDecline99::Count)> declines{};
};
CaptureOverlap99Summary ReadCaptureOverlap99() noexcept;
uint64_t ReadCaptureGpuDecline99(uint8_t reason) noexcept;
uint64_t ReadCaptureNativeDecline99(uint8_t reason) noexcept;
void NoteCaptureDecline99(CaptureOverlapDecline99,uint8_t detail=0,uint32_t entity=UINT32_MAX) noexcept;
void NoteCaptureNativeEligible99() noexcept;
void ReportCaptureOverlap99();
void ResetCaptureOverlap99() noexcept;
struct CaptureOverlap96Trace {
  uint64_t currentFrame=0,selectedFrame=0,generation=0,ownerThread=0,workerThread=0;
  uint64_t ownerBeginNs=0,recordBeginNs=0,recordEndNs=0,workerBeginNs=0,workerEndNs=0;
  uint64_t ownerEligibilityBeginNs=0,ownerEligibilityEndNs=0;
  uint64_t gpuWaitBeginNs=0,gpuWaitEndNs=0,gpuWaitNs=0,gpuGrantNs=0;
  uint64_t joinBeginNs=0,joinEndNs=0,consumeNs=0,submitSerial=0;
  bool workerStarted=false,recordStaged=false,accepted=false,fpFallback=false,aborted=false;
  bool workerFpRestored=false,ownerFpApplied=false;
  CaptureOverlapDecline99 firstDecline=CaptureOverlapDecline99::None;
  uint8_t gpuDecline=0,nativeDecline=0;
  uint32_t declineEntity=UINT32_MAX;
  CaptureFpSnapshot101 fpEntry;
  bool fpFeedbackLearned107=false,fpFeedbackSuppressed107=false;
  uint8_t fpFeedbackMissing107=0,fpFeedbackRemaining107=0;
};
CaptureOverlap96Trace LastCaptureOverlap96() noexcept;
// Optional finite-test observation of the actual job thread around RunOnWorker.
// The caller keeps this plain record alive until the existing synchronous join;
// only that job writes it, and the caller inspects it after the join. No callback
// or arbitrary FP environment is accepted by this diagnostic.
struct CaptureWorkerFpProbe106 {
  bool declineBeforeProducer=false;
  uint32_t calls=0;
  uint64_t workerThread=0;
  unsigned entryCsr=0,exitCsr=0;
  int entryErrno=0,exitErrno=0;
  unsigned originalHostCsr=0,restoredHostCsr=0;
  int originalHostErrno=0,restoredHostErrno=0;
  uint16_t entryControl=0,exitControl=0,entryStatus=0,exitStatus=0;
  uint8_t entryTag=0,exitTag=0;
  bool compared=false,matched=false,hostRestored=false;
};
static_assert(sizeof(CaptureWorkerFpProbe106)<=80,"Fixed caller-owned FP diagnostic; no scene/resource owners");
struct CaptureOverlap96Diagnostic {
  bool disable=false,waitForSky=false;
  // Finite isolated fault control: real execution succeeds, then its receipt
  // is withheld by an escaping exception. Ordinary callers leave this false.
  bool throwAfterRealExecute97=false;
  // Finite matched control only; bypasses both learning and optional suppression.
  bool disableFpFeedback107=false;
  CaptureWorkerFpProbe106 *workerFpProbe106=nullptr;
};
class CaptureOverlap96DiagnosticScope {
  const CaptureOverlap96Diagnostic *previous_;
public:
  explicit CaptureOverlap96DiagnosticScope(const CaptureOverlap96Diagnostic &) noexcept;
  ~CaptureOverlap96DiagnosticScope();
};
// Split only at the clean command, retaining the original frame prefix and
// timer queries. Final submission uses prefix, owned scene, then GUI/tone map.
bool SpliceCaptureOverlap96(nvrhi::CommandListHandle &);
uint64_t ExecuteCaptureBatch96(nvrhi::IDevice *,nvrhi::ICommandList *);
// true only at the foreground call site immediately after game-thread join.
void BeforeJoinedFrame(bool foregroundJoined = false);
NativeFrontendFrameTiming *JoinedFrameTiming();
// Called at the native RenderScene entry. Returns true only when this opt-in
// owner must block native rendering without a valid joined capture owner.
bool MarkView(idRenderWorldLocal &, const renderView_s *);
bool DiagnosticCutoutView(idRenderWorldLocal &, const renderView_s *, renderView_s &);
void WorldUnloading(idRenderWorldLocal *world = nullptr);
void TrimCompletedUploadPools(nvrhi::ICommandList *cmd) noexcept;
void Shutdown();
struct DisplayResult {
  nvrhi::TextureHandle hdr, receiver, identity;
  bool preparing = false; // Explicit bounded initial preparation, never a published scene.
  NativeCameraSnapshot camera;
  AdmissionError error;
  // Exact current publication buffers; diagnostic copies must be recorded in
  // this command list so its submission receipt covers those reads.
  nvrhi::BufferHandle currentLights, previousLights, lightRemap, sceneCounts;
  nvrhi::BufferHandle pathHistory, neeCandidates, muzzleDirectReadback;
  std::shared_ptr<const void> materialVersionOwner; // collectEvidence-only immutable material cohort lease.
  nvrhi::BufferHandle materialResponses, materialCoverage; // Exact diagnostic receipts.
  nvrhi::BufferHandle skyMaterialRecords;
  nvrhi::ITexture *materialPickSource = nullptr; // Only used during the recording call.
  nvrhi::TextureHandle primaryEmission; // Optional exact retained receiver evidence.
  nvrhi::BufferHandle emissionReplay,emissionGeometry,emissionDistribution,emissionLookup;
  nvrhi::BufferHandle sceneInstances, rigidHeaders;
  nvrhi::BufferHandle rigidExpandedVertices; // Optional evidence, not a new ABI.
  nvrhi::BufferHandle materialUvStatic,materialUvRigid,materialUvIndices,materialUvPools;
  nvrhi::BufferHandle skinOutput,skinLayout,skinHeaders,skinDispatch,skinJoints,skinPreviousJoints;
  uint32_t skinChildren=0,skinVertices=0;
  uint32_t sceneInstanceCount = 0, rigidHeaderCount = 0;
  uint32_t activeLights = 0, previousActiveLights = 0;
  // Optional diagnostic snapshot of the actual secondary consumer's published
  // layouts, bindings and constants. Fixed arrays add no frame allocation.
  std::array<nvrhi::BindingLayoutHandle,5> secondaryLayouts;
  std::array<nvrhi::BindingSetHandle,5> secondaryBindings;
  std::array<uint32_t,56> secondaryControls{};
};
DisplayResult Record(uint64_t frame, uint64_t generation, nvrhi::IDevice *, nvrhi::ICommandList *,
                     uint32_t width, uint32_t height);
void Submitted(uint64_t serial, uint64_t submitMicroseconds=0);
void DiagnosticOutput(nvrhi::IDevice *, nvrhi::ICommandList *,
                      nvrhi::ITexture *ldr);
void DiagnosticPresented();
void QueueComposedCapture(const idCmdArgs &);
void RecordComposedCapture(nvrhi::IDevice *,nvrhi::ICommandList *,nvrhi::ITexture *);
void ComposedCapturePresent(bool accepted);
void CancelComposedCapture();
// Scalar namespace/frame token; strong owners stay in the bounded handoff until
// their exact selected packet is consumed. Never regenerate an old token.
uint64_t FrameCommandGeneration(uint64_t frame);
void QueueCommand(uint64_t frame);
} // namespace renderer_clean::connected
