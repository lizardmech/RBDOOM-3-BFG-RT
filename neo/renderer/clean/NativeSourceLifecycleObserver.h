// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace renderer_clean {
// Same-thread observations only: not a change journal or freshness proof.
enum class NativeSourceObservationDomain : uint8_t { Model, Image };
enum class NativeSourceObservationKind : uint8_t {
  Track, Detach, InvalidateBefore, InvalidateAfter, BeginLoad, Ready, Unready, Destroy
};
struct NativeSourceObservation {
  NativeSourceObservationDomain domain;
  NativeSourceObservationKind kind;
  uint64_t identity,revision;
  bool alive,complete,loading;
};
struct NativeSourceLifecycleObserver {
  NativeSourceObservation *events=nullptr;
  size_t capacity=0,count=0;
  bool overflow=false;
  // These remain unknown even with an empty or non-overflowed buffer.
  const bool preTrackUnknown=true,outsideScopeUnknown=true,crossThreadUnknown=true,
             publicationDependenciesUnknown=true,materialAndSkinUnknown=true,
             skyGpuUnknown=true,rawWritesUnknown=true;
  void Record(NativeSourceObservation row) noexcept {
    if(!events || count>=capacity){overflow=true;return;}
    events[count++]=row;
  }
};
inline thread_local NativeSourceLifecycleObserver *activeNativeSourceLifecycleObserver=nullptr;
class NativeSourceLifecycleScope {
  NativeSourceLifecycleObserver *previous_;
public:
  explicit NativeSourceLifecycleScope(NativeSourceLifecycleObserver &observer) noexcept
      :previous_(activeNativeSourceLifecycleObserver) {activeNativeSourceLifecycleObserver=&observer;}
  ~NativeSourceLifecycleScope(){activeNativeSourceLifecycleObserver=previous_;}
  NativeSourceLifecycleScope(const NativeSourceLifecycleScope &)=delete;
  NativeSourceLifecycleScope &operator=(const NativeSourceLifecycleScope &)=delete;
};
} // namespace renderer_clean
