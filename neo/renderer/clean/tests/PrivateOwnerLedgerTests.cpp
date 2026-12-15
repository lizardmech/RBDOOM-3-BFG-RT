// SPDX-License-Identifier: GPL-3.0-or-later
#include "../PrivateOwnerLedger.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>
#include <utility>

namespace {
using Ledger = renderer_clean::connected::PrivateOwnerLedger;

void Require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

void RequireEmpty(Ledger &ledger) {
  const auto s = ledger.Inspect();
  Require(s.configured && s.liveBytes == 0 && s.provisionalBytes == 0 &&
              s.ownerCount == 0 && s.reservedOwnerSlots == 0 &&
              s.totalBytes == Ledger::MetadataBytes(),
          "ledger did not return to its fixed metadata charge");
}

void ByteAndSlotBoundaries() {
  Ledger invalid(Ledger::MetadataBytes() - 1);
  Ledger::Reservation rejected;
  Require(!invalid.Configured() && !invalid.Inspect().configured &&
              !invalid.Reserve(0, 0, rejected) && !rejected,
          "metadata must fit before any admission");

  Ledger ledger(Ledger::MetadataBytes() + 64);
  Ledger::Reservation exact;
  Require(ledger.Reserve(64, 1, exact), "exact byte capacity rejected");
  Require(!ledger.Reserve(1, 1, rejected) && !rejected,
          "provisional bytes did not enforce capacity");
  auto owner = std::make_shared<int>(1);
  Require(exact.CommitOwner(owner, 64), "exact owner commit rejected");
  auto s = ledger.Inspect();
  Require(s.liveBytes == 64 && s.provisionalBytes == 0 && s.ownerCount == 1 &&
              s.reservedOwnerSlots == 0 && s.totalBytes == s.capacityBytes &&
              s.peakBytes == s.capacityBytes,
          "reservation-to-owner conversion changed total charge");
  exact.Reset();
  Require(!ledger.Reserve(1, 1, rejected),
          "committed bytes did not enforce capacity");
  owner.reset();
  RequireEmpty(ledger);
  Require(!ledger.Reserve(std::numeric_limits<uint64_t>::max(), 1, rejected),
          "overflow-sized reservation was admitted");
  Require(!ledger.Reserve(0, Ledger::MaxOwners + 1, rejected),
          "more than fixed metadata capacity was admitted");
  Require(ledger.Reserve(64, 0, exact), "temporary workspace rejected");
  owner = std::make_shared<int>(2);
  Require(!exact.CommitOwner(owner, 1) && exact.RemainingBytes() == 64,
          "owner commit succeeded without a reserved metadata slot");
  owner.reset();
  exact.Reset();
  RequireEmpty(ledger);

  Ledger slots(Ledger::MetadataBytes() + 1024);
  Ledger::Reservation batch;
  Require(slots.Reserve(Ledger::MaxOwners, Ledger::MaxOwners, batch),
          "full metadata batch rejected");
  std::array<std::shared_ptr<int>, Ledger::MaxOwners> owners;
  for (uint32_t i = 0; i < Ledger::MaxOwners; ++i) {
    owners[i] = std::make_shared<int>(static_cast<int>(i));
    Require(batch.CommitOwner(owners[i], 1), "full metadata commit failed");
  }
  Require(slots.Inspect().ownerCount == Ledger::MaxOwners &&
              !slots.Reserve(0, 1, rejected),
          "metadata exhaustion did not reject despite spare byte capacity");
  batch.Reset();
  owners[0].reset();
  Require(slots.Reserve(1, 1, batch), "expired metadata slot was not reclaimed");
  owners[0] = std::make_shared<int>(256);
  Require(batch.CommitOwner(owners[0], 1), "reclaimed slot commit failed");
  batch.Reset();
  for (auto &value : owners)
    value.reset();
  RequireEmpty(slots);
}

void ControlBlockIdentity() {
  Ledger ledger(Ledger::MetadataBytes() + 256);
  Ledger::Reservation batch;
  Require(ledger.Reserve(96, 3, batch), "identity batch rejected");
  auto owner = std::make_shared<std::array<int, 2>>();
  std::shared_ptr<int> alias(owner, &(*owner)[1]);
  std::shared_ptr<const void> nullAlias(owner, nullptr);
  Require(!nullAlias && nullAlias.use_count() > 0,
          "test did not construct a null pointer with real shared ownership");
  Require(batch.CommitOwner(owner, 32) && batch.CommitOwner(alias, 32) &&
              batch.CommitOwner(nullAlias, 32),
          "control-block aliases were not accepted");
  Require(batch.RemainingBytes() == 64 && batch.RemainingOwnerSlots() == 2 &&
              ledger.Inspect().ownerCount == 1 &&
              ledger.IsTracked(alias, 32) && ledger.IsTracked(nullAlias, 32),
          "aliases charged the same allocation more than once");
  Require(!batch.CommitOwner(alias, 33) && batch.RemainingBytes() == 64 &&
              batch.RemainingOwnerSlots() == 2 &&
              !ledger.IsTracked(alias, 33),
          "unequal extent duplicate changed or bypassed accounting");
  const std::shared_ptr<int> empty;
  Require(!batch.CommitOwner(empty, 0) && !ledger.IsTracked(empty, 0),
          "empty pointer was treated as an allocation owner");

  int address = 7;
  auto noDelete = [](int *) noexcept {};
  std::shared_ptr<int> first(&address, noDelete);
  std::shared_ptr<int> second(&address, noDelete);
  Require(first.get() == second.get() &&
              (first.owner_before(second) || second.owner_before(first)),
          "test did not construct different owners at the same address");
  Require(batch.CommitOwner(first, 16) && batch.CommitOwner(second, 16),
          "different control blocks at the same address were rejected");
  Require(ledger.Inspect().ownerCount == 3 &&
              ledger.Inspect().liveBytes == 64,
          "raw address incorrectly deduplicated distinct allocations");
  batch.Reset();
  owner.reset();
  alias.reset();
  Require(ledger.Inspect().liveBytes == 64,
          "null alias did not retain the original owner charge");
  nullAlias.reset();
  Require(ledger.Inspect().liveBytes == 32,
          "last original reader did not release its charge");
  first.reset();
  second.reset();
  RequireEmpty(ledger);
}

void ReservationMovesAndPartialFailure() {
  Ledger ledger(Ledger::MetadataBytes() + 128);
  Ledger::Reservation original;
  Require(ledger.Reserve(64, 2, original), "move input reserve failed");
  Ledger::Reservation moved(std::move(original));
  Require(!original && moved.RemainingBytes() == 64 &&
              moved.RemainingOwnerSlots() == 2,
          "move construction lost reservation ownership");
  Require(!ledger.Reserve(1, 1, moved) && moved.RemainingBytes() == 64,
          "active output reservation was overwritten");
  Require(ledger.Reserve(8, 1, original), "move target reserve failed");
  original = std::move(moved);
  Require(!moved && ledger.Inspect().provisionalBytes == 64 &&
              ledger.Inspect().reservedOwnerSlots == 2,
          "move assignment failed to release its old reservation");
  original.Reset();
  RequireEmpty(ledger);

  Ledger::Reservation batch;
  Require(ledger.Reserve(128, 2, batch), "partial failure reserve failed");
  auto accepted = std::make_shared<int>(1);
  auto unpublished = std::make_shared<int>(2);
  std::weak_ptr<int> unpublishedWitness = unpublished;
  Require(batch.CommitOwner(accepted, 64), "first partial commit failed");
  Require(!batch.CommitOwner(unpublished, 80),
          "oversized partial commit unexpectedly succeeded");
  auto s = ledger.Inspect();
  Require(s.liveBytes == 64 && s.provisionalBytes == 64 && s.ownerCount == 1 &&
              s.reservedOwnerSlots == 1 && batch.RemainingBytes() == 64,
          "failed partial commit dropped its provisional protection");
  // This order is required: the uncommitted object dies while its reservation
  // is still held. Accepted independent owners can survive the rejected batch.
  unpublished.reset();
  Require(unpublishedWitness.expired() && batch.RemainingBytes() == 64,
          "unpublished owner did not die under its reservation");
  batch.Reset();
  s = ledger.Inspect();
  Require(s.liveBytes == 64 && s.provisionalBytes == 0 && s.ownerCount == 1,
          "partial failure released an independently accepted owner");
  accepted.reset();
  RequireEmpty(ledger);
}

struct Payload { int identity = 0; };
struct Generation {
  std::shared_ptr<const Payload> source;
  std::shared_ptr<const Payload> common;
};

void RetainedGenerations() {
  Ledger ledger(Ledger::MetadataBytes() + 256);
  Ledger::Reservation initial;
  Require(ledger.Reserve(16, 1, initial), "common owner reservation failed");
  std::shared_ptr<const Payload> common = std::make_shared<Payload>();
  Require(initial.CommitOwner(common, 16), "common owner commit failed");
  initial.Reset();
  std::array<std::shared_ptr<const Generation>, 3> readers;
  std::shared_ptr<const Generation> cache;
  std::weak_ptr<const Generation> oldest;
  for (size_t i = 0; i < readers.size(); ++i) {
    Ledger::Reservation reservation;
    Require(ledger.IsTracked(common, 16) && ledger.Reserve(80, 2, reservation),
            "replacement generation reservation failed");
    auto source = std::make_shared<Payload>();
    source->identity = static_cast<int>(i);
    auto root = std::make_shared<Generation>();
    root->source = source;
    root->common = common;
    Require(reservation.CommitOwner(source, 32) &&
                reservation.CommitOwner(root, 48) &&
                reservation.CommitOwner(common, 16),
            "generation graph commit or zero-remaining duplicate failed");
    readers[i] = root;
    cache = root;
    if (i == 0)
      oldest = root;
  }
  common.reset();
  auto s = ledger.Inspect();
  Require(s.liveBytes == 256 && s.ownerCount == 7 && !oldest.expired(),
          "cache replacement lost one of the three live generations");
  cache.reset();
  Require(ledger.Inspect().liveBytes == 256,
          "dropping cache released owners still held by readers");
  readers[0].reset();
  Require(oldest.expired() && ledger.Inspect().liveBytes == 176 &&
              ledger.Inspect().ownerCount == 5,
          "old reader retirement did not release exactly its generation");
  readers[1].reset();
  Require(ledger.Inspect().liveBytes == 96 && ledger.Inspect().ownerCount == 3,
          "second generation retirement released shared common owner");
  readers[2].reset();
  RequireEmpty(ledger);
}

void ConcurrentAdmission() {
  constexpr size_t workers = 8;
  constexpr uint64_t simultaneous = 4;
  Ledger ledger(Ledger::MetadataBytes() + simultaneous * 64);
  std::array<std::thread, workers> threads;
  std::atomic<size_t> ready{0};
  std::atomic<uint32_t> accepted{0};
  std::atomic<bool> release{false};
  std::atomic<bool> failed{false};
  auto work = [&]() {
    Ledger::Reservation reservation;
    std::shared_ptr<int> owner;
    try {
      if (ledger.Reserve(64, 1, reservation)) {
        owner = std::make_shared<int>(1);
        if (!reservation.CommitOwner(owner, 64))
          failed.store(true);
        else
          accepted.fetch_add(1);
      }
    } catch (...) {
      failed.store(true);
    }
    ready.fetch_add(1);
    while (!release.load())
      std::this_thread::yield();
    owner.reset(); // Also destroys an uncommitted allocation before Reset.
    reservation.Reset();
  };
  try {
    for (auto &thread : threads)
      thread = std::thread(work);
  } catch (...) {
    release.store(true);
    for (auto &thread : threads)
      if (thread.joinable())
        thread.join();
    throw;
  }
  while (ready.load() != workers)
    std::this_thread::yield();
  const auto s = ledger.Inspect();
  release.store(true);
  for (auto &thread : threads)
    thread.join();
  Require(!failed.load() && accepted.load() == simultaneous &&
              s.liveBytes == simultaneous * 64 && s.provisionalBytes == 0 &&
              s.ownerCount == simultaneous && s.totalBytes == s.capacityBytes &&
              s.peakBytes == s.capacityBytes,
          "concurrent admission exceeded capacity or lost a disjoint owner");
  RequireEmpty(ledger);
}

void RepeatedReplacementDoesNotAccumulate() {
  constexpr size_t readerSlots = 4;
  Ledger ledger(Ledger::MetadataBytes() + readerSlots * 64);
  std::array<std::shared_ptr<int>, readerSlots> readers;
  for (uint32_t i = 0; i < 5000; ++i) {
    const size_t slot = i % readerSlots;
    readers[slot].reset();
    Ledger::Reservation reservation;
    Require(ledger.Reserve(64, 1, reservation),
            "repeated replacement exhausted a nonaccumulating budget");
    auto value = std::make_shared<int>(static_cast<int>(i));
    Require(reservation.CommitOwner(value, 64), "stress owner commit failed");
    readers[slot] = value;
    reservation.Reset();
    const auto s = ledger.Inspect();
    Require(s.liveBytes <= readerSlots * 64 && s.ownerCount <= readerSlots &&
                s.provisionalBytes == 0 && s.reservedOwnerSlots == 0 &&
                s.peakBytes <= s.capacityBytes,
            "replacement accumulated bytes or ownership metadata");
  }
  for (auto &reader : readers)
    reader.reset();
  RequireEmpty(ledger);
  Require(ledger.Inspect().peakBytes == ledger.Inspect().capacityBytes,
          "stress fixture did not reach its declared live-owner bound");
}
} // namespace

int main() {
  try {
    ByteAndSlotBoundaries();
    ControlBlockIdentity();
    ReservationMovesAndPartialFailure();
    RetainedGenerations();
    ConcurrentAdmission();
    RepeatedReplacementDoesNotAccumulate();
    std::puts("PrivateOwnerLedger: boundaries, identity, failure, retained "
              "generations, concurrency and 5000 replacements passed");
    return 0;
  } catch (const std::exception &error) {
    std::fprintf(stderr, "PrivateOwnerLedger test failed: %s\n", error.what());
    return 1;
  }
}
