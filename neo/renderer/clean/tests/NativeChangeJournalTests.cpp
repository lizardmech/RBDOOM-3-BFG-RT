// SPDX-License-Identifier: GPL-3.0-or-later
#include "../NativeChangeJournal.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace { std::atomic<uint64_t> allocations{0}; }
void *operator new(std::size_t bytes) {
  ++allocations;
  if (void *p = std::malloc(bytes ? bytes : 1)) return p;
  throw std::bad_alloc();
}
void *operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

namespace renderer_clean {
// The production membership exposes only const observations. No production
// capture/queue/GPU path can acknowledge versions through that public API.
struct NativeChangeJournalTestAccess {
  static auto Make(uint32_t slots = 4, uint64_t world = 17) {
    return NativeChangeJournal::Create(slots, world,
        NativeChangeJournal::RequiredMetadataBytes(slots));
  }
  static auto UnderBudget(uint32_t slots) {
    return NativeChangeJournal::Create(slots, 17,
        NativeChangeJournal::RequiredMetadataBytes(slots) - 1);
  }
  static void Change(NativeChangeJournal &j, InstanceHandle h, bool live, bool created) {
    j.Record(h, live, created);
  }
  static bool Ack(NativeChangeJournal &j, const NativeChangeRecord &r) {
    return j.AcknowledgeCpuApplied(r);
  }
  static void Begin(NativeChangeJournal &j) { j.BeginMutation(); }
  static void End(NativeChangeJournal &j) { j.EndMutation(); }
  static void Revoke(NativeChangeJournal &j) { j.Revoke(); }
  static void ExhaustSerial(NativeChangeJournal &j) { j.serial_ = UINT64_MAX; }
  static void ExhaustDomain(NativeChangeJournal &j, uint32_t slot, size_t domain) {
    j.cells_[slot].versions[domain] = UINT64_MAX;
  }
  static uint64_t Mint(std::atomic<uint64_t> &counter) {
    return NativeChangeJournal::MintIdentity(counter);
  }
  static uint64_t LegacyMetadata(uint32_t capacity) {
    return 256+uint64_t(capacity)*(sizeof(NativeChangeJournal::Cell)+sizeof(uint32_t));
  }
  static void BindDirectory(NativeChangeJournal &j,const void *world,const void *membership,uint64_t revision) {
    j.sparseWorld_=static_cast<const idRenderWorldLocal*>(world);
    j.sparseMembership_=static_cast<const NativeWorldMembership*>(membership);
    j.sparseDirectoryRevision_=revision;j.sparseDirectoryTrusted_=revision!=0;
  }
  static bool MatchDirectory(const NativeChangeJournal &j,const void *world,const void *membership,uint64_t revision,bool closed=true) {
    return j.SparseDirectoryMatches(static_cast<const idRenderWorldLocal*>(world),
        static_cast<const NativeWorldMembership*>(membership),revision,closed);
  }
  static void SyncDirectory(NativeChangeJournal &j,const void *world,uint64_t revision,bool structural,bool actual=true,bool closed=true) {
    j.SyncSparseDirectory(static_cast<const idRenderWorldLocal*>(world),revision,closed,structural,actual);
  }
};
}
using namespace renderer_clean;
using Access = NativeChangeJournalTestAccess;
namespace {
unsigned checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); std::exit(1); } } while (false)
NativeChangeRecord Row(const NativeChangeJournal &journal, uint32_t index = 0) {
  NativeChangeRecord result;
  CHECK(journal.ReadPending(index, result));
  return result;
}
void CapacityAndEmpty() {
  CHECK(NativeChangeJournal::RequiredMetadataBytes(0) == 0);
  auto before = allocations.load();
  CHECK(!Access::UnderBudget(4));
  CHECK(allocations.load() == before);
  auto j = Access::Make();
  CHECK(j && j->Status() == NativeJournalStatus::Ready);
  CHECK(j->SlotCapacity() == 4 && j->PendingCount() == 0);
  CHECK(j->MetadataBytes() <= NativeChangeJournal::RequiredMetadataBytes(4));
  NativeChangeRecord out;
  out.live = true;
  CHECK(!j->ReadPending(0, out) && !out.live && !out.eventSerial);
  CHECK(j->NextCandidateSlot(0,false)==4 && j->NextCandidateSlot(0,true)==4);
  CHECK(NativeChangeJournal::RequiredMetadataBytes(8192)-Access::LegacyMetadata(8192)==2048);
  CHECK(NativeChangeJournal::RequiredMetadataBytes(65)-Access::LegacyMetadata(65)==32);
}
void SparseBitmapsAndAck() {
  auto j=Access::Make(130);
  const auto before=allocations.load();
  for(uint32_t slot:{129u,64u,63u,0u})Access::Change(*j,{17,slot,1},true,true);
  CHECK(j->NextCandidateSlot(0,false)==0 && j->NextCandidateSlot(1,false)==63);
  CHECK(j->NextCandidateSlot(64,false)==64 && j->NextCandidateSlot(65,false)==129);
  CHECK(j->NextCandidateSlot(130,false)==130 && j->NextCandidateSlot(UINT32_MAX,true)==130);
  while(j->PendingCount())CHECK(Access::Ack(*j,Row(*j)));
  CHECK(j->NextCandidateSlot(1,true)==63); // CPU ack must not remove live occupancy.
  Access::Change(*j,{17,63,1},false,false);
  const auto removed=Row(*j);
  CHECK(j->NextCandidateSlot(1,false)==64 && j->NextCandidateSlot(1,true)==63);
  auto partial=removed;for(size_t d=1;d<NativeEntityDomainCount;++d)partial.pendingVersions[d]=0;
  CHECK(Access::Ack(*j,partial) && j->NextCandidateSlot(1,true)==63);
  CHECK(Access::Ack(*j,removed) && j->NextCandidateSlot(1,true)==64);
  Access::Change(*j,{17,63,2},true,true);const auto replacement=Row(*j);
  CHECK(!Access::Ack(*j,removed) && j->NextCandidateSlot(1,false)==63);
  CHECK(Access::Ack(*j,replacement) && j->NextCandidateSlot(1,false)==63);
  for(uint32_t slot:{0u,63u,64u,129u})Access::Change(*j,{17,slot,slot==63?2u:1u},false,false);
  CHECK(j->NextCandidateSlot(0,false)==130 && j->NextCandidateSlot(0,true)==0);
  Access::Begin(*j);CHECK(j->NextCandidateSlot(0,true)==130);Access::End(*j);
  while(j->PendingCount())CHECK(Access::Ack(*j,Row(*j)));
  CHECK(j->NextCandidateSlot(0,true)==130 && allocations.load()==before);
  auto boundary=Access::Make(4096);Access::Change(*boundary,{17,4095,1},true,true);
  CHECK(boundary->NextCandidateSlot(0,false)==4095 && boundary->NextCandidateSlot(4096,true)==4096);
  CHECK(Access::Ack(*boundary,Row(*boundary)) && boundary->NextCandidateSlot(0,true)==4095);
}
void SparseDirectoryTrust() {
  int world=0,membership=0,foreign=0;
  auto j=Access::Make();CHECK(!Access::MatchDirectory(*j,&world,&membership,40));
  Access::BindDirectory(*j,&world,&membership,40);
  CHECK(Access::MatchDirectory(*j,&world,&membership,40));
  Access::SyncDirectory(*j,&world,41,true); // Actual one-slot insertion/removal.
  CHECK(Access::MatchDirectory(*j,&world,&membership,41));
  Access::SyncDirectory(*j,&world,41,false); // Parameter-only update.
  CHECK(Access::MatchDirectory(*j,&world,&membership,41));
  Access::SyncDirectory(*j,&world,41,true); // False structural hook, no directory change.
  CHECK(!Access::MatchDirectory(*j,&world,&membership,41) && j->Status()==NativeJournalStatus::Ready);
  Access::SyncDirectory(*j,&world,42,true);CHECK(!Access::MatchDirectory(*j,&world,&membership,42));
  for(unsigned kind=0;kind<6;++kind) {
    j=Access::Make();Access::BindDirectory(*j,&world,&membership,50);
    switch(kind) {
      case 0:CHECK(!Access::MatchDirectory(*j,&world,&membership,51));break; // Interrupted before hook.
      case 1:Access::SyncDirectory(*j,&world,52,true);break; // Missed structural event.
      case 2:Access::SyncDirectory(*j,&world,51,true,false);break; // Hook disagrees with actual slot.
      case 3:CHECK(!Access::MatchDirectory(*j,&world,&membership,50,false));break; // Sticky escape.
      case 4:CHECK(!Access::MatchDirectory(*j,&foreign,&membership,50));break;
      case 5:CHECK(!Access::MatchDirectory(*j,&world,&foreign,50));break;
    }
    CHECK(!Access::MatchDirectory(*j,&world,&membership,50) && j->Status()==NativeJournalStatus::Ready);
  }
  j=Access::Make();Access::BindDirectory(*j,&world,&membership,UINT64_MAX);
  Access::SyncDirectory(*j,&world,0,true);CHECK(!Access::MatchDirectory(*j,&world,&membership,0));
  j=Access::Make();Access::BindDirectory(*j,&world,&membership,60);
  Access::Begin(*j);CHECK(!Access::MatchDirectory(*j,&world,&membership,60));Access::End(*j);
  CHECK(Access::MatchDirectory(*j,&world,&membership,60));
  bool foreignAvailable=true;
  std::thread reader([&]{foreignAvailable=Access::MatchDirectory(*j,&world,&membership,60);});reader.join();
  CHECK(!foreignAvailable && Access::MatchDirectory(*j,&world,&membership,60));
  Access::Revoke(*j);CHECK(!Access::MatchDirectory(*j,&world,&membership,60));
}
void CoalescingAndExactAck() {
  auto j = Access::Make();
  const InstanceHandle a{17, 0, 7}, b{17, 3, 19};
  const auto before = allocations.load();
  Access::Change(*j, a, true, true); // Seed already-existing incarnation.
  const auto initial = Row(*j);
  Access::Change(*j, a, true, false);
  Access::Change(*j, a, true, false);
  Access::Change(*j, b, true, true);
  CHECK(j->PendingCount() == 2);
  auto current = Row(*j);
  CHECK(current.handle == a && current.live && current.eventSerial == 3);
  for (auto version : current.pendingVersions) CHECK(version == 3);
  CHECK(Access::Ack(*j, initial)); // No newer domain may be cleared.
  for (auto version : Row(*j).pendingVersions) CHECK(version == 3);
  auto partial = current;
  for (size_t d = 1; d < NativeEntityDomainCount; ++d) partial.pendingVersions[d] = 0;
  CHECK(Access::Ack(*j, partial));
  CHECK(j->PendingCount() == 2 && Row(*j).pendingVersions[0] == 0);
  CHECK(Access::Ack(*j, current));
  CHECK(j->PendingCount() == 1 && Row(*j).handle == b); // Swap removal.
  CHECK(Access::Ack(*j, Row(*j)) && j->PendingCount() == 0);
  Access::Change(*j, a, true, false);
  CHECK(j->PendingCount() == 1 && Row(*j).pendingVersions[0] == 4);
  CHECK(allocations.load() == before); // Hooks, snapshots and ack never allocate.
}
void RemovalAndReuse() {
  auto j = Access::Make();
  InstanceHandle old{17, 2, 4}, next{17, 2, 5};
  Access::Change(*j, old, true, true);
  auto seed = Row(*j);
  CHECK(Access::Ack(*j, seed));
  Access::Change(*j, old, false, false);
  auto removed = Row(*j);
  CHECK(!removed.live && removed.handle == old && removed.retired == old);
  Access::Change(*j, next, true, true);
  auto replaced = Row(*j);
  CHECK(j->PendingCount() == 1 && replaced.live && replaced.handle == next && replaced.retired == old);
  CHECK(!Access::Ack(*j, removed) && !Access::Ack(*j, seed));
  CHECK(Row(*j).pendingVersions == replaced.pendingVersions);
  CHECK(Access::Ack(*j, replaced));
  Access::Change(*j, next, false, false);
  CHECK(Access::Ack(*j, Row(*j)) && j->PendingCount() == 0);
  Access::Change(*j, {17, 2, 6}, true, true);
  CHECK(Row(*j).handle.generation == 6 && Row(*j).retired.generation == 5);
}
void MutationAndRevocation() {
  auto j = Access::Make();
  Access::Change(*j, {17, 0, 1}, true, true);
  const auto seed = Row(*j);
  Access::Begin(*j); Access::Begin(*j);
  CHECK(j->Status() == NativeJournalStatus::MutationInProgress);
  NativeChangeRecord out;
  CHECK(!j->ReadPending(0, out) && !Access::Ack(*j, seed));
  Access::End(*j);
  CHECK(j->Status() == NativeJournalStatus::MutationInProgress);
  Access::End(*j);
  CHECK(j->Status() == NativeJournalStatus::Ready);
  auto retained = std::shared_ptr<const NativeChangeJournal>(j);
  Access::Revoke(*j); j.reset();
  CHECK(retained->Status() == NativeJournalStatus::Revoked);
  CHECK(!retained->ReadPending(0, out));
}
void PoisonCases() {
  auto j = Access::Make();
  Access::Change(*j, {17, 4, 1}, true, true);
  CHECK(j->Status() == NativeJournalStatus::OutOfRange);
  Access::Change(*j, {17, 0, 1}, true, true);
  CHECK(j->PendingCount() == 0); // No work silently accepted after poison.
  for (unsigned kind = 0; kind < 6; ++kind) {
    j = Access::Make();
    if (kind < 3) Access::Change(*j, {17, 0, 1}, true, true);
    switch (kind) {
    case 0: Access::Change(*j, {17, 0, 1}, true, true); break; // Duplicate add.
    case 1: Access::Change(*j, {17, 0, 2}, true, false); break; // Lost identity.
    case 2: Access::Change(*j, {17, 0, 2}, false, false); break;
    case 3: Access::Change(*j, {17, 0, 1}, true, false); break;
    case 4: Access::Change(*j, {18, 0, 1}, true, true); break;
    case 5: Access::Change(*j, {17, 0, 0}, true, true); break;
    }
    CHECK(j->Status() == NativeJournalStatus::InvalidIdentity);
    NativeChangeRecord out;
    CHECK(!j->ReadPending(0, out));
  }
  j = Access::Make();
  Access::Change(*j, {17, 0, 1}, true, true);
  Access::Change(*j, {17, 0, 1}, false, false);
  Access::Change(*j, {17, 0, 1}, true, true); // Generation cannot recur.
  CHECK(j->Status() == NativeJournalStatus::InvalidIdentity);
  j = Access::Make(); Access::End(*j);
  CHECK(j->Status() == NativeJournalStatus::InvalidIdentity);
}
void ExhaustionAndWriter() {
  auto j = Access::Make(); Access::ExhaustSerial(*j);
  Access::Change(*j, {17, 0, 1}, true, true);
  CHECK(j->Status() == NativeJournalStatus::VersionExhausted && !j->PendingCount());
  j = Access::Make();
  Access::Change(*j, {17, 0, 1}, true, true);
  const auto old = Row(*j);
  Access::ExhaustDomain(*j, 0, 4);
  Access::Change(*j, {17, 0, 1}, true, false);
  CHECK(j->Status() == NativeJournalStatus::VersionExhausted);
  CHECK(!Access::Ack(*j, old));
  j = Access::Make();
  std::thread foreign([&] { Access::Change(*j, {17, 0, 1}, true, true); });
  foreign.join();
  CHECK(j->Status() == NativeJournalStatus::WrongWriter && !j->PendingCount());
  std::atomic<uint64_t> identityCounter{UINT64_MAX - 1};
  CHECK(Access::Mint(identityCounter) == UINT64_MAX);
  CHECK(Access::Mint(identityCounter) == 0 && identityCounter.load() == UINT64_MAX);
}
void ObservationNamespace() {
  auto first = Access::Make();
  Access::Change(*first, {17, 0, 1}, true, true);
  const auto old = Row(*first);
  Access::Revoke(*first); first.reset();
  auto replacement = Access::Make();
  Access::Change(*replacement, {17, 0, 1}, true, true);
  const auto current = Row(*replacement);
  CHECK(old.handle == current.handle && old.eventSerial == current.eventSerial);
  CHECK(old.pendingVersions == current.pendingVersions);
  CHECK(old.journalIdentity && old.journalIdentity != current.journalIdentity);
  CHECK(!Access::Ack(*replacement, old));
  CHECK(replacement->PendingCount() == 1 && Access::Ack(*replacement, current));
}
void FullCapacityChurn() {
  constexpr uint32_t slots = 64;
  auto j = Access::Make(slots);
  const auto before = allocations.load();
  for (uint32_t slot = 0; slot < slots; ++slot) Access::Change(*j, {17, slot, 1}, true, true);
  for (uint64_t generation = 1; generation < 33; ++generation)
    for (uint32_t slot = 0; slot < slots; ++slot) {
      Access::Change(*j, {17, slot, generation}, false, false);
      Access::Change(*j, {17, slot, generation + 1}, true, true);
    }
  CHECK(j->PendingCount() == slots && j->Status() == NativeJournalStatus::Ready);
  for (uint32_t index = 0; index < slots; ++index) {
    const auto record = Row(*j, index);
    CHECK(record.handle.slot == index && record.handle.generation == 33 && record.retired.generation == 32);
  }
  while (j->PendingCount()) CHECK(Access::Ack(*j, Row(*j)));
  CHECK(allocations.load() == before);
}
}
int main() {
  CapacityAndEmpty(); CoalescingAndExactAck(); RemovalAndReuse();
  SparseBitmapsAndAck(); SparseDirectoryTrust();
  MutationAndRevocation(); PoisonCases(); ExhaustionAndWriter(); ObservationNamespace(); FullCapacityChurn();
  std::printf("NativeChangeJournal: %u checks passed\n", checks);
  return 0;
}
