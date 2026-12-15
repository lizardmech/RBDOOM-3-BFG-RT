// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "CompiledDecalGeometry.h"
#include <utility>

namespace renderer_clean {

// R_RenderGuiSurf flattens the artwork onto the first triangle's axes.
// For a standalone marker only, certify a single UV tile even if the fourth
// corner of the interaction mesh is slightly off that plane.
struct ScreenMarkerCorner {
  double s,t;                 // Authored texture coordinates.
  double projectedS,projectedT,depth;
};

inline bool NativeScreenRectangle(const std::array<ScreenMarkerCorner,4> &points,
    const std::array<unsigned,6> &indices, double shortSide, double normalAgreement) {
  if (!(normalAgreement>=.999) || !(shortSide>0.) || !std::isfinite(shortSide)) return false;
  double s0=points[0].s,t0=points[0].t;
  for (const auto &p : points) {
    s0=std::min(s0,p.s);
    t0=std::min(t0,p.t);
  }
  s0=std::round(s0);
  t0=std::round(t0);
  unsigned corner[4],mask=0;
  for (unsigned i=0;i<4;++i) {
    const auto &p=points[i];
    const double s=p.s-s0,t=p.t-t0;
    const unsigned x=s>.5,y=t>.5;
    // Exact native corners, including UVs in a negative tile. Bound drift
    // independently along both axes and perpendicular to the display.
    if (!(s==x && t==y && std::abs(p.projectedS-s)<=1./32. &&
          std::abs(p.projectedT-t)<=1./32. && std::abs(p.depth)<=std::min(1.,shortSide/32.)))
      return false;
    corner[i]=x+2*y;
    mask|=1u<<corner[i];
  }
  if (mask!=15u) return false;
  // Exactly two consistently wound halves must share the diagonal.
  unsigned halves[2]{};
  for (unsigned i=0;i<6;++i) {
    if (indices[i]>=4) return false;
    const unsigned bit=1u<<corner[indices[i]];
    if (halves[i/3]&bit) return false;
    halves[i/3]|=bit;
  }
  const unsigned shared=halves[0]&halves[1];
  return shared==9u || shared==6u;
}

// Cold certification of a native GUI rectangle. Keep the union of accepted
// triangle footprints by subtracting each one from the uncovered pieces.
class WorldScreenBacking {
  using Point = decal_geometry::Point;
  using Polygon = decal_geometry::Polygon;
  using Triangle = decal_geometry::Triangle;
  static constexpr size_t MaxUncoveredPieces = 64;
  static constexpr double MinTwiceArea = 1.e-12;

  std::array<float, 4> bounds_;
  double recess_;
  double twiceArea_;
  std::vector<Polygon> uncovered_;
  bool overflowed_ = false;

public:
  WorldScreenBacking(const std::array<float, 4> &bounds, double recess)
      : bounds_(bounds), recess_(recess),
        twiceArea_(2.0*(bounds[2]-bounds[0])*(bounds[3]-bounds[1])),
        uncovered_{Polygon{{bounds[0],bounds[1],0.0}, {bounds[2],bounds[1],0.0},
                           {bounds[2],bounds[3],0.0}, {bounds[0],bounds[3],0.0}}} {}

  // Points are (marker U, marker V, depth behind marker). This owner-local
  // projection certifies normal incidence. The shader reprojects oblique hits
  // to the marker and checks the accepted receiver and actual ray depth.
  bool Add(const Triangle &triangle, float normalAlignment) {
    using namespace decal_geometry;
    if (!(normalAlignment >= .999f)) return false;

    const Point lo{bounds_[0],bounds_[1],-.002f}, hi{bounds_[2],bounds_[3],recess_};
    for (unsigned axis=0; axis<3; ++axis) {
      const auto [min,max] = std::minmax({triangle[0][axis],triangle[1][axis],triangle[2][axis]});
      if (max<lo[axis] || min>hi[axis]) return false;
    }

    Polygon covered(triangle.begin(),triangle.end());
    Clip(covered,[&](const Point &p) { return p[0]-bounds_[0]; });
    Clip(covered,[&](const Point &p) { return bounds_[2]-p[0]; });
    Clip(covered,[&](const Point &p) { return p[1]-bounds_[1]; });
    Clip(covered,[&](const Point &p) { return bounds_[3]-p[1]; });
    // Keep the existing cold depth window, which fits within the shader's
    // runtime depth interval including its numerical padding.
    Clip(covered,[](const Point &p) { return p[2]+.002f; });
    Clip(covered,[&](const Point &p) { return recess_-p[2]; });
    const double area = TwiceArea(covered);
    if (!(std::abs(area)>1.e-8)) return false;
    if (uncovered_.empty() || overflowed_) return true;

    const double winding = area>0.0 ? 1.0 : -1.0;
    std::vector<Polygon> remaining;
    for (auto &uncovered : uncovered_) {
      // Each outer fragment is disjoint from the previous fragments. The
      // polygon left inside all edges is covered and is discarded.
      for (size_t i=0; i<covered.size() && !uncovered.empty(); ++i) {
        const auto &a = covered[i], &b = covered[(i+1)%covered.size()];
        const auto edge = Difference(b,a);
        if (edge[0]==0.0 && edge[1]==0.0) continue;
        const auto distance = [&](const Point &p) {
          return winding*(edge[0]*(p[1]-a[1])-edge[1]*(p[0]-a[0]));
        };
        Polygon outside = uncovered;
        Clip(outside,[&](const Point &p) { return -distance(p); });
        Clip(uncovered,distance);
        if (std::abs(TwiceArea(outside))<=MinTwiceArea) continue;
        if (remaining.size()==MaxUncoveredPieces) {
          overflowed_ = true;
          return true;
        }
        remaining.push_back(std::move(outside));
      }
    }
    uncovered_.swap(remaining);
    return true;
  }

  bool Overflowed() const { return overflowed_; }

  bool Full() const {
    double remainingArea = 0.0;
    for (const auto &part : uncovered_)
      remainingArea += std::abs(decal_geometry::TwiceArea(part));
    return !overflowed_ && remainingArea<=1.e-7*twiceArea_;
  }
};

} // namespace renderer_clean
