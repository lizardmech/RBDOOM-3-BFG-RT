// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace renderer_clean {
// Positive native-manager membership only, for one uninterrupted serial
// capture. This is not a lifecycle/revision/readiness certificate. Collisions
// merely repeat the original owner scan, and failures are never memoized.
class CaptureOwnerMemo {
  static constexpr size_t slots=32;
  std::array<const void *,slots> models_{},images_{};
  template<typename Check>
  static bool Owns(std::array<const void *,slots> &cache,const void *key,Check check) {
    if(!key)return check();
    auto &entry=cache[(reinterpret_cast<std::uintptr_t>(key)>>4)&(slots-1)];
    if(entry==key)return true;
    if(!check())return false;
    entry=key;
    return true;
  }
public:
  template<typename Check> bool Model(const void *p,Check check) {return Owns(models_,p,check);}
  template<typename Check> bool Image(const void *p,Check check) {return Owns(images_,p,check);}
};
static_assert(sizeof(CaptureOwnerMemo)<=512,"Fixed stack-only capture owner cache");
} // namespace renderer_clean
