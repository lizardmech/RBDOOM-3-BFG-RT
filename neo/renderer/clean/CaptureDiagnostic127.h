// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>

namespace renderer_clean::capture_diagnostic127 {

enum class Site { Guard, Capture, Count };
enum class Reason {
  Precondition, ProfileDisabled, InboxEnableFailed, GuardNoRetainedState, DeferredBuildNotReached,
  InboxUnavailable, WriterPublicationInProgress, MirrorFailed, WriterEventChanged,
  WriterChangedDuringCollection,
  StateDisabled, NoCurrentRoot, NoDependencyFactory, DeclUnavailable, DeclEpochMismatch,
  ModelDirectoryInvalid, ModelEpochMismatch, AreaDirectoryUnowned, SparseDirectoryUnavailable,
  ImageManagerUnavailable, ImageDirectoryUnowned, PortalNotFullMap, DependencyPolicyMismatch,
  Eligible, Count
};

inline constexpr const char *ReasonNames[] = {
  "precondition", "profile_disabled", "inbox_enable_failed", "guard_no_retained_state",
  "deferred_build_not_reached", "inbox_unavailable", "writer_publication_in_progress",
  "mirror_failed", "writer_event_changed", "writer_changed_during_collection",
  "state_disabled", "no_current_root", "no_dependency_factory", "decl_unavailable",
  "decl_epoch_mismatch", "model_directory_invalid", "model_epoch_mismatch", "area_directory_unowned",
  "sparse_directory_unavailable", "image_manager_unavailable", "image_directory_unowned",
  "portal_not_full_map", "dependency_policy_mismatch", "eligible"
};
constexpr unsigned Index(Reason reason) noexcept { return static_cast<unsigned>(reason); }
static_assert(sizeof(ReasonNames) / sizeof(*ReasonNames) == Index(Reason::Count));
inline constexpr unsigned FirstCheck = Index(Reason::StateDisabled);
inline constexpr unsigned AfterChecks = Index(Reason::Eligible);

struct CheckCounts {
  uint64_t evaluated, passed, failed, notEvaluated;
};

using Tick = uint64_t;
using Clock = Tick (*)() noexcept;
inline constexpr unsigned Capacity = 2048;

struct Census {
  uint64_t loops = 0, complete = 0, slots = 0, liveEntities = 0;
  uint64_t classifiedSlots = 0, unclosedSlots = 0;
  uint64_t outsideWindow = 0, invalidClock = 0;
  unsigned timed = 0;
  std::array<Tick, Capacity> ticks{};
};

struct Counts {
  uint64_t sampled = 0, omitted = 0, profileEnabled = 0, profileNonFullMap = 0;
  std::array<uint64_t, Index(Reason::Count)> outcomes{};
  Census fallback, fast;

  CheckCounts Check(unsigned index) const noexcept {
    // Each terminal outcome after this predicate proves this predicate passed.
    uint64_t passed = 0;
    for (unsigned later = index + 1; later <= AfterChecks; ++later) passed += outcomes[later];
    const auto failed = outcomes[index];
    return {passed + failed, passed, failed, sampled - passed - failed};
  }
};

struct Session {
  Tick from = 0, until = 0;
  Clock clock = nullptr;
  std::array<Counts, static_cast<unsigned>(Site::Count)> sites{};

  bool Inside(Tick tick) const noexcept { return tick && from <= tick && tick < until; }
};

inline thread_local Session *active = nullptr;

class Attempt {
  Session *session = nullptr;
  Counts *stats = nullptr;
  Reason result = Reason::Precondition;

public:
  Attempt(Site site, bool profileEnabled, int fullMap) noexcept {
    auto *owner = active;
    if (!owner || !owner->Inside(owner->clock())) return;
    auto &destination = owner->sites[static_cast<unsigned>(site)];
    if (destination.sampled == Capacity) {
      ++destination.omitted;
      return;
    }
    ++destination.sampled;
    destination.profileEnabled += profileEnabled;
    destination.profileNonFullMap += fullMap != 1;
    session = owner;
    stats = &destination;
  }
  Attempt(const Attempt &) = delete;
  Attempt &operator=(const Attempt &) = delete;
  ~Attempt() {
    if (stats) ++stats->outcomes[Index(result)];
  }
  void Outcome(Reason reason) noexcept {
    if (stats) result = reason;
  }
  bool Check(Reason failed, bool passed) noexcept {
    if (!passed) Outcome(failed);
    return passed;
  }
  Session *Owner() const noexcept { return session; }
  Census *CensusFor(bool fast) noexcept {
    return !stats ? nullptr : fast ? &stats->fast : &stats->fallback;
  }
};

// Reuses the loop's existing counters. A partial loop retains the observed
// denominators and its duration. Only fallback loops request clock samples.
class CensusSpan {
  Session *session;
  Census *stats;
  const uint64_t &slots, &entities, &unclosed;
  Tick start = 0;
  bool fast, classified;

public:
  CensusSpan(Attempt &attempt, bool fastRoute, bool producerEnabled,
             const uint64_t &visited, const uint64_t &live, const uint64_t &fallback) noexcept
      : session(attempt.Owner()), stats(attempt.CensusFor(fastRoute)), slots(visited),
        entities(live), unclosed(fallback), fast(fastRoute), classified(producerEnabled) {
    if (stats && !fast) start = session->clock();
  }
  CensusSpan(const CensusSpan &) = delete;
  CensusSpan &operator=(const CensusSpan &) = delete;
  ~CensusSpan() { Finish(false); }

  void Finish(bool complete = true) noexcept {
    if (!stats) return;
    auto &census = *stats;
    stats = nullptr;
    ++census.loops;
    census.complete += complete;
    census.slots += slots;
    census.liveEntities += entities;
    if (classified) {
      census.classifiedSlots += slots;
      census.unclosedSlots += unclosed;
    }
    if (fast) return;
    const auto end = session->clock();
    if (!start || !end || end < start) ++census.invalidClock;
    else if (!session->Inside(start) || end > session->until) ++census.outsideWindow;
    else census.ticks[census.timed++] = end - start;
  }
};

} // namespace renderer_clean::capture_diagnostic127

