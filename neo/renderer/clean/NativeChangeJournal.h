// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "SceneState.h"
#include <array>
#include <atomic>
#include <limits>
#include <new>
#include <thread>

class idRenderWorldLocal;
namespace renderer_clean {
class NativeWorldMembership;
class NativeEntityMutationScope;
class NativeRetainedScene;
struct NativeChangeJournalTestAccess;

// Entity invalidations only. Assets, lights, callbacks, pose writers and policy
// still require their current authoritative capture/validation. This is never
// an unchanged-scene certificate and is not GPU submission history.
enum class NativeEntityDomain : uint8_t {
  Membership, SourceBinding, TransformBounds, MaterialBinding, MaterialInputs,
  PoseInputs, ViewPolicy, AuxiliaryRequirements, Count
};
constexpr size_t NativeEntityDomainCount = size_t(NativeEntityDomain::Count);
enum class NativeJournalStatus : uint8_t {
  Ready, MutationInProgress, Revoked, InvalidIdentity, OutOfRange,
  VersionExhausted, WrongWriter
};
struct NativeChangeRecord {
  InstanceHandle handle; // Final live incarnation, or the last freed one.
  InstanceHandle retired; // Latest removed incarnation, also across free/add.
  uint64_t journalIdentity = 0, eventSerial = 0;
  std::array<uint64_t, NativeEntityDomainCount> pendingVersions{};
  bool live = false;
  uint64_t writerFields120 = 0; // Union since last exact CPU acknowledgment.
};

namespace native_journal_detail {
// allocate_shared's actual rebound allocation is checked BEFORE allocating.
// The fixed owner allowance is a portable upper bound, not an assumed STL
// control-block layout. Unsupported implementations fail closed at enablement.
template<class T> struct OwnerAllocator {
  using value_type = T;
  uint64_t *actual = nullptr;
  explicit OwnerAllocator(uint64_t *bytes) noexcept : actual(bytes) {}
  template<class U> OwnerAllocator(const OwnerAllocator<U> &other) noexcept
      : actual(other.actual) {}
  T *allocate(size_t count) {
    if (count > 256 / sizeof(T)) throw std::bad_alloc();
    *actual = uint64_t(count) * sizeof(T);
    return std::allocator<T>{}.allocate(count);
  }
  void deallocate(T *p, size_t count) noexcept {
    std::allocator<T>{}.deallocate(p, count);
  }
  template<class U> bool operator==(const OwnerAllocator<U> &b) const noexcept {
    return actual == b.actual;
  }
  template<class U> bool operator!=(const OwnerAllocator<U> &b) const noexcept {
    return !(*this == b);
  }
};
}

// Single writer under the existing joined foreground lease; not thread safe.
// All hook/ack/read operations are bounded, allocation-free and noexcept.
// Const shared observations survive world detachment, but become Revoked.
class NativeChangeJournal {
  friend class NativeWorldMembership;
  friend class NativeEntityMutationScope;
  friend class NativeRetainedScene;
  friend class NativeFrontendViewBorrow96;
  friend struct NativeChangeJournalTestAccess;
  struct Cell {
    NativeChangeRecord record;
    std::array<uint64_t, NativeEntityDomainCount> versions{};
    uint32_t touchedIndex = UINT32_MAX;
  };
  std::unique_ptr<Cell[]> cells_;
  std::unique_ptr<uint32_t[]> touched_;
  std::unique_ptr<uint64_t[]> liveWords_,pendingWords_;
  const idRenderWorldLocal *sparseWorld_ = nullptr;
  const NativeWorldMembership *sparseMembership_ = nullptr;
  uint64_t sparseDirectoryRevision_ = 0;
  mutable bool sparseDirectoryTrusted_ = false;
  uint64_t world_ = 0, identity_ = 0, serial_ = 0, metadataBytes_ = 0;
  uint32_t capacity_ = 0, pendingCount_ = 0, mutationDepth_ = 0;
  const std::thread::id writer_ = std::this_thread::get_id();
  // The original writer never changes. Only the private, call-local View
  // capability can suspend it and install this exact journal on one worker.
  std::atomic<bool> writerBorrowed96_{false};
  inline static thread_local const NativeChangeJournal *borrowedWriter96_=nullptr;
  bool OwnsWriter() const noexcept {
    return writerBorrowed96_.load(std::memory_order_acquire)
        ? borrowedWriter96_==this : std::this_thread::get_id()==writer_;
  }
  std::atomic<NativeJournalStatus> status_{NativeJournalStatus::Ready};
  // Constructor key prevents public construction of an unseeded journal.
  struct Key {};
  static uint64_t WordCount(uint32_t capacity) noexcept { return (uint64_t(capacity)+63)/64; }
  void BindSparseDirectory(const idRenderWorldLocal &world,const NativeWorldMembership *membership,uint64_t revision) noexcept {
    sparseWorld_=&world;sparseMembership_=membership;sparseDirectoryRevision_=revision;
    sparseDirectoryTrusted_=revision!=0;
  }
  bool SparseDirectoryMatches(const idRenderWorldLocal *world,const NativeWorldMembership *membership,
      uint64_t revision,bool closed) const noexcept {
    if(Status()!=NativeJournalStatus::Ready || !sparseDirectoryTrusted_)return false;
    if(sparseWorld_!=world || sparseMembership_!=membership || !closed || !revision || revision!=sparseDirectoryRevision_) {
      sparseDirectoryTrusted_=false;return false;
    }
    return true;
  }
  void SyncSparseDirectory(const idRenderWorldLocal *world,uint64_t revision,bool closed,bool structural,bool slotMatches) noexcept {
    if(!sparseDirectoryTrusted_)return;
    if(!closed || !slotMatches || sparseWorld_!=world || !revision ||
       status_.load(std::memory_order_relaxed)!=NativeJournalStatus::Ready ||
       !OwnsWriter() ||
       (structural ? (sparseDirectoryRevision_==UINT64_MAX || revision!=sparseDirectoryRevision_+1)
                   : revision!=sparseDirectoryRevision_)) {
      sparseDirectoryTrusted_=false;return;
    }
    sparseDirectoryRevision_=revision;
  }
  static uint64_t MintIdentity(std::atomic<uint64_t> &counter) noexcept {
    auto current = counter.load(std::memory_order_relaxed);
    for (;;) {
      if (current == UINT64_MAX) return 0;
      if (counter.compare_exchange_weak(current, current + 1, std::memory_order_relaxed))
        return current + 1;
    }
  }
  static std::shared_ptr<NativeChangeJournal> Create(uint32_t capacity,
      uint64_t world, uint64_t budget) {
    const auto required = RequiredMetadataBytes(capacity);
    if (!world || !required || required > budget) return {};
    static std::atomic<uint64_t> identityCounter{0};
    const auto identity = MintIdentity(identityCounter);
    if (!identity) return {};
    uint64_t ownerBytes = 0;
    auto result = std::allocate_shared<NativeChangeJournal>(
        native_journal_detail::OwnerAllocator<NativeChangeJournal>(&ownerBytes),
        Key{}, capacity, world, identity);
    result->metadataBytes_ = required - 256 + ownerBytes;
    return result;
  }
  void Poison(NativeJournalStatus reason) noexcept {
    auto ready = NativeJournalStatus::Ready;
    status_.compare_exchange_strong(ready, reason, std::memory_order_relaxed);
  }
  void Revoke() noexcept { status_.store(NativeJournalStatus::Revoked, std::memory_order_relaxed); }
  bool Writer() noexcept {
    if (OwnsWriter()) return true;
    Poison(NativeJournalStatus::WrongWriter); return false;
  }
  void BeginMutation() noexcept {
    if (!Writer()) return;
    if (mutationDepth_ == UINT32_MAX) Poison(NativeJournalStatus::VersionExhausted);
    else ++mutationDepth_;
  }
  void EndMutation() noexcept {
    if (!Writer()) return;
    if (!mutationDepth_) Poison(NativeJournalStatus::InvalidIdentity);
    else --mutationDepth_;
  }
  void Record(InstanceHandle handle, bool live, bool created, uint64_t fields120=UINT64_MAX) noexcept {
    if (!Writer() || status_.load(std::memory_order_relaxed) != NativeJournalStatus::Ready) return;
    if (handle.slot >= capacity_) { Poison(NativeJournalStatus::OutOfRange); return; }
    if (handle.world != world_ || !handle.generation) {
      Poison(NativeJournalStatus::InvalidIdentity); return;
    }
    auto &cell = cells_[handle.slot];
    const auto &old = cell.record;
    if (live ? (created ? (old.live || (old.handle.generation &&
                    handle.generation <= old.handle.generation))
                : (!old.live || !(old.handle == handle)))
             : (!old.live || !(old.handle == handle))) {
      Poison(NativeJournalStatus::InvalidIdentity); return;
    }
    if (serial_ == UINT64_MAX) { Poison(NativeJournalStatus::VersionExhausted); return; }
    for (const auto version : cell.versions)
      if (version == UINT64_MAX) { Poison(NativeJournalStatus::VersionExhausted); return; }
    if (cell.touchedIndex == UINT32_MAX) {
      if (pendingCount_ >= capacity_) { Poison(NativeJournalStatus::OutOfRange); return; }
      cell.touchedIndex = pendingCount_;
      touched_[pendingCount_++] = handle.slot;
      pendingWords_[handle.slot/64] |= uint64_t(1)<<(handle.slot%64);
    }
    cell.record.handle = handle;
    cell.record.journalIdentity = identity_;
    cell.record.live = live;
    const auto bit=uint64_t(1)<<(handle.slot%64);
    if(live)liveWords_[handle.slot/64]|=bit;
    else liveWords_[handle.slot/64]&=~bit;
    if (!live) cell.record.retired = handle;
    cell.record.eventSerial = ++serial_;
    cell.record.writerFields120 |= fields120;
    // No partial field classification is an authority for transform-only reuse.
    for (size_t domain = 0; domain < NativeEntityDomainCount; ++domain)
      cell.record.pendingVersions[domain] = ++cell.versions[domain];
  }
  // Future retained CPU commit only. A queue/GPU receipt must never call this.
  // Stale acknowledgements clear only the exact represented domain versions.
  bool AcknowledgeCpuApplied(const NativeChangeRecord &applied) noexcept {
    if (Status() != NativeJournalStatus::Ready || applied.journalIdentity != identity_ || applied.handle.world != world_ ||
        applied.handle.slot >= capacity_) return false;
    auto &cell = cells_[applied.handle.slot];
    if (!(cell.record.handle == applied.handle) || cell.record.live != applied.live ||
        !(cell.record.retired == applied.retired) || !applied.eventSerial ||
        applied.eventSerial > cell.record.eventSerial) return false;
    bool pending = false;
    for (size_t domain = 0; domain < NativeEntityDomainCount; ++domain) {
      auto &version = cell.record.pendingVersions[domain];
      if (applied.pendingVersions[domain] && version == applied.pendingVersions[domain])
        version = 0;
      pending |= version != 0;
    }
    if (!pending && applied.eventSerial==cell.record.eventSerial) cell.record.writerFields120=0;
    if (!pending && cell.touchedIndex != UINT32_MAX) {
      const auto index = cell.touchedIndex;
      const auto moved = touched_[--pendingCount_];
      touched_[index] = moved;
      cells_[moved].touchedIndex = index;
      cell.touchedIndex = UINT32_MAX;
      pendingWords_[applied.handle.slot/64]&=~(uint64_t(1)<<(applied.handle.slot%64));
    }
    return true;
  }
public:
  // Only Create can supply Key. Array allocation extents are exactly capacity;
  // requested allocation payloads include the shared owner, not heap overhead.
  NativeChangeJournal(Key, uint32_t capacity, uint64_t world, uint64_t identity)
      : cells_(new Cell[capacity]), touched_(new uint32_t[capacity]),
        liveWords_(new uint64_t[size_t(WordCount(capacity))]{}),
        pendingWords_(new uint64_t[size_t(WordCount(capacity))]{}),
        world_(world), identity_(identity), capacity_(capacity) {}
  NativeChangeJournal(const NativeChangeJournal &) = delete;
  NativeChangeJournal &operator=(const NativeChangeJournal &) = delete;
  static uint64_t RequiredMetadataBytes(uint32_t capacity) noexcept {
    constexpr uint64_t stride = sizeof(Cell) + sizeof(uint32_t);
    const uint64_t bitmapBytes=WordCount(capacity)*2*sizeof(uint64_t);
    if (!capacity || capacity > (UINT64_MAX - 256 - bitmapBytes) / stride ||
        uint64_t(capacity) > SIZE_MAX / sizeof(Cell) ||
        uint64_t(capacity) > SIZE_MAX / sizeof(uint32_t) ||
        WordCount(capacity)>SIZE_MAX/sizeof(uint64_t)) return 0;
    return 256 + uint64_t(capacity) * stride + bitmapBytes;
  }
  NativeJournalStatus Status() const noexcept {
    const auto status = status_.load(std::memory_order_relaxed);
    if (status != NativeJournalStatus::Ready) return status;
    if (!OwnsWriter()) return NativeJournalStatus::WrongWriter;
    return mutationDepth_ ? NativeJournalStatus::MutationInProgress : status;
  }
  uint32_t SlotCapacity() const noexcept { return capacity_; }
  uint64_t Identity() const noexcept { return identity_; }
  uint64_t MetadataBytes() const noexcept { return metadataBytes_; }
  // Occupancy only. Every reached generic entity and dependency still reconciles.
  bool SparseDirectoryAvailable(const idRenderWorldLocal &) const noexcept;
  // Native callers must first establish SparseDirectoryAvailable for that world.
  uint32_t NextCandidateSlot(uint32_t first,bool includePending) const noexcept {
    if(Status()!=NativeJournalStatus::Ready || first>=capacity_)return capacity_;
    uint64_t word=first/64;
    auto bits=(liveWords_[size_t(word)] | (includePending?pendingWords_[size_t(word)]:0)) &
        (UINT64_MAX<<(first%64));
    for(;;) {
      if(bits) {
        // Bounded integer search; no native read, allocation or FP operation.
        unsigned bit=0;
        if(!(bits&0xffffffffull)){bits>>=32;bit+=32;}
        if(!(bits&0xffffull)){bits>>=16;bit+=16;}
        if(!(bits&0xffull)){bits>>=8;bit+=8;}
        if(!(bits&0xfull)){bits>>=4;bit+=4;}
        if(!(bits&0x3ull)){bits>>=2;bit+=2;}
        if(!(bits&1))++bit;
        const auto slot=word*64+bit;
        return slot<capacity_?uint32_t(slot):capacity_;
      }
      if(++word>=WordCount(capacity_))return capacity_;
      bits=liveWords_[size_t(word)] | (includePending?pendingWords_[size_t(word)]:0);
    }
  }
  // Count is diagnostic even while busy/poisoned. ReadPending rejects then.
  bool ReadPublication120(InstanceHandle handle,NativeChangeRecord &out) const noexcept {
    out={};
    if(Status()!=NativeJournalStatus::Ready || handle.slot>=capacity_)return false;
    const auto &record=cells_[handle.slot].record;
    if(!record.live || !(record.handle==handle))return false;
    out=record;return true;
  }
  uint32_t PendingCount() const noexcept { return pendingCount_; }
  bool ReadPending(uint32_t index, NativeChangeRecord &out) const noexcept {
    out = {};
    if (Status() != NativeJournalStatus::Ready || index >= pendingCount_) return false;
    out = cells_[touched_[index]].record;
    return true;
  }
};
} // namespace renderer_clean
