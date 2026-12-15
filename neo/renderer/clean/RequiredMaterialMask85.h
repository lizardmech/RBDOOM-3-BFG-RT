// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <functional>
namespace renderer_clean { namespace retained_detail {
// One Poll, one immutable deduplicated fact table, current selection pointers
// only. This is not native lifetime/readiness/version or inclusion authority.
// A first negative original query has already walked the complete selection;
// only a later query pays for the shared pointer-membership walk.
class RequiredMaterialMask85 {
  std::array<uint64_t,64> words_; // Intentionally uninitialized until Build.
  bool primed_=false,built_=false;
public:
  static constexpr uint64_t Capacity=4096;
  template<class Facts,class Index>
  static uint64_t FactOrdinal(const Facts &facts,const Index &index,uint64_t used,const void *pointer) {
    const std::less<const void*> less;
    uint64_t first=0,last=used;
    while(first<last) {
      const auto middle=first+(last-first)/2;
      if(less(facts[index[middle]].native,pointer))first=middle+1;else last=middle;
    }
    return first<used && facts[index[first]].native==pointer?index[first]:UINT64_MAX;
  }
  template<class Original,class Fill>
  bool Required(uint64_t facts,uint64_t ordinal,Original original,Fill fill) {
    if(facts>Capacity || ordinal>=facts)return original();
    if(!built_) {
      if(!primed_) {
        const bool required=original();
        if(!required)primed_=true;
        return required;
      }
      for(auto &word:words_)word=0;
      fill([&](uint64_t fact) {
        if(fact<facts)words_[fact/64]|=uint64_t(1)<<(fact%64);
      });
      built_=true;
    }
    return (words_[ordinal/64]&(uint64_t(1)<<(ordinal%64)))!=0;
  }
};
static_assert(sizeof(RequiredMaterialMask85)<=520,
    "512 automatic bit bytes plus bounded flags/padding; no heap or retained owner");
}} // namespace renderer_clean::retained_detail
