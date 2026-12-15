// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeAdmission.h"
#include <algorithm>
#include <limits>
namespace renderer_clean {
namespace connected { class PrivateFramePreparation; }
class NativeAssetServices;
class NativeWorldMembership;
class NativeGameFrontend;
class NativeFrontendController;
class NativeSourceProvider;
class NativeFrontendSerialScope;
uint64_t NativeFrontendSerialIdentity() noexcept;
namespace cohort_detail {
struct ExactFaultTestAccess;
struct GeometryStoreTestAccess;
// Only the asset service can access the live scope's instance. This value
// type is independently testable; it is not itself a native certificate.
struct CaptureTicket {
  const void *world=nullptr,*service=nullptr,*view=nullptr,*bindings=nullptr;
  uint64_t root=0,count=0;
  bool armed=false;
  void Arm(const void *w,const void *s,uint64_t r,const void *v,const void *b,uint64_t n) noexcept {
    world=w;service=s;root=r;view=v;bindings=b;count=n;armed=true;
  }
  bool Claim(const void *w,const void *s,uint64_t r,const void *v,const void *b,uint64_t n) noexcept {
    if(!armed || world!=w || service!=s || root!=r || view!=v || bindings!=b || count!=n)return false;
    armed=false;return true;
  }
  void Clear() noexcept {armed=false;world=service=view=bindings=nullptr;root=count=0;}
};
}
// Explicitly caller-owned and bounded. No native pointer or public mutable
// owner enters this store. This store and authoritative root each have an
// independently enforced logical limit; fallback may retain both and their
// limits can sum. Successful W1 checks the combined shadow ceiling. A caller
// needing a combined authority bound must include LogicalBytes() in its own
// retained input. Charges exclude allocator metadata and are not a process cap.
// One scope may stage at a time.
class NativeCohortGeometryStore {
  friend class NativeCohortShadow;
  friend class NativeWorldMembership;
  friend struct cohort_detail::GeometryStoreTestAccess;
  struct Entry {SourceKey key{};std::shared_ptr<const native_frontend::GeometryRevision> geometry;uint64_t bytes=0;};
  uint64_t world_=0,limit_=0,base_=0,committedBytes_=0,stagedBytes_=0;
  uint32_t maxSources_=0;
  std::vector<Entry> committed_,staged_;
  const void *owner_=nullptr;
  bool valid_=false;
  bool testFailColdCopy_=false; // Private per-store synthetic fixture fault, default off.
  void DropStage() noexcept {staged_.clear();stagedBytes_=0;}
  void Commit() noexcept {
    committed_.swap(staged_);committedBytes_=stagedBytes_;
    staged_.clear();stagedBytes_=0;
  }
public:
  NativeCohortGeometryStore(uint64_t world,uint32_t sources,uint64_t bytes) noexcept
      :world_(world),limit_(bytes),maxSources_(sources) {
    if(!world || !sources || !bytes || uint64_t(sources)>UINT64_MAX/(2*sizeof(Entry)))return;
    base_=uint64_t(sources)*2*sizeof(Entry);
    if(base_>bytes)return;
    try {committed_.reserve(sources);staged_.reserve(sources);valid_=true;} catch(...) {}
  }
  NativeCohortGeometryStore(const NativeCohortGeometryStore&)=delete;
  NativeCohortGeometryStore& operator=(const NativeCohortGeometryStore&)=delete;
  bool Valid() const noexcept {return valid_;}
  uint32_t CommittedSources() const noexcept {return uint32_t(committed_.size());}
  uint64_t LogicalBytes() const noexcept {return base_+committedBytes_+stagedBytes_;}
};
struct NativeCohortAdapterProfile {
  uint64_t elapsedNs=0,geometryBytes=0,geometryPayloadAllocations=0,geometryOwners=0;
  bool partialGeometryUnknown=false;
};
struct NativeCohortGeometryProfile {
  uint64_t comparisons=0,comparisonVertices=0,comparisonIndices=0,comparisonRanges=0,comparisonNs=0;
  uint64_t sourceScanChecks=0; // Bounded linear/pair scans; can be quadratic in parent count.
  uint64_t coldSources=0,warmSources=0,coldBytes=0,coldAllocations=0;
  uint64_t authoritativeNs=0,authoritativeGeometryBytes=0,authoritativeGeometryAllocations=0;
  uint64_t w1ConstructionNs=0,w1GeometryBytes=0,w1GeometryAllocations=0;
  bool coldPartialUnknown=false;
};
// Explicit offline shadow: an immutable as-of-view historical snapshot, never
// a certificate that the current native world or any public root is fresh.
// The cold cohort admits exactly one completed nonempty static area plus
// bounded nonempty static rigid members with constant materials and no custom
// selection, reference inputs, joints, callbacks, lights, sky or emission.
// Unsupported state rejects only the shadow; native capture remains authority.
// Every attempt reconstructs current products and evaluates current native
// state. An explicit caller-owned store may retain private source geometry
// across leases; each current source is compared and validated under the
// joined lease, and detached public outputs still receive independent copies.
// The live scope is confined to the creating thread and its joined serial
// lease; no frame, callback or asset/frontend lease may span its end. At lease
// end it becomes an inert tombstone, which may be inspected/destroyed by the
// same thread under a later joined lease. Already-taken exact frames survive.
class NativeCohortShadow {
public:
  static bool HasActiveScope() noexcept { return active_ != nullptr; }
  class ExactFrame;
private:
  friend struct cohort_detail::ExactFaultTestAccess;
  friend class NativeAssetServices;
  friend class NativeWorldMembership;
  friend class NativeGameFrontend;
  friend class NativeFrontendController;
  friend class NativeFrontendSerialScope;
  friend class NativeSourceProvider;
  friend bool NativeFrontendView(idRenderWorldLocal &,const renderView_s *);
  inline static thread_local NativeCohortShadow *active_=nullptr;
  NativeCohortShadow *previous_=nullptr;
  std::shared_ptr<NativeCohortGeometryStore> geometryStore_;
  NativeCohortGeometryProfile geometryProfile_{};
  cohort_detail::CaptureTicket captureTicket_{};
  bool installed_=false;
  uint64_t creatingSerialScope_=0;
  std::shared_ptr<const OwnedNativeRoot> candidate_,sealed_,ready_;
  std::weak_ptr<const OwnedNativeRoot> selectedRoot_;
  uint64_t selectedFrame_=0;
  uint64_t selectedSerialScope_=0;
  std::weak_ptr<const OwnedNativeRoot> candidateWitness_;
  std::weak_ptr<const OwnedNativeRoot> readyWitness_;
  NativeCameraSnapshot camera_{};
  RootStamp stamp_{};
  bool trusted_=false,assetsComplete_=false,endLeaseActive_=false,requested_=false;
  bool exactRequested_=false,readyExact_=false;
  const uint64_t logicalLimit_;
  const uint64_t totalLimit_;
  uint64_t preloadRetained_=0,producerPublicBytes_=0;
  uint64_t logicalBytes_=0,elapsedNs_=0,shadowCeiling_=0,exactReservation_=0;
  NativeCaptureProfile work_{};
  uint64_t rejectedReentries_=0;
  AdmissionError reentryError_{};
  struct PrivateImage {
    native_frontend::ImageRevision revision;
    std::unique_ptr<native_frontend::Image> image;
  };
  std::vector<PrivateImage> privateImages_;
  uint64_t privateImageBytes_=0,producerCopies_=0,producerNs_=0,producerBusySkips_=0;
  AdmissionError producerError_{};
  bool materialized_=false;
  AdmissionError error_{};
  // Called only by the entered serial owner's destructor, on its creating
  // thread. Detach before releasing descendants so a later probe cannot be
  // clobbered by destruction of this inert object. Weak witnesses remain to
  // let the diagnostic observe that the actual owners were released.
  static void EndSerialScope(uint64_t serial) noexcept {
    auto *s=active_;
    if(!s || !s->installed_ || !serial || s->creatingSerialScope_!=serial)return;
    active_=nullptr;s->installed_=false;
    if(s->geometryStore_) {s->geometryStore_->DropStage();s->geometryStore_->owner_=nullptr;}
    s->captureTicket_.Clear();s->candidate_.reset();s->sealed_.reset();s->ready_.reset();
    s->selectedRoot_.reset();s->selectedFrame_=s->selectedSerialScope_=0;
    s->trusted_=s->assetsComplete_=s->endLeaseActive_=s->requested_=false;
    s->exactRequested_=s->readyExact_=false;
    std::vector<PrivateImage>().swap(s->privateImages_);
    s->privateImageBytes_=s->producerPublicBytes_=0;
    if(!s->error_) {
      if(s->producerError_)s->error_=s->producerError_;
      else s->error_={AdmissionCode::StaleCurrentRoot,s->stamp_,{},0,0,
        "The shadow's joined serial lease ended","Start a fresh shadow in the new joined scope"};
    }
  }
  // Called only by the native provider before it publishes any Image alias.
  // Storage never leaves this scope; old lifecycle keys simply cannot match.
  void RecordDecodedImage(const native_frontend::Image &image) noexcept {
    // Never grow private producer storage while a captured/selected/ready
    // owner is live. The native preload still proceeds independently; a new
    // revision without a private snapshot will be unready next capture.
    if(trusted_ || candidate_ || sealed_ || ready_ || endLeaseActive_ || requested_) {
      if(producerBusySkips_!=UINT64_MAX)++producerBusySkips_;return;
    }
    if(producerError_)return;
    const auto start=std::chrono::steady_clock::now();
    uint64_t bytes=sizeof(PrivateImage)+sizeof(native_frontend::Image);
    bool overflow=false;
    auto add=[&](uint64_t n,uint64_t width){if(width && n>(UINT64_MAX-bytes)/width)overflow=true;else bytes+=n*width;};
    add(image.rgba.size(),1);add(image.packed.size(),1);add(image.mips.size(),sizeof(native_frontend::Image::Mip));
    add(image.program.size(),1);add(image.binaryName.size(),1);add(image.resolvedBinaryPath.size(),1);
    // The caller certifies other live logical ownership before each preload.
    // Charge one public native image and one private copy conservatively.
    uint64_t occupied=preloadRetained_;
    auto occupy=[&](uint64_t n){if(n>UINT64_MAX-occupied)overflow=true;else occupied+=n;};
    occupy(privateImageBytes_);occupy(producerPublicBytes_);
    if(geometryStore_)occupy(geometryStore_->LogicalBytes());
    occupy(bytes);occupy(bytes);
    const auto ceiling=std::min(logicalLimit_,totalLimit_);
    if(overflow || !image.revision.Valid() || !ceiling || occupied>ceiling) {
      const auto code=overflow?AdmissionCode::ByteOverflow:!image.revision.Valid()?AdmissionCode::SourceRevisionUnready:
          !ceiling?AdmissionCode::CapacityUnconfigured:AdmissionCode::CapacityExceeded;
      producerError_={code,{}, {},bytes,logicalLimit_,
        "Private native image snapshot exceeds its scoped logical capacity","Provide explicit offline shadow capacity"};return;
    }
    try {
      auto copy=std::make_unique<native_frontend::Image>(image);
      privateImages_.push_back({image.revision,std::move(copy)});
      privateImageBytes_+=bytes;producerPublicBytes_+=bytes;++producerCopies_;
    } catch(...) {producerError_={AdmissionCode::AllocationExhausted,{}, {},0,0,
        "Private native image snapshot allocation failed","Provide explicit offline shadow capacity"};}
    producerNs_+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());
  }
  const native_frontend::Image *PrivateDecodedImage(native_frontend::ImageRevision revision) const noexcept {
    for(auto i=privateImages_.rbegin();i!=privateImages_.rend();++i)
      if(i->revision==revision)return i->image.get();
    return nullptr;
  }
  static void StartFrontendAttempt() noexcept {
    if(auto *s=active_) {if(s->geometryStore_)s->geometryStore_->DropStage();s->geometryProfile_={};s->candidate_.reset();s->sealed_.reset();s->ready_.reset();s->selectedRoot_.reset();s->selectedFrame_=s->selectedSerialScope_=0;s->candidateWitness_.reset();s->readyWitness_.reset();s->assetsComplete_=false;s->endLeaseActive_=false;s->requested_=false;s->exactRequested_=false;s->readyExact_=false;s->stamp_={};
      s->error_={};s->reentryError_={};s->rejectedReentries_=0;s->work_={};s->materialized_=false;s->logicalBytes_=s->elapsedNs_=s->shadowCeiling_=s->exactReservation_=0;}
  }
  static void RejectFrontendAttempt() noexcept {
    if(auto *s=active_) {
      if(s->geometryStore_)s->geometryStore_->DropStage();
      s->candidate_.reset();s->sealed_.reset();s->ready_.reset();s->selectedRoot_.reset();s->selectedFrame_=s->selectedSerialScope_=0;s->assetsComplete_=false;s->endLeaseActive_=false;s->requested_=false;s->exactRequested_=false;s->readyExact_=false;s->materialized_=false;
      if(!s->error_)s->error_={AdmissionCode::IncompleteScene,s->stamp_,{},0,0,
        "Authoritative frontend rejected the shadow attempt","Use a successful current native view"};
    }
  }
  class FrontendLease {
    NativeCohortShadow *owner_;
  public:
    FrontendLease() noexcept :owner_(active_) {StartFrontendAttempt();}
    ~FrontendLease() {
      if(owner_ && !owner_->sealed_) {
        owner_->candidate_.reset();owner_->assetsComplete_=false;
        if(!owner_->error_)owner_->error_={AdmissionCode::IncompleteScene,owner_->stamp_,{},0,0,
          "Authoritative frontend did not finish the shadow capture","Use a successful current native view"};
      }
    }
  };
  class AssetLease {
    NativeCohortShadow *owner_;
    bool complete_=false;
  public:
    explicit AssetLease(NativeCohortShadow *owner) noexcept :owner_(owner && !owner->trusted_ ? owner : nullptr) {
      if(owner_) {owner_->captureTicket_.Clear();owner_->trusted_=true;owner_->assetsComplete_=false;owner_->candidate_.reset();owner_->sealed_.reset();
        owner_->error_={};owner_->work_={};owner_->materialized_=false;owner_->logicalBytes_=owner_->elapsedNs_=0;}
    }
    void Arm(const void *world,const void *service,uint64_t root,const void *view,const void *bindings,uint64_t count) noexcept {
      if(owner_)owner_->captureTicket_.Arm(world,service,root,view,bindings,count);
    }
    void Complete() noexcept {if(owner_) {complete_=true;owner_->assetsComplete_=true;}}
    ~AssetLease(){if(owner_) {owner_->captureTicket_.Clear();owner_->trusted_=false;if(!complete_){
      const bool hadCandidate=bool(owner_->candidate_);owner_->candidate_.reset();owner_->assetsComplete_=false;
      if(hadCandidate && !owner_->error_)owner_->error_={AdmissionCode::IncompleteScene,owner_->stamp_,{},0,0,
        "Authoritative source publication did not finish","Use a successfully published current native source"};
    }}}
  };
  static void FinishFrontend(const OwnedNativeRoot &root) noexcept {
    auto *s=active_;
    if(!s || !s->assetsComplete_ || !s->candidate_ ||
       !(s->stamp_==root.snapshot.stamp) || !root.camera.valid) return;
    // The capture-time scope has not reserved synchronous source preparation
    // added after admission. Keep legacy success and fail this narrow probe.
    if(root.preparedStatic) {
      s->candidate_.reset();s->assetsComplete_=false;
      s->error_={AdmissionCode::CapacityUnconfigured,s->stamp_,{},0,0,
        "Synchronous source preparation is outside the bounded shadow scope",
        "Use deferred source preparation for this offline probe"};return;
    }
    s->camera_=root.camera;s->sealed_=std::move(s->candidate_);
  }
  // Only the real controller can bind this as-of-view snapshot to the exact
  // frame packet and owned root it has just accepted. This is association,
  // never a certificate that a public root's contents are trustworthy.
  static void BindControllerFrame(uint64_t frame,const std::shared_ptr<const OwnedNativeRoot> &root) noexcept {
    auto *s=active_;
    if(s && frame && root && s->sealed_ && s->assetsComplete_ && s->stamp_==root->snapshot.stamp) {
      s->selectedFrame_=frame;s->selectedSerialScope_=NativeFrontendSerialIdentity();s->selectedRoot_=root;
    }
  }
  // Per-call friend-only injection; ordinary public calls pass nullptr. No
  // global allocator, TLS state or diagnostic action affects other callers.
  enum class ExactFaultPoint { TokenBeforeNew, AfterRoot, AfterGeometry, AfterMaterialImage, AfterFirstProduct };
  struct ExactFaultPlan {
    ExactFaultPoint point;
    bool hit=false;
    std::weak_ptr<const OwnedNativeRoot> partialRoot;
    std::weak_ptr<const native_frontend::Products> partialProduct;
  };
  static void ExactCheckpoint(ExactFaultPlan *,ExactFaultPoint);
  AdmissionError TakeExactAfterEndImpl(uint64_t,const std::shared_ptr<const OwnedNativeRoot> &,
                                     std::unique_ptr<ExactFrame> &,ExactFaultPlan *) noexcept;
  static AdmissionError AdaptExactImpl(const ExactFrame &,uint64_t,uint64_t,uint64_t,
                                       std::shared_ptr<const OwnedNativeRoot> &,ExactFaultPlan *,NativeCohortAdapterProfile * = nullptr) noexcept;
  AdmissionError BuildDetached(std::shared_ptr<const OwnedNativeRoot> &);
  static void EndControllerFrame(uint64_t frame,bool successful,const std::shared_ptr<const OwnedNativeRoot> &heldRoot) noexcept;
  static void BeginControllerEnd(uint64_t frame,bool successful) noexcept {
    auto *s=active_;
    if(s)s->endLeaseActive_=successful && frame && frame==s->selectedFrame_ && bool(s->sealed_);
  }
  static std::shared_ptr<const OwnedNativeRoot> HoldControllerRoot(const std::shared_ptr<const OwnedNativeRoot> &root) noexcept {
    auto *s=active_;
    return s && s->endLeaseActive_ ? root : std::shared_ptr<const OwnedNativeRoot>{};
  }
  static bool RejectReentrantView() noexcept {
    auto *s=active_;
    if(!s || !s->endLeaseActive_)return false;
    ++s->rejectedReentries_;
    s->reentryError_={AdmissionCode::UnsupportedEntity,s->stamp_,{},0,0,
      "Reentrant native view is not allowed during shadow handoff","Wait until the current frame handoff completes"};
    return true;
  }
public:
  // Opaque historical as-of-view owner, not a current-world certificate.
  class ExactFrame {
    friend class NativeCohortShadow;
    friend class connected::PrivateFramePreparation;
    std::shared_ptr<const OwnedNativeRoot> root_;
    NativeCameraSnapshot camera_{};
    RootStamp stamp_{};
    uint64_t frame_=0,reservation_=0;
    ExactFrame(std::shared_ptr<const OwnedNativeRoot> root,NativeCameraSnapshot camera,
               RootStamp stamp,uint64_t frame,uint64_t reservation) noexcept
      :root_(std::move(root)),camera_(camera),stamp_(stamp),frame_(frame),reservation_(reservation) {}
  public:
    ExactFrame(const ExactFrame&)=delete;
    ExactFrame& operator=(const ExactFrame&)=delete;
    ExactFrame(ExactFrame&&)=default;
    ExactFrame& operator=(ExactFrame&&)=default;
    uint64_t ReservationBytes() const noexcept {return reservation_;}
  };
  // retainedAtPreload is a conservative caller-supplied count of other live
  // scoped ownership, refreshed before any later preload. These checks are
  // admission-time logical reservations, not an ongoing hard process cap:
  // native preload may allocate before this observer runs and remains under
  // the existing legacy budget. They are not physical heap/whole-game bytes.
  explicit NativeCohortShadow(uint64_t logicalLimit,uint64_t totalLimit,uint64_t retainedAtPreload,
      std::shared_ptr<NativeCohortGeometryStore> store={}) noexcept
      :previous_(active_),geometryStore_(std::move(store)),logicalLimit_(logicalLimit),totalLimit_(totalLimit),preloadRetained_(retainedAtPreload) {
    creatingSerialScope_=NativeFrontendSerialIdentity();
    if(!creatingSerialScope_)error_={AdmissionCode::InvalidRoot,{}, {},0,0,
      "Native shadow requires a joined serial lease","Create the shadow inside the joined scope"};
    else if(previous_)error_={AdmissionCode::CapacityExhausted,{}, {},0,0,
      "Nested native shadow scopes are unsupported","Finish the existing scope before starting another"};
    else if(geometryStore_ && (!geometryStore_->Valid() || geometryStore_->owner_))error_={AdmissionCode::CapacityUnconfigured,{}, {},0,0,
      "Private geometry store is invalid or already in use","Provide a valid exclusive bounded store"};
    else {active_=this;installed_=true;if(geometryStore_)geometryStore_->owner_=this;}
  }
  ~NativeCohortShadow(){if(installed_)active_=previous_;if(geometryStore_ && geometryStore_->owner_==this){geometryStore_->DropStage();geometryStore_->owner_=nullptr;}}
  NativeCohortShadow(const NativeCohortShadow&)=delete;
  NativeCohortShadow& operator=(const NativeCohortShadow&)=delete;
  bool Available() const noexcept {return !endLeaseActive_ && !readyExact_ && bool(ready_) && selectedFrame_ && selectedSerialScope_ &&
      NativeFrontendSerialIdentity()==selectedSerialScope_ && !selectedRoot_.expired();}
  const AdmissionError &Error() const noexcept {return error_;}
  uint64_t LogicalBytes() const noexcept {return logicalBytes_;}
  uint64_t ElapsedNs() const noexcept {return elapsedNs_;}
  uint64_t PrivateImageBytes() const noexcept {return privateImageBytes_;}
  uint64_t ProducerCopies() const noexcept {return producerCopies_;}
  uint64_t ProducerNs() const noexcept {return producerNs_;}
  uint64_t ProducerBusySkips() const noexcept {return producerBusySkips_;}
  uint64_t RejectedReentries() const noexcept {return rejectedReentries_;}
  const AdmissionError &ReentryError() const noexcept {return reentryError_;}
  bool SetPreloadRetained(uint64_t bytes) noexcept {
    if(!installed_ || active_!=this || trusted_ || candidate_ || sealed_ || ready_ || endLeaseActive_ || requested_)return false;
    const uint64_t geometryBytes=geometryStore_?geometryStore_->LogicalBytes():0;
    if(bytes>UINT64_MAX-privateImageBytes_ || bytes+privateImageBytes_>UINT64_MAX-producerPublicBytes_ ||
       bytes+privateImageBytes_+producerPublicBytes_>UINT64_MAX-geometryBytes ||
       bytes+privateImageBytes_+producerPublicBytes_+geometryBytes>std::min(logicalLimit_,totalLimit_))return false;
    preloadRetained_=bytes;return true;
  }
  bool CandidateReleased() const noexcept {return candidateWitness_.expired();}
  bool CandidateWasCreated() const noexcept {
    const std::weak_ptr<const OwnedNativeRoot> empty;
    return candidateWitness_.owner_before(empty) || empty.owner_before(candidateWitness_);
  }
  bool ReadyReleased() const noexcept {return readyWitness_.expired();}
  const NativeCaptureProfile &Work() const noexcept {return work_;}
  const NativeCohortGeometryProfile &GeometryProfile() const noexcept {return geometryProfile_;}
  // Request inside End; no root escapes. The caller must retain the exact
  // authoritative root through Take. If it expires, Available is false and
  // a failed Take releases the bounded ready owner; next Begin/scope teardown
  // also releases it. Take is one-shot in the same serial scope. Output is untrusted.
  // Exact route is independently opt-in; Take is one-shot. Repeated adapters
  // retain the private historical token and return detached untrusted roots.
  AdmissionError RequestExact(uint64_t selectedFrame,const std::shared_ptr<const OwnedNativeRoot> &selectedRoot) noexcept;
  AdmissionError TakeExactAfterEnd(uint64_t selectedFrame,const std::shared_ptr<const OwnedNativeRoot> &selectedRoot,
                                  std::unique_ptr<ExactFrame> &) noexcept;
  // retainedBytes includes all other live owners/readers, including earlier
  // outputs; token charge is added separately. This is a logical admission
  // bound, not a physical or ongoing cap.
  static AdmissionError AdaptExact(const ExactFrame &,uint64_t selectedFrame,uint64_t logicalCapacity,
                                   uint64_t retainedBytes,std::shared_ptr<const OwnedNativeRoot> &) noexcept;
  static AdmissionError AdaptExactMeasured(const ExactFrame &,uint64_t selectedFrame,uint64_t logicalCapacity,
      uint64_t retainedBytes,std::shared_ptr<const OwnedNativeRoot> &,NativeCohortAdapterProfile &) noexcept;
  AdmissionError Request(uint64_t selectedFrame,const std::shared_ptr<const OwnedNativeRoot> &selectedRoot) noexcept;
  AdmissionError TakeAfterEnd(uint64_t selectedFrame,const std::shared_ptr<const OwnedNativeRoot> &selectedRoot,
                              std::shared_ptr<const OwnedNativeRoot> &) noexcept;
};
} // namespace renderer_clean
