// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeEmission.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <tuple>
#include <vector>

namespace renderer_clean::connected {
// Profiling only. Decisions are exclusive; subsequent reason flags overlap.
enum class EmissionEvent : size_t {
  Disabled, NoPrevious, SignatureUnchanged, Compared, CompareFailed,
  CountChanged, Added, Removed, SourceChanged, RowChanged, StageChanged,
  ImageChanged, RgbChanged, OrderChanged, Ambiguous, Unexplained, Count
};
constexpr size_t EmissionEventCount=static_cast<size_t>(EmissionEvent::Count);
inline constexpr std::array<const char *,EmissionEventCount> EmissionEventNames={
  "disabled","no_previous","signature_unchanged","compared","compare_failed",
  "count_changed","added","removed","source_changed","row_changed","stage_changed",
  "image_changed","rgb_changed","order_changed","ambiguous","unexplained"};
struct EmissionDifference {
  std::array<uint32_t,EmissionEventCount> events{};
  bool hasExample=false;
  uint32_t slot=0,surface=0,oldRow=0,newRow=0;
  uint64_t generation=0;
  uint32_t reasonMask=0; // source=1, row=2, stage=4, image=8, RGB=16.
  std::array<float,3> oldRgb{},newRgb{};
};
inline bool EmissionDecisionValid(const EmissionDifference &d) {
  uint32_t n=0;for(size_t i=0;i<5;++i)n+=d.events[i];return n==1;
}
inline EmissionDifference CompareEmissionMaterials(const PreparedEmission *old,const PreparedEmission *now) noexcept {
  EmissionDifference out;
  auto mark=[&](EmissionEvent e){out.events[static_cast<size_t>(e)]=1;};
  if(!now){mark(EmissionEvent::Disabled);return out;}
  if(!old){mark(EmissionEvent::NoPrevious);return out;}
  if(old->materialSignature==now->materialSignature){mark(EmissionEvent::SignatureUnchanged);return out;}
  using M=EmissionMaterialUpdate;
  auto key=[](const M *m){return std::make_tuple(m->owner.world,m->owner.slot,m->owner.generation,m->surface);};
  try {
    std::vector<const M *> a,b;a.reserve(old->materials.size());b.reserve(now->materials.size());
    for(const auto &m:old->materials)a.push_back(&m);for(const auto &m:now->materials)b.push_back(&m);
    bool sameOrder=a.size()==b.size();
    if(sameOrder)for(size_t i=0;i<a.size();++i)if(key(a[i])!=key(b[i])){sameOrder=false;break;}
    auto less=[&](const M *x,const M *y){return key(x)<key(y);};
    std::sort(a.begin(),a.end(),less);std::sort(b.begin(),b.end(),less);
    mark(EmissionEvent::Compared);
    if(a.size()!=b.size())mark(EmissionEvent::CountChanged);
    auto duplicates=[&](const auto &v){for(size_t i=1;i<v.size();++i)if(key(v[i-1])==key(v[i]))return true;return false;};
    if(duplicates(a) || duplicates(b)){mark(EmissionEvent::Ambiguous);return out;}
    bool added=false,removed=false;size_t i=0,j=0;
    while(i<a.size() || j<b.size()) {
      if(i==a.size() || (j<b.size() && key(b[j])<key(a[i]))){added=true;++j;continue;}
      if(j==b.size() || key(a[i])<key(b[j])){removed=true;++i;continue;}
      const M &x=*a[i++],&y=*b[j++];uint32_t mask=0;
      if(!(x.source==y.source)){mark(EmissionEvent::SourceChanged);mask|=1;}
      if(x.material!=y.material){mark(EmissionEvent::RowChanged);mask|=2;}
      if(x.stage!=y.stage){mark(EmissionEvent::StageChanged);mask|=4;}
      if(!(x.image==y.image)){mark(EmissionEvent::ImageChanged);mask|=8;}
      if(std::memcmp(x.color.data(),y.color.data(),3*sizeof(float))){mark(EmissionEvent::RgbChanged);mask|=16;}
      if(mask && !out.hasExample) {
        out.hasExample=true;out.slot=y.owner.slot;out.generation=y.owner.generation;out.surface=y.surface;
        out.oldRow=x.material;out.newRow=y.material;out.reasonMask=mask;
        std::copy_n(x.color.begin(),3,out.oldRgb.begin());std::copy_n(y.color.begin(),3,out.newRgb.begin());
      }
    }
    if(added)mark(EmissionEvent::Added);if(removed)mark(EmissionEvent::Removed);
    if(!sameOrder && !added && !removed)mark(EmissionEvent::OrderChanged);
    bool reason=false;for(size_t n=static_cast<size_t>(EmissionEvent::CountChanged);n<static_cast<size_t>(EmissionEvent::Unexplained);++n)reason|=out.events[n]!=0;
    if(!reason)mark(EmissionEvent::Unexplained);
  } catch(...) {out={};mark(EmissionEvent::CompareFailed);}
  return out;
}
}
