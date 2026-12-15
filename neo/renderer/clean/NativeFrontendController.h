// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeGameFrontend.h"
namespace renderer_clean {
namespace connected { class FramePreparation; }
class NativeFrontendController;
// Optional, joined-foreground-only wall-time sink. Callback work is nested;
// these intervals do not include the game Run() between construction and End.
struct NativeFrontendFrameTiming {
  struct Bucket { uint64_t count=0,totalNs=0,maxNs=0;
    void Add(uint64_t ns) noexcept {++count;totalNs+=ns;if(ns>maxNs)maxNs=ns;} };
  enum Construct { Unbound, Refused, Opened, OpenedError, ConstructCount };
  enum Finish { EndOk, EndRejected, EndCount };
  Bucket construct[ConstructCount]{},finish[EndCount]{};
};
struct NativeFrontendFrameStatus {
  uint64_t frame = 0;
  uint32_t views = 0;
  NativeFrontendOutcome outcome = NativeFrontendOutcome::Disabled;
  AdmissionError error;
  RootStamp capturedStamp;
  uint64_t ownedPayloadBytes = 0;
  bool captureAttempt = false; // View actually ran; Begin/BeforeView rejection may not.
};
// Both callbacks execute inside the joined serial scope with com_smp=0.
// Begin supplies explicit actions/budgets; End owns only an as-of-view result,
// never a persistent current-world or rendered-frame certificate.
using NativeFrontendBegin = AdmissionError (*)(NativeFrontendController &,
                                               void *) noexcept;
using NativeFrontendEnd = void (*)(const NativeFrontendFrameStatus &,
                                   std::shared_ptr<const OwnedNativeRoot>,
                                   void *) noexcept;
class NativeFrontendController {
  NativeGameFrontend frontend_;
  NativeFrontendBegin begin_ = nullptr;
  NativeFrontendEnd end_ = nullptr;
  void *context_ = nullptr;
  NativeFrontendFrameStatus status_;
  std::shared_ptr<const OwnedNativeRoot> root_;
  bool open_ = false, capacitySet_ = false, inputsOpen_ = false;
  bool endCaptureOpen96_=false;
  std::weak_ptr<const OwnedNativeRoot> endCaptureRoot96_;
  friend class connected::FramePreparation;
  static bool OwnsEndCapture(uint64_t,const std::shared_ptr<const OwnedNativeRoot> &) noexcept;
  AdmissionError Failure(AdmissionCode, const char *, const char *,
                         uint64_t observed = 0, uint64_t limit = 0);
  void Failed(AdmissionError);
  bool Begin();
  void End();
  bool BeforeView();
  void AfterView();

public:
  ~NativeFrontendController();
  NativeFrontendController() = default;
  NativeFrontendController(const NativeFrontendController &) = delete;
  NativeFrontendController &
  operator=(const NativeFrontendController &) = delete;
  // Caller owns callbacks/context until Unbind; no deletion during a frame.
  // All methods, status and destruction require joined serial ownership.
  AdmissionError Bind(NativeFrontendBegin, NativeFrontendEnd, void *);
  AdmissionError Unbind();
  AdmissionError Activate(idRenderWorldLocal *, const NativeFrontendConfig &,
                          const SupportedNativeSource *, uint64_t);
  AdmissionError Preload(uint32_t source);
  // Must be provided afresh every frame, counting externally retained roots.
  // Exactly one scene view is the supported handoff extent, not a VRAM cap.
  AdmissionError SetFrameCapacity(NativeAssetCaptureCapacity, uint32_t views);
  AdmissionError Deactivate();
  const NativeFrontendFrameStatus &Status() const { return status_; }
  uint64_t CaptureAttempts() const { return frontend_.Attempts(); }
  const NativeFrontendAttemptProfile &LastAttemptProfile() const { return frontend_.LastAttemptProfile(); }
  const NativeFrontendSelectionProfile &SelectionProfile() const { return frontend_.SelectionProfile(); }
  NativeRetainedProfile LastRetainedProfile() const { return frontend_.LastRetainedProfile(); }
  friend class NativeFrontendControllerFrame;
  friend bool NativeControllerBeforeView(NativeGameFrontend &);
  friend void NativeControllerAfterView(NativeGameFrontend &);
  friend void NativeControllerRevoked(NativeGameFrontend &);
  friend bool NativeControllerInactiveView();
  friend bool NativeControllerAllowsFrontend(const NativeGameFrontend &);
};
// Lives after the foreground serial scope and before Run. Destructor completes
// status handoff before that serial scope ends. Inactive path has no callbacks.
class NativeFrontendControllerFrame {
  NativeFrontendController *owner_ = nullptr;
  NativeFrontendFrameTiming *timing_ = nullptr;

public:
  explicit NativeFrontendControllerFrame(NativeFrontendFrameTiming *timing = nullptr);
  ~NativeFrontendControllerFrame();
  NativeFrontendControllerFrame(const NativeFrontendControllerFrame &) = delete;
  NativeFrontendControllerFrame &
  operator=(const NativeFrontendControllerFrame &) = delete;
};
bool NativeControllerBeforeView(NativeGameFrontend &);
void NativeControllerAfterView(NativeGameFrontend &);
void NativeControllerRevoked(NativeGameFrontend &);
bool NativeControllerInactiveView();
bool NativeControllerAllowsFrontend(const NativeGameFrontend &);
} // namespace renderer_clean
