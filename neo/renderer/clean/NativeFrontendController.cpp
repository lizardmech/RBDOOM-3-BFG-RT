// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "NativeFrontendController.h"
#include "NativeCohortShadow.h"
#include <chrono>
namespace renderer_clean {
namespace {
NativeFrontendController *bound = nullptr;
AdmissionError NoLease() {
  return {AdmissionCode::InvalidRoot,
          {},
          {},
          0,
          0,
          "Controller operation is outside its joined serial owner/phase",
          "Use com_smp=0 after join; bind/unbind outside frames and change "
          "activation/preparation/capacity only in Begin"};
}
} // namespace
AdmissionError NativeFrontendController::Failure(AdmissionCode c,
                                                 const char *reason,
                                                 const char *action,
                                                 uint64_t observed,
                                                 uint64_t limit) {
  return {c, status_.capturedStamp, {}, observed, limit, reason, action};
}
void NativeFrontendController::Failed(AdmissionError e) {
  NativeCohortShadow::RejectFrontendAttempt();
  root_.reset();
  status_.capturedStamp = {};
  status_.ownedPayloadBytes = 0;
  if (!status_.error)
    status_.error = e; // First required error stays actionable.
  status_.outcome = NativeFrontendOutcome::Rejected;
}
NativeFrontendController::~NativeFrontendController() {
  assert(!open_); // Caller must keep the frame owner alive through End.
  assert(bound != this || NativeFrontendHasSerialOwner());
  frontend_.Deactivate();
  if (bound == this)
    bound = nullptr;
}
AdmissionError NativeFrontendController::Bind(NativeFrontendBegin begin,
                                              NativeFrontendEnd end,
                                              void *context) {
  if (!NativeFrontendHasSerialOwner())
    return NoLease();
  if (open_ || bound || !begin || !end)
    return Failure(AdmissionCode::InvalidRoot,
                   "Invalid or competing frame owner",
                   "Bind one complete owner outside a frame");
  if (!NativeFrontendAllowsControllerOwner(frontend_))
    return Failure(
        AdmissionCode::CapacityExhausted,
        "An independently active frontend owns capture",
        "Deactivate the standalone frontend before binding a controller");
  begin_ = begin;
  end_ = end;
  context_ = context;
  bound = this;
  return {};
}
AdmissionError NativeFrontendController::Unbind() {
  if (!NativeFrontendHasSerialOwner())
    return NoLease();
  if (open_)
    return Failure(AdmissionCode::CapacityExhausted,
                   "Frame owner is still executing",
                   "Unbind only after the frame handoff");
  if(bound==this)NativeCohortShadow::StartFrontendAttempt();
  frontend_.Deactivate();
  root_.reset();
  status_ = {};
  if (bound == this)
    bound = nullptr;
  begin_ = nullptr;
  end_ = nullptr;
  context_ = nullptr;
  return {};
}
bool NativeFrontendController::Begin() {
  if (!NativeFrontendHasSerialOwner() || open_)
    return false;
  NativeCohortShadow::StartFrontendAttempt();
  const uint64_t frame = status_.frame;
  status_ = {};
  root_.reset();
  capacitySet_ = false;
  open_ = true;
  if (frame == UINT64_MAX) {
    status_.frame = frame;
    Failed(Failure(AdmissionCode::CapacityExhausted, "Frame identity exhausted",
                   "Create a new explicitly identified frame owner"));
    return true;
  }
  status_.frame = frame + 1;
  inputsOpen_ = true;
  auto error = begin_(*this, context_);
  inputsOpen_ = false;
  if (error)
    Failed(error);
  return true;
}
bool NativeFrontendController::OwnsEndCapture(uint64_t frame,
    const std::shared_ptr<const OwnedNativeRoot> &root) noexcept {
  if(!bound || !NativeFrontendHasSerialOwner() || !bound->open_ ||
      !bound->endCaptureOpen96_ || bound->status_.error ||
      !bound->status_.captureAttempt || bound->status_.frame!=frame || !root)return false;
  const auto held=bound->endCaptureRoot96_.lock();
  return held && held.get()==root.get() && !held.owner_before(root) && !root.owner_before(held);
}
void NativeFrontendController::End() {
  assert(open_ && NativeFrontendHasSerialOwner());
  if (!status_.error &&
      frontend_.Outcome() != NativeFrontendOutcome::Disabled &&
      status_.views == 0)
    Failed(Failure(
        AdmissionCode::IncompleteScene, "No current native view captured",
        "Supply one actual supported scene view; never reuse a prior frame"));
  NativeCohortShadow::BeginControllerEnd(status_.frame,!status_.error);
  auto shadowRootHold=NativeCohortShadow::HoldControllerRoot(root_);
  endCaptureRoot96_=root_;endCaptureOpen96_=true;
  end_(status_, std::move(root_), context_);
  endCaptureOpen96_=false;endCaptureRoot96_.reset();
  NativeCohortShadow::EndControllerFrame(status_.frame,!status_.error,shadowRootHold);
  root_.reset();
  open_ = false;
  capacitySet_ = false;
}
AdmissionError NativeFrontendController::Activate(
    idRenderWorldLocal *world, const NativeFrontendConfig &cfg,
    const SupportedNativeSource *sources, uint64_t count) {
  if (!NativeFrontendHasSerialOwner() || !open_ || !inputsOpen_)
    return NoLease();
  auto e = frontend_.Activate(world, cfg, sources, count);
  if (e)
    Failed(e);
  return e;
}
AdmissionError NativeFrontendController::Preload(uint32_t source) {
  if (!NativeFrontendHasSerialOwner() || !open_ || !inputsOpen_)
    return NoLease();
  auto e = frontend_.Preload(source);
  if (e)
    Failed(e);
  return e;
}
AdmissionError
NativeFrontendController::SetFrameCapacity(NativeAssetCaptureCapacity capacity,
                                           uint32_t views) {
  if (!NativeFrontendHasSerialOwner() || !open_ || !inputsOpen_)
    return NoLease();
  if (views != 1) {
    auto e = Failure(
        views ? AdmissionCode::CapacityExceeded
              : AdmissionCode::CapacityUnconfigured,
        "One complete view and explicit available root capacity are required",
        "Supply one-view capture extent and current retained-payload "
        "accounting",
        views, 1);
    Failed(e);
    return e;
  }
  if (!capacity.availableRootSlots) {
    auto e = Failure(
        AdmissionCode::CapacityExhausted,
        "Current frame has no available owned-root slot",
        "Provide explicit available capacity; no stale root is reused", 0, 1);
    Failed(e);
    return e;
  }
  auto e = frontend_.SetCaptureCapacity(capacity);
  if (e)
    Failed(e);
  else
    capacitySet_ = true;
  return e;
}
AdmissionError NativeFrontendController::Deactivate() {
  if (!NativeFrontendHasSerialOwner() || !open_ || !inputsOpen_)
    return NoLease();
  frontend_.Deactivate();
  root_.reset();
  status_.outcome = NativeFrontendOutcome::Disabled;
  status_.error = {};
  status_.capturedStamp = {};
  status_.ownedPayloadBytes = 0;
  capacitySet_ = false;
  return {};
}
bool NativeFrontendController::BeforeView() {
  if (!open_ || !NativeFrontendHasSerialOwner()) {
    Failed(Failure(AdmissionCode::InvalidRoot,
                   "Native view outside its joined controller frame",
                   "Capture only between joined frame Begin and End"));
    return true;
  }
  if (status_.views != UINT32_MAX)
    ++status_.views;
  if (status_.error)
    return true;
  if (!capacitySet_ || status_.views != 1) {
    Failed(Failure(
        !capacitySet_ ? AdmissionCode::CapacityUnconfigured
                      : AdmissionCode::UnsupportedEntity,
        !capacitySet_ ? "Current frame capacity was not supplied"
                      : "Multiple native scene views are unsupported",
        "Provide one complete current view with explicit frame accounting",
        status_.views, 1));
    return true;
  }
  return false;
}
void NativeFrontendController::AfterView() {
  status_.captureAttempt = true;
  if (frontend_.Error()) {
    Failed(frontend_.Error());
    return;
  }
  auto captured = frontend_.TakeCaptured(); // No caller mutation can interpose.
  if (!captured) {
    Failed(frontend_.Error()
               ? frontend_.Error()
               : Failure(AdmissionCode::IncompleteScene,
                         "Native view produced no complete owned root",
                         "Require a complete current capture"));
    return;
  }
  root_ = std::move(captured);
  status_.outcome = NativeFrontendOutcome::CapturedNoRender;
  status_.capturedStamp = root_->snapshot.stamp;
  status_.ownedPayloadBytes = root_->ownedPayloadBytes;
  NativeCohortShadow::BindControllerFrame(status_.frame,root_);
}
NativeFrontendControllerFrame::NativeFrontendControllerFrame(NativeFrontendFrameTiming *timing)
    : timing_(timing) {
  if (!timing_) {
    if (bound && bound->Begin()) owner_ = bound;
    return;
  }
  const auto start=std::chrono::steady_clock::now();
  auto outcome=NativeFrontendFrameTiming::Unbound;
  if (bound) {
    if (bound->Begin()) {
      owner_=bound;
      outcome=owner_->Status().error ? NativeFrontendFrameTiming::OpenedError : NativeFrontendFrameTiming::Opened;
    } else outcome=NativeFrontendFrameTiming::Refused;
  }
  timing_->construct[outcome].Add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now()-start).count()));
}
NativeFrontendControllerFrame::~NativeFrontendControllerFrame() {
  if (!owner_) return;
  if (!timing_) {owner_->End();return;}
  const auto start=std::chrono::steady_clock::now();
  owner_->End();
  const auto outcome=owner_->Status().error ? NativeFrontendFrameTiming::EndRejected : NativeFrontendFrameTiming::EndOk;
  timing_->finish[outcome].Add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now()-start).count()));
}
bool NativeControllerBeforeView(NativeGameFrontend &f) {
  return bound && &bound->frontend_ == &f ? bound->BeforeView() : false;
}
void NativeControllerAfterView(NativeGameFrontend &f) {
  if (bound && &bound->frontend_ == &f)
    bound->AfterView();
}
void NativeControllerRevoked(NativeGameFrontend &f) {
  if (bound && &bound->frontend_ == &f)
    bound->Failed(f.Error());
}
bool NativeControllerInactiveView() {
  // An explicit rejected Begin still owns the render attempt, even when no
  // frontend attachment was possible. Explicit disabled frames use native mode.
  if (bound && bound->open_ && bound->status_.error) {
    if (bound->status_.views != UINT32_MAX)
      ++bound->status_.views;
    return true;
  }
  return false;
}
bool NativeControllerAllowsFrontend(const NativeGameFrontend &frontend) {
  return !bound || &bound->frontend_ == &frontend;
}
} // namespace renderer_clean
