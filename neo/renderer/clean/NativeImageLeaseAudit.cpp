// SPDX-License-Identifier: GPL-3.0-or-later
#include "NativeImageLeaseAudit.h"
#include "ProviderAllocationAudit.h"
#include <chrono>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <utility>

namespace renderer_clean::image_lease_audit {
namespace {
constexpr uint64_t SlotBytes=256,BookkeepingCeiling=512ull<<10;
Error Err(Code c,Domain d,uint64_t used=0,uint64_t additional=0,uint64_t limit=0) noexcept {return {c,d,used,additional,limit};}
bool Add(uint64_t &n,uint64_t count,uint64_t width=1) noexcept {
  if(width && count>(UINT64_MAX-n)/width)return false;n+=count*width;return true;
}
bool Fits(uint64_t used,uint64_t n,uint64_t limit) noexcept {return used<=limit && n<=limit-used;}
void Raise(Error e) {throw Failure(e);}
uint64_t HostIdentity() {
  static std::atomic<uint64_t> next{0};auto n=next.load(std::memory_order_relaxed);
  do {if(n==UINT64_MAX)Raise(Err(Code::NamespaceExhausted,Domain::Namespace,n,1,n));}
  while(!next.compare_exchange_weak(n,n+1,std::memory_order_relaxed));return n+1;
}
template<class T> struct Ref {
  T *p=nullptr;
  Ref() noexcept=default;
  explicit Ref(T *v,bool retain=true) noexcept:p(v){if(p && retain)p->Retain();}
  Ref(const Ref &v) noexcept:Ref(v.p){}
  Ref(Ref &&v) noexcept:p(v.p){v.p=nullptr;}
  Ref &operator=(Ref v) noexcept {std::swap(p,v.p);return *this;}
  ~Ref(){if(p)p->Release();}
  T *operator->() const noexcept{return p;}
};
struct Block {
  void *p=nullptr;
  Block() noexcept=default;
  explicit Block(uint64_t bytes) {
    if(bytes>(std::numeric_limits<size_t>::max)())Raise(Err(Code::UnsupportedLayout,Domain::Layout,0,bytes));
    if(bytes)p=::operator new(size_t(bytes),std::align_val_t(alignof(std::max_align_t)));
  }
  Block(const Block &)=delete;Block &operator=(const Block &)=delete;
  ~Block(){if(p)::operator delete(p,std::align_val_t(alignof(std::max_align_t)));}
};
}
namespace detail {
struct Budget {
  std::atomic<uint64_t> refs{1};Limits limits;mutable std::mutex mutex;Stats stats;
  uint64_t operationProfilingScopes=0;
  explicit Budget(Limits l):limits(l) {stats.host=HostIdentity();stats.metadataBytes=stats.nativeBytes=sizeof(Budget);stats.peakNativeBytes=sizeof(Budget);}
  void Retain() noexcept {refs.fetch_add(1,std::memory_order_relaxed);}
  void Release() noexcept {if(refs.fetch_sub(1,std::memory_order_acq_rel)==1)delete this;}
  Stats Snapshot() const noexcept {std::lock_guard<std::mutex> lock(mutex);return stats;}
  Error EnrollOperationProfiling() noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    if(operationProfilingScopes==UINT64_MAX)return Err(Code::Exhausted,Domain::Metadata,operationProfilingScopes,1,UINT64_MAX);
    ++operationProfilingScopes;return {};
  }
  void LeaveOperationProfiling() noexcept {std::lock_guard<std::mutex> lock(mutex);if(!operationProfilingScopes)std::terminate();--operationProfilingScopes;}
  OwnedOperationCounters OperationSnapshot() const noexcept {std::lock_guard<std::mutex> lock(mutex);return stats.operations;}
  void Peak() noexcept {stats.peakAssetBytes=std::max(stats.peakAssetBytes,stats.assetBytes);stats.peakNativeBytes=std::max(stats.peakNativeBytes,stats.nativeBytes);stats.peakVersions=std::max(stats.peakVersions,stats.liveVersions);stats.peakControls=std::max(stats.peakControls,stats.liveControls);}
  Error Metadata(uint64_t n) noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    if(!Fits(stats.metadataBytes,n,limits.metadataBytes))return Err(Code::CapacityExceeded,Domain::Metadata,stats.metadataBytes,n,limits.metadataBytes);
    if(!Fits(stats.nativeBytes,n,limits.nativeBytes))return Err(Code::CapacityExceeded,Domain::Native,stats.nativeBytes,n,limits.nativeBytes);
    stats.metadataBytes+=n;stats.nativeBytes+=n;Peak();return {};
  }
  void ReleaseMetadata(uint64_t n) noexcept {std::lock_guard<std::mutex> lock(mutex);stats.metadataBytes-=n;stats.nativeBytes-=n;}
  Error Scratch(uint64_t n) noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    if(!Fits(stats.scratchReservedBytes,n,limits.adoptionBytes))return Err(Code::CapacityExceeded,Domain::Scratch,stats.scratchReservedBytes,n,limits.adoptionBytes);
    if(!Fits(stats.nativeBytes,n,limits.nativeBytes))return Err(Code::CapacityExceeded,Domain::Native,stats.nativeBytes,n,limits.nativeBytes);
    stats.scratchReservedBytes+=n;stats.nativeBytes+=n;Peak();return {};
  }
  void ReleaseScratch(uint64_t n) noexcept {std::lock_guard<std::mutex> lock(mutex);stats.scratchReservedBytes-=n;stats.nativeBytes-=n;}
  void ScratchInUse(uint64_t n) noexcept {std::lock_guard<std::mutex> lock(mutex);stats.scratchInUseBytes=n;}
  Error Backing(uint64_t n) noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    if(!Fits(stats.assetBytes,n,limits.assetBytes))return Err(Code::CapacityExceeded,Domain::Asset,stats.assetBytes,n,limits.assetBytes);
    if(!Fits(stats.nativeBytes,n,limits.nativeBytes))return Err(Code::CapacityExceeded,Domain::Native,stats.nativeBytes,n,limits.nativeBytes);
    if(stats.liveVersions>=limits.versions)return Err(Code::Exhausted,Domain::Versions,stats.liveVersions,1,limits.versions);
    stats.assetBytes+=n;stats.nativeBytes+=n;++stats.liveVersions;Peak();return {};
  }
  void ReleaseBacking(uint64_t n) noexcept {std::lock_guard<std::mutex> lock(mutex);stats.assetBytes-=n;stats.nativeBytes-=n;--stats.liveVersions;}
  Error ModeledNative(uint64_t n) noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    if(!Fits(stats.nativeBytes,n,limits.nativeBytes))return Err(Code::CapacityExceeded,Domain::Native,stats.nativeBytes,n,limits.nativeBytes);
    stats.nativeBytes+=n;stats.modeledNativeBytes+=n;Peak();return {};
  }
  void ReleaseModeledNative(uint64_t n) noexcept {std::lock_guard<std::mutex> lock(mutex);stats.nativeBytes-=n;stats.modeledNativeBytes-=n;}
  Error Provider(uint64_t n,bool metadata) noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    if(metadata && !Fits(stats.metadataBytes,n,limits.metadataBytes))return Err(Code::CapacityExceeded,Domain::Metadata,stats.metadataBytes,n,limits.metadataBytes);
    if(!Fits(stats.nativeBytes,n,limits.nativeBytes))return Err(Code::CapacityExceeded,Domain::Native,stats.nativeBytes,n,limits.nativeBytes);
    stats.nativeBytes+=n;
    if(metadata){stats.metadataBytes+=n;stats.providerMetadataBytes+=n;}
    else {stats.providerBytes+=n;stats.peakProviderBytes=std::max(stats.peakProviderBytes,stats.providerBytes);}
    Peak();return {};
  }
  void ReleaseProvider(uint64_t n,bool metadata) noexcept {
    std::lock_guard<std::mutex> lock(mutex);stats.nativeBytes-=n;
    if(metadata){stats.metadataBytes-=n;stats.providerMetadataBytes-=n;}else stats.providerBytes-=n;
  }
  void ProviderFailed(Error error) noexcept {
    std::lock_guard<std::mutex> lock(mutex);if(stats.providerFailures!=UINT64_MAX)++stats.providerFailures;
    if(!stats.firstProviderError)stats.firstProviderError=error;
  }
  Error Owned(uint64_t n,uint8_t kind) noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    if(operationProfilingScopes){auto &v=kind==1?stats.operations.bodyReserveAttempts:stats.operations.controlReserveAttempts;if(v!=UINT64_MAX)++v;}
    if(!Fits(stats.nativeBytes,n,limits.nativeBytes))return Err(Code::CapacityExceeded,Domain::Native,stats.nativeBytes,n,limits.nativeBytes);
    if(operationProfilingScopes){auto &v=kind==1?stats.operations.bodyReserves:stats.operations.controlReserves;if(v!=UINT64_MAX)++v;}
    stats.nativeBytes+=n;
    auto &current=kind==1?stats.ownedBodyBytes:stats.ownedControlBytes;
    auto &peak=kind==1?stats.peakOwnedBodyBytes:stats.peakOwnedControlBytes;
    current+=n;peak=std::max(peak,current);Peak();return {};
  }
  void ReleaseOwned(uint64_t n,uint8_t kind) noexcept {
    std::lock_guard<std::mutex> lock(mutex);stats.nativeBytes-=n;
    if(operationProfilingScopes){auto &v=kind==1?stats.operations.bodyRefunds:stats.operations.controlRefunds;if(v!=UINT64_MAX)++v;}
    (kind==1?stats.ownedBodyBytes:stats.ownedControlBytes)-=n;
  }
  void OwnedAllocated(uint64_t control,uint64_t alignment,uint64_t raw) noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    if(stats.ownedControlAllocations!=UINT64_MAX)++stats.ownedControlAllocations;
    stats.maxOwnedControlRequestBytes=std::max(stats.maxOwnedControlRequestBytes,control);
    stats.maxOwnedControlAlignment=std::max(stats.maxOwnedControlAlignment,alignment);
    stats.maxOwnedRawRequestBytes=std::max(stats.maxOwnedRawRequestBytes,raw);
  }
  void OwnedFailed(Error error) noexcept {
    std::lock_guard<std::mutex> lock(mutex);if(stats.ownedReservationFailures!=UINT64_MAX)++stats.ownedReservationFailures;
    if(!stats.firstOwnedError)stats.firstOwnedError=error;
  }
  void OwnedDeallocated() noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    if(stats.ownedControlDeallocations!=UINT64_MAX)++stats.ownedControlDeallocations;
  }
  uint64_t Namespace() {
    std::lock_guard<std::mutex> lock(mutex);
    if(stats.namespaces==UINT64_MAX)Raise(Err(Code::NamespaceExhausted,Domain::Namespace,stats.namespaces,1,UINT64_MAX));
    return ++stats.namespaces;
  }
  void ControlRequest(uint64_t n,uint64_t align) noexcept {std::lock_guard<std::mutex> lock(mutex);++stats.allocatorRequests;stats.maxControlRequestBytes=std::max(stats.maxControlRequestBytes,n);stats.maxControlAlignment=std::max(stats.maxControlAlignment,align);}
  void Control(bool allocate) noexcept {std::lock_guard<std::mutex> lock(mutex);if(allocate)++stats.liveControls;else --stats.liveControls;Peak();}
  void Entry(bool add) noexcept {std::lock_guard<std::mutex> lock(mutex);if(add)++stats.indexEntries;else --stats.indexEntries;}
  void Committed(uint64_t add,uint64_t reuse) noexcept {std::lock_guard<std::mutex> lock(mutex);stats.adoptions+=add;stats.reuses+=reuse;}
  void Rollback() noexcept {std::lock_guard<std::mutex> lock(mutex);++stats.rollbacks;}
  void Pruned(uint64_t n) noexcept {std::lock_guard<std::mutex> lock(mutex);stats.pruned+=n;}
};
namespace {
struct MetadataReservation {
  Ref<Budget> budget;uint64_t bytes=0;bool scratch=false;
  MetadataReservation(Budget *b,uint64_t n,bool s=false):budget(b),bytes(n),scratch(s){const auto e=s?b->Scratch(n):b->Metadata(n);if(e)Raise(e);}
  ~MetadataReservation(){if(bytes){if(scratch)budget->ReleaseScratch(bytes);else budget->ReleaseMetadata(bytes);}}
  void Commit() noexcept {bytes=0;}
};
struct Arena {
  std::atomic<uint64_t> refs{1};Ref<Budget> budget;uint64_t metadataBytes;
  Block storage,freeStorage,usedStorage;std::mutex mutex;uint32_t capacity,freeCount;uint64_t failAt=0;
  static uint64_t Bytes(uint32_t n) noexcept {return sizeof(Arena)+uint64_t(n)*(SlotBytes+sizeof(uint32_t)+sizeof(uint8_t));}
  Arena(Budget *b,uint32_t n):budget(b),metadataBytes(Bytes(n)),storage(uint64_t(n)*SlotBytes),freeStorage(uint64_t(n)*sizeof(uint32_t)),usedStorage(n),capacity(n),freeCount(n) {
    auto *free=static_cast<uint32_t*>(freeStorage.p);for(uint32_t i=0;i<n;++i)free[i]=n-1-i;
    if(n)std::memset(usedStorage.p,0,n);
  }
  static Arena *Create(Budget *b,uint32_t n) {MetadataReservation reserve(b,Bytes(n));auto *a=new Arena(b,n);reserve.Commit();return a;}
  void Retain() noexcept {refs.fetch_add(1,std::memory_order_relaxed);}
  void Release() noexcept {
    if(refs.fetch_sub(1,std::memory_order_acq_rel)!=1)return;
    Ref<Budget> held=budget;const auto bytes=metadataBytes;delete this;held->ReleaseMetadata(bytes);
  }
  void SetFailure(uint64_t n) noexcept {std::lock_guard<std::mutex> lock(mutex);failAt=n;}
  void *Allocate(uint64_t bytes,size_t alignment) {
    budget->ControlRequest(bytes,uint64_t(alignment));
    if(!bytes || bytes>SlotBytes || alignment>alignof(std::max_align_t) || SlotBytes%alignment)Raise(Err(Code::UnsupportedLayout,Domain::Layout,0,bytes,SlotBytes));
    std::lock_guard<std::mutex> lock(mutex);
    if(failAt && !--failAt)Raise(Err(Code::InjectedFailure,Domain::Allocation,0,bytes,SlotBytes));
    if(!freeCount)Raise(Err(Code::Exhausted,Domain::Controls,capacity,1,capacity));
    const auto slot=static_cast<uint32_t*>(freeStorage.p)[--freeCount];auto *used=static_cast<uint8_t*>(usedStorage.p);
    if(used[slot])std::terminate();used[slot]=1;budget->Control(true);
    return static_cast<uint8_t*>(storage.p)+uint64_t(slot)*SlotBytes;
  }
  void Free(void *p) noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    const auto base=reinterpret_cast<uintptr_t>(storage.p),address=reinterpret_cast<uintptr_t>(p);
    if(address<base || (address-base)%SlotBytes || (address-base)/SlotBytes>=capacity || freeCount>=capacity)std::terminate();
    const auto slot=uint32_t((address-base)/SlotBytes);auto *used=static_cast<uint8_t*>(usedStorage.p);
    if(!used[slot])std::terminate();used[slot]=0;static_cast<uint32_t*>(freeStorage.p)[freeCount++]=slot;budget->Control(false);
  }
};
template<class T> struct ControlAllocator {
  using value_type=T;Ref<Arena> arena;
  explicit ControlAllocator(Arena *a) noexcept:arena(a){}
  template<class U> ControlAllocator(const ControlAllocator<U> &a) noexcept:arena(a.arena){}
  T *allocate(size_t n) {
    if(n>UINT64_MAX/sizeof(T))Raise(Err(Code::UnsupportedLayout,Domain::Layout,0,UINT64_MAX,SlotBytes));
    return static_cast<T*>(arena->Allocate(uint64_t(n)*sizeof(T),alignof(T)));
  }
  void deallocate(T *p,size_t) noexcept {arena->Free(p);}
  template<class U> bool operator==(const ControlAllocator<U> &a) const noexcept{return arena.p==a.arena.p;}
  template<class U> bool operator!=(const ControlAllocator<U> &a) const noexcept{return !(*this==a);}
};
struct Receipt;
enum class Phase : uint8_t { Empty,Staged,Active,Retiring,Reclaimed };
struct Entry {
  std::weak_ptr<Receipt> canonical;const native_frontend::Image *address=nullptr;
  native_frontend::ImageRevision revision;uint64_t generation=0,hash=0;uint32_t bucket=UINT32_MAX;Phase phase=Phase::Empty;
};
struct TransactionItem {
  std::shared_ptr<Receipt> receipt;uint64_t bytes=0,generation=0;
  uint32_t slot=UINT32_MAX;bool newEntry=false,reserved=false;
};
struct LockedOwner {std::shared_ptr<Receipt> receipt;uint32_t slot=UINT32_MAX;};
uint64_t Hash(const ImagePtr &p) noexcept {
  auto n=uint64_t(reinterpret_cast<uintptr_t>(p.get()));n^=p->revision.identity+0x9e3779b97f4a7c15ull+(n<<6)+(n>>2);
  n^=p->revision.revision+0x9e3779b97f4a7c15ull+(n<<6)+(n>>2);return n;
}
uint32_t Buckets(uint32_t n) noexcept {uint32_t b=2;while(b<n*2)b*=2;return b;}
}
struct Index {
  std::atomic<uint64_t> refs{1};Ref<Budget> budget;Ref<Arena> arena;Layout layout;
  Block entryStorage,bucketStorage,scratchStorage;Entry *entries;uint32_t *buckets;TransactionItem *items;LockedOwner *lockedOwners;uint32_t lockedCount=0;
  mutable std::mutex mutex;bool transactionActive=false;uint64_t activeNamespace=0;
  FailurePoint failure=FailurePoint::None;uint64_t failAt=0;Hook hook=nullptr;void *hookContext=nullptr;
  Index(Budget *b,Arena *a,Layout l):budget(b),arena(a),layout(l),entryStorage(l.entryStorageBytes),bucketStorage(l.bucketStorageBytes),scratchStorage(l.scratchPlanBytes),
      entries(static_cast<Entry*>(entryStorage.p)),buckets(static_cast<uint32_t*>(bucketStorage.p)),items(static_cast<TransactionItem*>(scratchStorage.p)),
      lockedOwners(l.transactionCapacity?reinterpret_cast<LockedOwner*>(static_cast<uint8_t*>(scratchStorage.p)+uint64_t(l.transactionCapacity)*sizeof(TransactionItem)):nullptr) {
    activeNamespace=b->Namespace();
    for(uint32_t i=0;i<b->limits.versions;++i)::new(static_cast<void*>(entries+i)) Entry;
    for(uint32_t i=0;i<l.transactionCapacity;++i){::new(static_cast<void*>(items+i)) TransactionItem;::new(static_cast<void*>(lockedOwners+i)) LockedOwner;}
    std::memset(buckets,0,size_t(l.bucketStorageBytes));
  }
  ~Index() {
    // With no Ledger handles, the last Receipt can retire directly into index
    // destruction without any later Prune call. Remove those scalar rows too.
    for(uint32_t i=0;i<budget->limits.versions;++i) {
      if(entries[i].phase!=Phase::Empty)budget->Entry(false);
      entries[i].~Entry();
    }
    for(uint32_t i=0;i<layout.transactionCapacity;++i){items[i].~TransactionItem();lockedOwners[i].~LockedOwner();}
  }
  static Index *Create(Budget *b,Arena *a,Layout l) {
    MetadataReservation meta(b,l.indexHeaderBytes+l.entryStorageBytes+l.bucketStorageBytes);MetadataReservation scratch(b,l.scratchPlanBytes,true);
    auto *p=new Index(b,a,l);meta.Commit();scratch.Commit();return p;
  }
  void Retain() noexcept {refs.fetch_add(1,std::memory_order_relaxed);}
  void Release() noexcept {
    if(refs.fetch_sub(1,std::memory_order_acq_rel)!=1)return;
    Ref<Budget> held=budget;const auto meta=layout.indexHeaderBytes+layout.entryStorageBytes+layout.bucketStorageBytes,scratch=layout.scratchPlanBytes;
    delete this;held->ReleaseScratch(scratch);held->ReleaseMetadata(meta);
  }
  void Invoke(HookPoint point) noexcept {
    Hook fn=nullptr;void *context=nullptr;{std::lock_guard<std::mutex> lock(mutex);fn=hook;context=hookContext;}
    if(fn)fn(point,context);
  }
  bool Inject(FailurePoint point) noexcept {
    std::lock_guard<std::mutex> lock(mutex);
    if(failure!=point || !failAt)return false;
    if(--failAt)return false;failure=FailurePoint::None;return true;
  }
  void Retiring(uint32_t slot,uint64_t generation) noexcept {
    std::lock_guard<std::mutex> lock(mutex);auto &e=entries[slot];
    if(e.generation!=generation || e.phase==Phase::Empty || e.phase==Phase::Reclaimed)std::terminate();e.phase=Phase::Retiring;
  }
  void Reclaimed(uint32_t slot,uint64_t generation) noexcept {
    std::lock_guard<std::mutex> lock(mutex);auto &e=entries[slot];if(e.generation!=generation)std::terminate();e.phase=Phase::Reclaimed;
  }
  uint64_t PruneLocked() noexcept {
    uint64_t n=0;
    for(uint32_t i=0;i<budget->limits.versions;++i) {
      auto &e=entries[i];if(e.phase!=Phase::Reclaimed)continue;
      if(e.bucket>=layout.bucketCount || buckets[e.bucket]!=i+1)std::terminate();buckets[e.bucket]=UINT32_MAX;
      e.canonical.reset();e.address=nullptr;e.revision={};e.hash=0;e.bucket=UINT32_MAX;e.phase=Phase::Empty;budget->Entry(false);++n;
    }
    budget->Pruned(n);return n;
  }
  std::shared_ptr<Receipt> FindLocked(const ImagePtr &,uint64_t,Error &);
  uint32_t StageLocked(const ImagePtr &p,uint64_t hash,Error &error) {
    uint32_t slot=UINT32_MAX;
    for(uint32_t i=0;i<budget->limits.versions;++i)if(entries[i].phase==Phase::Empty && entries[i].generation<UINT64_MAX){slot=i;break;}
    if(slot==UINT32_MAX){error=Err(Code::Exhausted,Domain::Index,budget->Snapshot().indexEntries,1,budget->limits.versions);return slot;}
    uint32_t bucket=UINT32_MAX;
    for(uint32_t step=0;step<layout.bucketCount;++step) {
      const auto at=(uint32_t(hash)+step)&(layout.bucketCount-1);
      if(buckets[at]==0 || buckets[at]==UINT32_MAX){bucket=at;break;}
    }
    if(bucket==UINT32_MAX){error=Err(Code::Exhausted,Domain::Index,layout.bucketCount,1,layout.bucketCount);return UINT32_MAX;}
    auto &e=entries[slot];++e.generation;e.address=p.get();e.revision=p->revision;e.hash=hash;e.phase=Phase::Staged;
    e.bucket=bucket;buckets[bucket]=slot+1;budget->Entry(true);return slot;
  }
  void Cleanup(size_t count) noexcept;
};
namespace {
struct Receipt {
  ImagePtr original;Index *index;const native_frontend::Image *address;native_frontend::ImageRevision revision;
  uint64_t bytes,generation;uint32_t slot;
  Receipt(const ImagePtr &p,Index *i,uint32_t s,uint64_t g,uint64_t n) noexcept:original(p),index(i),address(p.get()),revision(p?p->revision:native_frontend::ImageRevision{}),bytes(n),generation(g),slot(s){if(index)index->Retain();}
  ~Receipt() {
    if(!index)return; // Exact-type allocation probe has no asset/index authority.
    index->Retiring(slot,generation);index->Invoke(HookPoint::ReleaseRetiring);
    original.reset();index->Invoke(HookPoint::ReleaseBackingDropped);
    index->budget->ReleaseBacking(bytes);index->Reclaimed(slot,generation);index->Invoke(HookPoint::ReleaseReclaimed);
    auto *held=index;index=nullptr;held->Release();
  }
};
}
std::shared_ptr<Receipt> Index::FindLocked(const ImagePtr &p,uint64_t hash,Error &error) {
  for(uint32_t step=0;step<layout.bucketCount;++step) {
    const auto at=(uint32_t(hash)+step)&(layout.bucketCount-1),cell=buckets[at];
    if(!cell)break;if(cell==UINT32_MAX)continue;
    auto &e=entries[cell-1];if(e.hash!=hash || e.address!=p.get() || !(e.revision==p->revision))continue;
    uint32_t held=0;while(held<lockedCount && lockedOwners[held].slot!=cell-1)++held;
    if(held==lockedCount) {
      if(lockedCount==layout.transactionCapacity){error=Err(Code::Exhausted,Domain::Scratch,lockedCount,1,layout.transactionCapacity);return {};}
      // Never drop a successful weak lock while holding the index mutex: it
      // could have become the final strong receipt on another thread.
      lockedOwners[held].slot=cell-1;lockedOwners[held].receipt=e.canonical.lock();++lockedCount;
    }
    const auto &receipt=lockedOwners[held].receipt;
    if(!receipt) {if(e.phase!=Phase::Reclaimed)error=Err(Code::Retiring,Domain::Index,1,0,budget->limits.versions);if(error)return {};continue;}
    if(!receipt->original.owner_before(p) && !p.owner_before(receipt->original))return receipt;
    if(!receipt.owner_before(p) && !p.owner_before(receipt)){error=Err(Code::NotOriginal,Domain::Image);return {};}
  }
  return {};
}
void Index::Cleanup(size_t count) noexcept {
  for(size_t i=0;i<count;++i) {
    auto &item=items[i];
    if(item.reserved){budget->ReleaseBacking(item.bytes);if(item.slot!=UINT32_MAX)Reclaimed(item.slot,item.generation);item.reserved=false;}
    else if(item.newEntry && !item.receipt)Reclaimed(item.slot,item.generation);
    item.receipt.reset();item.bytes=0;item.generation=0;item.slot=UINT32_MAX;item.newEntry=false;
  }
  for(uint32_t i=0;i<lockedCount;++i){lockedOwners[i].receipt.reset();lockedOwners[i].slot=UINT32_MAX;}lockedCount=0;
  budget->ScratchInUse(0);{std::lock_guard<std::mutex> lock(mutex);PruneLocked();transactionActive=false;}
}
Layout Plan(Limits l) {
  Layout p;p.budgetBytes=sizeof(Budget);p.arenaHeaderBytes=sizeof(Arena);p.indexHeaderBytes=sizeof(Index);p.entryBytes=sizeof(Entry);p.transactionItemBytes=sizeof(TransactionItem);p.receiptBytes=sizeof(Receipt);p.lockedOwnerBytes=sizeof(LockedOwner);
  p.controlSlotAlignment=alignof(std::max_align_t);p.controlStorageBytes=uint64_t(l.controls)*SlotBytes;
  p.controlFreeListBytes=uint64_t(l.controls)*(sizeof(uint32_t)+sizeof(uint8_t));p.entryStorageBytes=uint64_t(l.versions)*sizeof(Entry);
  p.bucketCount=Buckets(l.versions);p.bucketStorageBytes=uint64_t(p.bucketCount)*sizeof(uint32_t);
  p.transactionCapacity=uint32_t(std::min<uint64_t>(l.versions,l.adoptionBytes/(sizeof(TransactionItem)+sizeof(LockedOwner))));p.scratchPlanBytes=uint64_t(p.transactionCapacity)*(sizeof(TransactionItem)+sizeof(LockedOwner));
  p.metadataPlanBytes=p.budgetBytes+p.arenaHeaderBytes+p.indexHeaderBytes+p.controlStorageBytes+p.controlFreeListBytes+p.entryStorageBytes+p.bucketStorageBytes;
  if(sizeof(Entry)>256 || sizeof(Budget)+sizeof(Arena)+sizeof(Index)+p.controlFreeListBytes>BookkeepingCeiling)
    Raise(Err(Code::UnsupportedLayout,Domain::Layout,0,sizeof(Entry),256));
  return p;
}
} // namespace detail

const char *Name(Code code) noexcept {
  switch(code) {
    case Code::Ok:return "Ok";case Code::InvalidInput:return "InvalidInput";case Code::CapacityExceeded:return "CapacityExceeded";
    case Code::Exhausted:return "Exhausted";case Code::Busy:return "Busy";case Code::Retiring:return "Retiring";
    case Code::StaleNamespace:return "StaleNamespace";case Code::UnsupportedLayout:return "UnsupportedLayout";
    case Code::AllocationFailure:return "AllocationFailure";case Code::InjectedFailure:return "InjectedFailure";
    case Code::NamespaceExhausted:return "NamespaceExhausted";case Code::NotOriginal:return "NotOriginal";
  }return "Unknown";
}
const char *Name(Domain domain) noexcept {
  switch(domain) {
    case Domain::None:return "None";case Domain::Image:return "Image";case Domain::Asset:return "Asset";case Domain::Native:return "Native";
    case Domain::Versions:return "Versions";case Domain::Controls:return "Controls";case Domain::Metadata:return "Metadata";
    case Domain::Scratch:return "Scratch";case Domain::Index:return "Index";case Domain::Namespace:return "Namespace";
    case Domain::Layout:return "Layout";case Domain::Allocation:return "Allocation";
  }return "Unknown";
}
BudgetObserver::BudgetObserver(detail::Budget *b) noexcept:budget_(b){if(budget_)budget_->Retain();}
BudgetObserver::BudgetObserver(const BudgetObserver &b) noexcept:BudgetObserver(b.budget_){}
BudgetObserver::BudgetObserver(BudgetObserver &&b) noexcept:budget_(b.budget_){b.budget_=nullptr;}
BudgetObserver &BudgetObserver::operator=(const BudgetObserver &b) noexcept {BudgetObserver copy(b);std::swap(budget_,copy.budget_);return *this;}
BudgetObserver &BudgetObserver::operator=(BudgetObserver &&b) noexcept {BudgetObserver copy(std::move(b));std::swap(budget_,copy.budget_);return *this;}
BudgetObserver::~BudgetObserver(){if(budget_)budget_->Release();}
Stats BudgetObserver::Snapshot() const noexcept {return budget_?budget_->Snapshot():Stats{};}
Ledger::Ledger(detail::Index *i,uint64_t n,bool add) noexcept:index_(i),namespace_(n){if(index_ && add)index_->Retain();}
Ledger::Ledger(const Ledger &l) noexcept:Ledger(l.index_,l.namespace_,true){}
Ledger::Ledger(Ledger &&l) noexcept:index_(l.index_),namespace_(l.namespace_){l.index_=nullptr;l.namespace_=0;}
Ledger &Ledger::operator=(const Ledger &l) noexcept {Ledger copy(l);std::swap(index_,copy.index_);std::swap(namespace_,copy.namespace_);return *this;}
Ledger &Ledger::operator=(Ledger &&l) noexcept {Ledger copy(std::move(l));std::swap(index_,copy.index_);std::swap(namespace_,copy.namespace_);return *this;}
Ledger::~Ledger(){if(index_)index_->Release();}
Ledger Ledger::Create(const Limits &limits) {Error error;auto ledger=Create(limits,error);if(error)Raise(error);return ledger;}
Ledger Ledger::Create(const Limits &l,Error &error) noexcept {
  error={};
  try {
    const Limits ceiling;
    if(!l.versions || !l.controls || l.versions>ceiling.versions || l.controls>ceiling.controls ||
       l.assetBytes>ceiling.assetBytes || l.nativeBytes>ceiling.nativeBytes || l.metadataBytes>ceiling.metadataBytes || l.adoptionBytes>ceiling.adoptionBytes)
      Raise(Err(Code::InvalidInput,Domain::Layout));
    const auto plan=detail::Plan(l);
    if(plan.metadataPlanBytes>l.metadataBytes)Raise(Err(Code::CapacityExceeded,Domain::Metadata,0,plan.metadataPlanBytes,l.metadataBytes));
    if(!Fits(plan.metadataPlanBytes,plan.scratchPlanBytes,l.nativeBytes))Raise(Err(Code::CapacityExceeded,Domain::Native,plan.metadataPlanBytes,plan.scratchPlanBytes,l.nativeBytes));
    // Each explicit heap request has a checked size in the fixed metadata plan.
    // Canonical allocate_shared controls never use this bootstrap heap path.
    Ref<detail::Budget> budget(new detail::Budget(l),false);
    Ref<detail::Arena> arena(detail::Arena::Create(budget.p,l.controls),false);
    Ref<detail::Index> index(detail::Index::Create(budget.p,arena.p,plan),false);
    {
      // Probe the exact Receipt allocate_shared rebound request at enablement.
      // Every real allocation is checked again; there is no oversized fallback.
      auto probe=std::allocate_shared<detail::Receipt>(detail::ControlAllocator<detail::Receipt>(arena.p),
          ImagePtr{},static_cast<detail::Index*>(nullptr),uint32_t(UINT32_MAX),uint64_t(0),uint64_t(0));
      const auto measured=budget->Snapshot();index->layout.controlRequestBytes=measured.maxControlRequestBytes;
      index->layout.controlRequestAlignment=measured.maxControlAlignment;probe.reset();
    }
    return Ledger(index.p,index->activeNamespace,true);
  } catch(const Failure &f){error=f.error;}
    catch(const std::bad_alloc &){error=Err(Code::AllocationFailure,Domain::Allocation);}
    catch(...){error=Err(Code::AllocationFailure,Domain::Allocation);}
  return {};
}
Ledger Ledger::NewNamespace() const {Error error;auto result=NewNamespace(error);if(error)Raise(error);return result;}
Ledger Ledger::NewNamespace(Error &error) const noexcept {
  error={};if(!index_){error=Err(Code::InvalidInput,Domain::Namespace);return {};}
  Ref<detail::Index> held(index_);
  try {
    std::lock_guard<std::mutex> lock(held->mutex);
    if(held->transactionActive){error=Err(Code::Busy,Domain::Scratch);return {};}
    if(namespace_!=held->activeNamespace){error=Err(Code::StaleNamespace,Domain::Namespace,namespace_,0,held->activeNamespace);return {};}
    const auto next=held->budget->Namespace();held->activeNamespace=next;return Ledger(held.p,next,true);
  } catch(const Failure &f){error=f.error;}
    catch(...){error=Err(Code::AllocationFailure,Domain::Allocation);}
  return {};
}
Cost Ledger::CapacityCheckedCost(const ImagePtr &image) noexcept {
  Cost result;
  if(!image || !image->revision.Valid() || !image->width || !image->height){result.error=Err(Code::InvalidInput,Domain::Image);return result;}
  uint64_t bytes=sizeof(native_frontend::Image)+result.originalOwnerAllowance,represented=0;
  bool valid=Add(bytes,image->rgba.capacity()) && Add(bytes,image->packed.capacity()) &&
      Add(bytes,image->mips.capacity(),sizeof(native_frontend::Image::Mip));
  const std::string *strings[]={&image->program,&image->binaryName,&image->resolvedBinaryPath};
  for(const auto *str:strings) {
    valid=valid && Add(bytes,str->capacity()) && Add(bytes,1);
    valid=valid && Add(represented,str->size());
  }
  valid=valid && Add(represented,image->rgba.size()) && Add(represented,image->packed.size()) &&
      Add(represented,image->mips.size(),sizeof(native_frontend::Image::Mip));
  if(!valid){result.error=Err(Code::CapacityExceeded,Domain::Image,0,UINT64_MAX,UINT64_MAX);return result;}
  result.bytes=bytes;result.representedBytes=represented;return result;
}
AcquireResult Ledger::Acquire(const ImagePtr &original) noexcept {AcquireResult result;result.error=AcquireMany(&original,1,&result.image);return result;}
Error Ledger::AcquireMany(const ImagePtr *originals,size_t count,ImagePtr *outputs) noexcept {
  if(!index_)return Err(Code::InvalidInput,Domain::Namespace);
  Ref<detail::Index> held(index_);const auto namespaceId=namespace_;
  if(count && (!originals || !outputs))return Err(Code::InvalidInput,Domain::Image);
  if(count>held->layout.transactionCapacity)return Err(Code::Exhausted,Domain::Scratch,0,uint64_t(count),held->layout.transactionCapacity);
  try {
    std::lock_guard<std::mutex> lock(held->mutex);
    if(namespaceId!=held->activeNamespace)return Err(Code::StaleNamespace,Domain::Namespace,namespaceId,0,held->activeNamespace);
    if(held->transactionActive)return Err(Code::Busy,Domain::Scratch);
    if(!count)return {};
    held->transactionActive=true;held->PruneLocked();
  } catch(...){return Err(Code::AllocationFailure,Domain::Allocation);}
  held->budget->ScratchInUse(held->layout.scratchPlanBytes); // Exclusive fixed transaction/weak-lock backing.
  Error error;uint64_t adopted=0,reused=0;
  try {
    for(size_t i=0;i<count;++i) {
      const auto &original=originals[i];const auto cost=CapacityCheckedCost(original);if(cost.error)Raise(cost.error);
      auto &item=held->items[i];const auto hash=detail::Hash(original);
      {
        std::lock_guard<std::mutex> lock(held->mutex);
        item.receipt=held->FindLocked(original,hash,error);if(error)Raise(error);
        if(item.receipt) {
          if(item.receipt->bytes!=cost.bytes)Raise(Err(Code::InvalidInput,Domain::Image,item.receipt->bytes,cost.bytes,item.receipt->bytes));
          ++reused;continue;
        }
        error=held->budget->Backing(cost.bytes);if(error)Raise(error);
        item.reserved=true;item.bytes=cost.bytes;
        item.slot=held->StageLocked(original,hash,error);if(error)Raise(error);
        item.generation=held->entries[item.slot].generation;item.newEntry=true;
      }
      held->Invoke(HookPoint::AfterBackingReserved);
      if(held->Inject(FailurePoint::AfterBackingReserve))Raise(Err(Code::InjectedFailure,Domain::Allocation));
      item.receipt=std::allocate_shared<detail::Receipt>(detail::ControlAllocator<detail::Receipt>(held->arena.p),
          original,held.p,item.slot,item.generation,cost.bytes);
      item.reserved=false; // Receipt now owns the backing refund and retirement.
      {
        std::lock_guard<std::mutex> lock(held->mutex);held->entries[item.slot].canonical=item.receipt;
      }
      ++adopted;
    }
    held->Invoke(HookPoint::BeforePublish);
    if(held->Inject(FailurePoint::BeforePublish))Raise(Err(Code::InjectedFailure,Domain::Allocation));
    {
      std::lock_guard<std::mutex> lock(held->mutex);
      for(size_t i=0;i<count;++i)if(held->items[i].newEntry)held->entries[held->items[i].slot].phase=detail::Phase::Active;
    }
    held->budget->Committed(adopted,reused);
    // All reservations/constructions succeeded. Aliasing and move assignment
    // allocate no control storage; old output destruction runs outside locks.
    for(size_t i=0;i<count;++i)outputs[i]=ImagePtr(held->items[i].receipt,held->items[i].receipt->address);
  } catch(const Failure &f){error=f.error;}
    catch(const std::bad_alloc &){error=Err(Code::AllocationFailure,Domain::Allocation);}
    catch(...){error=Err(Code::AllocationFailure,Domain::Allocation);}
  if(error)held->budget->Rollback();
  // No index/budget/arena mutex is held during any final-strong destruction.
  held->Cleanup(count);return error;
}
uint64_t Ledger::Prune() noexcept {
  if(!index_)return 0;Ref<detail::Index> held(index_);
  std::lock_guard<std::mutex> lock(held->mutex);return held->PruneLocked();
}
NativeReservation::NativeReservation(detail::Budget *b,uint64_t n,uint8_t kind) noexcept:budget_(b),bytes_(n),kind_(kind){if(budget_)budget_->Retain();}
NativeReservation::NativeReservation(NativeReservation &&r) noexcept:budget_(r.budget_),bytes_(r.bytes_),kind_(r.kind_){r.budget_=nullptr;r.bytes_=0;r.kind_=0;}
NativeReservation &NativeReservation::operator=(NativeReservation &&r) noexcept {NativeReservation copy(std::move(r));std::swap(budget_,copy.budget_);std::swap(bytes_,copy.bytes_);std::swap(kind_,copy.kind_);return *this;}
NativeReservation::~NativeReservation(){if(budget_){if(kind_>=3)budget_->ReleaseProvider(bytes_,kind_==4);else if(kind_)budget_->ReleaseOwned(bytes_,kind_);else budget_->ReleaseModeledNative(bytes_);budget_->Release();}}
NativeReservation Ledger::ReserveNative(uint64_t n) const {Error e;auto r=ReserveNative(n,e);if(e)Raise(e);return r;}
NativeReservation Ledger::ReserveNative(uint64_t n,Error &error) const noexcept {
  error={};if(!index_){error=Err(Code::InvalidInput,Domain::Namespace);return {};}
  Ref<detail::Index> held(index_);std::lock_guard<std::mutex> lock(held->mutex);
  if(namespace_!=held->activeNamespace){error=Err(Code::StaleNamespace,Domain::Namespace,namespace_,0,held->activeNamespace);return {};}
  error=held->budget->ModeledNative(n);if(error)return {};return NativeReservation(held->budget.p,n);
}
BudgetObserver Ledger::Observe() const noexcept {return BudgetObserver(index_?index_->budget.p:nullptr);}
Stats Ledger::Snapshot() const noexcept {return index_?index_->budget->Snapshot():Stats{};}
Layout Ledger::GetLayout() const noexcept {return index_?index_->layout:Layout{};}
Limits Ledger::GetLimits() const noexcept {return index_?index_->budget->limits:Limits{};}
void Ledger::SetFailure(FailurePoint point,uint64_t ordinal) noexcept {
  if(!index_)return;
  {std::lock_guard<std::mutex> lock(index_->mutex);index_->failure=point==FailurePoint::BeforeControlAllocate?FailurePoint::None:point;index_->failAt=ordinal;}
  index_->arena->SetFailure(point==FailurePoint::BeforeControlAllocate?ordinal:0);
}
void Ledger::ClearFailure() noexcept {SetFailure(FailurePoint::None,0);}
void Ledger::SetHook(Hook hook,void *context) noexcept {if(index_){std::lock_guard<std::mutex> lock(index_->mutex);index_->hook=hook;index_->hookContext=context;}}
namespace {
// Thread-local observation only. No receipt, allocator, budget, retirement
// state or work reservation points back to this caller-owned scope.
thread_local AuditScope *activeAuditScope=nullptr;
thread_local OwnedContextScope *activeOwnedContext=nullptr;
}
const char *Name(WorkKind kind) noexcept {
  switch(kind) {
    case WorkKind::ReferenceCopy:return "ReferenceCopy";
    case WorkKind::PreflightScratch:return "PreflightScratch";
    case WorkKind::LoaderScratch:return "LoaderScratch";
    case WorkKind::Dependency:return "Dependency";
    case WorkKind::DenseRoot:return "DenseRoot";
    case WorkKind::Other:return "Other";
    case WorkKind::Count:return "Invalid";
  }return "Invalid";
}
void AuditScope::Note(Error error) noexcept {
  stats_.complete=false;
  if(!error)error=Err(Code::InvalidInput,Domain::Namespace);
  if(!stats_.firstError)stats_.firstError=error;
}
void AuditScope::Add(uint64_t &counter,uint64_t n) noexcept {
  if(n>UINT64_MAX-counter) {
    const auto before=counter;counter=UINT64_MAX;
    Note(Err(Code::CapacityExceeded,Domain::Metadata,before,n,UINT64_MAX));
  } else counter+=n;
}
AuditScope::AuditScope(Ledger &ledger,bool timing,bool owned,bool provider,bool operations) noexcept:ledger_(&ledger),timing_(timing),trackOwned_(owned),trackProvider_(provider),operationProfiling_(operations) {
  if(!ledger){Note(Err(Code::InvalidInput,Domain::Namespace));return;}
  if(activeAuditScope){Note(Err(Code::Busy,Domain::Namespace,1,1,1));return;}
  activeAuditScope=this;installed_=true;stats_.enabled=true;stats_.ownedTracking=owned;stats_.providerTracking=provider;
  if(operations){const auto error=ledger.index_->budget->EnrollOperationProfiling();if(error){Note(error);operationProfiling_=false;}else operationProfilingEnrolled_=true;}
  stats_.operationProfiling=operationProfiling_;
  if(provider)providerDomain_=provider_allocation_audit::detail::BeginSession(CurrentProviderContext(),operationProfiling_);
}
AuditScope::~AuditScope() {
  if(providerDomain_)provider_allocation_audit::detail::EndSession(providerDomain_);
  if(operationProfilingEnrolled_)ledger_->index_->budget->LeaveOperationProfiling();
  // Single joined-thread RAII contract: a rejected nested scope never changes
  // the installed caller. Provider records/observers may retain their bounded
  // metadata after EndSession releases this caller reference.
  if(installed_ && activeAuditScope==this)activeAuditScope=nullptr;
}
bool Active() noexcept {return activeAuditScope!=nullptr;}
ScopeStats CurrentStats() noexcept {return activeAuditScope?activeAuditScope->stats_:ScopeStats{};}
bool OperationProfilingActive() noexcept {return activeAuditScope && activeAuditScope->operationProfiling_;}
OwnedOperationCounters CurrentOwnedOperationCounters() noexcept {
  if(!OperationProfilingActive())return {};
  auto result=activeAuditScope->ledger_->index_->budget->OperationSnapshot();
  result.contextIndexResolutions=activeAuditScope->stats_.operationContextIndexResolutions;return result;
}
ImagePtr Publish(ImagePtr original) noexcept {
  auto *scope=activeAuditScope;if(!scope)return original;
  const auto start=scope->timing_?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  scope->Add(scope->stats_.publicationAttempts,1);ImagePtr published;
  try {
    auto acquired=scope->ledger_->Acquire(original);
    if(!acquired.error && acquired.image && original && acquired.image.get()==original.get() &&
        acquired.image->revision==original->revision) {
      published=std::move(acquired.image);scope->Add(scope->stats_.publicationSuccesses,1);
    } else {
      scope->Note(acquired.error?acquired.error:Err(Code::InvalidInput,Domain::Image));
    }
  } catch(...) {
    // Audit failures have no authority to alter a successful native load.
    scope->Note(Err(Code::AllocationFailure,Domain::Allocation));
  }
  if(!published) {scope->Add(scope->stats_.publicationFallbacks,1);published=std::move(original);}
  if(scope->timing_)scope->Add(scope->stats_.publicationNs,uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count()));
  return published;
}
NativeReservation BorrowWork(uint64_t bytes,WorkKind kind) noexcept {
  auto *scope=activeAuditScope;if(!scope)return {};
  const auto ordinal=size_t(kind);const bool valid=ordinal<WorkKindCount;
  auto &row=scope->stats_.work[valid?ordinal:size_t(WorkKind::Other)];auto &total=scope->stats_.workTotal;
  scope->Add(row.requests,1);scope->Add(total.requests,1);
  scope->Add(row.sumBytes,bytes);scope->Add(total.sumBytes,bytes);
  row.maxBytes=std::max(row.maxBytes,bytes);total.maxBytes=std::max(total.maxBytes,bytes);
  Error error;NativeReservation reservation;
  if(!valid)error=Err(Code::InvalidInput,Domain::Layout,ordinal,0,WorkKindCount);
  else try {reservation=scope->ledger_->ReserveNative(bytes,error);}
    catch(...) {error=Err(Code::AllocationFailure,Domain::Allocation);}
  if(error || !reservation) {
    scope->Note(error?error:Err(Code::AllocationFailure,Domain::Allocation));
    scope->Add(row.failures,1);scope->Add(total.failures,1);
    return {};
  }
  // Release never consults scope or statistics: only the retained ancestor.
  return reservation;
}
BudgetRef::BudgetRef(detail::Budget *budget) noexcept:budget_(budget){if(budget_)budget_->Retain();}
BudgetRef::BudgetRef(const BudgetRef &b) noexcept:BudgetRef(b.budget_){}
BudgetRef::BudgetRef(BudgetRef &&b) noexcept:budget_(b.budget_){b.budget_=nullptr;}
BudgetRef &BudgetRef::operator=(const BudgetRef &b) noexcept {BudgetRef copy(b);std::swap(budget_,copy.budget_);return *this;}
BudgetRef &BudgetRef::operator=(BudgetRef &&b) noexcept {BudgetRef copy(std::move(b));std::swap(budget_,copy.budget_);return *this;}
BudgetRef::~BudgetRef(){if(budget_)budget_->Release();}
BudgetRef BudgetRef::FromReservation(const NativeReservation &r) noexcept {return BudgetRef(r.budget_);}
OwnedContextScope::OwnedContextScope(BudgetRef context) noexcept:context_(std::move(context)),previous_(activeOwnedContext){activeOwnedContext=this;}
OwnedContextScope::~OwnedContextScope(){if(activeOwnedContext==this)activeOwnedContext=previous_;}
namespace detail {
struct OwnedAccess {
  static Budget *Get(const BudgetRef &b) noexcept {return b.budget_;}
  static Budget *Get(const NativeReservation &r) noexcept {return r.budget_;}
  static bool Tracking() noexcept {
    if(activeOwnedContext)return bool(activeOwnedContext->context_);
    return activeAuditScope && activeAuditScope->trackOwned_;
  }
  static void Note(Error error) noexcept {
    if(activeAuditScope && (activeAuditScope->trackOwned_ || activeAuditScope->trackProvider_))activeAuditScope->Note(error);
  }
  static void Request(bool control,uint64_t bytes) noexcept {
    if(!activeAuditScope || !activeAuditScope->trackOwned_)return;
    auto &row=control?activeAuditScope->stats_.ownedControls:activeAuditScope->stats_.ownedBodies;
    activeAuditScope->Add(row.requests,1);
    if(bytes!=UnknownBytes){activeAuditScope->Add(row.sumBytes,bytes);row.maxBytes=std::max(row.maxBytes,bytes);}
  }
  static void Failed(bool control,Budget *budget,Error error) noexcept {
    if(budget)budget->OwnedFailed(error);Note(error);
    if(activeAuditScope && activeAuditScope->trackOwned_) {
      auto &row=control?activeAuditScope->stats_.ownedControls:activeAuditScope->stats_.ownedBodies;
      activeAuditScope->Add(row.failures,1);
    }
  }
  static BudgetRef Current() noexcept {
    if(activeOwnedContext)return activeOwnedContext->context_;
    if(!Tracking())return {};
    return ScopeContext();
  }
  static BudgetRef ScopeContext() noexcept {
    auto *scope=activeAuditScope;if(!scope)return {};
    if(!scope->ledger_->index_){Note(Err(Code::InvalidInput,Domain::Namespace));return {};}
    Ref<Index> held(scope->ledger_->index_);std::lock_guard<std::mutex> lock(held->mutex);
    if(scope->operationProfiling_ && scope->stats_.operationContextIndexResolutions!=UINT64_MAX)++scope->stats_.operationContextIndexResolutions;
    if(scope->ledger_->namespace_!=held->activeNamespace) {
      Note(Err(Code::StaleNamespace,Domain::Namespace,scope->ledger_->namespace_,0,held->activeNamespace));return {};
    }
    return BudgetRef(held->budget.p);
  }
  static bool ProviderActive() noexcept {return activeAuditScope && activeAuditScope->trackProvider_;}
  static void ProviderNote(Error error) noexcept {if(ProviderActive())activeAuditScope->Note(error);}
  static NativeReservation ProviderReserve(const BudgetRef &context,uint64_t bytes,bool metadata,Error &error) noexcept {
    auto *budget=Get(context);if(!budget){error=Err(Code::InvalidInput,Domain::Namespace);ProviderNote(error);return {};}
    if(bytes==UnknownBytes)error=Err(Code::UnsupportedLayout,Domain::Layout);
    else error=budget->Provider(bytes,metadata);
    if(error){budget->ProviderFailed(error);ProviderNote(error);return {};}
    return NativeReservation(budget,bytes,metadata?4:3);
  }
  static NativeReservation Reserve(Budget *budget,uint64_t bytes,uint8_t kind,Error &error) noexcept {
    error=budget->Owned(bytes,kind);return error?NativeReservation{}:NativeReservation(budget,bytes,kind);
  }
};
namespace {
struct OwnedHeader {
  NativeReservation charge;void *base;
  OwnedHeader(NativeReservation reservation,void *allocation) noexcept:charge(std::move(reservation)),base(allocation){}
};
}
void *AllocateOwned(const BudgetRef &context,size_t count,size_t elementBytes,size_t alignment) {
  auto *budget=OwnedAccess::Get(context);uint64_t control=0,raw=sizeof(OwnedHeader);Error error;
  const uint64_t effectiveAlignment=std::max<uint64_t>(alignment,alignof(OwnedHeader));
  if(!budget || !count || !elementBytes || !alignment || (alignment&(alignment-1)))
    error=Err(Code::InvalidInput,Domain::Layout);
  else if(!Add(control,count,elementBytes) || !Add(raw,control) || !Add(raw,effectiveAlignment-1) || raw>SIZE_MAX)
    error=Err(Code::CapacityExceeded,Domain::Layout,0,UnknownBytes,SIZE_MAX);
  OwnedAccess::Request(true,error?UnknownBytes:raw);
  if(error){OwnedAccess::Failed(true,budget,error);throw AuditRefused{};}
  auto charge=OwnedAccess::Reserve(budget,raw,2,error);
  if(error){OwnedAccess::Failed(true,budget,error);throw AuditRefused{};}
  void *base=nullptr;
  try {id_allocation_observer::Pause alreadyCharged;base=::operator new(size_t(raw));}
    catch(const std::bad_alloc &) {
      // Only this helper allocation failed: no Holder/T/factory construction
      // has begun. Permit one ordinary construction, or preserve TrackContext's
      // existing owner. Constructor failures outside this call never retry.
      OwnedAccess::Failed(true,budget,Err(Code::AllocationFailure,Domain::Allocation));throw AuditRefused{};
    }
  if(!base){OwnedAccess::Failed(true,budget,Err(Code::AllocationFailure,Domain::Allocation));throw AuditRefused{};}
  const auto first=reinterpret_cast<uintptr_t>(base)+sizeof(OwnedHeader);
  const auto aligned=(first+effectiveAlignment-1)&~uintptr_t(effectiveAlignment-1);
  auto *header=reinterpret_cast<OwnedHeader*>(aligned-sizeof(OwnedHeader));
  ::new(static_cast<void*>(header)) OwnedHeader(std::move(charge),base);
  budget->OwnedAllocated(control,alignment,raw);
  return reinterpret_cast<void*>(aligned);
}
void FreeOwned(void *address) noexcept {
  if(!address)return;
  auto *header=reinterpret_cast<OwnedHeader*>(static_cast<unsigned char*>(address)-sizeof(OwnedHeader));
  // Never inspect a header after freeing it. The moved charge pins only Budget.
  auto charge=std::move(header->charge);auto *budget=OwnedAccess::Get(charge);void *base=header->base;
  header->~OwnedHeader();{id_allocation_observer::Pause alreadyCharged;::operator delete(base);}
  budget->OwnedDeallocated(); // Physical allocation is already gone.
}
}
bool OwnedTrackingActive() noexcept {return detail::OwnedAccess::Tracking();}
BudgetRef CurrentOwnedContext() noexcept {return detail::OwnedAccess::Current();}
bool ProviderTrackingActive() noexcept {return detail::OwnedAccess::ProviderActive();}
BudgetRef CurrentProviderContext() noexcept {return ProviderTrackingActive()?detail::OwnedAccess::ScopeContext():BudgetRef{};}
void MarkProviderIncomplete(Error error) noexcept {detail::OwnedAccess::ProviderNote(error);}
NativeReservation ReserveProviderBytes(const BudgetRef &context,uint64_t bytes,bool metadata,Error *output) noexcept {
  Error error;auto result=detail::OwnedAccess::ProviderReserve(context,bytes,metadata,error);if(output)*output=error;return result;
}
Counters CurrentCounters() noexcept {
  if(!activeAuditScope)return {};
  return {activeAuditScope->stats_.publicationAttempts,activeAuditScope->stats_.workTotal.requests};
}
NativeReservation ReserveOwnedBody(const BudgetRef &context,uint64_t bytes) noexcept {
  if(!context)return {};
  auto *budget=detail::OwnedAccess::Get(context);detail::OwnedAccess::Request(false,bytes);
  if(bytes==UnknownBytes) {
    detail::OwnedAccess::Failed(false,budget,Err(Code::UnsupportedLayout,Domain::Layout));return {};
  }
  Error error;auto charge=detail::OwnedAccess::Reserve(budget,bytes,1,error);
  if(error)detail::OwnedAccess::Failed(false,budget,error);return charge;
}
NativeReservation ReserveOwnedBody(uint64_t bytes) noexcept {
  if(!OwnedTrackingActive())return {};
  return ReserveOwnedBody(CurrentOwnedContext(),bytes);
}
namespace {
uint64_t UnknownPlan(Code code=Code::UnsupportedLayout) noexcept {
  if(OwnedTrackingActive())detail::OwnedAccess::Note(Err(code,Domain::Layout));return UnknownBytes;
}
constexpr bool PinnedOwnedPlans() noexcept {
#if defined(_MSC_VER) && _MSC_VER==1944 && defined(_MSVC_STL_VERSION) && _MSVC_STL_VERSION==143 && defined(_MSVC_STL_UPDATE) && _MSVC_STL_UPDATE==202503L && defined(_M_X64) && defined(_MSVC_LANG) && _MSVC_LANG==201703L && !defined(_DEBUG) && defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL==0
  return true;
#else
  return false;
#endif
}
}
uint64_t PlanVectorBytes(uint64_t capacity,uint64_t width,uint64_t alignment) noexcept {
  if(!capacity)return 0;
  if(!PinnedOwnedPlans() || !width || !alignment || (alignment&(alignment-1)))return UnknownPlan();
  uint64_t bytes=0;
  if(!Add(bytes,capacity,width) || bytes>uint64_t(PTRDIFF_MAX))return UnknownPlan(Code::CapacityExceeded);
  // MSVC x64 non-over-aligned Release STL backing requests +39 for >=4096.
  // Over-aligned backing instead uses the aligned-new bytes argument directly.
  if(alignment<=__STDCPP_DEFAULT_NEW_ALIGNMENT__ && bytes>=4096 && !Add(bytes,39))return UnknownPlan(Code::CapacityExceeded);
  return bytes;
}
uint64_t PlanStringCapacityBytes(uint64_t capacity) noexcept {
  if(!PinnedOwnedPlans())return UnknownPlan();
  if(capacity<=15)return 0;
  if(capacity>=uint64_t(PTRDIFF_MAX))return UnknownPlan(Code::CapacityExceeded);
  return PlanVectorBytes(capacity+1,1,alignof(char));
}
uint64_t PlanStringBytes(uint64_t length) noexcept {
  if(!PinnedOwnedPlans())return UnknownPlan();
  if(length<=15)return 0;
  if(length>=uint64_t(PTRDIFF_MAX))return UnknownPlan(Code::CapacityExceeded);
  return PlanStringCapacityBytes(length|uint64_t(15));
}
} // namespace renderer_clean::image_lease_audit
