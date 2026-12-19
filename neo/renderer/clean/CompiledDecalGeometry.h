// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GpuContract.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace renderer_clean::decal_geometry {

using Point = std::array<double, 3>;
using Triangle = std::array<Point, 3>;
using Polygon = std::vector<Point>;

inline Point Difference(const Point &a, const Point &b) {
  return {a[0]-b[0], a[1]-b[1], a[2]-b[2]};
}
inline double Dot(const Point &a, const Point &b) {
  return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}
inline Point Cross(const Point &a, const Point &b) {
  return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
}

// The accepted rigid affine maps model space to world space. Its orthonormal
// basis also supplies the inverse used by the receiver-chart shader.
inline Point RigidLocalPoint(const Point &p,const gpu::Affine &affine) {
  const Point relative{p[0]-affine.row0[3],p[1]-affine.row1[3],p[2]-affine.row2[3]};
  Point local;
  for (unsigned i=0;i<3;++i)
    local[i]=relative[0]*affine.row0[i]+relative[1]*affine.row1[i]+relative[2]*affine.row2[i];
  return local;
}

inline bool BackingWinsDepthTie(bool wetOnly,int receiverSlot,int otherSlot,bool otherEligible,
                               unsigned ordinal,unsigned primitive,unsigned otherOrdinal,unsigned otherPrimitive) {
  return wetOnly || receiverSlot!=otherSlot || !otherEligible ||
      otherOrdinal<ordinal || (otherOrdinal==ordinal && otherPrimitive<primitive);
}

// Local coordinates are the original card's two barycentric coordinates
// and signed distance along its oriented face normal.
struct Chart {
  Point origin, u, v, normal;

  static bool FromTriangle(const Triangle &triangle, Chart &chart) {
    const auto a=Difference(triangle[1],triangle[0]);
    const auto b=Difference(triangle[2],triangle[0]);
    const auto cross=Cross(a,b);
    const double area2=Dot(cross,cross);
    if (!(area2>1.e-12) || !std::isfinite(area2)) return false;
    chart.origin=triangle[0];
    chart.u=Cross(b,cross);
    chart.v=Cross(cross,a);
    for (unsigned i=0;i<3;++i) {
      chart.u[i]/=area2;
      chart.v[i]/=area2;
      chart.normal[i]=cross[i]/std::sqrt(area2);
    }
    return true;
  }

  Point Project(const Point &p) const {
    const auto delta=Difference(p,origin);
    return {Dot(delta,u),Dot(delta,v),Dot(delta,normal)};
  }
};

// The installed high-detail bind meshes reach 111 opaque candidates for
// one aperture (before lid motion). Keep the whole set or fall back.
inline constexpr size_t MaxPosedEyeCandidates = 112;

// One stage and its posed aperture are shared across all of this eye's
// receiver primitives. Only the batch reference and any new directory
// entry are per hit key. Offsets are relative to this frame's payload.
struct EyePayload {
  uint32_t offset=0, faces=0;
  size_t Rows() const { return 1u+4u*size_t(faces); }
  gpu::Uint4 Batch(uint32_t payloadBase) const {
    const uint32_t stage=payloadBase+offset;
    return {stage,1u,stage+1u,faces};
  }
  bool Reserve(size_t &rows,size_t charts,size_t receivers,size_t newKeys) const {
    const size_t extra=Rows()+receivers+newKeys;
    if (!faces || !receivers || receivers>MaxPosedEyeCandidates || newKeys>receivers ||
        charts+newKeys>gpu::CompiledProjectedDecalCharts ||
        rows+extra>gpu::CompiledProjectedDecalRows) return false;
    rows+=extra;
    return true;
  }
};

// Wounds arrive in dense slot order, newest mark first. Keep only small
// references sorted by hit key. A mark shares one evaluated stage across
// its triangles. The GPU still receives the original per-hit row layout.
struct PosedDirectory {
  using Key=std::pair<uint32_t,uint32_t>;
  struct Entry {
    Key key;
    EyePayload eye;
    uint32_t wound=gpu::Absent;
  };
  struct Piece {
    gpu::Uint4 u,v,uv;
    uint32_t stage;
  };
  std::vector<Entry> entries;
  std::vector<Key> pending;
  std::vector<Piece> pieces;
  std::vector<std::vector<gpu::Uint4>> stages;
  size_t charts=0;
  size_t batchRows=0;

  static bool Less(const Entry &a,const Entry &b) { return a.key<b.key; }

  void QueueTriangle(Key key,gpu::Uint4 u,gpu::Uint4 v,gpu::Uint4 uv) {
    pending.push_back(key);
    pieces.push_back({u,v,uv,uint32_t(stages.size())});
  }

  // ModelOverlay emits unique source indices in mesh order. Count new
  // primitives by merging with the previous marks of just this owner.
  // Failed admission rolls back the entire speculative piece range.
  bool CommitWound(const std::vector<gpu::Uint4> &stage,size_t &rows,size_t otherCharts) {
    if (pending.empty()) return false;
    const size_t base=pieces.size()-pending.size();
    const auto start=std::lower_bound(entries.begin(),entries.end(),pending.front(),
        [](const Entry &e,const Key &k) { return e.key<k; });
    auto at=start;
    size_t fresh=0;
    for (const auto &key : pending) {
      while (at!=entries.end() && at->key<key) ++at;
      fresh+=at==entries.end() || at->key!=key;
    }
    const size_t batches=pending.size()*(5+stage.size());
    if (stage.empty() || otherCharts+charts+fresh>gpu::CompiledProjectedDecalCharts ||
        rows+fresh+batches>gpu::CompiledProjectedDecalRows) {
      pieces.resize(base);
      pending.clear();
      return false;
    }
    const auto first=start-entries.begin();
    const auto mid=entries.size();
    stages.push_back(stage);
    for (size_t i=0;i<pending.size();++i)
      entries.push_back({pending[i],{},uint32_t(base+i)});
    // Stable merge preserves native ring order on overlapping wounds.
    if (size_t(first)!=mid)
      std::inplace_merge(entries.begin()+first,entries.begin()+mid,entries.end(),Less);
    pending.clear();
    charts+=fresh;
    rows+=fresh+batches;
    batchRows+=batches;
    return true;
  }

  bool Append(const std::vector<Key> &keys,EyePayload payload,size_t &rows,size_t otherCharts) {
    if (keys.empty()) return false;
    const auto owner=keys.front().first;
    const auto start=std::lower_bound(entries.begin(),entries.end(),owner,
        [](const Entry &e,uint32_t id) { return e.key.first<id; });
    const auto stop=std::upper_bound(start,entries.end(),owner,
        [](uint32_t id,const Entry &e) { return id<e.key.first; });
    size_t fresh=0;
    for (const auto &key : keys) {
      const auto pos=std::lower_bound(start,stop,key,
          [](const Entry &e,const Key &k) { return e.key<k; });
      fresh+=pos==stop || pos->key!=key;
    }
    if (!payload.Reserve(rows,otherCharts+charts,keys.size(),fresh)) return false;
    charts+=fresh;
    batchRows+=keys.size();
    const size_t first=size_t(start-entries.begin());
    const size_t mid=size_t(stop-entries.begin());
    entries.insert(stop,keys.size(),Entry{});
    for (size_t i=0;i<keys.size();++i) entries[mid+i]={keys[i],payload};
    // Eyes follow wounds even when both address the same primitive.
    const auto end=entries.begin()+mid+keys.size();
    if (!std::is_sorted(entries.begin()+mid,end,Less))
      std::sort(entries.begin()+mid,end,Less);
    if (first!=mid)
      std::inplace_merge(entries.begin()+first,entries.begin()+mid,end,Less);
    return true;
  }

  void PublishBefore(uint32_t owner,size_t &cursor,std::vector<gpu::Uint4> &rows,
                     unsigned &index,uint32_t irisBase) const {
    while (cursor<entries.size() && entries[cursor].key.first<owner) {
      const auto key=entries[cursor].key;
      const auto first=uint32_t(rows.size());
      const auto begin=cursor;
      do { ++cursor; } while (cursor<entries.size() && entries[cursor].key==key);
      rows[0].w|=gpu::ProjectedOwnerBit(key.first);
      rows[++index]={key.first,key.second,first,uint32_t(cursor-begin)};
      rows.resize(rows.size()+cursor-begin);
      for (size_t i=begin;i<cursor;++i) {
        const auto &e=entries[i];
        if (e.eye.faces) {
          rows[first+i-begin]=e.eye.Batch(irisBase);
          continue;
        }
        const auto &piece=pieces[e.wound];
        const auto &stage=stages[piece.stage];
        const uint32_t offset=uint32_t(rows.size());
        rows[first+i-begin]={offset,1u,offset+uint32_t(stage.size()),1u};
        rows.insert(rows.end(),stage.begin(),stage.end());
        rows.insert(rows.end(),{piece.u,piece.v,piece.uv,{~0u,~0u,~0u,0u}});
      }
    }
  }
};

// Doom's front normal is -chart.normal. Certify a local sclera at each
// aperture facet's center, then let the actual hit ray crop against lids.
// A projected wound's vertex correspondence cannot establish this pairing.
inline bool SupportsPosedEye(const Point &center,const Chart &iris,const Chart &head) {
  const double facing=Dot(iris.normal,head.normal);
  if (!(facing>.5)) return false;
  const auto local=head.Project(center);
  const double distance=-local[2]/facing;
  if (!(distance>0 && distance<=.125)) return false;
  const double u=local[0]+distance*Dot(iris.normal,head.u);
  const double v=local[1]+distance*Dot(iris.normal,head.v);
  return u>=-1.e-5 && v>=-1.e-5 && u+v<=1.00001;
}

struct EyeReceiver {
  uint32_t primitive, ordinal;
  Chart chart;
};

// All candidates come from one accepted head variant. A blink may cover
// individual centers. Only a fully certified bind aperture can bridge these
// gaps, and a current hit must still agree. The actual ray clips each lid.
class EyeSupport {
  uint32_t surface=gpu::Absent;
  bool partial=false, ambiguous=false;
public:
  void Observe(const Triangle &face,const Chart &aperture,const std::vector<EyeReceiver> &receivers) {
    Point center;
    for (int i=0;i<3;++i) center[i]=(face[0][i]+face[1][i]+face[2][i])/3.;
    bool supported=false;
    for (const auto &candidate : receivers) {
      if (!SupportsPosedEye(center,aperture,candidate.chart)) continue;
      if (surface!=gpu::Absent && surface!=candidate.ordinal) ambiguous=true;
      surface=candidate.ordinal;
      supported=true;
    }
    partial|=!supported;
  }
  uint32_t Resolve(uint32_t bindSurface=gpu::Absent) const {
    return ambiguous || (partial && bindSurface!=surface) ? gpu::Absent : surface;
  }
};

template<class Plane>
inline void Clip(Polygon &poly, Plane distance) {
  if (poly.empty()) return;
  Polygon result;
  auto previous=poly.back();
  double before=distance(previous);
  for (const auto &point : poly) {
    const double after=distance(point);
    if ((before>=0)!=(after>=0)) {
      const double t=before/(before-after);
      Point cut{};
      for (unsigned i=0;i<3;++i) cut[i]=previous[i]+t*(point[i]-previous[i]);
      result.push_back(cut);
    }
    if (after>=0) result.push_back(point);
    previous=point;
    before=after;
  }
  poly.swap(result);
}
inline double TwiceArea(const Polygon &poly) {
  double area=0.0;
  for (size_t i=0;i<poly.size();++i) {
    const auto &a=poly[i], &b=poly[(i+1)%poly.size()];
    area+=a[0]*b[1]-a[1]*b[0];
  }
  return area;
}
inline Polygon Intersection(const Chart &chart, const Triangle &triangle) {
  Polygon poly;
  for (const auto &p : triangle) poly.push_back(chart.Project(p));
  Clip(poly,[](const Point &p){ return p[0]; });
  Clip(poly,[](const Point &p){ return p[1]; });
  Clip(poly,[](const Point &p){ return 1.0-p[0]-p[1]; });
  return poly;
}

inline Polygon IntersectConvex(const Polygon &first,const Polygon &second) {
  Polygon intersection=first;
  const double orientation=TwiceArea(second)>=0.0 ? 1.0 : -1.0;
  for (size_t i=0;i<second.size() && !intersection.empty();++i) {
    const auto &a=second[i], &b=second[(i+1)%second.size()];
    Clip(intersection,[&](const Point &p) {
      return orientation*((b[0]-a[0])*(p[1]-a[1])-(b[1]-a[1])*(p[0]-a[0]));
    });
  }
  return intersection;
}

inline double Overlap(const Polygon &first,const Polygon &second) {
  return std::abs(TwiceArea(IntersectConvex(first,second)));
}

inline constexpr double CardMinSeparation = 0.001;
inline constexpr double CardPlaneTolerance = 0.002;
inline constexpr double CardMinFacing = 0.999999;

// Preserve the narrow, same-facing coplanar case for wet-only charts.
inline constexpr double LiquidPoolCoplanarTolerance = 0.002;
inline bool LiquidPoolCoplanar(double lo,double hi,double normalDot) {
  return lo>=-LiquidPoolCoplanarTolerance && hi<=LiquidPoolCoplanarTolerance &&
      hi-lo<=LiquidPoolCoplanarTolerance && normalDot>=CardMinFacing;
}

inline bool CardBackingSupported(double lo,double hi,double normalDot,double separation,
                                 bool thin,bool wetOnly) {
  if (wetOnly && LiquidPoolCoplanar(lo,hi,normalDot)) return true;
  // Depth is affine in card coordinates: extrema on the unclipped depth
  // footprint certify every point before we clip potential occluders.
  return normalDot>=CardMinFacing && lo>CardMinSeparation && hi<=separation &&
      (!thin || hi-lo<=CardPlaneTolerance);
}

// dmap snaps both surfaces independently to 1/32 unit (tritjunction.cpp).
// Certify a near-translation of the same facet, including cyclic index shifts.
// This is additional evidence for paired tessellation, never a tolerance for
// arbitrary angled walls, thin cards, coplanar wet marks or crossing planes.
inline bool MatchingCardFacet(const Triangle &art,const Triangle &face,double lo,double hi,
                              double facing,double separation,double area) {
  constexpr double grid=1.0/32.0;
  if (!(lo>CardMinSeparation && hi<=separation && hi-lo<=grid &&
        facing>=0.99998 && area>=0.98)) return false;
  for (unsigned offset=0;offset<3;++offset) {
    auto loDelta=Difference(face[offset],art[0]),hiDelta=loDelta;
    for (unsigned i=1;i<3;++i) {
      const auto delta=Difference(face[(offset+i)%3],art[i]);
      for (unsigned k=0;k<3;++k) {
        loDelta[k]=std::min(loDelta[k],delta[k]);
        hiDelta[k]=std::max(hiDelta[k],delta[k]);
      }
    }
    const auto span=Difference(hiDelta,loDelta);
    if (*std::max_element(span.begin(),span.end())<=2*grid) return true;
  }
  return false;
}

// dmap can tessellate matching slopes differently. Require one constant
// native normal on both triangles, a tight geometric match and at most
// two snap cells of depth drift over the actual overlap. Chart winding
// points into the backing, opposite the outward native vertex normals.
inline bool MatchingFlatCardPlanes(const Point &artNormal,const Triangle &faceNormals,
                                   const Point &artPlane,const Point &facePlane,
                                   double lo,double hi,double separation) {
  constexpr double grid=1.0/32.0;
  constexpr double nativeAlignment=0.99995; // Includes 8-bit normal quantization.
  return lo>CardMinSeparation && hi<=separation && hi-lo<=2*grid &&
      Dot(artPlane,facePlane)>=0.99998 &&
      Dot(artNormal,artPlane)<=-nativeAlignment && Dot(artNormal,facePlane)<=-nativeAlignment &&
      faceNormals[0]==artNormal && faceNormals[1]==artNormal && faceNormals[2]==artNormal;
}

// Cold proof for a planar decal bridging a gently curved receiver. The caller
// groups only one native surface at a time. Projected triangles must tile the
// entire card once and share welded 3D edges, not just meet in projection.
inline bool OppositeSharedEdge(const Triangle &a,const Triangle &b) {
  for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j)
    if (a[i]==b[(j+1)%3] && a[(i+1)%3]==b[j]) return true;
  return false;
}

inline constexpr size_t MaxCardBackings=64;
struct CardFacet {
  Triangle triangle;
  Point normal;
  bool supportedDepth;
};

template<class Candidate>
inline bool ContinuousCardSheet(const Candidate *faces,size_t count,const Point &normal) {
  if (count<3 || count>MaxCardBackings) return false;
  double area=0.0,closest=-1;
  for (size_t i=0;i<count;++i) {
    const auto &face=faces[i];
    const double alignment=Dot(face.facet.normal,normal);
    if (!face.facet.supportedDepth || !(alignment>=0.98)) return false;
    closest=std::max(closest,alignment);
    area+=std::abs(TwiceArea(face.footprint));
  }
  if (closest<0.999 || std::abs(area-1.0)>1.e-7) return false;
  std::array<uint64_t,MaxCardBackings> adjacent{};
  bool curved=false;
  for (size_t i=0;i<count;++i) for (size_t j=0;j<i;++j) {
    const auto &a=faces[i], &b=faces[j];
    if (Overlap(a.footprint,b.footprint)>1.e-9) return false;
    if (!OppositeSharedEdge(a.facet.triangle,b.facet.triangle)) continue;
    const double bend=Dot(a.facet.normal,b.facet.normal);
    if (bend<0.997) return false;
    curved|=bend<CardMinFacing;
    adjacent[i]|=uint64_t(1)<<j;
    adjacent[j]|=uint64_t(1)<<i;
  }
  if (!curved) return false;
  uint64_t seen=1;
  for (;;) {
    const auto before=seen;
    for (size_t i=0;i<count;++i) if (seen & (uint64_t(1)<<i)) seen|=adjacent[i];
    if (before==seen) return seen==(~uint64_t(0)>>(64-count));
  }
}

// The card's projected triangle has unit twice-area. The inset proves
// that any tolerated shortfall is confined to the edge band.
inline constexpr double ThinCardCoverageEpsilon = 1.e-7;
inline constexpr double ThinCardEdgeBand = 0.001;

inline const Polygon &ThinCardInterior() {
  constexpr double edge=ThinCardEdgeBand;
  static const Polygon interior{{edge,edge,0},{1-2*edge,edge,0},{edge,1-2*edge,0}};
  return interior;
}

inline bool ThinCardInteriorCovered(double covered) {
  return std::abs(covered-TwiceArea(ThinCardInterior()))<=ThinCardCoverageEpsilon;
}

// In the card chart, z along its normal is affine in the two barycentrics.
inline Point ProjectedDepthPlane(const Triangle &triangle) {
  const auto &a=triangle[0];
  const auto normal=Cross(Difference(triangle[1],a),Difference(triangle[2],a));
  const double u=-normal[0]/normal[2], v=-normal[1]/normal[2];
  return {u,v,a[2]-u*a[0]-v*a[1]};
}

// Compiled artwork is stationary. Reuse a receiver-local footprint only
// at the pose it was clipped against.
inline bool SameRigidDecalAnchor(const gpu::Affine &sealed,const gpu::Affine &current) {
  const auto same=[](const float (&a)[4],const float (&b)[4]) {
    return std::equal(a,a+4,b);
  };
  return same(sealed.row0,current.row0) && same(sealed.row1,current.row1) && same(sealed.row2,current.row2);
}

// The same depth tie wins everywhere, including along coincident footprints.
inline Polygon NearerOverlap(const Polygon &footprint,const Point &depth,
                             const Polygon &other,const Point &otherDepth,bool otherWinsTie) {
  auto overlap=IntersectConvex(footprint,other);
  const auto delta=Difference(depth,otherDepth);
  const double tie=otherWinsTie ? 1.e-6 : -1.e-6;
  Clip(overlap,[&](const Point &p) { return delta[0]*p[0]+delta[1]*p[1]+delta[2]+tie; });
  return overlap;
}

} // namespace renderer_clean::decal_geometry
