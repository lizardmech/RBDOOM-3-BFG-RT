// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include <chrono>
#include "NativeGameFrontend.h"
#include "NativeCohortShadow.h"
#include "NativeEntityLifecycleObserver.h"
#include "ConnectedStaticRenderer.h"
#include "../../d3xp/Game_local.h"
#include "../RenderCommon.h"
#include "NativeFrontendController.h"
#include "NativeSourceProvider.h"
#include "NativeBoundaryObserver.h"
#include "NativeAllocationAudit.h"
#include "NativeOwnedAreaDiagnostic.h"
#include "NativeOwnedInstanceDiagnostic.h"
#include "NativeSceneTraversalDiagnostic.h"
#include "ProviderAllocationAudit.h"
#include "../../idlib/ParallelJobList.h"
#include "../Model_gltf.h"
#include <atomic>
#include <cfenv>
#include <cerrno>
#include <cstring>
#include <thread>
#include <new>
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
#include <intrin.h>
#endif
extern idCVar com_smp;
static idCVar r_cleanCaptureProfile("r_cleanCaptureProfile","0",CVAR_RENDERER|CVAR_INIT|CVAR_BOOL,"Opt-in native capture counters and per-attempt geometry witness diagnostics");
namespace renderer_clean {
namespace {
NativeGameFrontend *active = nullptr;
thread_local uint64_t serialScope = 0, nextScope = 0;
thread_local const NativeFrontendViewBorrow96 *borrowedView96=nullptr;
std::atomic<bool> nativeViewBorrowed96{false};
bool Serial() {
  return serialScope && fileSystem && fileSystem->IsInitialized() && !com_smp.GetBool() &&
      (idLib::IsMainThread() ? !nativeViewBorrowed96.load(std::memory_order_acquire)
                            : borrowedView96 && nativeViewBorrowed96.load(std::memory_order_acquire));
}
struct BorrowFp96 {
  std::fenv_t environment{};unsigned mxcsr=0;int error=0;
  uint16_t x87Control=0,x87Status=0;uint8_t x87Tag=0;bool valid=false;
  static BorrowFp96 Read() noexcept {
    BorrowFp96 v;v.error=errno;v.valid=std::fegetenv(&v.environment)==0;
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    v.mxcsr=_mm_getcsr();alignas(16) unsigned char raw[512];_fxsave64(raw);
    std::memcpy(&v.x87Control,raw,2);std::memcpy(&v.x87Status,raw+2,2);
    v.x87Tag=raw[4];
#endif
    errno=v.error;return v;
  }
  bool Same(const BorrowFp96 &b) const noexcept {
    return valid && b.valid && mxcsr==b.mxcsr && error==b.error &&
        x87Control==b.x87Control && x87Status==b.x87Status && x87Tag==b.x87Tag &&
        !std::memcmp(&environment,&b.environment,sizeof(environment));
  }
  bool Apply() const noexcept {
    const bool ok=valid && std::fesetenv(&environment)==0;
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    _mm_setcsr(mxcsr);
#endif
    errno=error;return ok && Same(Read());
  }
  bool EmptyX87() const noexcept {return valid && x87Control==0x027fu && !x87Status && !x87Tag;}
  bool Supported() const noexcept {
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    // The worker installs this exact captured environment, not a normalized
    // default. Admit only the existing default and the renderer's paired
    // DAZ/FTZ policy; rounding, exception masks and x87 restrictions stay exact.
    const auto controls=mxcsr&~63u;
    return EmptyX87() && (controls==0x1f80u || controls==0x9fc0u);
#else
    return false;
#endif
  }
};
uint64_t BorrowNow96() noexcept {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}
bool BorrowScopesClear96() noexcept {
  return !image_lease_audit::Active() && !image_lease_audit::OwnedTrackingActive() &&
      !image_lease_audit::ProviderTrackingActive() &&
      !id_allocation_observer::activeCallbacks && !id_allocation_observer::noticeCallbacks &&
      !activeNativeAllocationAudit && !activeNativeBoundaryObserver &&
      !activeNativeEntityLifecycleObserver && !activeNativeSourceLifecycleObserver &&
      !activeNativeCaptureProfile && !activeNativeLightCaptureProfile &&
      !activeNativeDependencyEntityVisits && !activeNativeDependencyVertexSpans &&
      !activeNativeDependencyIndexSpans && !activeNativeDependencySnapshotBytes &&
      !activeNativeMaterialRegisterWords && !activeNativeMaterialValidationCalls &&
      !activeNativeGeometryWitnessDiagnostic && !activeNativeOwnedAreaDiagnostic &&
      !activeNativeOwnedInstanceDiagnostic && !activeNativeSceneTraversalDiagnostic;
}
} // namespace
bool NativeFrontendHasSerialOwner() { return Serial(); }
bool NativeFrontendHasBorrowedViewOwner96() {
  return !idLib::IsMainThread() && borrowedView96 && Serial();
}
uint64_t NativeFrontendSerialIdentity() noexcept { return Serial()?serialScope:0; }
NativeFrontendSerialScope::NativeFrontendSerialScope() {
  if (!serialScope && fileSystem && fileSystem->IsInitialized() &&
      idLib::IsMainThread() && !com_smp.GetBool() && nextScope != UINT64_MAX) {
    serialScope = ++nextScope;
    entered_ = true;
  }
}
NativeFrontendSerialScope::~NativeFrontendSerialScope() {
  if (entered_) {
    // Use the entered scope's raw TLS token, even if com_smp changed and the
    // public ownership query now returns zero. An unentered nested scope must
    // not revoke its caller's active shadow.
    NativeCohortShadow::EndSerialScope(serialScope);
    serialScope = 0;
  }
}
bool NativeGameFrontend::BorrowThreadScopesClear96() noexcept {
  return !NativeCohortShadow::active_ && BorrowScopesClear96();
}
bool NativeGameFrontend::CanBorrowView96(idRenderWorldLocal &world,const renderView_s *view) const {
  return idLib::IsMainThread() && Serial() && active==this && !busy_ && view &&
      membership_ && world_==&world && gameRenderWorld==&world &&
      world.cleanMembership==membership_.get() && !membership_->EntityMutationInProgress() &&
      retained_ && retained_->CpuVersion()!=0 && config_.retainedConstantRigid &&
      config_.deferPreparation && config_.assets.admission.maxNativeTableSamples &&
      config_.assets.admission.ValidNativeTableCapacity() && membership_->Assets() &&
      membership_->Sources() && membership_->Journal() &&
      membership_->Journal()->Status()==NativeJournalStatus::Ready &&
      parallelJobManager && parallelJobManager->GetNumProcessingUnits()>0 &&
      BorrowThreadScopesClear96();
}
void NativeGameFrontend::NoteOriginalMainPose97() noexcept {
  if(mainMd5CallbackReady97_ || !idLib::IsMainThread() || !Serial() || active!=this ||
      error_ || outcome_!=NativeFrontendOutcome::CapturedNoRender || !captured_ ||
      !retained_ || !retained_->Profile().includedPoseOwners)return;
  // A successful game-owned pose passed CaptureNativeSkinPose's exact native
  // callback check. That callback reached CreateFrame on main, whose local
  // r_showSkel construction precedes even its invalid-model early return.
  for(const auto &product:captured_->products)if(product && product->skinPose &&
      product->skinPose->gameOwner && product->skinPose->stamp==captured_->snapshot.stamp) {
    mainMd5CallbackReady97_=true;return;
  }
}
struct NativeFrontendViewBorrow96::State {
  NativeGameFrontend *frontend;idRenderWorldLocal *world;const renderView_s *view;
  const uint64_t serial;const std::thread::id owner=std::this_thread::get_id();
  std::shared_ptr<NativeChangeJournal> journal;
  BorrowFp96 seed,exit;
  NativeCaptureGpuWindow gpuWindow;
  std::atomic<unsigned> phase{0}; // issued, running, declined, completed
  std::atomic<bool> started{false};
  bool handled=false,workerRestored=false,ownerApplied=false,finished=false,restoreFailed=false;
  uint64_t eligibilityBeginNs=0,eligibilityEndNs=0;
  uint64_t beginNs=0,endNs=0,workerThread=0,ownerThread=Sys_GetCurrentThreadID();
  State(NativeGameFrontend &f,idRenderWorldLocal &w,const renderView_s *v,const BorrowFp96 &fp)
      :frontend(&f),world(&w),view(v),serial(serialScope),journal(f.membership_->journal_),seed(fp) {}
};
struct NativeFrontendViewBorrow96::DeclineInfo99 {
  Decline99 reason=Decline99::None;uint32_t entity=UINT32_MAX;
};
bool NativeFrontendViewBorrow96::Eligible96(const NativeGameFrontend &f,
    idRenderWorldLocal &world,const renderView_s *view,DeclineInfo99 *detail) {
  auto decline=[&](Decline99 reason,uint32_t entity=UINT32_MAX) {
    if(detail && detail->reason==Decline99::None){detail->reason=reason;detail->entity=entity;}
    return false;
  };
  if(!f.CanBorrowView96(world,view))return decline(Decline99::Owner);
  auto *provider=f.membership_->Sources();auto *assets=f.membership_->Assets();
  const auto cap=f.config_.assets.admission.maxNativeTableSamples;
  const idMaterial *last=nullptr;uint64_t lastVersion=0;bool lastReady=false;
  auto materialReady=[&](const idMaterial *m) {
    if(!m || DeclManagerMaterialIndex(m)<0)return false;
    const auto version=m->CleanMutationVersion();
    if(m==last && version==lastVersion)return lastReady;
    last=m;lastVersion=version;
    return lastReady=m->CleanMutationComplete() && m->GetState()==DS_PARSED &&
        !m->TestMaterialFlag(MF_DEFAULTED) && m->CleanHasArithmeticOrTableExpressions() &&
        m->CleanTablesReady(cap);
  };
  // Complete preflight, without omitting an entity to make the cohort eligible.
  // Unknown/excluded scene kinds retain the original owner View once.
  for(int slot=0;slot<world.CleanEntityDefCount();++slot)if(const auto *def=world.ReadCleanEntityDef(slot)) {
    const auto &e=def->ReadCleanParms();auto *model=e.hModel;
    if(e.callbackData || e.referenceShader || e.remoteRenderView || !model || !NativeSkinReady(e))return decline(Decline99::EntityReferences,uint32_t(slot));
    for(const auto *gui:e.gui)if(gui)return decline(Decline99::Gui,uint32_t(slot));
    if(!provider->ModelReady(model) || assets->SourceIndex(model)==assets->supported_.size())return decline(Decline99::Source,uint32_t(slot));
    const bool md5=NativeMd5Model(model);
    const bool known=typeid(*model)==typeid(idRenderModelStatic) ||
        typeid(*model)==typeid(idRenderModelGLTF);
    if((!known && !md5) || model->IsDefaultModel() || !model->IsLoaded())return decline(Decline99::ModelKind,uint32_t(slot));
    if(md5) {
      // No callback is issued here. Its original per-owner position, time
      // group, return value and failure prefix remain in CaptureNativeSkinPose.
      // The existing BFG utility worker has a 256 KiB stack. At <=512 joints,
      // CreateFrame/BlendAnim/GetInterpolatedFrame's nested variable buffers
      // use at most about 66 KiB (132 bytes/joint), leaving fixed-frame room.
      constexpr int MaxBorrowedPoseJoints97=512; // Optional cohort, not admission.
      if(!f.mainMd5CallbackReady97_ || e.callback!=idEntity::ModelCallback ||
         !f.config_.assets.admission.maxSkinJoints || e.numJoints<=0 ||
         e.numJoints>MaxBorrowedPoseJoints97 || uint64_t(e.numJoints)>f.config_.assets.admission.maxSkinJoints ||
         e.numJoints!=model->NumJoints() || !e.joints ||
         (reinterpret_cast<uintptr_t>(e.joints)&15u) || e.timeGroup<0 || e.timeGroup>1 ||
         (gameLocal.inCinematic && gameLocal.skipCinematic) ||
         g_debugAnim.GetInteger()!=-1 || r_showSkel.GetInteger()!=0)return decline(Decline99::Md5Context,uint32_t(slot));
      const int n=e.entityNum;
      if(n<0 || n>=MAX_GENTITIES || !gameLocal.entities[n] || gameLocal.spawnIds[n]<0 ||
         gameRenderWorld!=&world || def->world!=&world || def->index!=slot)return decline(Decline99::Md5Owner,uint32_t(slot));
      auto *owner=gameLocal.entities[n];
      if(!owner->IsType(idAnimatedEntity::Type))return decline(Decline99::Md5Owner,uint32_t(slot));
      // This is the sole nonnull in-tree GetAnimator implementation; qualify
      // it so preflight introduces no extra virtual producer dispatch.
      auto *animator=static_cast<idAnimatedEntity*>(owner)->idAnimatedEntity::GetAnimator();
      const auto *native=owner->idEntity::GetRenderEntity();
      if(!native || owner->idEntity::GetModelDefHandle()!=slot || native->hModel!=model ||
         native->callback!=idEntity::ModelCallback || native->joints!=e.joints ||
         native->numJoints!=e.numJoints || !animator || animator->GetEntity()!=owner ||
         !animator->ModelDef() || animator->ModelDef()->GetState()!=DS_PARSED ||
         animator->ModelHandle()!=model || animator->NumJoints()!=e.numJoints)return decline(Decline99::Md5Animator,uint32_t(slot));
      int count=0;idJointMat *palette=nullptr;animator->GetJoints(&count,&palette);
      if(count!=e.numJoints || palette!=e.joints)return decline(Decline99::Md5Animator,uint32_t(slot));
    } else if(e.callback || e.joints || e.numJoints || model->IsDynamicModel()!=DM_STATIC)return decline(Decline99::RigidCallback,uint32_t(slot));
    for(int ordinal=0;ordinal<NativeSurfaceCount(model);++ordinal) {
      const auto surface=NativeSurface(model,ordinal);
      const auto *material=surface?NativeEffectiveMaterial(e,surface.Shader()):nullptr;
      // Arithmetic/TABLE-only programs cannot inspect a dormant sound handle;
      // preserve the original native reference-input policy as an extra gate.
      if(!surface || !surface.Geometry() || !materialReady(material) ||
          NativeMaterialNeedsReferenceEvaluation(e,material))return decline(Decline99::SurfaceMaterial,uint32_t(slot));
    }
  }
  for(int slot=0;slot<world.lightDefs.Num();++slot)if(const auto *light=world.lightDefs[slot]) {
    if(light->parms.referenceSound)return decline(Decline99::LightSound,uint32_t(slot));
    if(!materialReady(light->lightShader))return decline(Decline99::LightMaterial,uint32_t(slot));
  }
  return true;
}
void NativeFrontendViewBorrow96::RunOnWorker() noexcept {
  auto &s=*state_;unsigned issued=0;
  if(!s.phase.compare_exchange_strong(issued,1,std::memory_order_acq_rel))return;
  const auto saved=BorrowFp96::Read();
  bool globalOwned=false,journalOwned=false,tlsOwned=false,fpInstalled=false;
  s.workerThread=Sys_GetCurrentThreadID();s.beginNs=BorrowNow96();
  auto cleanup=[&]() noexcept {
    if(journalOwned) {
      NativeChangeJournal::borrowedWriter96_=nullptr;
      s.journal->writerBorrowed96_.store(false,std::memory_order_release);
    }
    if(tlsOwned){borrowedView96=nullptr;serialScope=0;}
    if(globalOwned)nativeViewBorrowed96.store(false,std::memory_order_release);
    s.endNs=BorrowNow96();
    if(fpInstalled)s.workerRestored=saved.Apply();
    else {
      // Untouched/unsupported entry contexts are observed, never reinstalled.
      // Pre-install protocol is integer-only; preserve its caller's errno too.
      errno=saved.error;s.workerRestored=saved.Same(BorrowFp96::Read());
    }
    s.restoreFailed|=!s.workerRestored;
    s.phase.store(s.started.load(std::memory_order_relaxed)?3u:2u,std::memory_order_release);
  };
  // No native producer has run on any decline path. In particular an inline
  // zero-worker dispatch cannot adopt the main thread as its own borrower.
  if(idLib::IsMainThread() || std::this_thread::get_id()==s.owner || serialScope || borrowedView96 ||
     !saved.EmptyX87() || !s.seed.Supported() || !NativeGameFrontend::BorrowThreadScopesClear96() ||
     !s.journal || s.journal->writer_!=s.owner || s.journal->mutationDepth_ ||
     s.journal->status_.load(std::memory_order_acquire)!=NativeJournalStatus::Ready ||
     NativeChangeJournal::borrowedWriter96_) {cleanup();return;}
  bool idle=false;
  if(!nativeViewBorrowed96.compare_exchange_strong(idle,true,std::memory_order_acq_rel)) {cleanup();return;}
  globalOwned=true;idle=false;
  if(!s.journal->writerBorrowed96_.compare_exchange_strong(idle,true,std::memory_order_acq_rel)) {cleanup();return;}
  journalOwned=true;NativeChangeJournal::borrowedWriter96_=s.journal.get();
  serialScope=s.serial;borrowedView96=this;tlsOwned=true;
  // An attempted install may partially change the environment on failure.
  // Both snapshots passed the x87 gate before any such transport is attempted.
  fpInstalled=true;
  if(!s.seed.Apply()){cleanup();return;}
  {
    NativeCaptureGpuWindow::WorkerScope window(s.gpuWindow);
    if(!window.Entered()){cleanup();return;}
    s.started.store(true,std::memory_order_release);
    try {s.handled=s.frontend->View(*s.world,s.view);}
    catch(...) {
      s.frontend->busy_=false;
      s.frontend->Fail(AdmissionCode::InvalidEvaluation,"Borrowed native View terminated unexpectedly",
          "Reject this attempt after joining; never rerun a native producer");
      s.handled=true;
    }
    s.exit=BorrowFp96::Read();
  }
  cleanup();
}
bool NativeFrontendViewBorrow96::Started() const noexcept {return state_->started.load(std::memory_order_acquire);}
bool NativeFrontendViewBorrow96::WaitingForGpu96() const noexcept {
  try {return state_->gpuWindow.ReadTrace().waits!=0;}catch(...) {return false;}
}
bool NativeFrontendViewBorrow96::FinishOnMain() noexcept {
  auto &s=*state_;
  if(!idLib::IsMainThread() || std::this_thread::get_id()!=s.owner ||
      s.phase.load(std::memory_order_acquire)==1)std::terminate();
  if(s.finished)return s.handled;
  s.finished=true;
  if(!Started()) {
    s.ownerApplied=s.seed.Apply();
    if(!s.restoreFailed && s.ownerApplied)return false;
  } else s.ownerApplied=s.exit.valid && s.exit.EmptyX87() && s.exit.Apply();
  if(s.restoreFailed || !s.ownerApplied) {
    s.seed.Apply();s.frontend->busy_=false;
    s.frontend->Fail(AdmissionCode::InvalidEvaluation,"Native View ownership or FP restoration failed",
        "Reject after the actual join; never rerun a started producer");
    s.handled=true;
  }
  return s.handled;
}
void NativeFrontendViewBorrow96::GrantGpuWindow() {state_->gpuWindow.Grant();}
NativeFrontendViewBorrow96::Execution96 NativeFrontendViewBorrow96::Trace96() const noexcept {
  const auto &s=*state_;Execution96 out;
  const auto phase=s.phase.load(std::memory_order_acquire);
  // Waiting diagnostics use the separately locked accessor above. This method
  // is post-join only; do not inspect in-flight plain worker fields.
  if(phase==1)return out;
  out.ownerEligibilityBeginNs=s.eligibilityBeginNs;out.ownerEligibilityEndNs=s.eligibilityEndNs;
  out.workerBeginNs=s.beginNs;out.workerEndNs=s.endNs;out.workerThread=s.workerThread;out.ownerThread=s.ownerThread;
  out.started=Started();out.workerFpRestored=s.workerRestored;out.ownerFpApplied=s.ownerApplied;
  out.declined=phase==2;
  try {out.gpu=s.gpuWindow.ReadTrace();}catch(...){}
  return out;
}
uint64_t NativeFrontendViewBorrow96::WorkspaceBytes96() noexcept {return sizeof(State)+sizeof(NativeFrontendViewBorrow96);}
AdmissionError NativeGameFrontend::Fail(AdmissionCode code, const char *why,
                                        const char *action) {
  captured_.reset();
  captureScope_ = 0;
  error_ = {
      code,  membership_ ? membership_->CurrentStamp(attempt_) : RootStamp{},
      {},    0,
      0,     why,
      action};
  outcome_ = NativeFrontendOutcome::Rejected;
  return error_;
}
NativeGameFrontend::~NativeGameFrontend() { Deactivate(); }
void NativeGameFrontend::Deactivate() {
  mainMd5CallbackReady97_=false;
  if(active==this)NativeCohortShadow::StartFrontendAttempt();
  captured_.reset();
  preparedStatic_.reset();
  retained_.reset();
  membership_.reset();
  selection_ = {};
  world_ = nullptr;
  if (active == this)
    active = nullptr;
  error_ = {};
  outcome_ = NativeFrontendOutcome::Disabled;
  captureScope_ = 0;
  capacity_ = {};
}
void NativeGameFrontend::Unload() {
  mainMd5CallbackReady97_=false;
  NativeCohortShadow::StartFrontendAttempt();
  Fail(
      AdmissionCode::InvalidRoot, "Native level ownership was revoked",
      "Explicitly register/preload the next complete level with a newer epoch");
  NativeControllerRevoked(*this);
  preparedStatic_.reset();
  retained_.reset();
  membership_
      .reset(); // Detach source consumers before native owners are freed.
  selection_ = {};
  world_ = nullptr;
  capacity_ = {};
}
AdmissionError NativeGameFrontend::Activate(
    idRenderWorldLocal *world, const NativeFrontendConfig &cfg,
    const SupportedNativeSource *sources, uint64_t count) {
  if (!Serial())
    return Fail(
        AdmissionCode::InvalidRoot, "No foreground serial frontend lease",
        "Join game work and activate inside the serial com_smp=0 scope");
  if (active && active != this)
    return Fail(AdmissionCode::CapacityExhausted,
                "Another frontend owns capture",
                "Deactivate the existing owner first");
  if (!NativeControllerAllowsFrontend(*this))
    return Fail(AdmissionCode::CapacityExhausted,
                "A different controller owns the frontend boundary",
                "Unbind that controller before standalone activation");
  active = this;
  mainMd5CallbackReady97_=false;
  captured_.reset();
  preparedStatic_.reset();
  retained_.reset();
  membership_.reset();
  selection_ = {};
  world_ = nullptr;
  capacity_ = {};
  if (!world || gameRenderWorld != world)
    return Fail(
        AdmissionCode::InvalidRoot, "No current native loaded game world",
        "Supply the current loaded game world; do not render a stale level");
  if (!renderModelManager || !globalImages)
    return Fail(AdmissionCode::SourceRevisionUnready,
                "Native source service owners are unavailable",
                "Attach only while the existing native services are running");
  if (!cfg.nativeSlots || !cfg.epoch || cfg.epoch <= lastEpoch_ ||
      !cfg.config || !cfg.history || !cfg.ownerCapacity ||
      !cfg.portal.areaCapacity || !cfg.portal.adjacencyCapacity ||
      !cfg.portal.scratchBytes)
    return Fail(
        AdmissionCode::CapacityUnconfigured,
        "Explicit new epoch and complete frontend capacities are required",
        "Supply all typed limits; never reuse a previous level epoch");
  if (cfg.corePreview && cfg.filteredStaticDiagnostic)
    return Fail(AdmissionCode::InvalidRoot,
                "Core preview and finite diagnostic modes are exclusive",
                "Select one explicit content policy");
  if (cfg.retainedConstantRigid &&
      (!cfg.retained.journalMetadataBytes || !cfg.retained.metadataBytes ||
       !cfg.retained.logicalBytes || !cfg.retained.maxVersions))
    return Fail(AdmissionCode::CapacityUnconfigured,
                "Explicit retained journal, metadata, byte and version capacities are required",
                "Supply every retained scene limit before activation");
  if (cfg.retainedConstantRigid && cfg.incrementalRigidOwners &&
      (!cfg.deferPreparation || !cfg.staticLimits.rigidArena.Enabled()))
    return Fail(AdmissionCode::UnsupportedEntity,
                "Retained source preparation requires joined deferred preparation and explicit rigid arena capacities",
                "Supply the existing bounded append pipeline before retained source preparation");
  if (cfg.prepareStatic &&
      (!cfg.staticLimits.members || !cfg.staticLimits.vertices ||
       !cfg.staticLimits.indices || !cfg.staticLimits.surfaces ||
       !cfg.staticLimits.materials || !cfg.staticLimits.textures ||
       !cfg.staticLimits.imagePixels || !cfg.staticLimits.payloadBytes))
    return Fail(AdmissionCode::CapacityUnconfigured,
                "Explicit static preparation capacities are required",
                "Supply every static preparation limit; no production defaults "
                "are selected");
  try {
    config_ = cfg;
    auto m = std::make_unique<NativeWorldMembership>(cfg.nativeSlots);
    m->SetFilteredStaticDiagnostic(cfg.filteredStaticDiagnostic || cfg.corePreview,
                                     cfg.corePreview);
    auto status =
        m->AttachLoadedGameWorld(*world, cfg.epoch, cfg.config, cfg.history,
                                 cfg.ownerCapacity, cfg.portal.areaCapacity);
    if (status) {
      error_ = status;
      outcome_ = NativeFrontendOutcome::Rejected;
      return status;
    }
    lastEpoch_ = cfg.epoch;
    status = m->AttachAssetServices(*renderModelManager, *globalImages, sources,
                                    count, cfg.assets);
    if (status) {
      error_ = status;
      outcome_ = NativeFrontendOutcome::Rejected;
      return status;
    }
    NativeFrontendSelectionProfile selection;
    selection.requested = cfg.retainedConstantRigid
        ? NativeFrontendCaptureRoute::Retained : NativeFrontendCaptureRoute::Reference;
    selection.selected = selection.requested;
    selection.retainedMinLiveEntities = cfg.retainedMinLiveEntities;
    if (cfg.retainedConstantRigid && cfg.retainedMinLiveEntities) {
      if (!NativeRetainedScene::ConfigurationSupported(cfg))
        return Fail(AdmissionCode::UnsupportedEntity,
                    "Requested retained policy is outside the supported complete scene domain",
                    "Use the supported retained policy before selecting an activation route");
      const auto required = NativeChangeJournal::RequiredMetadataBytes(cfg.nativeSlots);
      if (!required || cfg.retained.journalMetadataBytes < required) {
        error_ = {AdmissionCode::CapacityExceeded, m->CurrentStamp(0), {},
                  required, cfg.retained.journalMetadataBytes,
                  "Complete journal metadata exceeds explicit budget",
                  "Supply the requested retained journal metadata capacity before route selection"};
        outcome_ = NativeFrontendOutcome::Rejected;
        return error_;
      }
      // No native producer or model/material dereference participates in this
      // activation-only choice. Holes count as visits, never as live entities.
      for (int slot=0;slot<world->CleanEntityDefCount();++slot) {
        const auto *entity=world->ReadCleanEntityDef(slot);
        ++selection.visitedSlots;
        if (entity) ++selection.liveEntities;
      }
      if (selection.liveEntities < cfg.retainedMinLiveEntities)
        selection.selected = NativeFrontendCaptureRoute::Reference;
    }
    config_.retainedConstantRigid = selection.selected == NativeFrontendCaptureRoute::Retained;
    if(config_.retainedConstantRigid) {
      status=m->EnableJournal(cfg.retained.journalMetadataBytes);
      if(status) {error_=status;outcome_=NativeFrontendOutcome::Rejected;return status;}
      retained_=std::make_unique<NativeRetainedScene>();
    }
    membership_ = std::move(m);
    world_ = world;
    Fail(
        AdmissionCode::SourceRevisionUnready,
        "Registered sources require explicit preparation and root capacity",
        "Preload the admitted sources and supply capture capacity before View");
    selection_ = selection; // Commit only this successful activation's route.
    return {}; // Registration succeeded; no render-ready state is implied.
  } catch (const std::bad_alloc &) {
    return Fail(
        AdmissionCode::AllocationExhausted, "Frontend metadata unavailable",
        "Provide explicit capacity; no retry or partial root is published");
  }
}
AdmissionError NativeGameFrontend::Preload(uint32_t source) {
  if (!Serial() || active != this || !membership_ || !world_ ||
      gameRenderWorld != world_ || busy_)
    return Fail(AdmissionCode::InvalidRoot, "No current serial source owner",
                "Prepare only inside the current serial level ownership scope");
  captured_.reset();
  auto status = membership_->Assets()->Preload(source);
  if (status) {
    error_ = status;
    captureScope_ = 0;
    outcome_ = NativeFrontendOutcome::Rejected;
  } else
    Fail(AdmissionCode::SourceRevisionUnready,
         "Preparation completed; no current view has been captured",
         "Request a complete current view with explicit capture capacity");
  return status;
}
AdmissionError
NativeGameFrontend::SetCaptureCapacity(NativeAssetCaptureCapacity c) {
  if (!Serial() || active != this || busy_)
    return Fail(AdmissionCode::InvalidRoot, "No serial capture capacity owner",
                "Set explicit accounting inside the serial frontend scope");
  capacity_ = c;
  Fail(AdmissionCode::SourceRevisionUnready,
       "Capacity updated; a fresh current view is required",
       "Capture the next complete current view; no prior root is reused");
  return {};
}
bool NativeGameFrontend::View(idRenderWorldLocal &world,
                              const renderView_s *view) {
  NativeCohortShadow::FrontendLease shadowAttempt;
  captured_.reset(); // A rejected/new attempt never exposes an older root.
  captureScope_ = 0;
  const bool profiling = r_cleanCaptureProfile.GetBool();
  lastAttemptProfile_.capture.enabled = false;
  lastAttemptProfile_.retainedCaptureEntered = false;
  lastAttemptProfile_.geometryWitness = {};
  lastAttemptProfile_.registrationCoverage117Enabled=profiling;
  if(profiling)lastAttemptProfile_.registrationCoverage117 = {};
  NativeCaptureProfile captureProfile;
  const auto attemptStart = profiling ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
  struct FinalizeAttempt {
    bool enabled; NativeFrontendAttemptProfile &profile; const NativeCaptureProfile &capture;
    const AdmissionError &error;
    std::chrono::steady_clock::time_point start;
    ~FinalizeAttempt() {
      if (!enabled) return;
      profile.capture = capture;
      profile.result = error.code;
      profile.elapsedUs = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now()-start).count());
    }
  } finalize{profiling,lastAttemptProfile_,captureProfile,error_,attemptStart};
  NativeCaptureProfileScope profileScope(profiling?&captureProfile:nullptr);
  NativeGeometryWitnessDiagnosticScope witnessScope(profiling?&lastAttemptProfile_.geometryWitness:nullptr);
  NativeRegistrationCoverageScope117 registrationScope117(profiling?&lastAttemptProfile_.registrationCoverage117:nullptr);
  if (attempt_ == UINT64_MAX) {
    Fail(AdmissionCode::CapacityExhausted,
         "Frontend attempt identity exhausted",
         "Create a new owner and explicit level identity");
    return true;
  }
  ++attempt_;
  if (!Serial() || busy_) {
    Fail(AdmissionCode::InvalidRoot,
         "Capture requires uninterrupted foreground ownership",
         "Use com_smp=0 serial RunGameAndDraw; no concurrent or reentrant "
         "capture");
    return true;
  }
  if (!membership_ || world_ != &world || gameRenderWorld != &world || !view) {
    Fail(AdmissionCode::InvalidRoot, "Current loaded world/view is unavailable",
         "Register the complete current level and provide its actual view");
    return true;
  }
  if (membership_->EntityMutationInProgress()) {
    Fail(AdmissionCode::InvalidRoot, "Native entity mutation is incomplete",
         "Capture after the native mutation completes");
    return true;
  }
  // Validate before invoking native BSP queries, not just during admission.
  for (unsigned i = 0; i < 3; ++i)
    if (!std::isfinite(view->vieworg[i])) {
      Fail(AdmissionCode::InvalidEvaluation, "Non-finite current view origin",
           "Supply the actual finite current native view");
      return true;
    }
  const auto captureStart = std::chrono::steady_clock::now();
  busy_ = true;
  auto portal = config_.portal;
  portal.stamp = membership_->CurrentStamp(attempt_);
  portal.viewArea = world.PointInArea(view->vieworg);
  for (unsigned i = 0; i < 3; ++i)
    portal.initialViewOrigin[i] = view->vieworg[i];
  try {
    error_={};
    if(config_.incrementalRigidOwners && config_.retainedConstantRigid && retained_) {
      if(profiling)++captureProfile.retainedPreparationGuardCalls;
      error_=retained_->ValidateBeforePreparation(world,*membership_,config_);
      if(error_) {
        error_.root=membership_->CurrentStamp(attempt_);
        if(profiling)++captureProfile.retainedPreparationGuardFailures;
      }
    }
    if (config_.incrementalRigidOwners) {
      if(!error_)error_ = config_.retainedConstantRigid && retained_ ?
          retained_->PrepareNewRigidOwners(world,*membership_,config_) :
          membership_->Assets()->PrepareNewRigidOwners();
      if(error_)error_.root=membership_->CurrentStamp(attempt_);
    }
    // This joined game-world entry is the root RenderScene seam. Native
    // mirror/portal subviews use R_RenderView and never enter this owner.
    auto rootCapacity=capacity_;rootCapacity.rootView=true;
    if (!error_) {
      if(config_.retainedConstantRigid && retained_) {
        if(profiling)lastAttemptProfile_.retainedCaptureEntered=true;
        error_=retained_->Capture(world,*membership_,config_,attempt_,*view,
            rootCapacity,config_.ownerCapacity,captured_,&portal);
      }
      else error_ = membership_->CaptureGameAssets(
          attempt_, *view, rootCapacity, config_.ownerCapacity, captured_, &portal);
    }
    if (!error_ && config_.prepareStatic) {
      bool cameraValid = std::isfinite(view->fov_x) &&
                         std::isfinite(view->fov_y) && view->fov_x > 0 &&
                         view->fov_x < 179 && view->fov_y > 0 &&
                         view->fov_y < 179;
      for (unsigned a = 0; a < 3; ++a)
        for (unsigned other = 0; other < 3; ++other) {
          float dot = 0;
          for (unsigned component = 0; component < 3; ++component)
            dot +=
                view->viewaxis[a][component] * view->viewaxis[other][component];
          cameraValid &= std::isfinite(dot) &&
                         std::abs(dot - (a == other ? 1.0f : 0.0f)) < 1e-4f;
        }
      if (!cameraValid) {
        error_ = {AdmissionCode::InvalidEvaluation,
                  captured_->snapshot.stamp,
                  {},
                  0,
                  0,
                  "Current native camera FOV/axes are invalid",
                  "Supply the actual current finite native view; no fixed "
                  "fixture camera"};
        captured_.reset();
        busy_ = false;
        outcome_ = NativeFrontendOutcome::Rejected;
        return true;
      }
      std::shared_ptr<const PreparedStaticWorld> prepared = preparedStatic_;
      if (config_.deferPreparation) prepared.reset();
      if (!config_.deferPreparation && (!prepared || !StaticPreparationMatches(*captured_, *prepared)))
        error_ = PrepareStaticWorld(*captured_, config_.staticLimits, prepared);
      if (!error_) {
        const uint64_t owned = captured_->ownedPayloadBytes;
        const auto limit = config_.assets.admission.ownedPayloadLimitBytes;
        if (owned > limit ||
            capacity_.retainedOwnedPayloadBytes > limit - owned ||
            (prepared ? prepared->ownedPayloadBytes : 0) >
                limit - owned - capacity_.retainedOwnedPayloadBytes)
          error_ = {
              AdmissionCode::CapacityExceeded,
              captured_->snapshot.stamp,
              {},
              prepared ? prepared->ownedPayloadBytes : 0,
              limit,
              "Capture plus static preparation exceeds explicit owned capacity",
              "Include prepared data and externally retained roots in caller "
              "accounting"};
        else {
          const auto copyStart=captureProfile.enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
          auto complete = CloneOwnedNativeRoot(captured_);
          if(captureProfile.enabled)RecordNativeRootCopy(captureProfile,NativeRootCopyPhase::Frontend,*captured_,
            uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-copyStart).count()));
          complete->timings.captureUs = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-captureStart).count());
          complete->timings.captureProfile=captureProfile;
          auto &camera = complete->camera;
          camera.valid = true;
          camera.fovX = view->fov_x;
          camera.fovY = view->fov_y;
          camera.cramZNear = view->cramZNear;
          camera.flipProjection = view->flipProjection;
          camera.viewId = view->viewID;
          camera.scriptCamera = view->scriptCamera;
          camera.scriptPlayback = view->scriptPlayback;
          camera.scriptSegment = view->scriptSegment;
          camera.eye = view->viewEyeBuffer;
          camera.flags = view->rdflags;
          camera.stereoSeparation = view->stereoScreenSeparation;
          for (unsigned i = 0; i < 3; ++i) {
            camera.origin[i] = view->vieworg[i];
            for (unsigned j = 0; j < 3; ++j)
              camera.axes[i][j] = view->viewaxis[i][j];
          }
          camera.time[0] = view->time[0];
          camera.time[1] = view->time[1];
          complete->preparedStatic = prepared;
          complete->ownedPayloadBytes += prepared ? prepared->ownedPayloadBytes : 0;
          NativeCohortShadow::FinishFrontend(*complete);
          captured_ = std::move(complete);
          preparedStatic_ = std::move(prepared);
        }
      }
      if (error_)
        captured_.reset();
    }
  } catch (const std::bad_alloc &) {
    busy_ = false;
    Fail(AdmissionCode::AllocationExhausted,
         "Complete capture allocation unavailable",
         "Provide explicit owned capacity; no partial root or automatic retry");
    return true;
  }
  busy_ = false;
  outcome_ = error_ ? NativeFrontendOutcome::Rejected
                    : NativeFrontendOutcome::CapturedNoRender;
  captureScope_ = error_ ? 0 : serialScope;
  NoteOriginalMainPose97();
  return true; // Capture-only also never invokes the native renderer.
}
std::shared_ptr<const OwnedNativeRoot> NativeGameFrontend::TakeCaptured() {
  if (outcome_ != NativeFrontendOutcome::CapturedNoRender)
    return {};
  if (!Serial() || active != this || captureScope_ != serialScope) {
    Fail(AdmissionCode::StaleCurrentRoot,
         "Capture is outside its serial owner scope",
         "Consume the as-of-view owned snapshot immediately in the same scope");
    return {};
  }
  return std::move(captured_);
}
bool NativeFrontendView(idRenderWorldLocal &world, const renderView_s *view) {
  if(NativeCohortShadow::RejectReentrantView())return true;
  renderView_s diagnosticView;
  if(connected::DiagnosticCutoutView(world,view,diagnosticView))view=&diagnosticView;
  if (connected::MarkView(world, view)) return true;
  if (!active)
    return NativeControllerInactiveView();
  if (NativeControllerBeforeView(*active))
    return true;
  bool handled=false,borrowed=false,triedBorrow=false;
  const bool potentialBorrow=connected::CanTryBorrowView96();
  // Optional preflight cannot change the original owner's FP/errno prefix.
  // Unsupported contexts/scopes stay entirely on the original View path.
  if(potentialBorrow && active->CanBorrowView96(world,view)) {
    const auto seed=BorrowFp96::Read();
    if(seed.Supported()) {
      const auto eligibilityBegin=BorrowNow96();
      bool eligible=false;NativeFrontendViewBorrow96::DeclineInfo99 decline;
      try {eligible=NativeFrontendViewBorrow96::Eligible96(*active,world,view,&decline);}catch(...) {
        decline.reason=NativeFrontendViewBorrow96::Decline99::Exception;
      }
      if(eligible)connected::NoteCaptureNativeEligible99();
      else connected::NoteCaptureDecline99(connected::CaptureOverlapDecline99::NativeCohort,uint8_t(decline.reason),decline.entity);
      if(!seed.Apply()) {
        active->Fail(AdmissionCode::InvalidEvaluation,"Native View preflight FP restoration failed",
            "Reject this attempt before any producer runs");
        handled=borrowed=true;
      } else if(eligible) {
        // Construction/dispatch may decline before View. The coordinator owns
        // the join on every exit, including its own exception paths.
        try {
          BorrowFp96 completed;
          {
            NativeFrontendViewBorrow96::State state(*active,world,view,seed);
            NativeFrontendViewBorrow96 borrow(state);
            // Mutex/condition-variable construction is new protocol work too.
            // Remove its context effects before the coordinator records A.
            if(seed.Apply()) {
              state.eligibilityBeginNs=eligibilityBegin;state.eligibilityEndNs=BorrowNow96();
              if(!seed.Apply()) {
                active->Fail(AdmissionCode::InvalidEvaluation,"Native View eligibility timing FP restoration failed",
                    "Reject this attempt before any producer runs");
                handled=borrowed=true;
              } else {
                triedBorrow=true;
                try {(void)connected::TryBorrowNativeView96(borrow);}catch(...) {}
              }
              if(!borrowed){handled=borrow.FinishOnMain();borrowed=handled;}
            } else {
              active->Fail(AdmissionCode::InvalidEvaluation,"Native View borrow setup FP restoration failed",
                  "Reject this attempt before any producer runs");
              handled=borrowed=true;
            }
            completed=BorrowFp96::Read();
            if(triedBorrow)connected::NoteBorrowFinish96(borrow);
          }
          // Destroy new rendezvous objects before exposing the original C exit.
          if(!completed.Apply()) {
            active->Fail(AdmissionCode::InvalidEvaluation,"Native View borrow teardown FP restoration failed",
                "Reject after the join; never rerun a started producer");
            handled=borrowed=true;
          }
        } catch(...) {
          if(!seed.Apply()) {
            active->Fail(AdmissionCode::InvalidEvaluation,"Native View borrow construction FP restoration failed",
                "Reject this attempt before any producer runs");
            handled=borrowed=true;
          }
        }
      }
    }
  }
  // CanTry may pin an optional warm checkpoint. A native cohort/setup miss
  // must release it before the original producer sees its ordinary budget.
  if(potentialBorrow && !triedBorrow) {
    connected::NoteCaptureDecline99(connected::CaptureOverlapDecline99::NativeSetup);
    connected::DeclineBorrowView96();
  }
  if(!borrowed)handled=active->View(world,view);
  NativeControllerAfterView(*active);
  return handled;
}
bool NativeFrontendAllowsControllerOwner(const NativeGameFrontend &frontend) {
  return !active || active == &frontend;
}
void NativeFrontendWorldUnloading(idRenderWorldLocal &world) {
  if (connected::Enabled()) connected::WorldUnloading(&world);
  if (active && active->world_ == &world)
    active->Unload();
}
void NativeFrontendMapShutdown() {
  if (connected::Enabled()) connected::WorldUnloading();
  if (active)
    active->Unload();
}
} // namespace renderer_clean
