// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace renderer_clean {
// One attempt, one immutable factory. Model addresses only partition recipe
// ordinals; callers must still establish lifetime and run the original match.
class CheckedRecipeOrdinals127 {
  static constexpr uint32_t MaxRecipes=1024, Buckets=2048, MaxProbe=32;
  // Recipe ordinals are encoded as ordinal+1, zero is end/empty.
  std::array<uint16_t,Buckets> head_;
  std::array<uint16_t,MaxRecipes> next_;
  bool ready_=false;

  static uint32_t FirstBucket(const void *model) noexcept {
    const auto hash=uint64_t(reinterpret_cast<uintptr_t>(model))*UINT64_C(0x9e3779b97f4a7c15);
    return uint32_t(hash>>53);
  }

public:
  template<typename Recipes>
  void Build(const Recipes &recipes) noexcept {
    ready_=false;
    if(recipes.size()<32 || recipes.size()>MaxRecipes)return;
    head_.fill(0);
    // Visit in reverse, prepending to each bucket. Walks from each bucket
    // therefore preserve the exact ascending factory order of that model.
    for(auto ordinal=uint32_t(recipes.size());ordinal>0;--ordinal) {
      const auto *model=recipes[ordinal-1].model;
      const auto first=FirstBucket(model);
      uint32_t probe=0;
      for(;probe<MaxProbe;++probe) {
        auto &head=head_[(first+probe)&(Buckets-1)];
        if(!head || recipes[head-1].model==model) {
          next_[ordinal-1]=head;
          head=uint16_t(ordinal);
          break;
        }
      }
      if(probe==MaxProbe)return;
    }
    ready_=true;
  }

  template<typename Recipes,typename Model,typename Match,typename Observe>
  bool TryFind(const Recipes &recipes,const Model *model,Match match,Observe observe,
               uint32_t &result) const {
    if(!ready_)return false;
    const auto first=FirstBucket(model);
    for(uint32_t probe=0;probe<MaxProbe;++probe) {
      auto ordinal=head_[(first+probe)&(Buckets-1)];
      if(!ordinal)return true; // No recipe with this model.
      if(recipes[ordinal-1].model!=model)continue;
      for(;ordinal;ordinal=next_[ordinal-1]) {
        observe();
        if(match(recipes[ordinal-1])){result=ordinal-1;break;}
      }
      return true;
    }
    return false; // A long cluster may obscure absence. Use the original scan.
  }
};
static_assert(sizeof(CheckedRecipeOrdinals127)<=6200,"Bounded attempt-local scratch");
} // namespace renderer_clean
