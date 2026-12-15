// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeRetainedScene.h"
#include <cassert>

namespace renderer_clean {
// A synchronous, root-specific bridge to the retained CPU ledger. Only the
// warm reference caller installs it. No budget or callback escapes to a root.
class NativeWarmReferenceReservation {
public:
  using Take = void (*)(void *, uint64_t, NativeRetainedReservationSite);
  using Give = void (*)(void *, uint64_t) noexcept;
  class Loan {
    NativeWarmReferenceReservation *owner_ = nullptr;
    uint64_t bytes_ = 0;
  public:
    Loan() = default;
    Loan(const Loan &) = delete;
    Loan &operator=(const Loan &) = delete;
    ~Loan() { if (owner_) owner_->give_(owner_->budget_, bytes_); }
    void Reserve(NativeWarmReferenceReservation &owner, uint64_t bytes,
                 NativeRetainedReservationSite site) {
      assert(!owner_);
      owner.take_(owner.budget_, bytes, site);
      owner_ = &owner;
      bytes_ = bytes;
    }
  };

  NativeWarmReferenceReservation(RootStamp stamp, void *budget, Take take, Give give) noexcept
      : stamp_(stamp), budget_(budget), take_(take), give_(give) {}
  NativeWarmReferenceReservation(const NativeWarmReferenceReservation &) = delete;
  NativeWarmReferenceReservation &operator=(const NativeWarmReferenceReservation &) = delete;
  class Scope {
    NativeWarmReferenceReservation *previous_;
  public:
    explicit Scope(NativeWarmReferenceReservation *owner) noexcept : previous_(active_) { active_ = owner; }
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;
    ~Scope() { active_ = previous_; }
  };
  static NativeWarmReferenceReservation *Find(RootStamp stamp) noexcept {
    return active_ && active_->stamp_ == stamp ? active_ : nullptr;
  }
  static bool Active() noexcept { return active_ != nullptr; }
  void ReserveOutput(uint64_t bytes) { output_.Reserve(*this, bytes, NativeRetainedReservationSite::ReferenceOutput); }

private:
  RootStamp stamp_;
  void *budget_;
  Take take_;
  Give give_;
  Loan output_;
  inline static thread_local NativeWarmReferenceReservation *active_ = nullptr;
};
}
