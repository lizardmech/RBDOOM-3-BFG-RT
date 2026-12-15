// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeImageLeaseAudit.h"
#include "../../idlib/AllocationObserver.h"
namespace renderer_clean::provider_allocation_audit {
using Unproved=id_allocation_observer::Unproved;
struct FamilyStats {
  uint64_t requests=0,allocations=0,allocationFailures=0,frees=0;
  uint64_t requestedBytes=0,allocatedBytes=0,freedBytes=0,liveBytes=0,peakBytes=0;
};
struct Stats {
  bool enabled=false,trackedOperationsComplete=true,wholeProviderCovered=false;
  image_lease_audit::Error firstError;
  uint64_t transactions=0,finishedTransactions=0,metadataBytes=0;
  uint64_t currentRawRecords=0,peakRawRecords=0,pendingBytes=0,liveBytes=0,peakChargedBytes=0;
  uint64_t refusals=0,slotRefusals=0,reallocRestores=0,unprovedMask=0;
  // Requests/committed bytes while an opaque worker context is attached.
  // Off-thread means different from this domain's creating thread, not a
  // certificate for thread stacks, runtime allocation or whole codec storage.
  uint64_t contextAttachments=0,offThreadContextAttachments=0;
  uint64_t contextAllocationRequests=0,contextRequestedBytes=0,contextAllocatedBytes=0;
  uint64_t offThreadContextAllocationRequests=0,offThreadContextAllocatedBytes=0;
  bool operationProfiling=false;uint64_t zeroRecordTableResets=0;
  uint32_t capacity=0;FamilyStats native16,crt;
};
// Process-wide slow-free work while at least one explicitly profiled provider
// domain exists. Zero-record fast exits remain untouched and are not counted.
// Snapshot takes the existing registry lock; call outside timed capture.
// The per-domain reset count follows that domain's lifetime, including escaped
// records/Observers after Scope ends. Added fixed State bytes are charged by the
// existing sizeof-based metadata plan even when profiling is disabled.
struct OperationCounters {
  bool enabled=false;
  uint64_t slowFreeCalls=0,slowFreeHits=0,slowFreeMisses=0,domainVisits=0,hashProbes=0,liveIndexedRecords=0;
};
OperationCounters SnapshotOperationCounters() noexcept;
namespace detail {struct State;void *BeginSession(image_lease_audit::BudgetRef,bool profileOperations=false) noexcept;void EndSession(void *) noexcept;}
class Observer {
  detail::State *state_=nullptr;
  explicit Observer(detail::State *) noexcept;friend Observer ObserveCurrent() noexcept;friend class TransactionScope;
public:
  Observer() noexcept=default;
  Observer(const Observer &) noexcept;Observer(Observer &&) noexcept;
  Observer &operator=(const Observer &) noexcept;Observer &operator=(Observer &&) noexcept;
  ~Observer();Stats Snapshot() const noexcept;
  explicit operator bool() const noexcept {return state_!=nullptr;}
};
Observer ObserveCurrent() noexcept;
// Same-thread LIFO allocation attribution only; never a native service lease.
// An explicit Observer supports test-owned buffers after the original session.
class TransactionScope {
  Observer observer_;detail::State *previous_=nullptr;
  const id_allocation_observer::Callbacks *previousCallbacks_=nullptr,*previousNotice_=nullptr;
public:
  TransactionScope() noexcept;
  explicit TransactionScope(const Observer &) noexcept;
  ~TransactionScope();
  TransactionScope(const TransactionScope &)=delete;TransactionScope &operator=(const TransactionScope &)=delete;
  Stats Snapshot() const noexcept {return observer_.Snapshot();}
};
using Pause=id_allocation_observer::Pause;
// Captures the exact current transaction, including an explicit nested
// Observer. The retained domain contains Budget/metadata only, no Scope or
// native authority. Empty captures allocate nothing; attachment is reversible.
using Context=id_allocation_observer::Context;
using ContextScope=id_allocation_observer::ContextScope;
using id_allocation_observer::CaptureContext;
using id_allocation_observer::Malloc;
using id_allocation_observer::Calloc;
using id_allocation_observer::Realloc;
using id_allocation_observer::Free;
inline bool Active() noexcept {return id_allocation_observer::Active();}
inline void MarkUnproved(Unproved reason) noexcept {id_allocation_observer::NoteUnproved(reason);}
} // namespace renderer_clean::provider_allocation_audit
