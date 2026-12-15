// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "StaticWorldPrepare.h"
#include "NativeCohortShadow.h"
#include "PrivateOwnerLedger.h"
namespace renderer_clean::connected {
namespace private_detail { struct PreparationTestAccess; struct GpuFrameHandle; }
// Test-only scoped FP transport/fallback controls, never source authority.
struct MaterialUvWorkerDiagnostic {bool inheritOwnerFp=false,forceMetadataFpChange=false;};
class MaterialUvWorkerDiagnosticScope {
  const MaterialUvWorkerDiagnostic *previous_;
public:
  explicit MaterialUvWorkerDiagnosticScope(const MaterialUvWorkerDiagnostic &) noexcept;
  ~MaterialUvWorkerDiagnosticScope();
};
class PrivateGpuTransaction;
class PrivateFramePreparation;
struct PrivateWorkerTimings {
  uint64_t sourcePrepareUs=0,lightPrepareUs=0,coldJoinUs=0;
  bool sourceWorker=false,lightWorker=false,sourceReused=false;
};
class PrivatePreparedFrame final {
  friend class PrivateFramePreparation;
  friend class PrivateGpuTransaction;
  friend struct private_detail::PreparationTestAccess;
  friend struct private_detail::GpuFrameHandle;
  // Keep the ledger alive until after the graph is released.
  std::shared_ptr<PrivateOwnerLedger> ledger_;
  std::shared_ptr<const OwnedNativeRoot> nativeRoot_;
  NativeCameraSnapshot camera_{};
  std::shared_ptr<const PreparedStaticWorld> preparedStatic_;
  std::shared_ptr<StaticGpuPlan> plan_;
  std::shared_ptr<const SphereLightTable> lights_;
  PrivateWorkerTimings workerTimings_{};
  // Compatibility presentation accounting; the ledger remains the unique
  // retained-owner authority. No native root is copied to form this envelope.
  uint64_t frame_=0,ownedPayloadBytes_=0;
  PrivatePreparedFrame()=default;
public:
  PrivatePreparedFrame(const PrivatePreparedFrame&)=delete;
  PrivatePreparedFrame& operator=(const PrivatePreparedFrame&)=delete;
  uint64_t Frame() const noexcept {return frame_;}
  RootStamp Stamp() const noexcept {return nativeRoot_?nativeRoot_->snapshot.stamp:RootStamp{};}
  uint64_t LogicalBytes() const noexcept {return ledger_?ledger_->Inspect().totalBytes:0;}
};
enum class PrivateDispatch { NeverAccepted, Accepted, Uncertain };
enum class PrivatePreparationFault { None, RejectBeforeAccept, AcceptedUncertain, SourceFailure, LightFailure };
struct PrivateQueueResult {
  AdmissionError error;
  PrivateDispatch dispatch=PrivateDispatch::NeverAccepted;
};
struct PrivatePreparationProfile {
  uint64_t accepted=0,rejected=0,uncertain=0,completed=0,sourceCacheHits=0,sourceCacheMisses=0;
  // Stage-18 compatibility field: this was a logical object/capacity extent,
  // never physical copy traffic. The stage-19 private transport leaves it zero.
  uint64_t queueRootCopyBytes=0,importGeometryBytes=0,sourceUs=0,lightUs=0;
  // Actual native transport construction/copy events, separate from ledger
  // capacity. Small fixed camera and worker-timing overlays are not root copies.
  uint64_t queueNativeRootCopies=0,queueNativeObjectBytes=0,queueInstanceRowsCopied=0,
      queueProductRefsCopied=0,queueLightRowsCopied=0,queueNativeElementBytes=0;
  // Completed wrapper-object allocations, excluding shared control blocks.
  uint64_t preparationEnvelopeAllocations=0,preparationEnvelopeBytes=0;
  uint64_t lastSourceWorkBound=0,maxSourceWorkBound=0;
  // Newly charged source owners only: existing input/cache owners are deduped.
  // These are finalized retained capacities, not transient allocator peaks.
  uint64_t maxFinalizedNewOwnerBytes=0,maxFinalizedNewOwners=0;
};
// Strict offline exact-cohort experiment. The normal FramePreparation remains
// authoritative. Two fixed slots are accepted atomically for two FIFO lanes;
// Cancel drains/joins both lanes and is terminal. No native reads occur here.
// The caller serializes Queue, Take and Cancel; only the two internal lanes
// operate concurrently. OS thread stacks and runtime allocator headers are
// outside the explicitly configured logical payload budget.
class PrivateFramePreparation final {
  friend struct private_detail::PreparationTestAccess;
  static bool SameExactInput(const NativeCohortShadow::ExactFrame&,const PrivatePreparedFrame&) noexcept;
  struct State;
  std::unique_ptr<State> state_;
public:
  PrivateFramePreparation(uint64_t logicalLimit,uint64_t sourceWorkReservationBytes,uint32_t ownerSlotsPerJob=64);
  ~PrivateFramePreparation();
  PrivateFramePreparation(const PrivateFramePreparation&)=delete;
  PrivateFramePreparation& operator=(const PrivateFramePreparation&)=delete;
  bool Ready() const noexcept;
  PrivateQueueResult Queue(uint64_t,const NativeCohortShadow::ExactFrame&,StaticPrepareLimits,
      uint32_t width,uint32_t height,uint32_t gpuSlots=0,PrivatePreparationFault=PrivatePreparationFault::None);
  AdmissionError Take(uint64_t,bool coldStart,std::shared_ptr<const PrivatePreparedFrame>&);
  void Cancel();
  PrivateOwnerLedger::Snapshot LedgerSnapshot() const noexcept;
  PrivatePreparationProfile Profile() const;
};
namespace detail {
// The slot is known consumed and its old jobs joined before this helper is
// called. A failed construction must not strand the newly moved input there.
// Independent readers retain their own shared owners. The caller classifies
// the rejection and preserves the original exception.
template<class Factory>
void CopyQueuedRoot(std::shared_ptr<const OwnedNativeRoot> &input,
                    std::shared_ptr<OwnedNativeRoot> &output,Factory &&factory) {
  try { output=factory(*input); }
  catch (...) { input.reset();throw; }
}
} // namespace detail
enum class PreparationCapacityTerm : uint8_t { None, PreparedOwners, Plan, Input, Retained };
// Exact terms of the source worker's complete-owned, pre-light guard. These
// copied scalars retain no owners. Descendant-inclusive logical charges may
// overlap; pointer-equality flags and queue snapshots grant no deduction.
struct PreparationCapacityBreakdown {
  RootStamp stamp;
  PreparedStaticWorld::CertificatePreparation certificates; // Copied diagnostics only; no owner or admission credit.
  uint64_t ownedLimit=0,preparedBytes=0,basePreparedBytes=0,catalogueBytes=0,membershipBytes=0,
      rgbaRegistryBytes=0,oldRgbaPayloadBytes=0,oldRgbaCatalogueBytes=0,
      planBytes=0,inputBytes=0,retainedBytes=0,lightReservation=0,totalBytes=0,
      queueSourceBytes=0,queueSlotBytes=0,sourceOwnerBytesBefore=0,
      liveRgbaPayloads=0,oldRgbaCatalogues=0,catalogueBatches=0;
  bool measured=false,rejected=false,totalOverflow=false,catalogueIsBase=false,
      membershipIsBase=false,catalogueChanged=false,membershipChanged=false;
  PreparationCapacityTerm firstRejected=PreparationCapacityTerm::None;
};
struct FrameCapacityReport {
  PreparationCapacityBreakdown owned;
  SceneDemand scene;
  AdmissionError sceneError;
  Md5Demand md5;
  Md5BufferPlan buffers, minimumBuffers;
  StaticPrepareLimits::SkinCapacity allowed;
  uint64_t capturedPayloadBytes=0;
  AdmissionError bufferError, minimumBufferError;
};
// Finished worker attempts, harvested only after an existing join/poll succeeds.
// A not-ready poll is not a second terminal attempt.
struct PreparationAttemptProfile {
  uint64_t queued=0,queueRejected=0,notReadyPolls=0,accepted=0,rejected=0,
           discarded=0,cancelled=0,sourceUs=0,lightUs=0,
           rejectedSourceUs=0,rejectedLightUs=0,
           sourceFailures=0,lightFailures=0,postJoinCapacityFailures=0;
  NativeRootCopyStats queueCopies;
  uint64_t areaNs=0,areaRows=0,receiptRows=0,queueOwnerNs=0,takeOwnerNs=0,
           joinNs=0,sourceAreaOverlapNs=0,workerSpanNs=0,queueToWorkersNs=0;
  uint64_t instanceNs=0,sourceInstanceOverlapNs=0,instanceRows=0,
           instanceDeliveredRows=0,instanceBindNs=0,meshIndexNs=0;
};
// One joined attempt. Times use the same monotonic clock and actual executing
// thread IDs. No unfinished worker field is read on a NotReady poll.
struct PreparationExecutionTrace {
  uint64_t queueBeginNs=0,queueOwnerNs=0,sourceBeginNs=0,sourceEndNs=0,
      lightBeginNs=0,lightEndNs=0,areaBeginNs=0,areaEndNs=0,
      sourceThread=0,lightThread=0,areaThread=0,queueThread=0,takeThread=0,
      joinNs=0,takeOwnerNs=0,areaRows=0,receiptRows=0;
  uint64_t instanceBeginNs=0,instanceEndNs=0,instanceThread=0,instanceRows=0,
      instanceWorkspaceBytes=0,meshBeginNs=0,meshEndNs=0,meshCandidates=0,
      meshWorkspaceBytes=0,instanceBoundBytes=0,instanceDeliveredRows=0,instanceBindNs=0;
  uint64_t sourcePreludeEndNs=0,sourceFinishBeginNs=0,sourceFinishThread=0,
      uvMetadataBeginNs=0,uvMetadataEndNs=0,uvMetadataThread=0,
      uvBeginNs=0,uvEndNs=0,uvThread=0,uvParallel=0,uvDraftBytes=0,
      uvCopiedBytes=0,uvAllocatedPlanes=0,uvReusedPlanes=0,
      uvContextFallback=0,uvMetadataFpRestored=0,uvNumericFpRestored=0,
      uvOldOwnerBoundBytes=0,uvReservationUpperBytes=0;
  uint64_t uvPlanBeginNs=0,uvPlanEndNs=0,uvPlanThread=0,uvPlanFpRestored=0,uvSerialRestart=0,uvFinishFpRestored=0;
  std::array<uint64_t,2> uvLaneBeginNs{},uvLaneEndNs{},uvLaneThread{},uvLaneVertices{},uvLaneFpRestored{};
};
// The completed native Take owns the only root this recording route accepts.
// An empty or moved-from value grants nothing.
class NativeTakenFrame final {
  friend class FramePreparation;
  std::shared_ptr<const OwnedNativeRoot> root_;
public:
  NativeTakenFrame() = default;
  NativeTakenFrame(const NativeTakenFrame &) = delete;
  NativeTakenFrame &operator=(const NativeTakenFrame &) = delete;
  NativeTakenFrame(NativeTakenFrame &&) noexcept = default;
  NativeTakenFrame &operator=(NativeTakenFrame &&) noexcept = default;
  explicit operator bool() const noexcept { return bool(root_); }
  const OwnedNativeRoot *Get() const noexcept { return root_.get(); }
  std::shared_ptr<const OwnedNativeRoot> Release() && noexcept { return std::move(root_); }
};
class FramePreparation {
  struct State;
  std::unique_ptr<State> state_;

public:
  static constexpr const char *NotReadyReason =
      "Required one-frame preparation is not ready at publication";
  // Current-instance workers are integrated but default off: owner sealing
  // improves, while complete-path latency has not shown a repeatable gain.
  explicit FramePreparation(bool ownedAreaWorkers=true, bool currentInstanceWorkers=false,bool materialUvWorkers=true);
  ~FramePreparation();
  // Serialized owner configuration; affects only the next queued optional job.
  // Disabling always retains the complete public validation path.
  void SetOwnedAreaWorkers(bool enabled) noexcept;
  void SetCurrentInstanceWorkers(bool enabled) noexcept;
  void SetMaterialUvWorkers(bool enabled) noexcept;
  AdmissionError Queue(uint64_t frame, std::shared_ptr<const OwnedNativeRoot>,
                       StaticPrepareLimits, uint32_t width, uint32_t height,
                       uint64_t ownedLimit, uint64_t retainedBytes,
                       uint32_t gpuSlots=0);
  // Same admission and work as Queue. Native provenance is issued only inside
  // the bound controller's actual End callback; arbitrary/public inputs retain
  // the original path. This grants no budget or validation exemption.
  AdmissionError QueueNative(uint64_t frame, std::shared_ptr<const OwnedNativeRoot>,
                       StaticPrepareLimits, uint32_t width, uint32_t height,
                       uint64_t ownedLimit, uint64_t retainedBytes,
                       uint32_t gpuSlots=0);
  // Private connected-route preview. Never consumes/harvests, charges output,
  // creates receipts or changes the selected frame. Its lease must end before
  // the accounted slot is consumed/cancelled/reused.
  bool PeekNativeReady(uint64_t frame,
                       std::shared_ptr<const OwnedNativeRoot>&) const noexcept;
  // coldStart=true is reserved for finite diagnostic warmup, never a live
  // loading policy. Normal calls are nonblocking. Missing/late data
  // rejects that attempt; never returns a previous successful frame instead.
  AdmissionError Take(uint64_t frame, bool coldStart,
                      std::shared_ptr<const OwnedNativeRoot> &,
                      FrameCapacityReport *report=nullptr,
                      std::shared_ptr<const OwnedAreaPreparationReceipt> *area=nullptr,
                      PreparationExecutionTrace *trace=nullptr,
                      std::unique_ptr<SceneInstancePreparation> *instances=nullptr);
  AdmissionError Take(uint64_t frame, bool coldStart,
                      std::shared_ptr<const OwnedNativeRoot> &out,
                      FrameCapacityReport *report,
                      std::shared_ptr<const OwnedAreaPreparationReceipt> *area,
                      PreparationExecutionTrace *trace,
                      std::unique_ptr<SceneInstancePreparation> *instances,
                      NativeTakenFrame *native);
  // Separate bounded publication workspace domain, outside legacy root payload.
  // At most two queued reservations; returned sidecars/publications own theirs.
  uint64_t PublicationWorkspaceBoundBytes() const noexcept;
  uint64_t RetainedBytes() const;
  uint32_t RetainedRoots() const;
  const PreparationAttemptProfile &AttemptProfile() const;
  void ResetAttemptProfile();
  // Explicit same-world cold retry only: drop obsolete frame snapshots once
  // jobs have finished, retaining immutable source products for fresh capture.
  // Nonblocking; never supplies a captured frame or advances GPU history.
  bool DiscardCompletedFrames();
  void
  Cancel(); // Joined teardown only; drains jobs before releasing their data.
};
} // namespace renderer_clean::connected
