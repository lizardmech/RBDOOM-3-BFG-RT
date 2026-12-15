// SPDX-License-Identifier: GPL-3.0-or-later
#include "ProviderAllocationAudit.h"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <new>
#include <thread>
#include <utility>
namespace renderer_clean::provider_allocation_audit {
namespace {
using namespace image_lease_audit;
using Family=id_allocation_observer::Family;
using Ticket=id_allocation_observer::Ticket;
constexpr uint32_t Capacity=4096,Buckets=8192,Empty=UINT32_MAX;
std::mutex domainsMutex;detail::State *domains=nullptr;
uint64_t profiledDomains=0;OperationCounters operationCounters;
std::atomic<uint64_t> liveIndexedRecords{0};
thread_local detail::State *session=nullptr,*transaction=nullptr;
thread_local uint64_t attachedDepth=0;
Error AuditError(Code code,Domain domain,uint64_t used=0,uint64_t additional=0,uint64_t limit=0) noexcept {return {code,domain,used,additional,limit};}
void Add(uint64_t &value,uint64_t n=1) noexcept {value=n>UINT64_MAX-value?UINT64_MAX:value+n;}
uint32_t Hash(Family family,const void *p) noexcept {
  auto n=uint64_t(reinterpret_cast<uintptr_t>(p)>>4);n^=n>>29;n*=0x9e3779b97f4a7c15ull;n^=uint64_t(family);return uint32_t(n)&(Buckets-1);
}
}
namespace detail {
enum class Phase : uint8_t { Empty,Reserved,Live,Retiring };
struct Record {
  image_lease_audit::NativeReservation charge;void *pointer=nullptr;
  uint64_t generation=0,bytes=0;uint32_t bucket=Empty;Family family=Family::Native16;Phase phase=Phase::Empty;
  bool attached=false,offThread=false;
};
struct State {
  std::atomic<uint64_t> refs{1};image_lease_audit::BudgetRef budget;
  image_lease_audit::NativeReservation metadata;State *next=nullptr;
  mutable std::mutex mutex;Stats stats;Record *records;uint32_t *buckets,*freeSlots,freeCount=Capacity;
  const std::thread::id creatingThread=std::this_thread::get_id();
  State(image_lease_audit::BudgetRef b,image_lease_audit::NativeReservation charge,Record *r,uint32_t *table,uint32_t *slots,uint64_t bytes,bool operations) noexcept
      :budget(std::move(b)),metadata(std::move(charge)),records(r),buckets(table),freeSlots(slots) {
    stats.enabled=true;stats.capacity=Capacity;stats.metadataBytes=bytes;stats.operationProfiling=operations;
    for(uint32_t i=0;i<Capacity;++i){::new(static_cast<void*>(records+i)) Record;freeSlots[i]=Capacity-1-i;}
    for(uint32_t i=0;i<Buckets;++i)buckets[i]=0;
  }
  void Retain() noexcept {refs.fetch_add(1,std::memory_order_relaxed);}
  void Release() noexcept {
    if(refs.fetch_sub(1,std::memory_order_acq_rel)!=1)return;
    {std::lock_guard<std::mutex> guard(domainsMutex);auto **at=&domains;while(*at && *at!=this)at=&(*at)->next;if(*at)*at=next;if(stats.operationProfiling)--profiledDomains;}
    // No live record remains: each reserved/live/retiring slot retains State.
    auto charge=std::move(metadata);for(uint32_t i=0;i<Capacity;++i)records[i].~Record();
    this->~State();{id_allocation_observer::Pause bootstrap;::operator delete(static_cast<void*>(this));}
    // The actual domain block is gone before its metadata reservation refunds.
  }
  Stats Snapshot() const noexcept {std::lock_guard<std::mutex> lock(mutex);return stats;}
  FamilyStats &For(Family family) noexcept {return family==Family::Native16?stats.native16:stats.crt;}
  void Note(Error error,bool slot=false) noexcept {
    stats.trackedOperationsComplete=false;if(!stats.firstError)stats.firstError=error;Add(stats.refusals);if(slot)Add(stats.slotRefusals);
    image_lease_audit::MarkProviderIncomplete(error);
    // Refusal disables further allocation attribution for THIS transaction.
    // Free hooks remain installed, including through pauses and later threads.
    id_allocation_observer::activeCallbacks=nullptr;
  }
  bool Match(Ticket ticket,Phase expected) const noexcept {
    return ticket.slot<Capacity && records[ticket.slot].generation==ticket.generation && records[ticket.slot].phase==expected;
  }
  bool Insert(uint32_t slot) noexcept {
    auto &record=records[slot];const auto hash=Hash(record.family,record.pointer);
    for(uint32_t n=0;n<Buckets;++n){const auto at=(hash+n)&(Buckets-1);if(buckets[at]==0 || buckets[at]==UINT32_MAX){buckets[at]=slot+1;record.bucket=at;return true;}}
    Note(AuditError(Code::Exhausted,Domain::Index,Buckets,1,Buckets),true);return false;
  }
  uint32_t Find(Family family,void *pointer,uint64_t *probes=nullptr) const noexcept {
    const auto hash=Hash(family,pointer);
    for(uint32_t n=0;n<Buckets;++n){if(probes)Add(*probes);const auto at=(hash+n)&(Buckets-1),value=buckets[at];if(!value)return Empty;if(value==UINT32_MAX)continue;
      const auto slot=value-1;const auto &record=records[slot];if(record.phase==Phase::Live && record.family==family && record.pointer==pointer)return slot;}
    return Empty;
  }
  void Clear(uint32_t slot) noexcept {
    auto &record=records[slot];record.pointer=nullptr;record.bytes=0;record.bucket=Empty;record.phase=Phase::Empty;freeSlots[freeCount++]=slot;
    if(!stats.currentRawRecords){if(stats.operationProfiling)Add(stats.zeroRecordTableResets);for(uint32_t i=0;i<Buckets;++i)buckets[i]=0;}
  }
};
}
namespace {
Ticket BeforeAllocationFor(detail::State *state,Family family,size_t requested,size_t actual) noexcept {
  if(!state)return {};
  id_allocation_observer::Pause backend;
  std::lock_guard<std::mutex> lock(state->mutex);auto &stats=state->stats;auto &row=state->For(family);
  Add(row.requests);Add(row.requestedBytes,requested);
  const bool attached=attachedDepth!=0,offThread=attached && std::this_thread::get_id()!=state->creatingThread;
  if(attached){Add(stats.contextAllocationRequests);Add(stats.contextRequestedBytes,requested);}
  if(offThread)Add(stats.offThreadContextAllocationRequests);
  if(actual<requested){stats.unprovedMask|=uint32_t(Unproved::Arithmetic);state->Note(AuditError(Code::CapacityExceeded,Domain::Layout,requested,actual));return {};}
  uint32_t slot=Empty;
  while(state->freeCount){auto candidate=state->freeSlots[--state->freeCount];if(state->records[candidate].generation!=UINT64_MAX){slot=candidate;break;}}
  if(slot==Empty){state->Note(AuditError(Code::Exhausted,Domain::Controls,stats.currentRawRecords,1,Capacity),true);return {};}
  Error error;auto charge=ReserveProviderBytes(state->budget,actual,false,&error);
  if(error){state->freeSlots[state->freeCount++]=slot;state->Note(error);return {};}
  auto &record=state->records[slot];record.charge=std::move(charge);record.bytes=actual;record.family=family;record.phase=detail::Phase::Reserved;++record.generation;
  record.attached=attached;record.offThread=offThread;
  state->Retain();Add(stats.currentRawRecords);stats.peakRawRecords=std::max(stats.peakRawRecords,stats.currentRawRecords);
  Add(stats.pendingBytes,actual);stats.peakChargedBytes=std::max(stats.peakChargedBytes,stats.liveBytes+stats.pendingBytes);
  return {nullptr,state,record.generation,slot};
}
Ticket BeforeAllocation(Family family,size_t requested,size_t actual) noexcept {return BeforeAllocationFor(transaction,family,requested,actual);}
Ticket BeforeReallocation(Ticket old,size_t bytes) noexcept {
  return BeforeAllocationFor(static_cast<detail::State*>(old.owner),Family::Crt,bytes,bytes);
}
void AfterAllocation(Ticket ticket,void *pointer) noexcept {
  auto *state=static_cast<detail::State*>(ticket.owner);if(!state)return;
  image_lease_audit::NativeReservation released;bool failed=false;
  {std::lock_guard<std::mutex> lock(state->mutex);
    if(!state->Match(ticket,detail::Phase::Reserved))std::terminate();
    auto &record=state->records[ticket.slot];auto &stats=state->stats;auto &row=state->For(record.family);stats.pendingBytes-=record.bytes;
    if(pointer){record.pointer=pointer;record.phase=detail::Phase::Live;state->Insert(ticket.slot);
      Add(row.allocations);Add(row.allocatedBytes,record.bytes);Add(row.liveBytes,record.bytes);row.peakBytes=std::max(row.peakBytes,row.liveBytes);
      if(record.attached)Add(stats.contextAllocatedBytes,record.bytes);
      if(record.offThread)Add(stats.offThreadContextAllocatedBytes,record.bytes);
      Add(stats.liveBytes,record.bytes);liveIndexedRecords.fetch_add(1,std::memory_order_release);
    }else{Add(row.allocationFailures);--stats.currentRawRecords;released=std::move(record.charge);state->Clear(ticket.slot);failed=true;}
  }
  if(failed){released={};state->Release();}
}
Ticket BeforeFree(Family family,void *pointer) noexcept {
  if(!liveIndexedRecords.load(std::memory_order_acquire))return {};
  // Global list protection keeps even a zero-ref State alive until inspection
  // ends. A matching slot itself owns the reference transferred to the ticket.
  std::lock_guard<std::mutex> list(domainsMutex);
  const bool profiling=profiledDomains!=0;if(profiling)Add(operationCounters.slowFreeCalls);
  for(auto *state=domains;state;state=state->next){std::lock_guard<std::mutex> lock(state->mutex);
    if(profiling)Add(operationCounters.domainVisits);
    const auto slot=state->Find(family,pointer,profiling?&operationCounters.hashProbes:nullptr);if(slot==Empty)continue;
    if(profiling)Add(operationCounters.slowFreeHits);
    auto &record=state->records[slot];record.phase=detail::Phase::Retiring;state->buckets[record.bucket]=UINT32_MAX;record.bucket=Empty;
    liveIndexedRecords.fetch_sub(1,std::memory_order_release);
    return {nullptr,state,record.generation,slot};
  }if(profiling)Add(operationCounters.slowFreeMisses);return {};
}
void AfterFree(Ticket ticket) noexcept {
  auto *state=static_cast<detail::State*>(ticket.owner);if(!state)return;
  image_lease_audit::NativeReservation released;
  {std::lock_guard<std::mutex> lock(state->mutex);if(!state->Match(ticket,detail::Phase::Retiring))std::terminate();
    auto &record=state->records[ticket.slot];auto &stats=state->stats;auto &row=state->For(record.family);
    stats.liveBytes-=record.bytes;--stats.currentRawRecords;row.liveBytes-=record.bytes;Add(row.frees);Add(row.freedBytes,record.bytes);
    released=std::move(record.charge);state->Clear(ticket.slot);
  }
  // The caller already performed the real free/realloc. No registry lock is
  // held while either this charge or the last domain reference is released.
  released={};state->Release();
}
void RestoreFree(Ticket ticket) noexcept {
  auto *state=static_cast<detail::State*>(ticket.owner);if(!state)return;
  std::lock_guard<std::mutex> lock(state->mutex);if(!state->Match(ticket,detail::Phase::Retiring))std::terminate();
  state->records[ticket.slot].phase=detail::Phase::Live;state->Insert(ticket.slot);liveIndexedRecords.fetch_add(1,std::memory_order_release);Add(state->stats.reallocRestores);
}
void UnprovedNotice(Unproved reason) noexcept {
  if(!transaction)return;std::lock_guard<std::mutex> lock(transaction->mutex);transaction->stats.unprovedMask|=uint32_t(reason);
  if(reason==Unproved::Arithmetic || reason==Unproved::ZeroRealloc)transaction->Note(AuditError(Code::UnsupportedLayout,Domain::Layout));
}
void *CaptureTransactionContext() noexcept {
  auto *state=transaction;if(state)state->Retain();return state;
}
void RetainContext(void *owner) noexcept {if(owner)static_cast<detail::State*>(owner)->Retain();}
void ReleaseContext(void *owner) noexcept {if(owner)static_cast<detail::State*>(owner)->Release();}
void *EnterContext(void *owner) noexcept {
  auto *previous=transaction;transaction=static_cast<detail::State*>(owner);
  if(attachedDepth!=UINT64_MAX)++attachedDepth;
  if(transaction){std::lock_guard<std::mutex> lock(transaction->mutex);Add(transaction->stats.contextAttachments);
    if(std::this_thread::get_id()!=transaction->creatingThread)Add(transaction->stats.offThreadContextAttachments);}
  return previous;
}
void LeaveContext(void *previous) noexcept {transaction=static_cast<detail::State*>(previous);if(attachedDepth)--attachedDepth;}
const id_allocation_observer::Callbacks callbacks{BeforeAllocation,AfterAllocation,BeforeFree,AfterFree,RestoreFree,BeforeReallocation,UnprovedNotice,
    CaptureTransactionContext,RetainContext,ReleaseContext,EnterContext,LeaveContext};
}
namespace detail {
void *BeginSession(image_lease_audit::BudgetRef budget,bool operations) noexcept {
  id_allocation_observer::Pause bootstrap;
  if(!budget){image_lease_audit::MarkProviderIncomplete(AuditError(Code::InvalidInput,Domain::Namespace));return nullptr;}
  constexpr uint64_t recordsOffset=(sizeof(State)+alignof(Record)-1)&~uint64_t(alignof(Record)-1);
  constexpr uint64_t bucketsOffset=recordsOffset+uint64_t(Capacity)*sizeof(Record);
  constexpr uint64_t slotsOffset=bucketsOffset+uint64_t(Buckets)*sizeof(uint32_t);
  constexpr uint64_t bytes=slotsOffset+uint64_t(Capacity)*sizeof(uint32_t);
  Error error;auto metadata=ReserveProviderBytes(budget,bytes,true,&error);if(error)return nullptr;
  void *storage=nullptr;try{storage=::operator new(size_t(bytes));}
  catch(...){image_lease_audit::MarkProviderIncomplete(AuditError(Code::AllocationFailure,Domain::Allocation));return nullptr;}
  if(!storage){image_lease_audit::MarkProviderIncomplete(AuditError(Code::AllocationFailure,Domain::Allocation));return nullptr;}
  auto *base=static_cast<unsigned char*>(storage);
  auto *state=::new(storage) State(std::move(budget),std::move(metadata),reinterpret_cast<Record*>(base+recordsOffset),
      reinterpret_cast<uint32_t*>(base+bucketsOffset),reinterpret_cast<uint32_t*>(base+slotsOffset),bytes,operations);
  {std::lock_guard<std::mutex> guard(domainsMutex);state->next=domains;domains=state;if(operations)++profiledDomains;}
  session=state;id_allocation_observer::releaseCallbacks.store(&callbacks,std::memory_order_release);return state;
}
void EndSession(void *opaque) noexcept {
  auto *state=static_cast<State*>(opaque);if(session==state)session=nullptr;if(state)state->Release();
}
}
OperationCounters SnapshotOperationCounters() noexcept {
  std::lock_guard<std::mutex> lock(domainsMutex);auto result=operationCounters;
  result.enabled=profiledDomains!=0;result.liveIndexedRecords=liveIndexedRecords.load(std::memory_order_acquire);return result;
}
Observer::Observer(detail::State *state) noexcept:state_(state){if(state_)state_->Retain();}
Observer::Observer(const Observer &other) noexcept:Observer(other.state_){}
Observer::Observer(Observer &&other) noexcept:state_(other.state_){other.state_=nullptr;}
Observer &Observer::operator=(const Observer &other) noexcept {Observer copy(other);std::swap(state_,copy.state_);return *this;}
Observer &Observer::operator=(Observer &&other) noexcept {Observer copy(std::move(other));std::swap(state_,copy.state_);return *this;}
Observer::~Observer(){if(state_)state_->Release();}
Stats Observer::Snapshot() const noexcept {return state_?state_->Snapshot():Stats{};}
Observer ObserveCurrent() noexcept {return Observer(session);}
TransactionScope::TransactionScope() noexcept:TransactionScope(ObserveCurrent()){}
TransactionScope::TransactionScope(const Observer &observer) noexcept:observer_(observer),previous_(transaction),
    previousCallbacks_(id_allocation_observer::activeCallbacks),previousNotice_(id_allocation_observer::noticeCallbacks) {
  transaction=observer_.state_;id_allocation_observer::activeCallbacks=transaction?&callbacks:nullptr;
  id_allocation_observer::noticeCallbacks=transaction?&callbacks:nullptr;
  if(transaction){std::lock_guard<std::mutex> lock(transaction->mutex);Add(transaction->stats.transactions);}
}
TransactionScope::~TransactionScope(){
  if(observer_.state_){std::lock_guard<std::mutex> lock(observer_.state_->mutex);Add(observer_.state_->stats.finishedTransactions);}
  transaction=previous_;id_allocation_observer::activeCallbacks=previousCallbacks_;id_allocation_observer::noticeCallbacks=previousNotice_;
}
} // namespace renderer_clean::provider_allocation_audit
