// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace renderer_clean {
// Passive, same-thread observations only. Rows are supplied and zeroed by
// the caller; they never own native objects and are not freshness certificates.
enum class NativeEntityObservation : uint8_t { Seed, Add, Update, Free };
struct NativeEntityObservationRow {
  uint64_t epoch=0,firstGeneration=0,lastGeneration=0;
  uint64_t seeds=0,adds=0,updates=0,frees=0;
  uint32_t slot=0;
  bool generationChanged=false;
};
struct NativeEntityLifecycleObserver {
  NativeEntityObservationRow *rows=nullptr;
  size_t capacity=0;
  uint64_t attachCount=0,detachCount=0,currentEpoch=0,lastAttachedEpoch=0,invalidEvents=0;
  bool attached=false,overflow=false,epochHistoryOverwritten=false,epochReuseObserved=false,scopeGapUnknown=true;
  // These gaps are intrinsic to this slice, even if no recorded events were lost.
  const bool preAttachUnknown=true,detachedIntervalUnknown=true,crossThreadUnknown=true,
             unmappedCoverageUnknown=true,assetsCallbacksDeclarationsViewsUnknown=true;
  void Increment(uint64_t &value) noexcept {
    if(value==UINT64_MAX)overflow=true;else ++value;
  }
  void Attach(uint64_t epoch) noexcept {
    if(attached || !epoch)Increment(invalidEvents);
    if(lastAttachedEpoch && epoch<=lastAttachedEpoch)epochReuseObserved=true;
    lastAttachedEpoch=epoch;
    Increment(attachCount);attached=true;currentEpoch=epoch;
  }
  void Detach(uint64_t epoch) noexcept {
    if(!attached || !epoch || epoch!=currentEpoch)Increment(invalidEvents);
    Increment(detachCount);attached=false;currentEpoch=0;
  }
  void Invalid() noexcept {Increment(invalidEvents);}
  void Entity(NativeEntityObservation kind,uint64_t epoch,uint32_t slot,uint64_t generation) noexcept {
    if(!attached || !epoch || epoch!=currentEpoch || !generation)Increment(invalidEvents);
    if(!rows || size_t(slot)>=capacity){overflow=true;return;}
    auto &row=rows[slot];
    if(row.epoch!=epoch) {
      if(row.epoch)epochHistoryOverwritten=true;
      row={};row.epoch=epoch;row.slot=slot;
    }
    if(!row.firstGeneration)row.firstGeneration=generation;
    else if(row.lastGeneration!=generation)row.generationChanged=true;
    row.lastGeneration=generation;
    switch(kind) {
    case NativeEntityObservation::Seed:Increment(row.seeds);break;
    case NativeEntityObservation::Add:Increment(row.adds);break;
    case NativeEntityObservation::Update:Increment(row.updates);break;
    case NativeEntityObservation::Free:Increment(row.frees);break;
    }
  }
};
inline thread_local NativeEntityLifecycleObserver *activeNativeEntityLifecycleObserver=nullptr;
class NativeEntityLifecycleScope {
  NativeEntityLifecycleObserver *previous_;
public:
  explicit NativeEntityLifecycleScope(NativeEntityLifecycleObserver &observer) noexcept
      :previous_(activeNativeEntityLifecycleObserver) {
    observer.scopeGapUnknown=true;
    activeNativeEntityLifecycleObserver=&observer;
  }
  ~NativeEntityLifecycleScope(){activeNativeEntityLifecycleObserver=previous_;}
  NativeEntityLifecycleScope(const NativeEntityLifecycleScope &)=delete;
  NativeEntityLifecycleScope &operator=(const NativeEntityLifecycleScope &)=delete;
};
} // namespace renderer_clean
