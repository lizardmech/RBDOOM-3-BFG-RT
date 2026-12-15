// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <utility>

namespace renderer_clean::connected {

// Logical CPU allocation ownership, deliberately independent of GPU serials.
// The fixed table is charged at construction. Payload charges are identified by
// shared control block, never by get(), resource names or reused native slots.
// Allocator/control-block overhead and driver memory are not measured here.
//
// A ledger must outlive its reservations and all owners whose budget it governs.
// Prepared results therefore retain the ledger as well as their immutable graph.
// The caller reserves before allocating, then commits every independent owner.
// On a failed commit it must destroy unpublished allocations BEFORE releasing
// the remaining reservation. There is no implicit acceptance of an untracked
// payload, and no growing container inside the ledger itself.
class PrivateOwnerLedger final {
public:
  static constexpr uint32_t MaxOwners = 256;

  struct Snapshot {
    bool configured = false;
    uint64_t capacityBytes = 0;
    uint64_t metadataBytes = 0;
    uint64_t liveBytes = 0;
    uint64_t provisionalBytes = 0;
    uint64_t totalBytes = 0;
    uint64_t peakBytes = 0;
    uint32_t ownerCount = 0;
    uint32_t reservedOwnerSlots = 0;
  };

  class Reservation final {
    friend class PrivateOwnerLedger;
    PrivateOwnerLedger *ledger_ = nullptr;
    uint64_t id_ = 0;
    uint64_t bytes_ = 0;
    uint32_t slots_ = 0;

  public:
    Reservation() noexcept = default;
    ~Reservation() { Reset(); }
    Reservation(const Reservation &) = delete;
    Reservation &operator=(const Reservation &) = delete;
    Reservation(Reservation &&other) noexcept { Swap(other); }
    Reservation &operator=(Reservation &&other) noexcept {
      if (this != &other) {
        Reset();
        Swap(other);
      }
      return *this;
    }

    explicit operator bool() const noexcept { return ledger_ != nullptr; }
    uint64_t RemainingBytes() const noexcept { return bytes_; }
    uint32_t RemainingOwnerSlots() const noexcept { return slots_; }

    // A successful duplicate consumes no reservation. A failed commit changes
    // nothing and keeps all remaining provisional bytes and slots reserved.
    // The reservation itself has one serial owner; do not mutate it concurrently.
    template <class T>
    bool CommitOwner(const std::shared_ptr<T> &owner, uint64_t bytes) noexcept {
      if (!ledger_ || owner.use_count() == 0)
        return false;
      try {
        return ledger_->Commit(*this, std::weak_ptr<const void>(owner), bytes);
      } catch (...) {
        return false; // A failed lock must not silently drop the reservation.
      }
    }

    // A synchronization failure in teardown is fatal rather than releasing
    // memory with an unproved charge. Normal Reset performs no allocation.
    void Reset() noexcept {
      if (ledger_)
        ledger_->Release(*this);
    }

  private:
    void Swap(Reservation &other) noexcept {
      std::swap(ledger_, other.ledger_);
      std::swap(id_, other.id_);
      std::swap(bytes_, other.bytes_);
      std::swap(slots_, other.slots_);
    }
  };

  explicit PrivateOwnerLedger(uint64_t capacityBytes) noexcept
      : capacity_(capacityBytes),
        configured_(capacityBytes >= sizeof(PrivateOwnerLedger)),
        peak_(configured_ ? sizeof(PrivateOwnerLedger) : 0) {}
  PrivateOwnerLedger(const PrivateOwnerLedger &) = delete;
  PrivateOwnerLedger &operator=(const PrivateOwnerLedger &) = delete;

  static constexpr uint64_t MetadataBytes() noexcept {
    return sizeof(PrivateOwnerLedger);
  }
  bool Configured() const noexcept { return configured_; }

  // Reserve both prospective payload extent and bounded ownership metadata.
  // Zero owner slots are useful for temporary workspace held by this lease.
  // An existing reservation is never overwritten, even by a rejected request.
  bool Reserve(uint64_t bytes, uint32_t ownerSlots,
               Reservation &out) noexcept {
    if (out || !configured_ || ownerSlots > MaxOwners)
      return false;
    try {
      std::lock_guard<std::mutex> lock(mutex_);
      CollectLocked();
      const uint64_t total = TotalLocked();
      if (bytes > capacity_ - total ||
          nextId_ == std::numeric_limits<uint64_t>::max())
        return false;
      uint32_t available = 0;
      for (const auto &entry : entries_)
        available += entry.state == EntryState::Empty;
      if (ownerSlots > available)
        return false;

      const uint64_t id = ++nextId_;
      uint32_t left = ownerSlots;
      for (auto &entry : entries_) {
        if (left && entry.state == EntryState::Empty) {
          entry.state = EntryState::Reserved;
          entry.reservation = id;
          --left;
        }
      }
      provisional_ += bytes;
      reservedSlots_ += ownerSlots;
      out.ledger_ = this;
      out.id_ = id;
      out.bytes_ = bytes;
      out.slots_ = ownerSlots;
      if (TotalLocked() > peak_)
        peak_ = TotalLocked();
      return true;
    } catch (...) {
      // Only acquiring the lock can throw; nothing has been admitted yet.
      return false;
    }
  }

  // Callers holding owner alive may omit already tracked nodes from their next
  // batch reservation. Keeping that shared owner alive makes this check stable
  // until CommitOwner. An extent mismatch is never a successful identity hit.
  template <class T>
  bool IsTracked(const std::shared_ptr<T> &owner, uint64_t bytes) const noexcept {
    if (owner.use_count() == 0)
      return false;
    try {
      const std::weak_ptr<const void> key(owner);
      std::lock_guard<std::mutex> lock(mutex_);
      for (const auto &entry : entries_)
        if (entry.state == EntryState::Owned && SameOwner(entry.owner, key))
          return entry.bytes == bytes;
      return false;
    } catch (...) {
      return false;
    }
  }

  // Collection is explicit and is also performed before admission/observation.
  // It releases a charge only after every strong reader of that control block
  // has gone. Weak witnesses and this fixed metadata table may remain alive.
  Snapshot Inspect() noexcept {
    try {
      std::lock_guard<std::mutex> lock(mutex_);
      CollectLocked();
      return {configured_, capacity_, MetadataBytes(), live_, provisional_,
              configured_ ? TotalLocked() : 0, peak_, owners_, reservedSlots_};
    } catch (...) {
      return {}; // Unavailable accounting must not look like configured zero.
    }
  }

private:
  enum class EntryState : uint8_t { Empty, Reserved, Owned };
  struct Entry {
    std::weak_ptr<const void> owner;
    uint64_t bytes = 0;
    uint64_t reservation = 0;
    EntryState state = EntryState::Empty;
  };
  std::array<Entry, MaxOwners> entries_{};
  mutable std::mutex mutex_;
  const uint64_t capacity_;
  const bool configured_;
  uint64_t live_ = 0;
  uint64_t provisional_ = 0;
  uint64_t peak_ = 0;
  uint64_t nextId_ = 0;
  uint32_t owners_ = 0;
  uint32_t reservedSlots_ = 0;

  static bool SameOwner(const std::weak_ptr<const void> &a,
                        const std::weak_ptr<const void> &b) noexcept {
    return !a.owner_before(b) && !b.owner_before(a);
  }
  uint64_t TotalLocked() const noexcept {
    return MetadataBytes() + live_ + provisional_;
  }
  void CollectLocked() noexcept {
    for (auto &entry : entries_) {
      if (entry.state == EntryState::Owned && entry.owner.expired()) {
        live_ -= entry.bytes;
        --owners_;
        entry.owner.reset();
        entry.bytes = entry.reservation = 0;
        entry.state = EntryState::Empty;
      }
    }
  }
  bool Commit(Reservation &reservation,
              const std::weak_ptr<const void> &owner, uint64_t bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    // The caller's shared pointer keeps owner alive throughout this operation.
    for (const auto &entry : entries_) {
      if (entry.state == EntryState::Owned && SameOwner(entry.owner, owner))
        return entry.bytes == bytes;
    }
    if (bytes > reservation.bytes_ || !reservation.slots_)
      return false;
    Entry *selected = nullptr;
    for (auto &entry : entries_) {
      if (entry.state == EntryState::Reserved &&
          entry.reservation == reservation.id_) {
        selected = &entry;
        break;
      }
    }
    if (!selected)
      return false;
    selected->owner = owner;
    selected->bytes = bytes;
    selected->reservation = 0;
    selected->state = EntryState::Owned;
    reservation.bytes_ -= bytes;
    --reservation.slots_;
    provisional_ -= bytes;
    --reservedSlots_;
    live_ += bytes;
    ++owners_;
    return true;
  }
  void Release(Reservation &reservation) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &entry : entries_) {
      if (entry.state == EntryState::Reserved &&
          entry.reservation == reservation.id_) {
        entry.state = EntryState::Empty;
        entry.reservation = 0;
      }
    }
    provisional_ -= reservation.bytes_;
    reservedSlots_ -= reservation.slots_;
    reservation.ledger_ = nullptr;
    reservation.id_ = reservation.bytes_ = 0;
    reservation.slots_ = 0;
  }
};

} // namespace renderer_clean::connected
