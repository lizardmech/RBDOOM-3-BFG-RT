// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Inactive-by-default shadow accounting. Neither receipts nor work borrows
// grant production admission credit or prove native pre-allocation bounds.
#include "NativeOwnedProducts.h"
#include "../../idlib/AllocationObserver.h"
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <utility>
#include <type_traits>

namespace renderer_clean::image_lease_audit {
using ImagePtr=std::shared_ptr<const native_frontend::Image>;
enum class Code : uint8_t { Ok,InvalidInput,CapacityExceeded,Exhausted,Busy,Retiring,StaleNamespace,
  UnsupportedLayout,AllocationFailure,InjectedFailure,NamespaceExhausted,NotOriginal };
enum class Domain : uint8_t { None,Image,Asset,Native,Versions,Controls,Metadata,Scratch,Index,Namespace,Layout,Allocation };
struct Error {
  Code code=Code::Ok;Domain domain=Domain::None;
  uint64_t used=0,additional=0,limit=0;
  explicit operator bool() const noexcept {return code!=Code::Ok;}
};
const char *Name(Code) noexcept;
const char *Name(Domain) noexcept;
struct Failure final : std::exception {
  Error error;
  explicit Failure(Error e) noexcept:error(e) {}
  const char *what() const noexcept override {return "image lease audit failure";}
};
struct Limits {
  uint64_t assetBytes=768ull<<20,nativeBytes=1ull<<30,metadataBytes=8ull<<20,adoptionBytes=1ull<<20;
  uint32_t versions=8192,controls=16384;
};
struct Cost {
  Error error;
  uint64_t bytes=0,representedBytes=0,imageHeaderBytes=sizeof(native_frontend::Image),originalOwnerAllowance=256;
  // Completed snapshots are measured after their real production allocation.
  // Audit reservation precedes audit adoption only, not native loading.
  bool nativePreallocationProven=false;
};
// Optional operation census, updated only under locks already required by the
// accounting path. Body/control counts accumulate on Budget only while at least
// one explicitly profiled Scope is enrolled. A later refund is not counted, so
// these window counts need not balance. Context resolutions belong to the
// current calling Scope, not that Budget-wide window. No timing/lock-wait claim.
// Fixed counter storage enlarges private Budget metadata even when disabled;
// its existing sizeof-based charge includes that storage. Scene ABI is unchanged.
struct OwnedOperationCounters {
  uint64_t bodyReserveAttempts=0,bodyReserves=0,bodyRefunds=0;
  uint64_t controlReserveAttempts=0,controlReserves=0,controlRefunds=0;
  uint64_t contextIndexResolutions=0;
};
struct Stats {
  uint64_t host=0,namespaces=0,assetBytes=0,nativeBytes=0,metadataBytes=0,scratchReservedBytes=0,scratchInUseBytes=0;
  uint64_t liveVersions=0,liveControls=0,indexEntries=0,modeledNativeBytes=0;
  uint64_t peakAssetBytes=0,peakNativeBytes=0,peakVersions=0,peakControls=0;
  uint64_t allocatorRequests=0,maxControlRequestBytes=0,maxControlAlignment=0;
  uint64_t adoptions=0,reuses=0,rollbacks=0,pruned=0;
  uint64_t providerBytes=0,peakProviderBytes=0,providerMetadataBytes=0,providerFailures=0;Error firstProviderError;
  uint64_t ownedBodyBytes=0,ownedControlBytes=0,peakOwnedBodyBytes=0,peakOwnedControlBytes=0;
  uint64_t ownedReservationFailures=0;Error firstOwnedError;
  uint64_t ownedControlAllocations=0,ownedControlDeallocations=0,maxOwnedControlRequestBytes=0,maxOwnedControlAlignment=0,maxOwnedRawRequestBytes=0;
  OwnedOperationCounters operations;
};
struct Layout {
  uint64_t budgetBytes=0,arenaHeaderBytes=0,indexHeaderBytes=0,entryBytes=0,transactionItemBytes=0;
  uint64_t receiptBytes=0,lockedOwnerBytes=0,controlSlotBytes=256,controlSlotAlignment=0,controlRequestBytes=0,controlRequestAlignment=0;
  uint64_t controlStorageBytes=0,controlFreeListBytes=0,entryStorageBytes=0,bucketStorageBytes=0;
  uint64_t metadataPlanBytes=0,scratchPlanBytes=0;
  uint32_t bucketCount=0,transactionCapacity=0;
};
enum class FailurePoint : uint8_t { None,AfterBackingReserve,BeforeControlAllocate,BeforePublish };
enum class HookPoint : uint8_t { AfterBackingReserved,BeforePublish,ReleaseRetiring,ReleaseBackingDropped,ReleaseReclaimed };
// Hooks run without index/budget/arena locks. A concurrent/reentrant acquisition
// can return Busy while another transaction owns the fixed scratch region.
// Context lifetime is the test caller's responsibility until hooks are cleared
// and every outstanding receipt release has finished.
using Hook=void (*)(HookPoint,void *) noexcept;
namespace detail {struct Budget;struct Index;struct OwnedAccess;}
class BudgetRef;
class BudgetObserver {
  detail::Budget *budget_=nullptr;
  explicit BudgetObserver(detail::Budget *) noexcept;
  friend class Ledger;
public:
  BudgetObserver() noexcept=default;
  BudgetObserver(const BudgetObserver &) noexcept;
  BudgetObserver(BudgetObserver &&) noexcept;
  BudgetObserver &operator=(const BudgetObserver &) noexcept;
  BudgetObserver &operator=(BudgetObserver &&) noexcept;
  ~BudgetObserver();
  Stats Snapshot() const noexcept;
  explicit operator bool() const noexcept {return budget_!=nullptr;}
};
// Native-L shadow reservation; allocates no backing and grants no asset
// or scene credit. Its lifetime pins the common ancestor, never index/arena.
class NativeReservation {
  detail::Budget *budget_=nullptr;uint64_t bytes_=0;uint8_t kind_=0;
  NativeReservation(detail::Budget *,uint64_t,uint8_t kind=0) noexcept;
  friend class Ledger;friend class BudgetRef;friend struct detail::OwnedAccess;
public:
  NativeReservation() noexcept=default;
  NativeReservation(const NativeReservation &)=delete;NativeReservation &operator=(const NativeReservation &)=delete;
  NativeReservation(NativeReservation &&) noexcept;NativeReservation &operator=(NativeReservation &&) noexcept;
  ~NativeReservation();
  uint64_t Bytes() const noexcept {return bytes_;}
  explicit operator bool() const noexcept {return budget_!=nullptr;}
};
struct AcquireResult {Error error;ImagePtr image;};
class Ledger {
  friend struct detail::OwnedAccess;
  friend class AuditScope;
  friend OwnedOperationCounters CurrentOwnedOperationCounters() noexcept;
  detail::Index *index_=nullptr;uint64_t namespace_=0;
  Ledger(detail::Index *,uint64_t,bool addReference) noexcept;
public:
  Ledger() noexcept=default;
  Ledger(const Ledger &) noexcept;
  Ledger(Ledger &&) noexcept;
  Ledger &operator=(const Ledger &) noexcept;
  Ledger &operator=(Ledger &&) noexcept;
  ~Ledger();
  static Ledger Create(const Limits &); // Throws Failure on bounded setup failure.
  static Ledger Create(const Limits &,Error &) noexcept;
  Ledger NewNamespace() const; // Same canonical index/arena/ancestor; old acquisitions become stale.
  Ledger NewNamespace(Error &) const noexcept;
  static Cost CapacityCheckedCost(const ImagePtr &) noexcept;
  AcquireResult Acquire(const ImagePtr &) noexcept;
  // Caller owns stable input/output arrays; no outputs change on failure.
  // Inputs MUST be original completed provider owners before first publication
  // or originals collected under completed Bind, never factory/canonical aliases.
  // This shadow ledger cannot establish native authority or authenticate owners.
  Error AcquireMany(const ImagePtr *originals,size_t count,ImagePtr *outputs) noexcept;
  uint64_t Prune() noexcept;
  BudgetObserver Observe() const noexcept;
  NativeReservation ReserveNative(uint64_t modeledBytes) const;
  NativeReservation ReserveNative(uint64_t modeledBytes,Error &) const noexcept;
  Stats Snapshot() const noexcept;
  Layout GetLayout() const noexcept;
  Limits GetLimits() const noexcept;
  uint64_t Namespace() const noexcept {return namespace_;}
  explicit operator bool() const noexcept {return index_!=nullptr;}
  void SetFailure(FailurePoint,uint64_t ordinal=1) noexcept;
  void ClearFailure() noexcept;
  void SetHook(Hook,void *context=nullptr) noexcept;
};
// A caller-owned, single-thread joined-native observation scope. This facade
// does not authenticate the caller or provide a native serial lease. The Ledger
// reference must remain alive and unchanged throughout this scope; copying or
// moving the scope, nesting installations, and cross-thread destruction are not
// supported. Receipts NEVER retain a Scope pointer or its statistics.
enum class WorkKind : uint8_t { ReferenceCopy,PreflightScratch,LoaderScratch,Dependency,DenseRoot,Other,Count };
constexpr size_t WorkKindCount=size_t(WorkKind::Count);
const char *Name(WorkKind) noexcept;
struct WorkBorrowStats {
  uint64_t requests=0,failures=0,sumBytes=0,maxBytes=0;
};
struct Counters;
struct ScopeStats {
  bool enabled=false,complete=true;
  Error firstError;
  uint64_t publicationAttempts=0,publicationSuccesses=0,publicationFallbacks=0,publicationNs=0;
  WorkBorrowStats workTotal,work[WorkKindCount]{};
  bool providerTracking=false;
  bool ownedTracking=false;WorkBorrowStats ownedBodies,ownedControls;
  bool operationProfiling=false;uint64_t operationContextIndexResolutions=0;
};
class AuditScope {
  Ledger *ledger_=nullptr;ScopeStats stats_;bool installed_=false,timing_=false,trackOwned_=false,trackProvider_=false;void *providerDomain_=nullptr;
  bool operationProfiling_=false,operationProfilingEnrolled_=false;
  void Note(Error) noexcept;
  void Add(uint64_t &,uint64_t) noexcept;
  friend ImagePtr Publish(ImagePtr) noexcept;
  friend NativeReservation BorrowWork(uint64_t,WorkKind) noexcept;
  friend ScopeStats CurrentStats() noexcept;
  friend struct detail::OwnedAccess;
  friend bool OwnedTrackingActive() noexcept;
  friend struct Counters;
  friend Counters CurrentCounters() noexcept;
  friend bool OperationProfilingActive() noexcept;
  friend OwnedOperationCounters CurrentOwnedOperationCounters() noexcept;
public:
  explicit AuditScope(Ledger &,bool timePublications=false,bool trackOwned=false,bool trackProvider=false,bool profileOperations=false) noexcept;
  ~AuditScope();
  AuditScope(const AuditScope &)=delete;AuditScope &operator=(const AuditScope &)=delete;
  AuditScope(AuditScope &&)=delete;AuditScope &operator=(AuditScope &&)=delete;
  ScopeStats Snapshot() const noexcept {return stats_;}
  void MarkIncomplete(Error error) noexcept {Note(error);}
};
using PublicationScope=AuditScope;
bool Active() noexcept;
ScopeStats CurrentStats() noexcept;
// Provider passes its fresh completed original immediately before first
// publication, after private-shadow recording. Failure returns that original
// unchanged and marks the active audit incomplete. Raw foreign inputs are not
// authenticated. No lookup or adoption is required when consumers copy aliases.
ImagePtr Publish(ImagePtr original) noexcept;
inline ImagePtr PublishImage(ImagePtr original) noexcept {return Publish(std::move(original));}
// Borrow-only shadow reservation; never use an empty token as a production
// failure or admission decision. Its destructor touches the common Budget only.
NativeReservation BorrowWork(uint64_t bytes,WorkKind kind=WorkKind::Other) noexcept;
// Narrow measurement reads: no copy of the expanded fixed scope statistics.
struct Counters {uint64_t publications=0,workRequests=0;};
Counters CurrentCounters() noexcept;
bool OperationProfilingActive() noexcept;
// Diagnostic read locks Budget; call outside the measured capture interval.
OwnedOperationCounters CurrentOwnedOperationCounters() noexcept;
bool OwnedTrackingActive() noexcept;
// Checked named-site planning for the pinned x64 C++17 MSVC Release STL.
// Unknown plans mark an owned-enabled scope incomplete and grant no credit.
constexpr uint64_t UnknownBytes=UINT64_MAX;
uint64_t PlanVectorBytes(uint64_t capacity,uint64_t elementBytes,uint64_t alignment) noexcept;
template<class T> uint64_t PlanVectorBytes(uint64_t capacity) noexcept {
  return PlanVectorBytes(capacity,sizeof(T),alignof(T));
}
uint64_t PlanStringBytes(uint64_t freshLength) noexcept;
uint64_t PlanStringCapacityBytes(uint64_t capacity) noexcept;
NativeReservation ReserveOwnedBody(uint64_t dynamicBound) noexcept;
NativeReservation ReserveOwnedBody(const BudgetRef &,uint64_t dynamicBound) noexcept;
// Intrusive reference to Budget only: no Ledger/Index/arena/Scope or payload.
class BudgetRef {
  detail::Budget *budget_=nullptr;
  explicit BudgetRef(detail::Budget *) noexcept;
  friend struct detail::OwnedAccess;
public:
  BudgetRef() noexcept=default;
  BudgetRef(const BudgetRef &) noexcept;BudgetRef(BudgetRef &&) noexcept;
  BudgetRef &operator=(const BudgetRef &) noexcept;BudgetRef &operator=(BudgetRef &&) noexcept;
  ~BudgetRef();
  static BudgetRef FromReservation(const NativeReservation &) noexcept;
  explicit operator bool() const noexcept {return budget_!=nullptr;}
  bool operator==(const BudgetRef &b) const noexcept {return budget_==b.budget_;}
  bool operator!=(const BudgetRef &b) const noexcept {return !(*this==b);}
};
// Same-thread LIFO observation override, e.g. inherited from an existing root
// on a preparation worker. An empty override disables owned helpers. It grants
// no publication/native authority and is never retained by an allocation.
class OwnedContextScope {
  BudgetRef context_;OwnedContextScope *previous_=nullptr;
  friend struct detail::OwnedAccess;
public:
  explicit OwnedContextScope(BudgetRef) noexcept;
  ~OwnedContextScope();
  OwnedContextScope(const OwnedContextScope &)=delete;OwnedContextScope &operator=(const OwnedContextScope &)=delete;
  OwnedContextScope(OwnedContextScope &&)=delete;OwnedContextScope &operator=(OwnedContextScope &&)=delete;
};
BudgetRef CurrentOwnedContext() noexcept;
bool ProviderTrackingActive() noexcept;
BudgetRef CurrentProviderContext() noexcept;
NativeReservation ReserveProviderBytes(const BudgetRef &,uint64_t bytes,bool metadata=false,Error *error=nullptr) noexcept;
void MarkProviderIncomplete(Error) noexcept;
namespace detail {
// Only the raw audit allocator emits this refusal, before object construction.
// Only helper operator-new failure is converted here, before construction.
// Holder/value/factory exceptions are never converted into refusal.
class AuditRefused final {
  AuditRefused() noexcept=default;
  friend void *AllocateOwned(const BudgetRef &,size_t,size_t,size_t);
};
void *AllocateOwned(const BudgetRef &,size_t count,size_t elementBytes,size_t alignment);
void FreeOwned(void *) noexcept;
template<class T> struct OwnedAllocator {
  using value_type=T;BudgetRef budget;
  explicit OwnedAllocator(BudgetRef b) noexcept:budget(std::move(b)){}
  template<class U> OwnedAllocator(const OwnedAllocator<U> &b) noexcept:budget(b.budget){}
  T *allocate(size_t n) {return static_cast<T*>(AllocateOwned(budget,n,sizeof(T),alignof(T)));}
  void deallocate(T *p,size_t) noexcept {FreeOwned(p);}
  template<class U> bool operator==(const OwnedAllocator<U> &b) const noexcept {return budget==b.budget;}
  template<class U> bool operator!=(const OwnedAllocator<U> &b) const noexcept {return !(*this==b);}
};
template<class T> struct OwnedHolder {
  // Reverse destruction order: release real vector/string backing first.
  NativeReservation body;T value;
  template<class... Args> OwnedHolder(NativeReservation b,Args&&... args)
      :body(std::move(b)),value(std::forward<Args>(args)...){}
};
template<class T> struct UniqueHolder {
  NativeReservation body;std::unique_ptr<T> value;
  template<class Factory> UniqueHolder(NativeReservation b,Factory&& factory)
      :body(std::move(b)),value(std::forward<Factory>(factory)()){}
};
}
// The bound covers directly owned dynamic storage only; inline object bytes are
// already in the observed allocate_shared rebound request. Unwrapped children,
// later growth, transfers and copies require separate accounting. Off is the
// original make_shared path. Quota refusal falls back before args are moved;
// value allocation/constructor failures propagate without a second attempt.
// Reserve the directly owned body BEFORE evaluating any allocation-producing
// copy. Inline T storage is accounted by the holder control. Empty reservation
// preserves ordinary make_shared; only pre-construction helper refusal retries.
template<class T,class... Args> std::shared_ptr<T> MakeSharedOwnedReserved(NativeReservation body,Args&&... args) {
  if(!body)return std::make_shared<T>(std::forward<Args>(args)...);
  using Value=typename std::remove_cv<T>::type;using Holder=detail::OwnedHolder<Value>;
  auto budget=BudgetRef::FromReservation(body);
  try {
    id_allocation_observer::Pause alreadyCharged;
    auto owner=std::allocate_shared<Holder>(detail::OwnedAllocator<Holder>(std::move(budget)),
        std::move(body),std::forward<Args>(args)...);
    T *address=&owner->value;return std::shared_ptr<T>(owner,address);
  } catch(const detail::AuditRefused &) {
    body={};return std::make_shared<T>(std::forward<Args>(args)...);
  }
}
template<class T,class... Args> std::shared_ptr<T> MakeSharedOwned(const BudgetRef &context,uint64_t dynamicBound,Args&&... args) {
  if(!context)return std::make_shared<T>(std::forward<Args>(args)...);
  return MakeSharedOwnedReserved<T>(ReserveOwnedBody(context,dynamicBound),std::forward<Args>(args)...);
}
template<class T,class... Args> std::shared_ptr<T> MakeSharedOwned(uint64_t dynamicBound,Args&&... args) {
  if(!OwnedTrackingActive())return std::make_shared<T>(std::forward<Args>(args)...);
  return MakeSharedOwned<T>(CurrentOwnedContext(),dynamicBound,std::forward<Args>(args)...);
}
// ReserveOwnedBody MUST run before the caller begins CopyGeometry or any other
// body allocation. The bound includes the raw T request for this variant. The
// factory returns unique_ptr<remove_cv_t<T>> and is invoked at most once. An
// empty reservation uses the original raw-object shared_ptr ownership path.
template<class T,class Factory> std::shared_ptr<T> MakeOwnedUnique(NativeReservation body,Factory&& factory) {
  using Value=typename std::remove_cv<T>::type;using Holder=detail::UniqueHolder<Value>;
  if(!body) {auto value=std::forward<Factory>(factory)();return std::shared_ptr<T>(value.release());}
  auto budget=BudgetRef::FromReservation(body);
  try {
    id_allocation_observer::Pause alreadyCharged;
    auto owner=std::allocate_shared<Holder>(detail::OwnedAllocator<Holder>(std::move(budget)),
        std::move(body),std::forward<Factory>(factory));
    T *address=owner->value.get();return std::shared_ptr<T>(owner,address);
  } catch(const detail::AuditRefused &) {
    body={};auto value=std::forward<Factory>(factory)();return std::shared_ptr<T>(value.release());
  }
}
namespace detail {
template<class T> struct ContextDeleter {
  mutable std::shared_ptr<const T> inner;BudgetRef budget;
  void operator()(const T *) const noexcept {inner.reset();}
};
}
// Roots opt in explicitly. This extra control allocation is fully observed.
// On audit refusal retain and return the exact existing owner, never rebuild T.
// Its final-strong deleter drops inner before weak-only control accounting ends.
template<class T> std::shared_ptr<T> TrackContext(std::shared_ptr<T> inner,const BudgetRef &context) {
  if(!context || !inner)return inner;
  using Value=typename std::remove_cv<T>::type;
  T *address=inner.get();
  try {
    return std::shared_ptr<T>(address,detail::ContextDeleter<Value>{inner,context},
        detail::OwnedAllocator<T>(context));
  } catch(const detail::AuditRefused &) {return inner;}
}
template<class T> std::shared_ptr<T> TrackContext(std::shared_ptr<T> inner) {
  return TrackContext(std::move(inner),CurrentOwnedContext());
}
template<class T> BudgetRef GetOwnedContext(const std::shared_ptr<T> &owner) noexcept {
  using Value=typename std::remove_cv<T>::type;
  if(const auto *context=std::get_deleter<detail::ContextDeleter<Value>>(owner))return context->budget;
  return {};
}
} // namespace renderer_clean::image_lease_audit
