// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "NativeAdmission.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace renderer_clean {

using WorldScreenPoint = std::array<float, 3>;
// Corners follow the authored front face in local space.
using WorldScreenFootprint = std::array<WorldScreenPoint, 4>;

enum class WorldScreenPriority { Offscreen, Direct, Weapon };

struct WorldScreenRank {
  WorldScreenPriority priority;
  float distanceSquared;

  bool operator<(const WorldScreenRank &other) const {
    if (priority != other.priority) return priority > other.priority;
    return distanceSquared < other.distanceSquared;
  }
};

class WorldScreenProjection {
  const NativeCameraSnapshot &camera;
  const float halfWidth, halfHeight, clipX, clipY;

public:
  WorldScreenProjection(const NativeCameraSnapshot &view, int width, int height)
      : camera(view), halfWidth(float(width)*.5f), halfHeight(float(height)*.5f),
        clipX(1.f/std::tan(view.fovX*.00872664626f)),
        clipY(1.f/std::tan(view.fovY*.00872664626f)) {}

  bool Readable(const WorldScreenFootprint &footprint, const gpu::Affine &affine, bool resident) const {
    const auto dot = [](const auto &a, const auto &b) {
      return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
    };
    const auto cross = [](const WorldScreenPoint &a, const WorldScreenPoint &b) -> WorldScreenPoint {
      return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
    };
    const auto difference = [](const WorldScreenPoint &a, const WorldScreenPoint &b) -> WorldScreenPoint {
      return {a[0]-b[0], a[1]-b[1], a[2]-b[2]};
    };
    // A mirrored instance still uses the transformed authored plane normal.
    const float orientation = dot(affine.row0, cross({affine.row1[0],affine.row1[1],affine.row1[2]},
                                                    {affine.row2[0],affine.row2[1],affine.row2[2]}));
    if (!std::isfinite(orientation) || orientation == 0.f) return false;
    // A convex quadrilateral can gain at most one corner per clip plane.
    std::array<WorldScreenPoint, 9> polygon, clipped;
    for (size_t i=0; i<footprint.size(); ++i) {
      const auto &point=footprint[i];
      const WorldScreenPoint delta{
          dot(affine.row0,point)+affine.row0[3]-camera.origin[0],
          dot(affine.row1,point)+affine.row1[3]-camera.origin[1],
          dot(affine.row2,point)+affine.row2[3]-camera.origin[2]};
      polygon[i]={dot(camera.axes[1],delta)*clipX, dot(camera.axes[2],delta)*clipY,
                  dot(camera.axes[0],delta)};
    }
    const float facing=-dot(cross(difference(polygon[1],polygon[0]),difference(polygon[3],polygon[0])),
                            polygon[0]);
    if (!(orientation>0.f ? facing>0.f : facing<0.f)) return false;

    size_t count=footprint.size();
    const auto clip = [&](auto distance) {
      if (count<3) return;
      size_t output=0;
      for (size_t i=0; i<count; ++i) {
        const auto &a=polygon[i], &b=polygon[(i+1)%count];
        const float da=distance(a), db=distance(b);
        if (da>=0.f) clipped[output++]=a;
        if ((da<0.f && db>0.f) || (da>0.f && db<0.f)) {
          const auto delta=difference(b,a);
          const float t=da/(da-db);
          clipped[output++]={a[0]+t*delta[0],a[1]+t*delta[1],a[2]+t*delta[2]};
        }
      }
      std::copy_n(clipped.begin(),output,polygon.begin());
      count=output;
    };
    clip([](const auto &p) { return p[2]-.1f; });
    clip([](const auto &p) { return p[2]+p[0]; });
    clip([](const auto &p) { return p[2]-p[0]; });
    clip([](const auto &p) { return p[2]+p[1]; });
    clip([](const auto &p) { return p[2]-p[1]; });
    if (count<3) return false;

    // Test the visible polygon, including thin and almost edge-on panels.
    // A current lease can survive down to one pixel along each projected axis.
    const float minPixels=resident ? 1.f : 2.f;
    float loX=1.f, loY=1.f, hiX=-1.f, hiY=-1.f;
    for (size_t i=0; i<count; ++i) {
      auto &p=polygon[i];
      p[0]/=p[2]; p[1]/=p[2];
      loX=std::min(loX,p[0]); loY=std::min(loY,p[1]);
      hiX=std::max(hiX,p[0]); hiY=std::max(hiY,p[1]);
    }
    if ((hiX-loX)*halfWidth<minPixels || (hiY-loY)*halfHeight<minPixels) return false;
    float twiceArea=0.f;
    for (size_t i=2; i<count; ++i) {
      const auto a=difference(polygon[i-1],polygon[0]), b=difference(polygon[i],polygon[0]);
      twiceArea+=a[0]*b[1]-a[1]*b[0];
    }
    return std::abs(twiceArea)*halfWidth*halfHeight>=2.f*minPixels*minPixels;
  }
};

} // namespace renderer_clean
