// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeAssetServices.h"
#include "NativeCaptureGpuWindow.h"
#include "NativeGeometryWitnessDiagnostic.h"
#include "NativeRegistrationCoverage117.h"
#include "NativeRetainedScene.h"
#include "StaticWorldPrepare.h"
namespace renderer_clean {
class NativeGameFrontend;
// Call-local capability issued only by the real View boundary after complete
// main-owner preflight. The coordinator joins before this stack owner expires.
class NativeFrontendViewBorrow96 final {
  struct State;
  State *state_;
  explicit NativeFrontendViewBorrow96(State &state) noexcept :state_(&state) {}
  struct DeclineInfo99;
  static bool Eligible96(const NativeGameFrontend &,idRenderWorldLocal &,const renderView_s *,DeclineInfo99 *);
  friend bool NativeFrontendView(idRenderWorldLocal &,const renderView_s *);
public:
  enum class Decline99 : uint8_t {
    None,Owner,EntityReferences,Gui,Source,ModelKind,Md5Context,Md5Owner,
    Md5Animator,RigidCallback,SurfaceMaterial,LightSound,LightMaterial,Exception,Count
  };
  struct Execution96 {
    uint64_t ownerEligibilityBeginNs=0,ownerEligibilityEndNs=0;
    uint64_t workerBeginNs=0,workerEndNs=0,workerThread=0,ownerThread=0;
    bool started=false,workerFpRestored=false,ownerFpApplied=false,declined=false;
    NativeCaptureGpuWindow::Trace gpu;
  };
  ~NativeFrontendViewBorrow96()=default;
  NativeFrontendViewBorrow96(const NativeFrontendViewBorrow96&)=delete;
  NativeFrontendViewBorrow96 &operator=(const NativeFrontendViewBorrow96&)=delete;
  void RunOnWorker() noexcept;
  bool Started() const noexcept;
  bool WaitingForGpu96() const noexcept;
  // After actual join on the issuing main thread. False means no producer ran;
  // only that outcome permits the original View to execute once.
  bool FinishOnMain() noexcept;
  void GrantGpuWindow();
  // Plain execution fields are inspected only after the coordinator joins.
  Execution96 Trace96() const noexcept;
  static uint64_t WorkspaceBytes96() noexcept;
};
namespace connected {
// False promises no producer started. True promises an actual join and removal
// of speculative backend FP effects before the owner applies the View exit.
bool TryBorrowNativeView96(NativeFrontendViewBorrow96 &);
}
// Caller must have joined game work and excluded native service mutation.
// Production scope is in foreground RunGameAndDraw, after WaitForThread.
// This is a serial ownership contract, not a lock or a stamp-based substitute.
class NativeFrontendSerialScope {
  bool entered_ = false;

public:
  NativeFrontendSerialScope();
  ~NativeFrontendSerialScope();
  NativeFrontendSerialScope(const NativeFrontendSerialScope &) = delete;
  NativeFrontendSerialScope &
  operator=(const NativeFrontendSerialScope &) = delete;
};
bool NativeFrontendHasSerialOwner();
// Read-only role query; only the private issued capability can install it.
bool NativeFrontendHasBorrowedViewOwner96();
struct NativeFrontendConfig {
  uint32_t nativeSlots = 0;
  uint64_t epoch = 0, config = 0, history = 0, ownerCapacity = 0;
  NativeAssetBudgets assets;
  NativePortalRequest portal; // Only typed depth/fullmap/capacity inputs used.
  bool prepareStatic = false;
  bool deferPreparation = false; // Connected immutable CPU jobs, never native work.
  bool incrementalRigidOwners = false; // Serial new-owner preparation before capture.
  bool filteredStaticDiagnostic = false; // Explicit selected diagnostic domain, never a complete gameplay world.
  bool corePreview = false; // Explicit ongoing subset; required-input readiness remains fail closed.
  // Legacy name: opt in to the bounded retained scene domain, with explicit
  // core-preview selection when requested. Current values/poses stay native.
  bool retainedConstantRigid = false;
  bool eventFedStatic121 = false; // Experimental production consumer; explicit opt-in.
  bool auditEventFed121 = false; // Closed static oracle only; not a timed warm path.
  uint32_t auditEventFedRoots123 = 0; // Diagnostic only: zero keeps explicit unlimited audit; otherwise accepted CPU roots.
  // Optional activation-only selection. Zero preserves forced retained capture.
  // The threshold counts all live native entities, including inline areas.
  uint32_t retainedMinLiveEntities = 0;
  NativeRetainedLimits retained;
  StaticPrepareLimits staticLimits; // Required explicitly when enabled.
};
enum class NativeFrontendCaptureRoute { Unselected, Reference, Retained };
struct NativeFrontendSelectionProfile {
  NativeFrontendCaptureRoute requested = NativeFrontendCaptureRoute::Unselected,
                             selected = NativeFrontendCaptureRoute::Unselected;
  uint32_t retainedMinLiveEntities = 0;
  // Selection census only: zero when no threshold census was requested.
  uint64_t liveEntities = 0, visitedSlots = 0;
};
enum class NativeFrontendOutcome { Disabled, Rejected, CapturedNoRender };
// A single completed native View attempt. Kept separately from an owned root
// so rejected attempts do not lose their profiling counters.
struct NativeFrontendAttemptProfile {
  NativeCaptureProfile capture;
  NativeGeometryWitnessDiagnostic geometryWitness;
  NativeRegistrationCoverage117 registrationCoverage117;
  bool registrationCoverage117Enabled=false;
  uint64_t elapsedUs = 0;
  AdmissionCode result = AdmissionCode::Ok;
  // Reset at every View, including pre-Capture/identity-exhaustion rejection.
  bool retainedCaptureEntered = false;
};
// Single opt-in game/frontend owner. No global service init/shutdown, auto
// discovery/preload/retry, GPU work, renderer enablement or presentation.
// All access is by the joined serial game/frontend owner, including status
// consumption and destruction. This class is deliberately not thread-safe.
class NativeGameFrontend {
  std::unique_ptr<NativeWorldMembership> membership_;
  std::unique_ptr<NativeRetainedScene> retained_;
  idRenderWorldLocal *world_ = nullptr;
  NativeFrontendConfig config_;
  NativeAssetCaptureCapacity capacity_;
  std::shared_ptr<const OwnedNativeRoot> captured_;
  std::shared_ptr<const PreparedStaticWorld> preparedStatic_;
  AdmissionError error_;
  NativeFrontendAttemptProfile lastAttemptProfile_;
  NativeFrontendSelectionProfile selection_;
  NativeFrontendOutcome outcome_ = NativeFrontendOutcome::Disabled;
  uint64_t lastEpoch_ = 0, attempt_ = 0, captureScope_ = 0;
  bool busy_ = false;
  // Initialization readiness only. Set from an actual successful main-owner
  // game pose, never from a model flag, caller declaration or test observer.
  bool mainMd5CallbackReady97_ = false;
  void NoteOriginalMainPose97() noexcept;
  bool CanBorrowView96(idRenderWorldLocal &,const renderView_s *) const;
  static bool BorrowThreadScopesClear96() noexcept;
  AdmissionError Fail(AdmissionCode, const char *, const char *);
  void Unload();
  bool View(idRenderWorldLocal &, const renderView_s *);

public:
  ~NativeGameFrontend();
  NativeGameFrontend() = default;
  NativeGameFrontend(const NativeGameFrontend &) = delete;
  NativeGameFrontend &operator=(const NativeGameFrontend &) = delete;
  // Once this owner is registered, failure stays opted in/fail closed until
  // explicit Deactivate. Invalid lease/competing-owner requests do not replace
  // the existing owner. Null world reports InvalidRoot, without native
  // fallback.
  AdmissionError Activate(idRenderWorldLocal *, const NativeFrontendConfig &,
                          const SupportedNativeSource *, uint64_t count);
  AdmissionError
  Preload(uint32_t source); // Explicit preparation, outside View.
  AdmissionError SetCaptureCapacity(NativeAssetCaptureCapacity);
  void Deactivate();
  NativeFrontendOutcome Outcome() const { return outcome_; }
  const AdmissionError &Error() const { return error_; }
  uint64_t Attempts() const { return attempt_; }
  const NativeFrontendAttemptProfile &LastAttemptProfile() const { return lastAttemptProfile_; }
  const NativeFrontendSelectionProfile &SelectionProfile() const { return selection_; }
  NativeRetainedProfile LastRetainedProfile() const {
    return retained_ ? retained_->Profile() : NativeRetainedProfile{};
  }
  // Consume immediately after RenderScene, before any native mutation, in the
  // same serial scope. Owned snapshots may live as historical readers, but are
  // not persistent current-world certificates and never GPU publications.
  std::shared_ptr<const OwnedNativeRoot> TakeCaptured();
  friend class NativeFrontendViewBorrow96;
  friend bool NativeFrontendView(idRenderWorldLocal &, const renderView_s *);
  friend void NativeFrontendWorldUnloading(idRenderWorldLocal &);
  friend void NativeFrontendMapShutdown();
};
// True means the opted-in attempt was handled, including rejection: RenderScene
// must return before native rendering. Capture success also submits no
// renderer.
bool NativeFrontendView(idRenderWorldLocal &, const renderView_s *);
bool NativeFrontendAllowsControllerOwner(const NativeGameFrontend &);
void NativeFrontendWorldUnloading(idRenderWorldLocal &);
void NativeFrontendMapShutdown();
} // namespace renderer_clean
