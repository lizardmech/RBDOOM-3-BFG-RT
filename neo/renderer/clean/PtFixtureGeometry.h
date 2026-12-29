// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace renderer_clean::fixture {
using Point = std::array<float,3>;

// Intersect the triangle with the aperture plane, then clip that segment
// against the rectangle. A flush panel or mere edge contact is intentional.
inline bool CutsAperture(const Point &a,const Point &b,const Point &c,float halfU,float halfV,bool disc=false) {
  constexpr float eps = .005f;
  if (std::min({a[2],b[2],c[2]}) >= -eps || std::max({a[2],b[2],c[2]}) <= eps) return false;
  Point hits[2]{};
  int n = 0;
  auto edge = [&](const Point &p,const Point &q) {
    if ((p[2] < 0) == (q[2] < 0)) return;
    const float t = p[2]/(p[2]-q[2]);
    for (int i=0; i<2; ++i) hits[n][i] = p[i]+t*(q[i]-p[i]);
    ++n;
  };
  edge(a,b); edge(b,c); edge(c,a);
  if (n != 2) return false;
  if (disc) {
    const float u=hits[0][0],v=hits[0][1],du=hits[1][0]-u,dv=hits[1][1]-v;
    const float t=std::clamp(-(u*du+v*dv)/std::max(1.e-15f,du*du+dv*dv),0.f,1.f);
    return (u+t*du)*(u+t*du)+(v+t*dv)*(v+t*dv)<(halfU-eps)*(halfU-eps);
  }
  float lo = 0, hi = 1;
  for (int i=0; i<2; ++i) {
    const float h = (i ? halfV : halfU)-eps;
    const float x = hits[0][i], dx = hits[1][i]-x;
    if (std::abs(dx) < 1.e-7f) {
      if (std::abs(x) > h) return false;
    } else {
      const float l = (-h-x)/dx, r = (h-x)/dx;
      lo = std::max(lo,std::min(l,r));
      hi = std::min(hi,std::max(l,r));
    }
  }
  return hi > lo;
}

// An aperture translated straight through a ceiling stops intersecting
// the plane. Probe from its emitting side. The nearest face winding
// distinguishes a surface we are behind from a prop in front of the bulb.
// In the right-handed (u,v,normal) basis Doom front faces wind clockwise.
struct ApertureProbes {
  static constexpr float reach = 8.f;
  static constexpr float clearance = .02f;
  struct Probe { float u,v,depth; bool behind; };
  std::array<Probe,9> points;

  ApertureProbes(float halfU,float halfV,bool disc=false) {
    for (int i=0;i<9;++i) {
      const float extent=disc && i%3!=1 && i/3!=1 ? .67f : .95f;
      points[i] = {(i%3-1)*extent*halfU,(i/3-1)*extent*halfV,reach,false};
    }
  }

  void Test(const Point &a,const Point &b,const Point &c) {
    if (std::max({a[2],b[2],c[2]}) <= clearance || std::min({a[2],b[2],c[2]}) > reach) return;
    const float x=b[0]-a[0], y=b[1]-a[1], s=c[0]-a[0], t=c[1]-a[1];
    const float det=x*t-y*s;
    if (std::abs(det)<1.e-7f) return;
    for (auto &p:points) {
      const float dx=p.u-a[0], dy=p.v-a[1];
      const float u=(dx*t-dy*s)/det, v=(x*dy-y*dx)/det;
      if (u < -1.e-6f || v < -1.e-6f || u+v > 1.000001f) continue;
      const float z=a[2]+u*(b[2]-a[2])+v*(c[2]-a[2]);
      if (z<=clearance || z>p.depth) continue;
      // Coplanar two-sided geometry is ambiguous. Prefer the front hit.
      if (z<p.depth || det>0) p.behind=det<0;
      p.depth=z;
    }
  }
  bool Embedded() const {
    for (const auto &p:points) if (p.behind) return true;
    return false;
  }
};

// Clip a camera-space segment before dividing by depth. Components are
// right/tan(fovX/2), down/tan(fovY/2), forward. Output is in viewport UV.
inline bool ProjectEdge(Point &a,Point &b) {
  float lo = 0, hi = 1;
  auto plane = [&](float x,float y) {
    if (x < 0 && y < 0) return false;
    if (x < 0) lo = std::max(lo,x/(x-y));
    if (y < 0) hi = std::min(hi,x/(x-y));
    return lo <= hi;
  };
  if (!plane(a[2]-.1f,b[2]-.1f)) return false;
  for (int i=0;i<2;++i)
    if (!plane(a[2]-a[i],b[2]-b[i]) || !plane(a[2]+a[i],b[2]+b[i])) return false;
  auto uv = [&](float t) {
    const float z = a[2]+t*(b[2]-a[2]);
    return Point{.5f+.5f*(a[0]+t*(b[0]-a[0]))/z,.5f+.5f*(a[1]+t*(b[1]-a[1]))/z,z};
  };
  const Point begin=uv(lo), end=uv(hi);
  a=begin; b=end;
  return a[2]>0 && b[2]>0 && std::isfinite(a[0]+a[1]+b[0]+b[1]);
}
}
