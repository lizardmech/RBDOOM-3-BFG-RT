// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>

namespace renderer_clean {

// One record per accepted owner and surface. Picture leases can come and go
// without touching this table. GPU samples carry the serial to reject old RGB
// after allocating a slot to a different owner.
template<typename Key, std::size_t Capacity>
class WorldScreenLightSlots {
public:
  struct Record {
    uint32_t slot, generation;
    bool seen;
  };

  void BeginFrame() {
    for (auto &entry : records_) entry.second.seen=false;
  }

  void Keep(const Key &key) {
    auto found=records_.find(key);
    if (found!=records_.end()) found->second.seen=true;
  }

  void RetireMissing() {
    for (auto it=records_.begin(); it!=records_.end();) {
      if (it->second.seen) { ++it; continue; }
      occupied_[it->second.slot]=false;
      it=records_.erase(it);
    }
  }

  const Record *Find(const Key &key) const {
    const auto found=records_.find(key);
    return found!=records_.end() ? &found->second : nullptr;
  }

  const Record *Add(const Key &key) {
    if (const auto *existing=Find(key)) return existing;
    const auto free=std::find(occupied_.begin(),occupied_.end(),false);
    if (free==occupied_.end() || generation_==UINT32_MAX-1u) return nullptr;
    *free=true;
    return &records_.emplace(key,Record{uint32_t(free-occupied_.begin()),++generation_,true}).first->second;
  }

  void Clear() {
    records_.clear();
    occupied_={};
    // Keep generations unique across maps while the GPU atlas survives.
  }

private:
  std::map<Key,Record> records_;
  std::array<bool,Capacity> occupied_{};
  uint32_t generation_=0;
};

} // namespace renderer_clean
