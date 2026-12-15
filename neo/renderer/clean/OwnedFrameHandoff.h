// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <type_traits>
#include <utility>

namespace renderer_clean {

// Serial owned-frame mailbox. A command identifies one reserved frame in this
// mailbox's current namespace; issuing a token never advances frame selection.
// Payload owns the already-existing frame graph, without another graph or lease.
template<class Payload> class OwnedFrameHandoff {
  static_assert(std::is_nothrow_move_constructible<Payload>::value,
                "Owned frame payloads must move without throwing");

public:
  struct Token {
    uint64_t generation = 0;
    uint64_t frame = 0;
  };
  enum class Result { Priming, Ready, Missing, Stale, Duplicate };
  struct Selected {
    Result kind = Result::Missing;
    uint64_t requestFrame = 0;
    uint64_t selectedFrame = 0;
    Payload payload{};
  };

  OwnedFrameHandoff() noexcept : generation_(IssueGeneration()) {}
  OwnedFrameHandoff(const OwnedFrameHandoff &) = delete;
  OwnedFrameHandoff &operator=(const OwnedFrameHandoff &) = delete;
  OwnedFrameHandoff(OwnedFrameHandoff &&) = delete;
  OwnedFrameHandoff &operator=(OwnedFrameHandoff &&) = delete;

  // Existing cells remain available at the bound. Only a new cell allocates,
  // and only after the explicit root-slot limit has admitted it.
  Payload *Reserve(uint64_t frame, uint64_t explicitRootSlots) {
    if (!generation_ || !frame)
      return nullptr;
    const auto found = cells_.find(frame);
    if (found != cells_.end())
      return &found->second;
    if (cells_.size() >= explicitRootSlots)
      return nullptr;
    return &cells_.try_emplace(frame).first->second;
  }

  Token TokenFor(uint64_t frame) const noexcept {
    if (!generation_ || !frame || cells_.find(frame) == cells_.end())
      return {};
    return {generation_, frame};
  }

  // No allocation or alternate-frame search occurs during consumption. A valid
  // request advances the selector before its selected target is looked up,
  // matching the original delayed Record path even when that target is absent.
  Selected Consume(Token token, bool delayed) {
    if (!generation_ || !token.generation || !token.frame ||
        token.generation != generation_)
      return {Result::Stale, token.frame, 0, {}};
    if (token.frame <= lastConsumed_)
      return {Result::Duplicate, token.frame, 0, {}};
    if (cells_.find(token.frame) == cells_.end())
      return {Result::Missing, token.frame, 0, {}};

    const uint64_t selected = delayed ? lastConsumed_ : token.frame;
    lastConsumed_ = token.frame;
    if (!selected)
      return {Result::Priming, token.frame, 0, {}};
    const auto found = cells_.find(selected);
    if (found == cells_.end())
      return {Result::Missing, token.frame, selected, {}};

    // Extracting an existing node allocates nothing. The selected graph moves
    // exactly once into the returned packet; the request cell stays reserved
    // when it differs from the selected frame.
    auto cell = cells_.extract(found);
    return {Result::Ready, token.frame, selected, std::move(cell.mapped())};
  }

  Payload *Find(uint64_t frame) noexcept {
    const auto found = cells_.find(frame);
    return found == cells_.end() ? nullptr : &found->second;
  }
  const Payload *Find(uint64_t frame) const noexcept {
    const auto found = cells_.find(frame);
    return found == cells_.end() ? nullptr : &found->second;
  }
  bool Erase(uint64_t frame) noexcept { return cells_.erase(frame) != 0; }
  std::size_t Size() const noexcept { return cells_.size(); }
  bool Empty() const noexcept { return cells_.empty(); }

  template<class Fn> void ForEach(Fn &&fn) {
    for (auto &cell : cells_)
      fn(cell.first, cell.second);
  }
  template<class Fn> void ForEach(Fn &&fn) const {
    for (const auto &cell : cells_)
      fn(cell.first, cell.second);
  }

  // Unload retains occupied error cells and their commands. Only delayed
  // selection restarts; those commands must still deliver their stored errors.
  void ResetSelection() noexcept { lastConsumed_ = 0; }
  void Clear() noexcept {
    cells_.clear();
    RevokeCommands();
  }

  uint64_t Generation() const noexcept { return generation_; }
  uint64_t LastConsumed() const noexcept { return lastConsumed_; }
  bool Exhausted() const noexcept { return generation_ == 0; }

private:
  // Clearing the mailbox invalidates its old command namespace permanently.
  // An exhausted namespace cannot become valid again.
  void RevokeCommands() noexcept {
    ResetSelection();
    if (generation_)
      generation_ = IssueGeneration();
  }

  static uint64_t IssueGeneration() noexcept {
    auto previous = issuedGeneration_.load(std::memory_order_relaxed);
    while (previous != (std::numeric_limits<uint64_t>::max)()) {
      const auto next = previous + 1;
      if (issuedGeneration_.compare_exchange_weak(
              previous, next, std::memory_order_relaxed,
              std::memory_order_relaxed))
        return next;
    }
    return 0;
  }

  inline static std::atomic<uint64_t> issuedGeneration_{0};
  std::map<uint64_t, Payload> cells_;
  uint64_t generation_ = 0;
  uint64_t lastConsumed_ = 0;
};

} // namespace renderer_clean
