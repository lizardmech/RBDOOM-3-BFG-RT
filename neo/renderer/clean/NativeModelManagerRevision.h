// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

class idRenderModelManager;
class idRenderModel;
namespace renderer_clean {
// Pointer-read lifetime proof for current, unregistered AllocModel outputs.
// Never registered source ownership, readiness, contents or retained authority.
// The intrusive native allocation record disappears before destruction and
// upon AddModel/manager shutdown. Query only under the joined serial owner.
bool ModelManagerOwnsTemporaryModel(const idRenderModelManager *, const idRenderModel *) noexcept;
// A process-local manager collection revision, independent of source/image
// revisions. Reads and mutations require the existing serial manager owner;
// this does not synchronize the native list or certify model/image contents.
struct ModelManagerRevisionSnapshot {
  uint64_t manager=0,revision=0;
  bool valid=false,pending=false,poisoned=false;
};
enum class ModelManagerMutation : uint8_t { Add, Remove, Shutdown, RegisteredFree };
enum class ModelManagerObservationPhase : uint8_t {
  Begin, Commit, Noop, PoisonReentrant, PoisonOverflow, PoisonIncomplete, PoisonRegisteredFree
};
struct ModelManagerObservation {
  uint64_t manager,revision;
  ModelManagerMutation kind;
  ModelManagerObservationPhase phase;
};
struct ModelManagerObserver {
  ModelManagerObservation *events=nullptr;
  size_t capacity=0,count=0;
  bool overflow=false;
  // Even a non-overflowed thread-local tape cannot cover these domains.
  const bool preScopeUnknown=true,outsideScopeUnknown=true,crossThreadUnknown=true,
             rawWritesUnknown=true,sourceMaterialImageUnknown=true;
  void Record(ModelManagerObservation event) noexcept {
    if(overflow)return;
    if(!events || count>=capacity){overflow=true;return;}
    events[count++]=event;
  }
};
inline thread_local ModelManagerObserver *activeModelManagerObserver=nullptr;
class ModelManagerObservationScope {
  ModelManagerObserver *previous_;
public:
  explicit ModelManagerObservationScope(ModelManagerObserver &observer) noexcept
      :previous_(activeModelManagerObserver){activeModelManagerObserver=&observer;}
  ~ModelManagerObservationScope(){activeModelManagerObserver=previous_;}
  ModelManagerObservationScope(const ModelManagerObservationScope&)=delete;
  ModelManagerObservationScope &operator=(const ModelManagerObservationScope&)=delete;
};

// State itself never locks or allocates. It is separately constructible for
// synthetic abort/reentrancy/overflow tests; only the native singleton below
// produces a real manager observation. Poison is permanent for this lifetime.
class ModelManagerRevisionState {
  uint64_t manager_,revision_;
  bool pending_=false,poisoned_=false;
  void Observe(ModelManagerMutation kind,ModelManagerObservationPhase phase) noexcept {
    if(auto *o=activeModelManagerObserver)o->Record({manager_,revision_,kind,phase});
  }
  void Advance(ModelManagerMutation kind) noexcept {
    if(revision_==UINT64_MAX) {
      poisoned_=true;Observe(kind,ModelManagerObservationPhase::PoisonOverflow);
    } else ++revision_;
  }
  bool Begin(ModelManagerMutation kind) noexcept {
    Advance(kind); // Invalidates a previous revision before collection writes.
    if(pending_) {
      poisoned_=true;Observe(kind,ModelManagerObservationPhase::PoisonReentrant);return false;
    }
    pending_=true;Observe(kind,ModelManagerObservationPhase::Begin);return true;
  }
  void Commit(ModelManagerMutation kind) noexcept {
    pending_=false;Observe(kind,ModelManagerObservationPhase::Commit);
  }
  void Abort(ModelManagerMutation kind) noexcept {
    poisoned_=true;pending_=false;Observe(kind,ModelManagerObservationPhase::PoisonIncomplete);
  }
public:
  explicit ModelManagerRevisionState(uint64_t manager,uint64_t revision=1) noexcept
      :manager_(manager),revision_(revision),poisoned_(!manager || !revision) {}
  ModelManagerRevisionState(const ModelManagerRevisionState&)=delete;
  ModelManagerRevisionState &operator=(const ModelManagerRevisionState&)=delete;
  ModelManagerRevisionSnapshot Snapshot() const noexcept {
    return {manager_,revision_,manager_ && revision_ && !pending_ && !poisoned_,pending_,poisoned_};
  }
  void NoopRemove() noexcept {Observe(ModelManagerMutation::Remove,ModelManagerObservationPhase::Noop);}
  void PoisonRegisteredFree() noexcept {
    Advance(ModelManagerMutation::RegisteredFree);poisoned_=true;
    Observe(ModelManagerMutation::RegisteredFree,ModelManagerObservationPhase::PoisonRegisteredFree);
  }
  class Mutation {
    ModelManagerRevisionState &state_;ModelManagerMutation kind_;bool owns_,completed_=false;
  public:
    Mutation(ModelManagerRevisionState &s,ModelManagerMutation kind) noexcept
        :state_(s),kind_(kind),owns_(s.Begin(kind)) {}
    ~Mutation(){if(owns_ && !completed_)state_.Abort(kind_);}
    void Complete() noexcept {if(owns_ && !completed_){state_.Commit(kind_);completed_=true;}}
    Mutation(const Mutation&)=delete;
    Mutation &operator=(const Mutation&)=delete;
  };
};

// The sole native renderer manager uses process-local identity 1. Other or
// null manager pointers return an invalid zero snapshot without dereferencing.
// A valid snapshot alone cannot authorize reuse or replace OwnsModel().
ModelManagerRevisionSnapshot ModelManagerMembershipSnapshot(const idRenderModelManager *) noexcept;
} // namespace renderer_clean
