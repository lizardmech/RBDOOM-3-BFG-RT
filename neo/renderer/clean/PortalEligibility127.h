// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "SceneState.h"
#include <array>
#include <cstdint>

namespace renderer_clean::portal_eligibility127 {

enum class Mesh : uint8_t { Unobserved, TokenNotCurrent, SourceMismatch, NoProduct, NotExactStatic, NotFileBinary, Ready };
enum class Bindings : uint8_t {
  Unobserved, UnsupportedRecipe, Declaration, RegistersOrDeform, SelectedCoverage, StagePolicy, Ready
};
enum class Row : uint8_t {
  Unobserved, NotIncluded, MissingRecipe, LocalRecipe, UnlinkedSource, Mesh, Bindings,
  RecipeMesh, InstanceRoute, Incarnation, ViewPolicy, Inputs, Ready, Reused
};
enum class Lookup : uint8_t { NotVisited, Miss, Factory, Local };
struct SourceEvidence {
  uint64_t root = 0;
  Mesh result = Mesh::Unobserved;
  uint8_t writerRoute = 0, origin = 0;
};
struct BindingEvidence {
  uint64_t root = 0, material = 0, version = 0;
  uint32_t evaluated = 0, witnessOrdinal = UINT32_MAX;
  Bindings result = Bindings::Unobserved;
  bool witnessOmitted = false;
};
struct Owner {
  InstanceHandle handle;
  SourceKey source;
  SourceEvidence mesh;
  BindingEvidence bindings;
  uint64_t inputRevision = 0, instanceRoot = 0;
  uint32_t sourceIndex = UINT32_MAX, recipeIndex = UINT32_MAX, ordinalCount = 0;
  uint8_t writerRoute = 0;
  Row outcome = Row::Unobserved;
  bool local = false;
};
struct LookupEvidence {
  InstanceHandle handle;
  SourceKey source;
  uint64_t factoryRoot = 0;
  uint32_t recipeIndex = UINT32_MAX, ordinals = 0;
  Lookup result = Lookup::NotVisited;
};
constexpr unsigned MaxSlots = 8192;
struct Root {
  RootStamp stamp;
  uint64_t qpc = 0, factoryRoot = 0, admitted = 0;
  uint64_t omittedOwners = 0;
  uint64_t meshEvaluations = 0, recipesEvaluated = 0, bindingOrdinalsEvaluated = 0;
  std::array<uint64_t, 4> lookups{};
  uint64_t lookupMatchedOrdinals = 0, omittedLookups = 0;
  bool candidateEnabled = false, producerEnabled = false, fast = false, applied = false;
  std::array<Owner, MaxSlots> owner{};
  std::array<LookupEvidence, MaxSlots> lookup{};

  void Observe(const Owner &value) noexcept {
    if (!value.handle.generation) return;
    if (value.handle.slot < MaxSlots) owner[value.handle.slot] = value;
    else ++omittedOwners;
  }

  void ObserveLookup(const LookupEvidence &value) noexcept {
    ++lookups[static_cast<unsigned>(value.result)];
    lookupMatchedOrdinals += value.ordinals;
    if (value.handle.slot < MaxSlots) lookup[value.handle.slot] = value;
    else ++omittedLookups;
  }
};

using Clock = uint64_t (*)() noexcept;
struct Session {
  uint64_t from = 0, until = 0, invalidClock = 0;
  uint64_t applied = 0, enabledApplied = 0, fastApplied = 0, zeroAdmitted = 0;
  uint64_t admittedSum = 0, admittedMin = 0, admittedMax = 0;
  Clock clock = nullptr;
  std::array<Root, 2> roots{};
};
inline thread_local Session *active = nullptr;

class Attempt {
  Session *session = nullptr;
public:
  Root *sample = nullptr;
  Attempt(const RootStamp &stamp, bool candidate, bool producer) noexcept {
    auto *state = active;
    if (!state) return;
    const auto tick = state->clock();
    if (!tick) { ++state->invalidClock; return; }
    if (tick < state->from || tick >= state->until) return;
    session = state;
    auto &slot = state->roots[tick >= state->from + (state->until - state->from) / 2];
    if (!slot.qpc) {
      sample = &slot;
      slot.stamp = stamp;
      slot.qpc = tick;
      slot.candidateEnabled = candidate;
      slot.producerEnabled = producer;
    }
  }
  void Applied(bool enabled, bool fast, uint64_t admitted, uint64_t factoryRoot) noexcept {
    if (!session) return;
    ++session->applied;
    if (enabled) {
      ++session->enabledApplied;
      session->fastApplied += fast;
      session->zeroAdmitted += admitted == 0;
      session->admittedSum += admitted;
      if (session->enabledApplied == 1 || admitted < session->admittedMin) session->admittedMin = admitted;
      if (admitted > session->admittedMax) session->admittedMax = admitted;
    }
    if (sample) {
      sample->applied = true;
      sample->fast = fast;
      sample->admitted = admitted;
      sample->factoryRoot = factoryRoot;
    }
  }
};
static_assert(sizeof(Session) <= 4 * 1024 * 1024);

} // namespace renderer_clean::portal_eligibility127
