// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "PtFixturePresets.h"

namespace renderer_clean::fixture::inspection {
constexpr float Range=8192.f, LayerDepth=128.f;

struct Trigger {
  bool held=true;
  bool Press(bool down,bool enabled) {
    const bool mark=enabled && down && !held;
    held=down;
    return mark;
  }
};

struct Hit {
  float distance=Range, u=0,v=0;
  int slot=-1,surface=-1,index=-1;
};

// Two-sided geometry probe. UV layout, material and winding are evidence,
// never eligibility requirements. Keep the nearest triangle per surface.
inline void Intersect(Point eye,Point ray,Point a,Point b,Point c,int index,Hit &best) {
  using namespace preset;
  const auto ab=Sub(b,a),ac=Sub(c,a),p=Cross(ray,ac);
  const float det=Dot(ab,p);
  if (!(std::abs(det)>1.e-8f)) return;
  const auto d=Sub(eye,a),q=Cross(d,ab);
  const float u=Dot(d,p)/det,v=Dot(ray,q)/det,t=Dot(ac,q)/det;
  if (u>=-.00001f && v>=-.00001f && u+v<=1.00001f && t>.001f && t<best.distance) {
    best.distance=t;best.u=u;best.v=v;best.index=index;
  }
}
struct Layers {
  std::array<Hit,8> hits{};
  int count=0;
  void Insert(const Hit &hit) {
    if (hit.index<0) return;
    int i=0;
    while (i<count && hits[i].distance<=hit.distance) ++i;
    if (i==int(hits.size())) return;
    if (count<int(hits.size())) ++count;
    for (int j=count-1;j>i;--j) hits[j]=hits[j-1];
    hits[i]=hit;
    while (count>1 && hits[count-1].distance>hits[0].distance+LayerDepth) --count;
  }
};
}
