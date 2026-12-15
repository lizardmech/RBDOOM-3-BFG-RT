// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace renderer_clean {
// Diagnostic observer: caller owns all storage, and must hold the existing
// serial native lease. Disabled by default; it never invokes native code.
enum class BoundaryEventKind : uint8_t {
  EntityVisited, EntityOutsideView, EntityExcluded, SurfaceVisited,
  SurfaceExcluded, PoseCallbackEnter, PoseCallbackExit,
  SurfaceRegisters, LightRegisters
};
struct BoundaryEvent {
  BoundaryEventKind kind;
  int slot, ordinal, viewTimeMilliseconds, animatorTimeMilliseconds;
  uint64_t generation;
  size_t valueOffset, valueCount;
  bool evaluated;
  // -1 means no callback result; 0/1 is the exact return of the one call.
  int8_t callbackResult;
};
// Detailed rows are optional and caller-owned. Numeric lifecycle keys are
// observations, not certificates of native bytes or current-world freshness.
struct BoundaryBinding {
  uint32_t slot; uint64_t world, generation, asset, reload, topology;
};
enum class BoundaryImageRole : uint8_t { Diffuse, Normal, Specular, Coverage, Emission };
struct BoundaryImage {
  uint32_t slot, ordinal; BoundaryImageRole role; uint64_t world, generation, identity, revision;
};
struct BoundaryLightOwner {
  uint32_t slot, entity; uint64_t world, generation; int spawn, level;
  bool hidden, evaluatedStageColor; float color[3];
};
struct BoundaryPose {
  uint64_t world,config,history,root,membership;
  uint32_t slot; uint64_t handleWorld,generation,asset,reload,topology;
  uint32_t joints,paddedJoints; int32_t ownerSpawn,viewId;
  bool gameOwner,viewWeapon;
  size_t byteOffset,byteCount;
};
struct NativeBoundaryObserver {
  BoundaryEvent *events = nullptr;
  size_t eventCapacity = 0, eventCount = 0;
  float *values = nullptr;
  size_t valueCapacity = 0, valueCount = 0;
  bool overflow = false;
  // Off unless the caller explicitly enables these rows and supplies storage.
  bool detailEnabled = false;
  BoundaryBinding *bindings = nullptr; size_t bindingCapacity = 0, bindingCount = 0;
  BoundaryImage *images = nullptr; size_t imageCapacity = 0, imageCount = 0;
  BoundaryLightOwner *owners = nullptr; size_t ownerCapacity = 0, ownerCount = 0;
  // Pose recording is separate from light/binding details and remains off
  // unless caller-owned row and byte storage are explicitly provided.
  bool poseEnabled = false;
  BoundaryPose *poses = nullptr; size_t poseCapacity = 0, poseCount = 0;
  uint8_t *poseBytes = nullptr; size_t poseByteCapacity = 0, poseByteCount = 0;
  void Pose(BoundaryPose row,const void *bytes,size_t count) noexcept {
    if (!poseEnabled || overflow) return;
    if (!poses || poseCount >= poseCapacity || poseByteCount > poseByteCapacity ||
        count > poseByteCapacity-poseByteCount || (count && (!poseBytes || !bytes))) {
      overflow=true; return;
    }
    row.byteOffset=poseByteCount;row.byteCount=count;
    if(count)std::memcpy(poseBytes+poseByteCount,bytes,count);
    poseByteCount+=count;poses[poseCount++]=row;
  }
  void Binding(const BoundaryBinding &row) noexcept {
    if (!detailEnabled || overflow) return;
    if (!bindings || bindingCount >= bindingCapacity) { overflow = true; return; }
    bindings[bindingCount++] = row;
  }
  void Image(const BoundaryImage &row) noexcept {
    if (!detailEnabled || overflow) return;
    if (!images || imageCount >= imageCapacity) { overflow = true; return; }
    images[imageCount++] = row;
  }
  void LightOwner(const BoundaryLightOwner &row) noexcept {
    if (!detailEnabled || overflow) return;
    if (!owners || ownerCount >= ownerCapacity) { overflow = true; return; }
    owners[ownerCount++] = row;
  }
  void Record(BoundaryEventKind kind, int slot, int ordinal, int time,
              bool evaluated = false, const float *data = nullptr,
              size_t count = 0, int animatorTime = 0,
              uint64_t generation = 0, int8_t callbackResult = -1) noexcept {
    if (overflow) return;
    if (!events || eventCount >= eventCapacity || valueCount > valueCapacity ||
        count > valueCapacity - valueCount || count > SIZE_MAX / sizeof(float) ||
        (count && (!values || !data))) { overflow = true; return; }
    events[eventCount++] = {kind, slot, ordinal, time, animatorTime, generation,
                            valueCount, count, evaluated, callbackResult};
    if (count) std::memcpy(values + valueCount, data, count * sizeof(float));
    valueCount += count;
  }
};
inline thread_local NativeBoundaryObserver *activeNativeBoundaryObserver = nullptr;
class NativeBoundaryObserverScope {
  NativeBoundaryObserver *previous_;
public:
  explicit NativeBoundaryObserverScope(NativeBoundaryObserver &observer) noexcept
      : previous_(activeNativeBoundaryObserver) { activeNativeBoundaryObserver = &observer; }
  ~NativeBoundaryObserverScope() { activeNativeBoundaryObserver = previous_; }
  NativeBoundaryObserverScope(const NativeBoundaryObserverScope &) = delete;
  NativeBoundaryObserverScope &operator=(const NativeBoundaryObserverScope &) = delete;
};
} // namespace renderer_clean
