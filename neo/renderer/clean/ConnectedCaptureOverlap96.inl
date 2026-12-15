// SPDX-License-Identifier: GPL-3.0-or-later
// Included by ConnectedStaticRenderer.cpp in its namespace. All state and public
// orchestration stay on the original owner; only the issued View executes away.
namespace {
uint64_t OverlapNow96() noexcept {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}
struct OverlapFp96 {
  std::fenv_t environment{};unsigned csr=0;int error=0;bool valid=false;
  uint16_t control=0,status=0;uint8_t tag=0;
  static OverlapFp96 Read() noexcept {
    OverlapFp96 v;v.error=errno;v.valid=std::fegetenv(&v.environment)==0;
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    v.csr=_mm_getcsr();
    alignas(16) unsigned char raw[512];_fxsave64(raw);
    std::memcpy(&v.control,raw,2);std::memcpy(&v.status,raw+2,2);v.tag=raw[4];
#else
    v.valid=false;
#endif
    errno=v.error;return v;
  }
  bool Apply() const noexcept {
    const bool ok=valid && std::fesetenv(&environment)==0;
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    _mm_setcsr(csr);
#endif
    errno=error;return ok && Same(Read());
  }
  bool Same(const OverlapFp96 &v) const noexcept {
    return valid && v.valid && csr==v.csr && error==v.error && control==v.control && status==v.status && tag==v.tag &&
      !std::memcmp(&environment,&v.environment,sizeof(environment));
  }
  bool ControlsSupported106() const noexcept {
    const auto controls=csr&~63u;
    return controls==0x1f80u || controls==0x9fc0u;
  }
  bool Supported() const noexcept {return valid && control==0x027f && !status && !tag && ControlsSupported106();}
  uint8_t RejectedBits101() const noexcept {
    return uint8_t((!valid?1:0) | (control!=0x027f?2:0) | (status?4:0) |
        (tag?8:0) | (!ControlsSupported106()?16:0));
  }
};
struct PreserveOverlapFp96 {
  OverlapFp96 saved=OverlapFp96::Read();
  ~PreserveOverlapFp96(){
    errno=saved.error;
    if(saved.valid && !saved.Same(OverlapFp96::Read()) && !saved.Apply())std::terminate();
  }
};
struct CaptureBatchOwner96 {
  std::unique_ptr<WarmRecord96> transaction;
  nvrhi::DeviceHandle device;
  std::array<nvrhi::CommandListHandle,3> commands;
  uint64_t serial=0;bool attempted=false;
};
struct CaptureAttempt96 {
  std::unique_ptr<WarmRecord96> record;
  std::unique_ptr<CaptureBatchOwner96> batch;
  std::shared_ptr<const OwnedNativeRoot> preview;
  uint64_t current=0,selected=0,generation=0;uint32_t width=0,height=0;
  OverlapFp96 gpuEntry,gpuExit;bool effects=false;
};
CaptureAttempt96 captureAttempt96;
std::unique_ptr<CaptureBatchOwner96> captureBatch96;
CaptureBatchOwner96 *quarantinedBatch96=nullptr;
CaptureOverlap96Trace overlapTrace96;
struct CaptureOverlapDiagnostics99 {
  CaptureOverlap99Summary summary;
  CaptureFpDiagnostics101 fp;
  std::array<uint64_t,static_cast<size_t>(WarmRecordDecline::Count)> gpu{};
  std::array<uint64_t,static_cast<size_t>(NativeFrontendViewBorrow96::Decline99::Count)> native{};
  std::array<uint32_t,static_cast<size_t>(NativeFrontendViewBorrow96::Decline99::Count)> nativeFirstEntity{};
  uint64_t frame=0,generation=0;unsigned stages=0;bool observing=false;
} overlapDiagnostics99;
void NoteCaptureFpEntry101(const OverlapFp96 &entry) noexcept {
  auto &d=overlapDiagnostics99;
  CaptureFpSnapshot101 row;row.frame=overlapTrace96.currentFrame;row.generation=overlapTrace96.generation;
  row.observations=1;row.valid=entry.valid;row.csr=entry.csr;row.control=entry.control;
  row.status=entry.status;row.tag=entry.tag;row.rejected=entry.RejectedBits101();
  overlapTrace96.fpEntry=row;
  if(!d.observing || d.frame!=row.frame || d.generation!=row.generation)return;
  ++d.fp.attempts;
  for(size_t i=0;i<d.fp.reasons.size();++i)if(row.rejected&(uint8_t(1)<<i))++d.fp.reasons[i];
  for(uint32_t i=0;i<d.fp.count;++i) {
    auto &old=d.fp.samples[i];
    if(old.valid==row.valid && old.csr==row.csr && old.control==row.control &&
        old.status==row.status && old.tag==row.tag && old.rejected==row.rejected) {
      ++old.observations;return;
    }
  }
  if(d.fp.count<d.fp.samples.size())d.fp.samples[d.fp.count++]=row;
  else ++d.fp.unrecordedAttempts;
}
enum OverlapStage99 : unsigned { Eligible99=1,Worker99=2,Staged99=4,Accepted99=8,Aborted99=16,FpMiss99=32,GpuReady99=64 };
void NoteOverlapStage99(unsigned stage,uint64_t &counter) noexcept {
  auto &d=overlapDiagnostics99;
  if(d.observing && d.frame==overlapTrace96.currentFrame && !(d.stages&stage)) {d.stages|=stage;++counter;}
}
thread_local const CaptureOverlap96Diagnostic *overlapDiagnostic96=nullptr;
// Owner-thread scheduling evidence only. No resource/native pointer, replay,
// environment mutation or acceptance authority is stored here.
struct CaptureFpFeedbackKey107 {
  uint64_t generation=0,world=0,config=0,history=0;uint32_t controls=0;
  bool Valid() const noexcept {return generation && world && config && history;}
  bool operator==(const CaptureFpFeedbackKey107 &o) const noexcept {return generation==o.generation && world==o.world && config==o.config && history==o.history && controls==o.controls;}
};
struct CaptureFpFeedback107 {
  CaptureFpFeedbackKey107 key;uint64_t frame=0;uint32_t missing=0;uint8_t remaining=0;bool suppressed=false;
  void Clear() noexcept {*this={};}
  void Controls(uint32_t controls) noexcept {if(key.controls && key.controls!=controls)Clear();}
  bool Train(const CaptureFpFeedbackKey107 &k,uint64_t current,uint32_t raised) noexcept {
    if(!k.Valid() || k.controls!=0x9fc0u || !current || !(raised&0x10u) || (raised&~63u))return false;
    key=k;frame=current;missing=raised;remaining=3;suppressed=false;return true;
  }
  bool Suppress(const CaptureFpFeedbackKey107 &k,uint64_t current,uint32_t csr) noexcept {
    if(!(key==k)){Clear();key=k;}
    if(!k.Valid() || k.controls!=0x9fc0u || !current)return false;
    if(frame==current)return suppressed; // Same decision even after serial View raises the bits.
    frame=current;suppressed=false;
    if(remaining && (csr&missing)!=missing){--remaining;suppressed=true;}
    return suppressed;
  }
} captureFpFeedback107;
static_assert(sizeof(CaptureFpFeedback107)<=64,"Bounded scalar scheduling hint; no owned scene/resource bytes");
CaptureFpFeedbackKey107 FeedbackKey107(uint64_t generation,const RootStamp &stamp,uint32_t controls) noexcept {
  return {generation,stamp.world,stamp.config,stamp.history,controls};
}
bool FeedbackBypassed107() noexcept {return overlapDiagnostic96 && overlapDiagnostic96->disableFpFeedback107;}
void FeedbackTrace107(bool learned,bool suppressed) noexcept {
  overlapTrace96.fpFeedbackLearned107=learned;overlapTrace96.fpFeedbackSuppressed107=suppressed;
  overlapTrace96.fpFeedbackMissing107=uint8_t(captureFpFeedback107.missing);overlapTrace96.fpFeedbackRemaining107=captureFpFeedback107.remaining;
}
nvrhi::CommandListHandle overlapScene96,overlapPrefix96;
nvrhi::CommandListHandle overlapTail96;
std::array<nvrhi::CommandListHandle,2> overlapGuiCache96;
bool overlapBatchAttempted96=false;
idParallelJobList *captureJobs96=nullptr;
struct CaptureNativeViewJobInput106 {
  NativeFrontendViewBorrow96 *borrow=nullptr;
  CaptureWorkerFpProbe106 *probe=nullptr;
};
static_assert(sizeof(CaptureNativeViewJobInput106)==2*sizeof(void*),"Joined job packet borrows two bounded call-local records");
void CaptureNativeViewJob96(void *p) {
  auto &input=*static_cast<CaptureNativeViewJobInput106*>(p);
  if(!input.probe){input.borrow->RunOnWorker();return;}
  auto &probe=*input.probe;++probe.calls;
  const auto original=OverlapFp96::Read();
  probe.originalHostCsr=original.csr;probe.originalHostErrno=original.error;
  probe.workerThread=Sys_GetCurrentThreadID();
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
  // Never alter an inline main dispatch or a host whose x87 payload cannot be
  // transported. The fixed test seed is fully masked, round-down, DAZ-only,
  // with a preexisting divide-by-zero flag. It is deliberately unlike either
  // accepted producer control pattern and never supplied by an external mask.
  if(!idLib::IsMainThread() && original.valid && original.control==0x027f && !original.status && !original.tag) {
    struct RestoreHost {
      const OverlapFp96 &original;CaptureWorkerFpProbe106 &probe;
      ~RestoreHost() noexcept {
        const bool applied=original.Apply();
        const auto restored=OverlapFp96::Read();
        probe.restoredHostCsr=restored.csr;probe.restoredHostErrno=restored.error;
        probe.hostRestored=applied && original.Same(restored);
        if(!probe.hostRestored)std::terminate();
      }
    } restoreHost{original,probe};
    _mm_setcsr(0x3fc4u);errno=EDOM;
    const auto before=OverlapFp96::Read();
    if(probe.declineBeforeProducer) {
      NativeBoundaryObserver blocker;
      NativeBoundaryObserverScope scope(blocker);
      input.borrow->RunOnWorker();
    } else input.borrow->RunOnWorker();
    const auto after=OverlapFp96::Read();
    probe.entryCsr=before.csr;probe.exitCsr=after.csr;
    probe.entryErrno=before.error;probe.exitErrno=after.error;
    probe.entryControl=before.control;probe.exitControl=after.control;
    probe.entryStatus=before.status;probe.exitStatus=after.status;
    probe.entryTag=before.tag;probe.exitTag=after.tag;
    probe.compared=true;probe.matched=before.Same(after);
    return;
  }
#endif
  input.borrow->RunOnWorker();
}
REGISTER_PARALLEL_JOB(CaptureNativeViewJob96,"clean privately borrowed native View");
void AbortCaptureOverlap96() noexcept {
  PreserveOverlapFp96 preserve;
  if(captureAttempt96.record) {
    captureAttempt96.record->AbortNeverExecuted();captureAttempt96.record.reset();
    overlapTrace96.aborted=true;
    NoteOverlapStage99(Aborted99,overlapDiagnostics99.summary.abortedDrafts);
    NoteCaptureDecline99(CaptureOverlapDecline99::AbandonedDraft);
  }
  captureAttempt96.preview.reset();captureAttempt96.effects=false;
  captureAttempt96.batch.reset();
}
uint64_t QueueRetainedGpuPayload96() {return RetainedGpuPayload();}
bool AcceptCaptureOverlap96(uint64_t request,uint64_t selected,uint64_t generation,
    const std::shared_ptr<const OwnedNativeRoot> &root,nvrhi::IDevice *device,uint32_t width,uint32_t height,
    DisplayResult &result) {
  auto &a=captureAttempt96;
  if(!a.record || !a.batch)return false;
  const auto owner=OverlapFp96::Read();
    const bool matches=request==a.current && selected==a.selected && generation==a.generation &&
      width==a.width && height==a.height && device==a.batch->device && root==a.preview && a.effects &&
      !a.record->RequiresSerialFallback() && owner.Same(a.gpuEntry);
  if(!matches) {
    overlapTrace96.fpFallback=a.effects && !owner.Same(a.gpuEntry);
    if(overlapTrace96.fpFallback)NoteOverlapStage99(FpMiss99,overlapDiagnostics99.summary.fpFallbacks);
    // Newly raised UF is a risk hint, not a claim that opaque CRT fenv bytes
    // differ only in flags. All original Same/Apply and fallback rules remain.
    const auto raised=(owner.csr&~a.gpuEntry.csr)&63u;
    if(overlapTrace96.fpFallback && !FeedbackBypassed107() && owner.valid && a.gpuEntry.valid &&
        (owner.csr&~63u)==0x9fc0u && (a.gpuEntry.csr&~63u)==0x9fc0u && (raised&0x10u) &&
        !(a.gpuEntry.csr&~owner.csr&63u) && owner.error==a.gpuEntry.error && owner.control==a.gpuEntry.control &&
        owner.status==a.gpuEntry.status && owner.tag==a.gpuEntry.tag && request==a.current && selected==a.selected && generation==a.generation &&
        width==a.width && height==a.height && device==a.batch->device && root && root==a.preview && !a.record->RequiresSerialFallback()) {
      if(captureFpFeedback107.Train(FeedbackKey107(a.generation,root->snapshot.stamp,a.gpuEntry.csr&~63u),a.current,raised))FeedbackTrace107(true,false);
    }
    NoteCaptureDecline99(overlapTrace96.fpFallback?CaptureOverlapDecline99::ContextMismatch:CaptureOverlapDecline99::Checkpoint);
    AbortCaptureOverlap96();return false;
  }
  nvrhi::CommandListHandle segment;
  // Verify both context transports while the unexposed draft can still abort.
  if(!a.gpuExit.Apply() || !owner.Apply()) {
    AbortCaptureOverlap96();result.error=Error(AdmissionCode::InvalidEvaluation,
        "Deferred GPU context could not be verified");return true;
  }
  if(!a.record->Accept(root,result,segment)) {NoteCaptureDecline99(CaptureOverlapDecline99::AcceptFailed);AbortCaptureOverlap96();owner.Apply();return false;}
  a.batch->transaction=std::move(a.record);a.batch->commands[1]=segment;
  captureBatch96=std::move(a.batch);
  overlapScene96=std::move(segment);overlapPrefix96=nullptr;overlapBatchAttempted96=false;
  overlapTrace96.accepted=true;overlapTrace96.consumeNs=OverlapNow96();
  NoteOverlapStage99(Accepted99,overlapDiagnostics99.summary.acceptedDrafts);
  const auto effects=a.gpuExit;
  a.preview.reset();a.effects=false;
  if(!effects.Apply())std::terminate(); // Verified above before accepting the draft.
  return true;
}
} // namespace

CaptureOverlap96DiagnosticScope::CaptureOverlap96DiagnosticScope(
    const CaptureOverlap96Diagnostic &value) noexcept :previous_(overlapDiagnostic96) {overlapDiagnostic96=&value;}
CaptureOverlap96DiagnosticScope::~CaptureOverlap96DiagnosticScope(){overlapDiagnostic96=previous_;}
CaptureOverlap96Trace LastCaptureOverlap96() noexcept {return overlapTrace96;}
CaptureOverlap99Summary ReadCaptureOverlap99() noexcept {return overlapDiagnostics99.summary;}
CaptureFpDiagnostics101 ReadCaptureFp101() noexcept {return overlapDiagnostics99.fp;}
uint64_t ReadCaptureGpuDecline99(uint8_t reason) noexcept {
  return reason<overlapDiagnostics99.gpu.size()?overlapDiagnostics99.gpu[reason]:0;
}
uint64_t ReadCaptureNativeDecline99(uint8_t reason) noexcept {
  return reason<overlapDiagnostics99.native.size()?overlapDiagnostics99.native[reason]:0;
}
void NoteCaptureDecline99(CaptureOverlapDecline99 reason,uint8_t detail,uint32_t entity) noexcept {
  const auto index=static_cast<size_t>(reason);
  if(reason==CaptureOverlapDecline99::None || index>=static_cast<size_t>(CaptureOverlapDecline99::Count) ||
      overlapTrace96.firstDecline!=CaptureOverlapDecline99::None)return;
  overlapTrace96.firstDecline=reason;overlapTrace96.declineEntity=entity;
  if(reason==CaptureOverlapDecline99::GpuWarm)overlapTrace96.gpuDecline=detail;
  if(reason==CaptureOverlapDecline99::NativeCohort)overlapTrace96.nativeDecline=detail;
  auto &d=overlapDiagnostics99;
  if(!d.observing || d.frame!=overlapTrace96.currentFrame)return;
  ++d.summary.declines[index];
  if(reason==CaptureOverlapDecline99::GpuWarm && detail<d.gpu.size())++d.gpu[detail];
  if(reason==CaptureOverlapDecline99::NativeCohort && detail<d.native.size()) {
    if(!d.native[detail])d.nativeFirstEntity[detail]=entity;
    ++d.native[detail];
  }
}
void NoteCaptureNativeEligible99() noexcept {NoteOverlapStage99(Eligible99,overlapDiagnostics99.summary.nativeEligible);}
void ResetCaptureOverlap99() noexcept {overlapDiagnostics99={};overlapTrace96={};}
void ReportCaptureOverlap99() {
  const auto &d=overlapDiagnostics99;const auto &s=d.summary;
  common->Printf("  capture_overlap99 calls=%llu keyed_attempts=%llu unkeyed_calls=%llu duplicate_calls=%llu gpu_ready=%llu native_eligible=%llu worker_started=%llu record_staged=%llu draft_accepted=%llu draft_aborted=%llu fp_fallback=%llu storage_bytes=%llu; owner-side joined observations, draft acceptance is not a GPU receipt\n",
      s.calls,s.keyedAttempts,s.unkeyedCalls,s.duplicateCalls,s.gpuReady,s.nativeEligible,s.workerStarted,s.recordStaged,s.acceptedDrafts,s.abortedDrafts,s.fpFallbacks,uint64_t(sizeof(CaptureOverlapDiagnostics99)));
  static constexpr std::array<const char*,static_cast<size_t>(CaptureOverlapDecline99::Count)> names={
    "None","FpContext","Terminal","NoWorkers","Busy","Controller","Startup","Diagnostic","BackendSkipped","Device","NativeOwner","View","Selection","JobCapacity","PacketMissing","Preparation","GpuWarm","Exception","NativeCohort","NativeSetup","WorkerPreflight","RecordStage","Checkpoint","ContextMismatch","AcceptFailed","AbandonedDraft","FpFeedback107"};
  for(size_t i=1;i<s.declines.size();++i)common->Printf("  capture_overlap_decline reason=%s attempts=%llu\n",names[i],s.declines[i]);
  for(size_t i=1;i<d.gpu.size();++i)common->Printf("  capture_overlap_gpu_decline reason=%s attempts=%llu\n",WarmRecordDeclineName(static_cast<WarmRecordDecline>(i)),d.gpu[i]);
  static constexpr std::array<const char*,static_cast<size_t>(NativeFrontendViewBorrow96::Decline99::Count)> nativeNames={
    "None","Owner","EntityReferences","Gui","Source","ModelKind","Md5Context","Md5Owner","Md5Animator","RigidCallback","SurfaceMaterial","LightSound","LightMaterial","Exception"};
  for(size_t i=1;i<d.native.size();++i)common->Printf("  capture_overlap_native_decline reason=%s attempts=%llu first_entity=%u\n",nativeNames[i],d.native[i],d.nativeFirstEntity[i]);
  common->Printf("  capture_overlap_fp101 attempts=%llu context_samples=%u capacity=4 unrecorded_attempts=%llu; original entry snapshot, guard unchanged, rejection bits overlap\n",
      d.fp.attempts,d.fp.count,d.fp.unrecordedAttempts);
  static constexpr std::array<const char*,5> fpNames={"InvalidSnapshot","X87Control","X87Status","X87Tag","MxcsrControls"};
  for(size_t i=0;i<fpNames.size();++i)common->Printf("  capture_overlap_fp_reason name=%s attempts=%llu\n",fpNames[i],d.fp.reasons[i]);
  for(uint32_t i=0;i<d.fp.count;++i) {
    const auto &r=d.fp.samples[i];
    common->Printf("  capture_overlap_fp_context first_frame=%llu first_generation=%llu observations=%llu valid=%d rejected_bits=%u mxcsr=0x%08x x87_control=0x%04x x87_status=0x%04x x87_tag=0x%02x\n",
        r.frame,r.generation,r.observations,r.valid,r.rejected,r.csr,unsigned(r.control),unsigned(r.status),unsigned(r.tag));
  }
}
void NoteBorrowFinish96(const NativeFrontendViewBorrow96 &borrow) noexcept {
  const auto trace=borrow.Trace96();overlapTrace96.workerFpRestored=trace.workerFpRestored;
  overlapTrace96.ownerFpApplied=trace.ownerFpApplied;
  overlapTrace96.ownerEligibilityBeginNs=trace.ownerEligibilityBeginNs;
  overlapTrace96.ownerEligibilityEndNs=trace.ownerEligibilityEndNs;
}
void DeclineBorrowView96() noexcept {AbortCaptureOverlap96();}
bool CanTryBorrowView96() noexcept {
  PreserveOverlapFp96 preserve;
  auto &d=overlapDiagnostics99;bool duplicate=false;
  const bool diagnostic=overlapDiagnostic96 || (cvarSystem && cvarSystem->GetCVarBool("r_cleanCaptureProfile"));
  if(diagnostic) {
    ++d.summary.calls;
    const auto frame=controller?controller->Status().frame:0;const auto generation=frames.Generation();
    if(!frame) {
      ++d.summary.unkeyedCalls;d.observing=false;
      overlapTrace96={};overlapTrace96.generation=generation;
    } else if(d.frame==frame && d.generation==generation) {
      ++d.summary.duplicateCalls;duplicate=true;
      // This call is not a second keyed attempt. Keep the original draft's
      // later accept/abort observation, and do not label its trace Busy.
    }
    else {
      d.frame=frame;d.generation=generation;d.stages=0;d.observing=true;++d.summary.keyedAttempts;
      // A failed warm gate must not expose the preceding frame's positive trace.
      overlapTrace96={};overlapTrace96.currentFrame=frame;overlapTrace96.generation=generation;
      overlapTrace96.selectedFrame=frames.LastConsumed();
    }
  } else {
    d.observing=false;
    // The trace itself already exists in the ordinary path. A disabled summary
    // still must not lend a preceding positive trace to a new failed request.
    overlapTrace96={};overlapTrace96.currentFrame=controller?controller->Status().frame:0;
    overlapTrace96.generation=frames.Generation();overlapTrace96.selectedFrame=frames.LastConsumed();
  }
  auto decline=[duplicate](CaptureOverlapDecline99 reason){if(!duplicate)NoteCaptureDecline99(reason);return false;};
  try {
    captureFpFeedback107.Controls(preserve.saved.csr&~63u);
    if(!preserve.saved.Supported()) {
      if(!duplicate && overlapTrace96.firstDecline==CaptureOverlapDecline99::None)NoteCaptureFpEntry101(preserve.saved);
      return decline(CaptureOverlapDecline99::FpContext);
    }
    if(WarmRecord96::Terminal() || quarantinedBatch96)return decline(CaptureOverlapDecline99::Terminal);
    if(!parallelJobManager || parallelJobManager->GetNumProcessingUnits()<=1)return decline(CaptureOverlapDecline99::NoWorkers);
    if(captureAttempt96.record || captureBatch96 || overlapScene96)return decline(CaptureOverlapDecline99::Busy);
    if(!controller || !preparation || failure)return decline(CaptureOverlapDecline99::Controller);
    if(StartupPending() || resetRequested || coldPreparation)return decline(CaptureOverlapDecline99::Startup);
    if(r_cleanStaticEnpro.GetBool() || DiagnosticRawEvidence() || (overlapDiagnostic96 && overlapDiagnostic96->disable))return decline(CaptureOverlapDecline99::Diagnostic);
    if(cvarSystem->GetCVarBool("r_skipBackEnd"))return decline(CaptureOverlapDecline99::BackendSkipped);
    if(!deviceManager)return decline(CaptureOverlapDecline99::Device);
    if(!NativeFrontendHasSerialOwner())return decline(CaptureOverlapDecline99::NativeOwner);
    if(controller->Status().views!=1 || controller->Status().error)return decline(CaptureOverlapDecline99::View);
    if(!frames.LastConsumed())return decline(CaptureOverlapDecline99::Selection);
    if(!captureJobs96 && parallelJobManager->GetNumFreeJobLists()<=0)return decline(CaptureOverlapDecline99::JobCapacity);
    std::shared_ptr<const OwnedNativeRoot> root;
    const auto selected=frames.LastConsumed();
    if(!frames.Find(selected))return decline(CaptureOverlapDecline99::PacketMissing);
    if(!preparation->PeekNativeReady(selected,root))return decline(CaptureOverlapDecline99::Preparation);
    if(!FeedbackBypassed107() && captureFpFeedback107.Suppress(FeedbackKey107(frames.Generation(),root->snapshot.stamp,preserve.saved.csr&~63u),controller->Status().frame,preserve.saved.csr)) {
      FeedbackTrace107(false,true);return decline(CaptureOverlapDecline99::FpFeedback107);
    }
    const auto width=uint32_t(renderSystem->GetWidth()),height=uint32_t(renderSystem->GetHeight());
    WarmRecordDecline gpuDecline=WarmRecordDecline::None;
    auto record=WarmRecord96::Begin(root,deviceManager->GetDevice(),width,height,shaderDirectory,
        gpuBytes,rootSlots,config.assets.admission.allowOrdinaryEmission ?
        config.assets.admission.emission.combinedLights:uint32_t(config.assets.admission.maxNativeLights),gpuSceneVersions,&gpuDecline);
    if(!record){if(!duplicate)NoteCaptureDecline99(CaptureOverlapDecline99::GpuWarm,uint8_t(gpuDecline));return false;}
    auto batch=std::make_unique<CaptureBatchOwner96>();batch->device=deviceManager->GetDevice();
    captureAttempt96.batch=std::move(batch);
    captureAttempt96.record=std::move(record);captureAttempt96.preview=std::move(root);
    captureAttempt96.current=controller->Status().frame;captureAttempt96.selected=selected;
    captureAttempt96.generation=frames.Generation();captureAttempt96.width=width;captureAttempt96.height=height;
    NoteOverlapStage99(GpuReady99,d.summary.gpuReady);
    overlapTrace96.currentFrame=captureAttempt96.current;
    overlapTrace96.selectedFrame=selected;overlapTrace96.generation=frames.Generation();
    return true;
  }catch(...) {if(!duplicate)NoteCaptureDecline99(CaptureOverlapDecline99::Exception);AbortCaptureOverlap96();return false;}
}
bool TryBorrowNativeView96(NativeFrontendViewBorrow96 &borrow) {
  if(!captureAttempt96.record)return false;
  const auto seed=OverlapFp96::Read();
  idParallelJobList *jobs=nullptr;
  CaptureNativeViewJobInput106 jobInput106{&borrow,
      overlapDiagnostic96?overlapDiagnostic96->workerFpProbe106:nullptr};
  auto grantAndJoin=[&] {
    // Grant is unconditional and precedes the join even when recording failed.
    borrow.GrantGpuWindow();overlapTrace96.joinBeginNs=OverlapNow96();
    if(jobs){jobs->Wait();jobs=nullptr;}
    overlapTrace96.joinEndNs=OverlapNow96();
  };
  overlapTrace96.ownerBeginNs=OverlapNow96();overlapTrace96.ownerThread=Sys_GetCurrentThreadID();
  try {
    if(!captureJobs96)
      captureJobs96=parallelJobManager->AllocJobList(JOBLIST_UTILITY,JOBLIST_PRIORITY_HIGH,1,0,nullptr);
    jobs=captureJobs96;
    jobs->AddJob(CaptureNativeViewJob96,&jobInput106);
    jobs->Submit();
    if(overlapDiagnostic96 && overlapDiagnostic96->waitForSky) {
      const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(2);
      while(!jobs->TryWait() && !borrow.WaitingForGpu96() && std::chrono::steady_clock::now()<limit)
        std::this_thread::yield();
    }
    captureAttempt96.gpuEntry=OverlapFp96::Read();overlapTrace96.recordBeginNs=OverlapNow96();
    captureAttempt96.record->StageRecord();
    overlapTrace96.recordEndNs=OverlapNow96();captureAttempt96.gpuExit=OverlapFp96::Read();
    captureAttempt96.effects=captureAttempt96.gpuEntry.valid && captureAttempt96.gpuExit.valid;
    overlapTrace96.recordStaged=captureAttempt96.record->Staged();
  }catch(...) {captureAttempt96.effects=false;}
  grantAndJoin();
  const auto trace=borrow.Trace96();overlapTrace96.workerStarted=borrow.Started();
  overlapTrace96.workerThread=trace.workerThread;overlapTrace96.workerBeginNs=trace.workerBeginNs;
  overlapTrace96.workerEndNs=trace.workerEndNs;overlapTrace96.gpuWaitBeginNs=trace.gpu.waitBeginNs;
  overlapTrace96.gpuWaitEndNs=trace.gpu.waitEndNs;overlapTrace96.gpuWaitNs=trace.gpu.waitedNs;
  overlapTrace96.gpuGrantNs=trace.gpu.grantNs;
  const bool started=borrow.Started();
  if(started)NoteOverlapStage99(Worker99,overlapDiagnostics99.summary.workerStarted);
  if(overlapTrace96.recordStaged)NoteOverlapStage99(Staged99,overlapDiagnostics99.summary.recordStaged);
  if(!started)NoteCaptureDecline99(CaptureOverlapDecline99::WorkerPreflight);
  else if(!captureAttempt96.effects || captureAttempt96.record->RequiresSerialFallback())NoteCaptureDecline99(CaptureOverlapDecline99::RecordStage);
  if(!started || !captureAttempt96.effects || captureAttempt96.record->RequiresSerialFallback())
    AbortCaptureOverlap96();
  // FinishOnMain applies C's actual exit after protocol work has been removed.
  if(!seed.Apply())std::terminate();return started;
}

bool SpliceCaptureOverlap96(nvrhi::CommandListHandle &commands) {
  if(quarantinedBatch96)throw std::runtime_error("Owned scene backend has an unverified batch");
  if(!overlapScene96)return false;
  if(overlapPrefix96 || overlapBatchAttempted96 || !commands)
    throw std::runtime_error("Owned scene batch was spliced more than once");
  if(!captureBatch96 || commands->getDevice()!=captureBatch96->device ||
      overlapScene96->getDevice()!=captureBatch96->device)
    throw std::runtime_error("Owned scene batch requires its exact recording device");
  // A replaced caller stream may have terminally abandoned the tail handed
  // out previously. Such a list cannot be reopened. Only retain this cache
  // across continuation of one of its own returned streams; submitted/active
  // batch and queue owners keep their independent lifetime authority.
  if(commands!=overlapGuiCache96[0] && commands!=overlapGuiCache96[1])
    overlapGuiCache96={};
  auto &cache=overlapGuiCache96[overlapGuiCache96[0]==commands?1:0];
  if(!cache || cache->getDevice()!=commands->getDevice())
    cache=commands->getDevice()->createCommandList(commands->getDesc());
  auto tail=cache;
  if(!tail)throw std::runtime_error("Owned scene GUI tail allocation failed");
  commands->close();overlapPrefix96=commands;commands=std::move(tail);
  overlapTail96=commands;
  captureBatch96->commands[0]=overlapPrefix96;captureBatch96->commands[2]=commands;
  commands->open();return true;
}
uint64_t ExecuteCaptureBatch96(nvrhi::IDevice *device,nvrhi::ICommandList *tail) {
  if(quarantinedBatch96)throw std::runtime_error("Owned scene backend has an unverified batch");
  if(!overlapScene96) {
    if(captureBatch96)throw std::runtime_error("Owned scene batch awaits its submission acknowledgement");
    return NativeSkyExecute(device,tail);
  }
  if(!overlapPrefix96 || overlapTail96!=tail || overlapBatchAttempted96)
    throw std::runtime_error("Owned scene batch is incomplete");
  if(!captureBatch96 || device!=captureBatch96->device || tail->getDevice()!=device ||
      overlapPrefix96->getDevice()!=device || overlapScene96->getDevice()!=device)
    throw std::runtime_error("Owned scene submission requires its exact recording device");
  nvrhi::ICommandList *lists[]={overlapPrefix96,overlapScene96,tail};
  overlapBatchAttempted96=true;
  captureBatch96->attempted=true;
  const auto serial=NativeSkyExecuteBatch(device,lists,3);
  if(serial && overlapDiagnostic96 && overlapDiagnostic96->throwAfterRealExecute97)
    throw std::runtime_error("Isolated post-execute receipt-loss control");
  if(serial){captureBatch96->serial=serial;overlapTrace96.submitSerial=serial;overlapPrefix96=nullptr;overlapScene96=nullptr;overlapTail96=nullptr;overlapBatchAttempted96=false;}
  return serial;
}
namespace {
void CaptureBatchSubmitted96(uint64_t serial) noexcept {
  if(captureBatch96 && captureBatch96->serial==serial)captureBatch96.reset();
}
void CleanupCaptureOverlap96() noexcept {
  captureFpFeedback107.Clear();
  AbortCaptureOverlap96();
  if(captureJobs96){parallelJobManager->FreeJobList(captureJobs96);captureJobs96=nullptr;}
  if(captureBatch96) {
    bool safe=true;
    for(auto &commands:captureBatch96->commands)if(commands)try {
      if(!(captureBatch96->attempted?commands->abandonAfterIdle():commands->abandon()))safe=false;
    }catch(...){safe=false;}
    if(!safe) {
      // Preallocated before any recording. No destructor order may drop an
      // unverified command graph: its device and accepted pipeline live forever.
      if(quarantinedBatch96)std::terminate();
      quarantinedBatch96=captureBatch96.release();
    }else captureBatch96.reset();
    overlapScene96=nullptr;overlapPrefix96=nullptr;overlapTail96=nullptr;overlapBatchAttempted96=false;
  }
  for(auto &commands:overlapGuiCache96)commands=nullptr;
}
} // namespace
