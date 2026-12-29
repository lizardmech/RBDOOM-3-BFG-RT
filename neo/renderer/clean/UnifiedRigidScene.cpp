// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "UnifiedRigidScene.h"
#include "WorldScreenBacking.h"
#include "MaterialSurfaceClassifier.h"
#include "NativeAdmission.h"
#include "NativeSourceProvider.h"
#include "../Model_local.h"
#include "../RenderCommon.h"
#include "../RenderWorld_local.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace renderer_clean {

std::shared_ptr<const SpectrumMesh> CaptureSpectrumMesh(const idMaterial &material, NativeTriangleView mesh) {
  if (material.Spectrum() <= 0 || !material.IsDrawn() || material.GetState() != DS_PARSED ||
      !material.CleanMutationComplete() || material.TestMaterialFlag(MF_DEFAULTED) ||
      material.Coverage() != MC_TRANSLUCENT || material.SurfaceCastsShadow() ||
      material.HasGui() || material.HasSubview() || material.Deform() != DFRM_NONE ||
      !mesh || !mesh.Vertices() || !mesh.Indices() || mesh.HasJoints() ||
      mesh.NumIndexes() <= 0 || mesh.NumIndexes() % 3 ||
      mesh.NumVerts() <= 0 || uint32_t(mesh.NumVerts()) > SpectrumFrame::MaxIndices ||
      uint32_t(mesh.NumIndexes()) > SpectrumFrame::MaxIndices) return {};
  auto result = std::make_shared<SpectrumMesh>();
  result->material = &material;
  result->revision = material.CleanMutationVersion();
  const auto bounds = mesh.Bounds();
  for (int axis = 0; axis < 3; ++axis) {
    result->mins[axis] = bounds[0][axis];
    result->maxs[axis] = bounds[1][axis];
  }
  result->vertices.reserve(mesh.NumVerts());
  for (int i = 0; i < mesh.NumVerts(); ++i) {
    const auto &v = mesh.Vertices()[i];
    const auto n = v.GetNormal();
    const auto uv = v.GetTexCoord();
    uint32_t color;
    std::memcpy(&color, v.color, sizeof(color));
    result->vertices.push_back({{v.xyz.x,v.xyz.y,v.xyz.z}, {n.x,n.y,n.z}, {uv.x,uv.y}, color});
  }
  for (int i = 0; i < mesh.NumIndexes(); ++i) {
    const auto index = mesh.Indices()[i];
    if (index >= mesh.NumVerts()) return {};
    result->indices.push_back(index);
  }
  // Read the same vertex/UV corners the picture pass uses. Preserve the
  // native winding: the sampler will reject whichever side cannot emit.
  if (result->indices.size()/3 <= gpu::SpectrumSpillMaxTriangles) {
    float cumulative = 0.f;
    for (size_t i=0; i<result->indices.size(); i+=3) {
      const auto &a=result->vertices[result->indices[i]];
      const auto &b=result->vertices[result->indices[i+1]];
      const auto &c=result->vertices[result->indices[i+2]];
      const idVec3 ab(b.position[0]-a.position[0],b.position[1]-a.position[1],
          b.position[2]-a.position[2]);
      const idVec3 ac(c.position[0]-a.position[0],c.position[1]-a.position[1],
          c.position[2]-a.position[2]);
      const float next = cumulative + .5f * ab.Cross(ac).Length();
      if (!(next>cumulative) || !std::isfinite(next)) continue;
      cumulative = next;
      result->spillTriangles.push_back({a.position,cumulative,b.position,a.color,c.position,b.color,
          a.normal,c.color,b.normal,c.uv[0],c.normal,c.uv[1],a.uv,b.uv});
    }
  }
  return result;
}

// Preserve the native corner order. The coverage draw pulls these vertices
// directly so the fragment can publish an exact triangle without a GS.
bool AppendGlassPane(std::vector<GlassPane> &panes, uint32_t ordinal,
    NativeTriangleView mesh, const OrdinaryGlassStages &stages,
    UnifiedShadingCache &cache, UnifiedShadingAppend &shading) {
  if (!stages.valid || !mesh || !mesh.Vertices() || !mesh.Indices() ||
      mesh.NumVerts() <= 0 || mesh.NumIndexes() <= 0 ||
      mesh.NumIndexes() % 3 || mesh.NumIndexes() > 65535) return false;

  using Image = native_frontend::Image;
  const auto color = [&](const idImage *image) {
    auto result = cache.ResolveImage(image, Image::Usage::Emission, Image::Encoding::Rgba, shading);
    if (!result.valid)
      result = cache.ResolveImage(image, Image::Usage::Diffuse, Image::Encoding::Rgba, shading);
    return result;
  };
  auto mask = cache.ResolveImage(stages.coverage.image, Image::Usage::Coverage,
      Image::Encoding::GreenAlpha, shading);
  if (!mask.valid && stages.coverage.image) mask = color(stages.coverage.image);
  const auto normal = cache.ResolveImage(stages.normal.image, Image::Usage::Normal,
      Image::Encoding::NormalWY, shading);
  auto filter = color(stages.filter.image);
  if (!filter.valid && stages.filter.image)
    filter = cache.ResolveImage(stages.filter.image, Image::Usage::Diffuse, Image::Encoding::YCoCg, shading);
  if ((stages.coverage.image && !mask.valid) || (stages.filter.image && !filter.valid)) return false;

  const auto artwork = color(stages.artwork.image);
  if (stages.artwork.image && !artwork.valid) return false;

  GlassPane pane;
  pane.ordinal = ordinal;
  pane.mask = mask.bindlessIndex;
  pane.normal = normal.bindlessIndex;
  pane.filter = filter.bindlessIndex;
  pane.flags = (mask.repeat ? 1u : 0u) | (normal.repeat ? 2u : 0u) |
      (filter.repeat ? 4u : 0u) | (filter.encoding == Image::Encoding::YCoCg ? 8u : 0u) |
      (stages.frontOnly ? 16u : 0u) | (stages.litDiffuse ? 32u : 0u) | (stages.backOnly ? 64u : 0u);
  pane.maskUv = stages.coverage.uv;
  pane.normalUv = stages.normal.uv;
  pane.filterUv = stages.filter.uv;
  pane.flags |= (stages.litSpecular ? 128u : 0u) | (stages.filterOnly ? 256u : 0u) |
      (artwork.repeat ? 1024u : 0u);
  pane.artwork = artwork.bindlessIndex;
  pane.artworkUv = stages.artwork.uv;
  pane.alphaCutoff = stages.alphaCutoff;
  pane.alphaScale = stages.alphaScale;
  pane.min.fill(std::numeric_limits<float>::max());
  pane.max.fill(-std::numeric_limits<float>::max());
  pane.vertices.reserve(mesh.NumIndexes());
  for (int i = 0; i < mesh.NumIndexes(); ++i) {
    const auto index = mesh.Indices()[i];
    if (index >= mesh.NumVerts()) return false;
    const auto &src = mesh.Vertices()[index];
    const auto uv = src.GetTexCoord();
    const auto n = src.GetNormal();
    const auto t = src.GetTangent();
    for (int d = 0; d < 3; ++d) {
      if (!std::isfinite(src.xyz[d])) return false;
      pane.min[d] = std::min(pane.min[d], src.xyz[d]);
      pane.max[d] = std::max(pane.max[d], src.xyz[d]);
    }
    pane.vertices.push_back({{src.xyz.x, src.xyz.y, src.xyz.z}, {uv.x, uv.y},
        {n.x, n.y, n.z}, {t.x, t.y, t.z}, src.GetBiTangentSign()});
  }
  panes.push_back(std::move(pane));
  return true;
}
namespace {

uint32_t PackBasis(const idVec3 &v) noexcept {
  const float arr[3] = {
      std::isfinite(v.x) ? v.x : 0.0f,
      std::isfinite(v.y) ? v.y : 0.0f,
      std::isfinite(v.z) ? v.z : 1.0f,
  };
  uint32_t result = 0;
  for (unsigned i = 0; i < 3; ++i) {
    result |= (uint32_t(int(std::round(std::clamp(arr[i], -1.0f, 1.0f) * 127.0f))) & 255u) << (8 * i);
  }
  return result;
}

uint32_t HashStableSurface(uint64_t worldEpoch, SourceKey source, uint32_t ordinal, const char *declName) noexcept {
  uint64_t h = 1469598103934665603ull;
  auto feedByte = [&](uint8_t b) {
    h ^= b;
    h *= 1099511628211ull;
  };
  for (uint64_t word : {worldEpoch, source.asset, source.reload, source.topology, uint64_t(ordinal)}) {
    for (unsigned k = 0; k < 8; ++k) {
      feedByte(uint8_t(word >> (k * 8)));
    }
  }
  if (declName) {
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(declName); *p; ++p) {
      feedByte(*p);
    }
  }
  const uint32_t id = uint32_t(h) ^ uint32_t(h >> 32);
  return id ? id : 1u;
}

} // namespace

bool AppendOpaqueMirror(std::vector<GlassPane> &panes, uint64_t epoch, SourceKey source,
    uint32_t ordinal, NativeTriangleView mesh, const idMaterial &material,
    UnifiedShadingCache &cache, UnifiedShadingAppend &shading, ClassifiedSurfaceMaterial &cls) {
  const auto mirror = FindOpaqueMirror(material);
  if (!AppendGlassPane(panes, ordinal, mesh, mirror, cache, shading)) return false;
  // Keep a real primary hit for depth, motion and occlusion even when optics
  // are disabled. The filter is also a conservative non-recursive fallback.
  panes.back().receiverMaterial = HashStableSurface(epoch, source, ordinal, material.GetName());
  panes.back().flags |= GlassOpaqueMirror;
  cls.surfaceClass = SurfaceClass::Opaque;
  cls.diffuse = mirror.filter.image;
  cls.diffuseStage = 0;
  return true;
}

bool ExtractRigidAffine(const renderEntity_t &parms, gpu::Affine &out) noexcept {
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(parms.origin[i])) return false;
    for (int j = 0; j < 3; ++j) {
      if (!std::isfinite(parms.axis[i][j])) return false;
    }
  }
  // Normalize / check right-handed orthonormal frame (allow slight float drift from physics/scripts).
  idVec3 c0 = parms.axis[0];
  idVec3 c1 = parms.axis[1];
  idVec3 c2 = parms.axis[2];
  const float l0 = c0.Length();
  const float l1 = c1.Length();
  const float l2 = c2.Length();
  if (!(l0 > 1e-4f && l1 > 1e-4f && l2 > 1e-4f)) return false;
  c0 /= l0;
  c1 -= c0 * (c1 * c0);
  const float l1o = c1.Length();
  if (!(l1o > 1e-4f)) return false;
  c1 /= l1o;
  c2 = c0.Cross(c1);
  if (c2 * parms.axis[2] <= 0.0f) {
    // Reflected axis is unsupported by rigid normal transform.
    return false;
  }
  const idVec3 cols[3] = {c0, c1, c2};
  float *rows[3] = {out.row0, out.row1, out.row2};
  for (unsigned r = 0; r < 3; ++r) {
    for (unsigned c = 0; c < 3; ++c) {
      rows[r][c] = cols[c][r];
    }
    rows[r][3] = parms.origin[r];
  }
  return true;
}

namespace {

bool AffineEqual(const gpu::Affine &a, const gpu::Affine &b) noexcept {
  return std::memcmp(&a, &b, sizeof(gpu::Affine)) == 0;
}

uint8_t ComputeVisibilityMask(bool active, bool hasDrawables, bool castsShadow, bool noSelfShadow) noexcept {
  if (!active || !hasDrawables) return 0u;
  uint8_t mask = RigidRayMaskWorldDefault;
  if (!castsShadow) mask &= static_cast<uint8_t>(~RigidRayMaskShadow);
  if (noSelfShadow) mask &= static_cast<uint8_t>(~RigidRayMaskSelfShadow);
  return mask;
}

} // namespace

void RigidModelCache::Initialize(uint64_t worldEpoch,
                                 uint32_t rigidGeometryBase,
                                 uint32_t staticFactCount,
                                 const UnifiedRigidArenaLimits &limits) {
  Reset();
  worldEpoch_ = worldEpoch;
  rigidGeometryBase_ = rigidGeometryBase;
  staticFactCount_ = staticFactCount;
  limits_ = limits;
}

void RigidModelCache::Reset() {
  worldEpoch_ = 0;
  rigidGeometryBase_ = 0;
  staticFactCount_ = 0;
  vertexHighwater_ = 0;
  indexHighwater_ = 0;
  factHighwater_ = 0;
  nextModelId_ = 0;
  nextSourceAsset_ = 1;
  warnedCapacity_ = false;
  keyToIndex_.clear();
  entries_.clear();
  stats_ = {};
}

bool IsScreenMarker(const idMaterial *material) {
  return material && material->GetEntityGui() > 0 && material->GetEntityGui() <= MAX_RENDERENTITY_GUI &&
      material->IsDiscrete() && !material->SurfaceCastsShadow() && material->GetNumStages() == 0 &&
      !material->HasSubview() && material->Deform() == DFRM_NONE;
}

static void SetScreenFootprint(WorldScreenSurface &screen, const idVec3 &origin,
    const idVec3 &s, const idVec3 &t, const idVec3 &normal, const std::array<float,4> &bounds) {
  const idVec3 a=origin+s*bounds[0]+t*bounds[1];
  const idVec3 b=origin+s*bounds[2]+t*bounds[1];
  const idVec3 c=origin+s*bounds[2]+t*bounds[3];
  const idVec3 d=origin+s*bounds[0]+t*bounds[3];
  screen.footprint={{{a.x,a.y,a.z},{b.x,b.y,b.z},{c.x,c.y,c.z},{d.x,d.y,d.z}}};
  if (s.Cross(t)*normal<0.f) std::swap(screen.footprint[1],screen.footprint[3]);
}

static bool BuildScreenRectangle(const idMaterial &material, const srfTriangles_t &tri,
    WorldScreenSurface &screen, bool standalone) {
  constexpr float tolerance = .002f;
  constexpr float cornerTolerance = 1.f / 64.f;
  if (!tri.verts || !tri.indexes || tri.numVerts != 4 || tri.numIndexes != 6) return false;
  for (int i=0; i<tri.numIndexes; ++i)
    if (tri.indexes[i]>=tri.numVerts) return false;
  idVec3 origin{}, axis[3];
  R_SurfaceToTextureAxis(&tri, origin, axis);
  const idVec3 normal = axis[2];
  const idVec3 uDual = axis[1].Cross(normal), vDual = normal.Cross(axis[0]);
  const float determinant = axis[0] * uDual;
  if (!std::isfinite(determinant) || fabsf(determinant) < 1e-6f) return false;
  const idVec3 u = uDual * (1.f / determinant), v = vDual * (1.f / determinant);
  std::array<float,4> bounds{1.f,1.f,0.f,0.f};
  idVec2 uv[4];
  bool valid = true;
  for (int i = 0; i < tri.numVerts; ++i) {
    const idVec3 delta = tri.verts[i].xyz - origin;
    const float s = u * delta, t = v * delta;
    valid &= fabsf(normal * delta) <= tolerance &&
        s >= -tolerance && s <= 1.f + tolerance && t >= -tolerance && t <= 1.f + tolerance;
    uv[i].Set(s,t);
    bounds[0] = std::min(bounds[0],s);
    bounds[1] = std::min(bounds[1],t);
    bounds[2] = std::max(bounds[2],s);
    bounds[3] = std::max(bounds[3],t);
  }
  valid &= bounds[0] <= cornerTolerance && bounds[1] <= cornerTolerance &&
      bounds[2] >= 1.f - cornerTolerance && bounds[3] >= 1.f - cornerTolerance;
  unsigned corners = 0;
  for (const auto &point : uv) {
    const bool right = point.x > .5f, bottom = point.y > .5f;
    if (fabsf(point.x - bounds[right ? 2 : 0]) <= cornerTolerance &&
        fabsf(point.y - bounds[bottom ? 3 : 1]) <= cornerTolerance)
      corners |= 1u << ((right ? 1u : 0u) | (bottom ? 2u : 0u));
  }
  if (!valid || corners!=15u) {
    if (!standalone) return false;
    const auto *ix=tri.indexes;
    idPlane second;
    if (!second.FromPoints(tri.verts[ix[3]].xyz,tri.verts[ix[4]].xyz,tri.verts[ix[5]].xyz)) return false;
    std::array<ScreenMarkerCorner,4> points;
    for (int i=0;i<4;++i) {
      const auto st=tri.verts[i].GetTexCoord();
      points[i]={st.x,st.y,uv[i].x,uv[i].y,normal*(tri.verts[i].xyz-origin)};
    }
    if (!NativeScreenRectangle(points,{ix[0],ix[1],ix[2],ix[3],ix[4],ix[5]},
          std::min(axis[0].Length(),axis[1].Length()),second.Normal()*normal)) return false;
    bounds={0.f,0.f,1.f,1.f};
  }
  screen = {&material,material.CleanMutationVersion(),0u,0u,
      material.GetEntityGui()-1,{origin.x,origin.y,origin.z},{u.x,u.y,u.z},{v.x,v.y,v.z},
      {normal.x,normal.y,normal.z},bounds};
  screen.recess=std::clamp(.04f*std::min(axis[0].Length(),axis[1].Length()),.5f,1.f);
  SetScreenFootprint(screen,origin,axis[0],axis[1],normal,bounds);
  return true;
}

bool BuildPlanarScreen(const idMaterial &material, const srfTriangles_t &tri, WorldScreenSurface &screen) {
  return BuildScreenRectangle(material,tri,screen,false);
}

namespace {
struct OpaqueScreenBacking {
  uint32_t ordinal, first;
  const idMaterial *material;
  uint64_t materialRevision;
};

void FindRigidWorldScreens(const RigidModelKey &key, RigidModelEntry &entry,
    const std::vector<OpaqueScreenBacking> &opaqueBackings) {
  for (int ordinal = 0; ordinal < NativeSurfaceCount(key.model); ++ordinal) {
    const auto surface = NativeSurface(key.model, ordinal);
    const auto *authored = surface.Shader();
    if (!IsScreenMarker(authored)) continue;
    const auto *marker = R_RemapShaderBySkin(authored, key.skin, key.customShader);
    const auto mesh = surface.Geometry();
    if (!IsScreenMarker(marker) || !mesh) continue;
    srfTriangles_t tri{};
    tri.staticModelWithJoints = nullptr;
    tri.numVerts = mesh.NumVerts();
    tri.numIndexes = mesh.NumIndexes();
    tri.verts = const_cast<idDrawVert *>(mesh.Vertices());
    tri.indexes = const_cast<triIndex_t *>(mesh.Indices());
    WorldScreenSurface screen;
    if (!BuildScreenRectangle(*marker, tri, screen, opaqueBackings.empty())) continue;
    const idVec3 origin(screen.origin[0], screen.origin[1], screen.origin[2]);
    const idVec3 normal(screen.normal[0], screen.normal[1], screen.normal[2]);
    const idVec3 u(screen.u[0], screen.u[1], screen.u[2]);
    const idVec3 v(screen.v[0], screen.v[1], screen.v[2]);
    WorldScreenBacking coverage(screen.bounds,screen.recess);
    for (const auto &range : opaqueBackings) {
      const auto receiver=NativeSurface(key.model,int(range.ordinal)).Geometry();
      const auto *m=NativeSurface(key.model,int(range.ordinal)).Shader();
      const auto *effective=m ? R_RemapShaderBySkin(m,key.skin,key.customShader) : nullptr;
      if (effective!=range.material || effective->CleanMutationVersion()!=range.materialRevision) continue;
      for (int i=0;i<receiver.NumIndexes();i+=3) {
        const idVec3 a=receiver.Vertices()[receiver.Indices()[i]].xyz-origin;
        const idVec3 b=receiver.Vertices()[receiver.Indices()[i+1]].xyz-origin;
        const idVec3 c=receiver.Vertices()[receiver.Indices()[i+2]].xyz-origin;
        idPlane plane;
        if (!plane.FromPoints(a,b,c)) continue;
        const decal_geometry::Triangle projected{{
            {u*a,v*a,-normal*a}, {u*b,v*b,-normal*b}, {u*c,v*c,-normal*c}}};
        if (!coverage.Add(projected,plane.Normal()*normal)) continue;
        const uint32_t primitive=range.first+uint32_t(i/3);
        auto &ranges=screen.backingRanges;
        if (!ranges.empty() && ranges.back()[0]+ranges.back()[1]==primitive) ++ranges.back()[1];
        else ranges.push_back({primitive,1});
      }
    }
    if (coverage.Overflowed() || screen.backingRanges.size()>gpu::WorldScreenBackingRanges) continue;
    // A partial chart would suppress the transparent marker everywhere else.
    // Route the whole native marker by depth, with no backing chart or backing light proposal.
    if (!coverage.Full()) screen.backingRanges.clear();
    if (!screen.backingRanges.empty()) {
      screen.firstPrimitive=screen.backingRanges.front()[0];
      const auto &last=screen.backingRanges.back();
      screen.primitiveCount=last[0]+last[1]-screen.firstPrimitive;
    }
    entry.screens.push_back(std::move(screen));
  }
}
} // namespace

const RigidModelEntry &RigidModelCache::GetOrBuild(const RigidModelKey &key,
                                                   UnifiedShadingCache &shading,
                                                   std::vector<RigidModelGpuAppend> &outAppends,
                                                   UnifiedShadingAppend &outShading) {
  auto found = keyToIndex_.find(key);
  if (found != keyToIndex_.end()) {
    ++stats_.cacheHits;
    return entries_[found->second];
  }

  ++stats_.cacheMisses;
  const uint32_t entryIdx = uint32_t(entries_.size());
  entries_.emplace_back();
  keyToIndex_.emplace(key, entryIdx);
  ++stats_.modelsCached;

  auto &entry = entries_[entryIdx];
  if (!key.model) {
    ++stats_.modelsEmpty;
    return entry;
  }

  const int surfaceCount = NativeSurfaceCount(key.model);
  if (surfaceCount <= 0) {
    ++stats_.modelsEmpty;
    return entry;
  }

  auto &classifier = GlobalMaterialSurfaceClassifier();
  const uint64_t sourceAsset = nextSourceAsset_++;
  const SourceKey sourceKey{sourceAsset, 1, 1};

  struct AdmittedSurface {
    uint32_t ordinal = 0;
    const idMaterial *effective = nullptr;
    ClassifiedSurfaceMaterial classified;
    NativeTriangleView geometry;
    uint32_t materialIndex = gpu::Absent;
    uint32_t stableMaterialId = 0;
    uint32_t triangleClass = 1;
    uint32_t candidateFlags = 0;
    ResidentTextureInfo emissiveInfo;
    uint32_t conditionalBinding = gpu::Absent;
  };

  std::vector<AdmittedSurface> admitted;
  admitted.reserve(size_t(surfaceCount));
  uint64_t totalVerts = 0;
  uint64_t totalIndices = 0;
  bool anyCastingSurface = false;
  bool anyCutout = false;

  // Reserve first-slice standalone bindings before admitting optional layered rows.
  unsigned remainingLocks = 0;
  bool hasScreenMarker = false;
  for (int ordinal = 0; ordinal < surfaceCount; ++ordinal) {
    const auto *authored = NativeSurface(key.model, ordinal).Shader();
    const auto *effective = authored ? R_RemapShaderBySkin(authored, key.skin, key.customShader) : nullptr;
    hasScreenMarker |= IsScreenMarker(authored) && IsScreenMarker(effective);
    if (effective && effective->Coverage() == MC_TRANSLUCENT && FindConditionalAdditiveStages(*effective).image)
      ++remainingLocks;
  }
  std::vector<GlassPane> glassPanes;
  for (int ordinal = 0; ordinal < surfaceCount; ++ordinal) {
    const NativeSurfaceView surf = NativeSurface(key.model, ordinal);
    const idMaterial *authored = surf.Shader();
    if (!authored) continue;
    const idMaterial *effective = R_RemapShaderBySkin(authored, key.skin, key.customShader);
    if (!effective) continue;

    if (auto spectrum = CaptureSpectrumMesh(*effective, surf.Geometry()))
      entry.spectrumMeshes.push_back(std::move(spectrum));
    if (HasTransientCardDeform(*effective)) {
      entry.cardSurfaces.push_back({uint32_t(ordinal),effective,effective->CleanMutationVersion()});
      if (effective->Deform()==DFRM_FLARE) continue;
    }
    auto cls = classifier.Classify(effective);
    if (effective->Deform()==DFRM_TURB || (effective->Deform()==DFRM_NONE &&
        effective->GetNumStages()==3 && effective->GetStage(0)->texture.hasMatrix))
      shading.ResolveFlow(*effective,cls);
    const bool mirror = effective->IsMirrorSubView() && AppendOpaqueMirror(glassPanes,
        worldEpoch_, sourceKey, uint32_t(ordinal), surf.Geometry(), *effective, shading, outShading, cls);
    if (!cls.IsDrawableSolid() || cls.surfaceClass == SurfaceClass::Cutout) {
      const auto pane = FindOrdinaryGlassStages(*effective);
      if (AppendGlassPane(glassPanes, uint32_t(ordinal), surf.Geometry(), pane, shading, outShading)) {
        if (cvarSystem->GetCVarBool("r_cleanNativeCoverage"))
          common->Printf("PT ordinary glass admitted: model=%s ordinal=%d material=%s alphaClip=%d\n",
              key.model->Name(), ordinal, effective->GetName(), pane.coverage.image != nullptr);
        continue;
      }
    }
    auto conditional = entry.conditionalBindings.size() < gpu::RigidConditionalBindingsPerSlot
        ? FindConditionalAdditiveStages(*effective) : ConditionalAdditiveStages{};
    if (conditional.image && remainingLocks) --remainingLocks;
    LayeredEmissionRecipe layers;
    gpu::RigidConditionalEmission layerRow;
    if (!conditional.image && entry.conditionalBindings.size() + remainingLocks < gpu::RigidConditionalBindingsPerSlot) {
      layers = FindLayeredEmission(*effective, cls, true);
      if (shading.ResolveLayeredEmission(layers, outShading, layerRow)) {
        cls.emissive = layers.images[0];
        cls.emissiveEnabled = true;
        cls.emissiveLightCandidate = true;
        cls.emissiveDynamic = false;
        cls.emissiveColor = {};
      } else {
        layers = {};
      }
    }
    const bool separateConditionalStages = conditional.stages.size() > 1 &&
        conditional.stages.size() <= std::size(layerRow.textures);
    const bool layered = layers.images[0] != nullptr || separateConditionalStages;
    // Both native recipes enumerate only potentially active additive stages.
    // Require complete coverage before the accepted row can drive artwork.
    const size_t boundStages = conditional.image ? conditional.stages.size() : layers.stages.size();
    const bool artworkPower = boundStages != 0 && boundStages == cls.additiveArtworkStages;
    if (artworkPower) cls.artworkPower = gpu::ArtworkBoundPower;
    if (conditional.image) {
      cls.surfaceClass = SurfaceClass::Opaque; // Existing standalone emitter traversal.
      cls.castsShadow = false;
      cls.diffuseTint = {0.0f, 0.0f, 0.0f, 1.0f};
      cls.emissive = conditional.image;
      cls.emissiveColor = {};
      cls.emissiveEnabled = true;
      cls.pureAdditiveEmitter = true;
      cls.emissiveDynamic = false;
      cls.emissiveLightCandidate = true;
    }
    const idImage *unitAlphaImage = nullptr;
    ResidentTextureInfo unitAlphaTexture;
    bool staticArtwork = false;
    if (!cls.IsDrawableSolid() &&
        entry.conditionalBindings.size() + remainingLocks < gpu::RigidConditionalBindingsPerSlot) {
      unitAlphaImage = FindUnitAlphaLightBody(*effective, staticArtwork);
      unitAlphaTexture = shading.ResolveUnitAlphaLightBody(unitAlphaImage, outShading, staticArtwork);
      if (unitAlphaImage) unitAlphaTexture.repeat = unitAlphaImage->GetDeclaredRepeat() == TR_REPEAT;
      if (unitAlphaTexture.valid) {
        cls = {};
        cls.surfaceClass = SurfaceClass::Opaque;
        cls.castsShadow = false;
      } else {
        unitAlphaImage = nullptr;
      }
    }
    // Per-surface independent classification: NonDrawn, Sky, DeferredEffect are
    // omitted cleanly and NEVER veto valid Opaque/Cutout sibling surfaces.
    if (!cls.IsDrawableSolid()) {
      if (cls.surfaceClass == SurfaceClass::DeferredEffect && IsRigidTransientMesh(*effective))
        entry.cardSurfaces.push_back({uint32_t(ordinal), effective, effective->CleanMutationVersion()});
      continue;
    }

    const NativeTriangleView tri = surf.Geometry();
    if (!tri || !tri.Vertices() || !tri.Indices() ||
        tri.NumVerts() <= 0 || tri.NumIndexes() <= 0 || (tri.NumIndexes() % 3) != 0) {
      continue;
    }

    const bool isCutout = (cls.surfaceClass == SurfaceClass::Cutout);
    const bool useEntityTint = cls.emissiveEnabled && cls.emissiveDynamic;
    const uint32_t stableMaterial = HashStableSurface(worldEpoch_, sourceKey, uint32_t(ordinal), effective->GetName());
    const bool artwork = !mirror && !isCutout && stableMaterial && !cls.emissiveEnabled &&
        AppendGlassPane(glassPanes, uint32_t(ordinal), tri,
            FindOpaqueReceiverArtwork(*effective), shading, outShading);
    if (artwork) {
      // The native specular-only receiver has no diffuse contribution.
      cls.diffuseTint = {0, 0, 0, 1};
      glassPanes.back().receiverMaterial = stableMaterial;
    }
    ResidentTextureInfo emissiveInfo;
    auto switchRecipe = layers.images[0] ? FindRigidInteractionSwitch(*effective, cls) : RigidInteractionRecipe{};
    const auto responses = shading.EncodeRigidInteractionSwitch(switchRecipe, outShading, emissiveInfo);
    const uint32_t materialIndex = responses[0] != gpu::Absent ? responses[0] : unitAlphaImage
        ? shading.EncodeUnitAlphaLightBody(unitAlphaTexture, outShading, staticArtwork)
        : shading.ResolveAndEncodeSurface(cls, outShading, true, conditional.image != nullptr || layered,
            cls.emissiveLightCandidate, &emissiveInfo, nullptr, useEntityTint, conditional.image != nullptr, layered);
    if (materialIndex == gpu::Absent || (conditional.image && !emissiveInfo.valid)) {
      if (artwork || mirror) glassPanes.pop_back();
      continue;
    }
    if (unitAlphaImage && staticArtwork && cvarSystem->GetCVarBool("r_cleanNativeCoverage"))
      common->Printf("PT unit alpha artwork admitted: model=%s ordinal=%d material=%s image=%u\n",
          key.model->Name(), ordinal, effective->GetName(), unitAlphaTexture.bindlessIndex);
    if (artwork && cvarSystem->GetCVarBool("r_cleanNativeCoverage"))
      common->Printf("PT opaque receiver artwork admitted: model=%s ordinal=%d material=%s\n",
          key.model->Name(), ordinal, effective->GetName());

    // On rigid models, ShouldCreateBackSides() generates reversed back-face triangles,
    // so front-cutout winding culling applies both to front-sided cutouts and paired
    // back-side cutouts; only CT_TWO_SIDED without back-side generation disables it.
    const bool frontCutout = isCutout &&
        (cls.frontCutout || effective->ShouldCreateBackSides());
    const bool noEmitterShadow = !cls.castsShadow;
    const uint32_t candidateFlags = isCutout
        ? (3u | (noEmitterShadow ? gpu::CandidateNoEmitterShadow : 0u))
        : (noEmitterShadow ? gpu::CandidateNoEmitterShadow : 0u);
    const bool cutoutShadow = isCutout && cls.structuralCutout;
    const uint32_t triangleClass = 1u | (frontCutout || unitAlphaImage ? gpu::CompiledFrontCutout : 0u) |
        (cutoutShadow ? gpu::CompiledCutoutShadow : 0u);

    AdmittedSurface item;
    item.ordinal = uint32_t(ordinal);
    item.effective = effective;
    item.classified = cls;
    item.geometry = tri;
    item.materialIndex = materialIndex;
    item.stableMaterialId = stableMaterial;
    item.triangleClass = triangleClass;
    item.candidateFlags = candidateFlags;
    if (conditional.image || layered || unitAlphaImage) {
      if (conditional.image) item.candidateFlags |= gpu::MaterialRigidConditionalEmitter;
      if (layered) item.candidateFlags |= gpu::MaterialLayeredEmitter;
      if (unitAlphaImage) item.candidateFlags |= gpu::MaterialUnitAlphaLightBody;
      item.conditionalBinding = uint32_t(entry.conditionalBindings.size());
      layerRow.materialIndex = materialIndex;
      if (separateConditionalStages)
        std::fill_n(layerRow.textures, conditional.stages.size(), emissiveInfo.bindlessIndex);
      entry.hasDynamicLayers |= layers.dynamic;
      entry.hasClockLayers |= layers.readsClock;
      entry.hasUnitAlphaBody |= unitAlphaImage != nullptr;
      entry.conditionalBindings.push_back({effective, effective->CleanMutationVersion(),
                                           materialIndex, std::move(conditional.stages),
                                           std::move(layers), layerRow, unitAlphaImage, unitAlphaTexture.revision,
                                           switchRecipe.alternateCondition, responses[1], artworkPower, staticArtwork});
    }
    item.emissiveInfo = emissiveInfo;
    admitted.push_back(std::move(item));

    totalVerts += uint64_t(tri.NumVerts());
    totalIndices += uint64_t(tri.NumIndexes());
    // Keep eligible triangles reachable by shadow rays even for a model
    // entirely authored noShadows. Entity suppression still wins at TLAS time.
    anyCastingSurface |= cls.castsShadow || cutoutShadow;
    anyCutout |= isCutout;
  }

  if (!glassPanes.empty())
    entry.glass = std::make_shared<const std::vector<GlassPane>>(std::move(glassPanes));
  if (admitted.empty() || totalVerts == 0 || totalIndices == 0) {
    entry.sourceKey = sourceKey;
    if (hasScreenMarker) FindRigidWorldScreens(key, entry, {});
    ++stats_.modelsEmpty;
    return entry;
  }

  const uint64_t totalPrims = totalIndices / 3;
  const bool mergedMultiSurface = (admitted.size() > 1) || anyCutout;
  const uint64_t neededFacts = mergedMultiSurface ? totalPrims : 0;

  if (nextModelId_ >= limits_.maxModels ||
      vertexHighwater_ + totalVerts > limits_.maxVertices ||
      indexHighwater_ + totalIndices > limits_.maxIndices ||
      (mergedMultiSurface && factHighwater_ + neededFacts > limits_.maxFacts)) {
    if (!warnedCapacity_) {
      warnedCapacity_ = true;
      common->Warning("UnifiedRigidCache capacity reached (models=%u/%u verts=%u+%llu/%u idx=%u+%llu/%u facts=%u+%llu/%u)",
                      nextModelId_, limits_.maxModels,
                      vertexHighwater_, (unsigned long long)totalVerts, limits_.maxVertices,
                      indexHighwater_, (unsigned long long)totalIndices, limits_.maxIndices,
                      factHighwater_, (unsigned long long)neededFacts, limits_.maxFacts);
    }
    ++stats_.modelsEmpty;
    return entry;
  }

  RigidModelGpuAppend append;
  append.modelId = nextModelId_++;
  append.vertexBase = vertexHighwater_;
  append.vertexCount = uint32_t(totalVerts);
  append.indexBase = indexHighwater_;
  append.indexCount = uint32_t(totalIndices);
  append.factBase = mergedMultiSurface ? (staticFactCount_ + factHighwater_) : 0u;
  append.primitiveCount = uint32_t(totalPrims);
  append.mergedMultiSurface = mergedMultiSurface;
  append.debugName = key.model->Name();

  append.positions.reserve(size_t(totalVerts) * 3);
  append.uvs.reserve(size_t(totalVerts) * 2);
  append.normalUvs.reserve(size_t(totalVerts) * 2);
  append.normals.reserve(size_t(totalVerts));
  append.tangents.reserve(size_t(totalVerts));
  append.bitangents.reserve(size_t(totalVerts));
  append.indices.reserve(size_t(totalIndices));
  if (mergedMultiSurface) {
    append.facts.reserve(size_t(totalPrims));
    append.policies.reserve(size_t(totalPrims));
  }

  uint32_t localVertOffset = 0;
  uint32_t localPrim = 0;
  uint32_t packedPrimitive = 0;
  std::vector<RigidEmissionTriangle> emitters;
  std::vector<OpaqueScreenBacking> opaqueScreenBackings;
  for (const auto &surf : admitted) {
    const int nVerts = surf.geometry.NumVerts();
    const int nIdx = surf.geometry.NumIndexes();
    const idDrawVert *verts = surf.geometry.Vertices();
    const triIndex_t *idxs = surf.geometry.Indices();
    const auto &cls = surf.classified;
    const bool opaqueBacking = cls.surfaceClass == SurfaceClass::Opaque && !cls.pureAdditiveEmitter &&
        surf.effective->Coverage() == MC_OPAQUE;
    if (opaqueBacking && hasScreenMarker) {
      opaqueScreenBackings.push_back({surf.ordinal, packedPrimitive,
          surf.effective, surf.effective->CleanMutationVersion()});
    }
    const auto *permanentMaterial = cls.surfaceClass == SurfaceClass::Opaque && !cls.emissiveEnabled &&
        surf.conditionalBinding == gpu::Absent && surf.effective->Coverage() == MC_OPAQUE
        ? surf.effective : nullptr;
    entry.decalReceiverRanges.push_back({surf.ordinal, packedPrimitive, uint32_t(nIdx / 3),
        permanentMaterial ? permanentMaterial->CleanMutationVersion() : 0, permanentMaterial});
    packedPrimitive+=uint32_t(nIdx / 3);

    for (int v = 0; v < nVerts; ++v) {
      const idDrawVert &dv = verts[v];
      const float px = std::isfinite(dv.xyz.x) ? dv.xyz.x : 0.0f;
      const float py = std::isfinite(dv.xyz.y) ? dv.xyz.y : 0.0f;
      const float pz = std::isfinite(dv.xyz.z) ? dv.xyz.z : 0.0f;
      append.positions.push_back(px);
      append.positions.push_back(py);
      append.positions.push_back(pz);

      const idVec2 rawUv = dv.GetTexCoord();
      const float u0 = std::isfinite(rawUv.x) ? rawUv.x : 0.0f;
      const float v0 = std::isfinite(rawUv.y) ? rawUv.y : 0.0f;
      float pu = u0, pv = v0;
      if (cls.hasPrimaryUv) {
        const float tu = u0 * cls.primaryUvMatrix[0] + v0 * cls.primaryUvMatrix[1] + cls.primaryUvMatrix[2];
        const float tv = u0 * cls.primaryUvMatrix[3] + v0 * cls.primaryUvMatrix[4] + cls.primaryUvMatrix[5];
        if (std::isfinite(tu) && std::isfinite(tv)) {
          pu = tu;
          pv = tv;
        }
      }
      float nu = pu, nv = pv;
      if (cls.hasNormalUv) {
        const float tu = u0 * cls.normalUvMatrix[0] + v0 * cls.normalUvMatrix[1] + cls.normalUvMatrix[2];
        const float tv = u0 * cls.normalUvMatrix[3] + v0 * cls.normalUvMatrix[4] + cls.normalUvMatrix[5];
        if (std::isfinite(tu) && std::isfinite(tv)) {
          nu = tu;
          nv = tv;
        }
      }
      if (cls.flowSlot != gpu::Absent)
        gpu::FlowBasis(gpu::FlowPhase(px,py,pz,cls.flowDomain),nu,nv);
      append.uvs.push_back(pu);
      append.uvs.push_back(pv);
      append.normalUvs.push_back(nu);
      append.normalUvs.push_back(nv);

      const float sign = dv.GetBiTangentSign();
      append.normals.push_back(PackBasis(dv.GetNormal()));
      append.tangents.push_back(PackBasis(dv.GetTangent()) | (sign >= 0.0f ? 0x7f000000u : 0x81000000u));
      append.bitangents.push_back(PackBasis(dv.GetBiTangent()));
    }

    for (int j = 0; j < nIdx; ++j) {
      const uint32_t localIndex = (idxs[j] < uint32_t(nVerts)) ? uint32_t(idxs[j]) : 0u;
      append.indices.push_back(append.vertexBase + localVertOffset + localIndex);
    }

    if (cls.emissiveLightCandidate && surf.emissiveInfo.valid) {
      const bool surfaceUsesEntityRgb = cls.emissiveEnabled && cls.emissiveDynamic;
      for (int t = 0; t < nIdx / 3; ++t) {
        RigidEmissionTriangle source;
        source.surface = surf.ordinal;
        source.editorMaterialKey = uint16_t(cls.editorMaterialKey);
        source.primitive = uint32_t(t);
        source.canonical = localPrim + uint32_t(t);
        source.material = surf.materialIndex;
        source.stableMaterial = surf.stableMaterialId;
        source.texture = surf.emissiveInfo.bindlessIndex;
        source.emissionRepeat = surf.emissiveInfo.repeat && cls.emissive && cls.emissive->GetDeclaredRepeat()==TR_REPEAT;
        source.width = surf.emissiveInfo.width;
        source.height = surf.emissiveInfo.height;
        source.color = cls.emissiveColor;
        source.flowDomain = cls.flowDomain;
        source.flowSlot = cls.flowSlot;
        source.embedded = !cls.pureAdditiveEmitter;
        source.usesEntityRgb = surfaceUsesEntityRgb || surf.conditionalBinding != gpu::Absent;
        source.conditionalBinding = surf.conditionalBinding;
        source.layered = (surf.candidateFlags & gpu::MaterialLayeredEmitter) != 0;
        if (source.layered && source.conditionalBinding < entry.conditionalBindings.size()) {
          const auto &binding=entry.conditionalBindings[source.conditionalBinding];
          // Preserve the lane count, not a claim that the branches are exclusive.
          // StageKey verifies the exact pair under the declaration lease.
          if (binding.stages.empty() && binding.layers.stages.size()<=2)
            source.panelStages=uint8_t(binding.layers.stages.size());
        }
        bool valid = true;
        idVec3 authoredNormal(0, 0, 0);
        for (int corner = 0; corner < 3; ++corner) {
          const auto index = idxs[t * 3 + corner];
          if (index >= uint32_t(nVerts)) {
            valid = false;
            break;
          }
          const auto &v = verts[index];
          const auto uv = v.GetTexCoord();
          float u = uv.x, w = uv.y;
          if (cls.hasPrimaryUv) {
            const float tu = u * cls.primaryUvMatrix[0] + w * cls.primaryUvMatrix[1] + cls.primaryUvMatrix[2];
            const float tw = u * cls.primaryUvMatrix[3] + w * cls.primaryUvMatrix[4] + cls.primaryUvMatrix[5];
            if (std::isfinite(tu) && std::isfinite(tw)) {
              u = tu;
              w = tw;
            }
          }
          valid &= std::isfinite(v.xyz.x) && std::isfinite(v.xyz.y) && std::isfinite(v.xyz.z) &&
                   std::isfinite(u) && std::isfinite(w);
          source.points[corner] = {v.xyz.x, v.xyz.y, v.xyz.z};
          source.uv[corner] = {u, w};
          authoredNormal += v.GetNormal();
        }
        if (!valid) continue;
        const auto &a = verts[idxs[t * 3]].xyz;
        const auto &b = verts[idxs[t * 3 + 1]].xyz;
        const auto &c = verts[idxs[t * 3 + 2]].xyz;
        source.reverseNormal = ((b - a).Cross(c - a) * authoredNormal) < 0.0f;
        emitters.push_back(source);
      }
    }
    if (mergedMultiSurface) {
      const uint32_t surfPrims = uint32_t(nIdx / 3);
      for (uint32_t t = 0; t < surfPrims; ++t, ++localPrim) {
        append.facts.push_back({surf.materialIndex, surf.stableMaterialId, surf.triangleClass, localPrim});
        append.policies.push_back({surf.materialIndex, surf.triangleClass, surf.candidateFlags, localPrim});
      }
    }
    localVertOffset += uint32_t(nVerts);
  }

  vertexHighwater_ += append.vertexCount;
  indexHighwater_ += append.indexCount;
  if (mergedMultiSurface) {
    factHighwater_ += append.primitiveCount;
  }

  const uint32_t uniformMat = mergedMultiSurface ? gpu::Absent : admitted.front().materialIndex;
  const uint32_t uniformStable = mergedMultiSurface ? 0u : admitted.front().stableMaterialId;
  const uint32_t uniformClass = mergedMultiSurface ? 1u : admitted.front().triangleClass;
  const uint32_t uniformFlags = mergedMultiSurface ? 0u : admitted.front().candidateFlags;

  gpu::SceneGeometry geom{};
  geom.attributePool = 2;
  geom.indexBase = append.indexBase;
  geom.indexCount = append.indexCount;
  geom.vertexCount = vertexHighwater_;
  geom.primitiveCount = append.primitiveCount;
  geom.uniformMaterialIndex = uniformMat;
  geom.uniformStableMaterialId = uniformStable;
  geom.uniformTriangleClassFlags = uniformClass;
  if (mergedMultiSurface) {
    geom.triangleFactBase = append.factBase;
    geom.geometryFlags = 1u;
  }
  append.geometry = geom;

  entry.modelId = append.modelId;
  entry.sourceKey = sourceKey;
  entry.hasDrawables = true;
  entry.allNonCasting = !anyCastingSurface;
  entry.mergedMultiSurface = mergedMultiSurface;
  entry.vertexBase = append.vertexBase;
  entry.vertexCount = append.vertexCount;
  entry.indexBase = append.indexBase;
  entry.indexCount = append.indexCount;
  entry.factBase = append.factBase;
  entry.primitiveCount = append.primitiveCount;
  entry.vertexHighwater = vertexHighwater_;
  entry.geometryIndex = rigidGeometryBase_ + append.modelId;
  entry.uniformMaterial = uniformMat;
  entry.uniformStableMaterial = uniformStable;
  entry.uniformClass = uniformClass;
  entry.uniformFlags = uniformFlags;
  entry.debugName = append.debugName;
  for (const auto &surface : admitted) {
    if (surface.classified.emissiveEnabled && surface.classified.emissiveDynamic &&
        surface.emissiveInfo.valid && surface.effective && surface.classified.emissiveStage >= 0) {
      entry.usesEmitterTint = true;
      entry.dynamicEmissiveMaterial = surface.effective;
      entry.dynamicEmissiveStage = surface.classified.emissiveStage;
      entry.dynamicEmissiveFallback = surface.classified.emissiveColor;
      break;
    }
  }
  if (!emitters.empty()) {
    std::stable_partition(emitters.begin(), emitters.end(),
        [](const RigidEmissionTriangle &source) { return !source.embedded; });
    entry.emitters = std::make_shared<const std::vector<RigidEmissionTriangle>>(std::move(emitters));
  }

  if (hasScreenMarker) FindRigidWorldScreens(key, entry, opaqueScreenBackings);
  for (const auto &range : entry.decalReceiverRanges) {
    const auto surface = NativeSurface(key.model, int(range.ordinal));
    const auto *material = surface.Shader()
        ? R_RemapShaderBySkin(surface.Shader(), key.skin, key.customShader) : nullptr;
    WorldScreenSurface screen;
    if (material && CertifyStandaloneVideo(*material, surface.Geometry(), range.first, range.count, screen))
      entry.screens.push_back(screen);
  }
  outAppends.push_back(std::move(append));

  ++stats_.modelsDrawable;
  ++stats_.lazyAppends;
  stats_.arenaVertices = vertexHighwater_;
  stats_.arenaIndices = indexHighwater_;
  stats_.arenaFacts = factHighwater_;
  return entry;
}

// -----------------------------------------------------------------------------
// SparseRigidEntityTable
// -----------------------------------------------------------------------------

void SparseRigidEntityTable::Initialize(uint64_t worldEpoch, uint32_t maxSlots) {
  Reset();
  worldEpoch_ = worldEpoch;
  maxSlots_ = maxSlots;
  freeSlots_.reserve(maxSlots);
}

bool CertifyStandaloneVideo(const idMaterial &material, const NativeTriangleView &mesh,
    uint32_t firstPrimitive, uint32_t primitiveCount, WorldScreenSurface &screen) {
  if (material.GetState() != DS_PARSED || !material.CleanMutationComplete() ||
      material.TestMaterialFlag(MF_DEFAULTED | MF_POLYGONOFFSET) || !material.IsDrawn() ||
      material.Coverage() != MC_OPAQUE || material.GetSort() != SS_OPAQUE ||
      material.HasGui() || material.GetEntityGui() || material.HasSubview() ||
      material.IsPortalSky() || material.Deform() != DFRM_NONE || material.Spectrum() != 0 ||
      material.GetNumStages() != 1 || !mesh || !mesh.Vertices() || !mesh.Indices() ||
      mesh.NumVerts() < 3 || mesh.NumIndexes() < 3 || !primitiveCount) return false;

  const auto &stage = *material.GetStage(0);
  const uint64_t blendMask = GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_BLENDOP_BITS;
  if (stage.lighting != SL_AMBIENT || !stage.texture.videoMap || !stage.texture.cinematic ||
      stage.texture.texgen != TG_EXPLICIT || stage.texture.hasMatrix || stage.hasAlphaTest ||
      stage.newStage || stage.stencilStage || stage.privatePolygonOffset ||
      stage.vertexColor != SVC_IGNORE || (stage.drawStateBits & GLS_COLORMASK) ||
      (stage.drawStateBits & blendMask) != (GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO | GLS_BLENDOP_ADD))
    return false;

  // Solve the affine map into the source panel's native UV domain. The
  // committed ray hit supplies coverage, including irregular panel outlines.
  const auto vertex = [&](int index) -> const idDrawVert & { return mesh.Vertices()[mesh.Indices()[index]]; };
  const auto &a = vertex(0), &b = vertex(1), &c = vertex(2);
  const idVec3 edge1 = b.xyz - a.xyz, edge2 = c.xyz - a.xyz;
  idPlane plane;
  if (!plane.FromPoints(a.xyz, b.xyz, c.xyz)) return false;
  const idVec3 normal = plane.Normal();
  const idVec3 dual1 = edge2.Cross(normal), dual2 = normal.Cross(edge1);
  const float determinant = edge1 * dual1;
  if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f) return false;
  const idVec2 st = a.GetTexCoord(), d1 = b.GetTexCoord() - st, d2 = c.GetTexCoord() - st;
  if (std::abs(d1.x * d2.y - d1.y * d2.x) < 1e-8f) return false;
  const idVec3 u = (dual1 * d1.x + dual2 * d2.x) * (1.f / determinant);
  const idVec3 v = (dual1 * d1.y + dual2 * d2.y) * (1.f / determinant);
  const idVec3 tx = v.Cross(normal), ty = normal.Cross(u);
  const float uvDet = u * tx;
  if (!std::isfinite(uvDet) || uvDet == 0.f) return false;
  const idVec3 origin = a.xyz - (tx * st.x + ty * st.y) * (1.f / uvDet);
  constexpr float tolerance = .001f;
  std::array<float,4> footprintBounds{1.f,1.f,0.f,0.f};
  for (int i = 0; i < mesh.NumVerts(); ++i) {
    const auto &vert = mesh.Vertices()[i];
    const idVec2 uv = vert.GetTexCoord();
    const idVec3 local = vert.xyz - origin;
    if (!(uv.x >= 0.f && uv.x <= 1.f && uv.y >= 0.f && uv.y <= 1.f &&
          std::abs(normal * local) < tolerance && std::abs(u * local - uv.x) < tolerance &&
          std::abs(v * local - uv.y) < tolerance)) return false;
    footprintBounds[0]=std::min(footprintBounds[0],uv.x);
    footprintBounds[1]=std::min(footprintBounds[1],uv.y);
    footprintBounds[2]=std::max(footprintBounds[2],uv.x);
    footprintBounds[3]=std::max(footprintBounds[3],uv.y);
  }
  screen = {&material,material.CleanMutationVersion(),firstPrimitive,primitiveCount,-1,
            {origin.x,origin.y,origin.z},{u.x,u.y,u.z},{v.x,v.y,v.z},{normal.x,normal.y,normal.z}};
  SetScreenFootprint(screen,origin,tx*(1.f/uvDet),ty*(1.f/uvDet),normal,footprintBounds);
  return true;
}

void SparseRigidEntityTable::Reset() {
  screenOwners_.clear();
  cardOwners_.clear();
  spectrumOwners_.clear();
  particleOwners_.clear();
  worldEpoch_ = 0;
  maxSlots_ = 0;
  revision_ = 0;
  nextGeneration_ = 1;
  activeCount_ = 0;
  peakActiveCount_ = 0;
  dirtyObservations_ = 0;
  warnedSlotsFull_ = false;
  entities_.clear();
  glass_.reset();
  dirtyHandles_.clear();
  settlingHandles_.clear();
  dynamicEmissionHandles_.clear();
  freeSlots_.clear();
  nextFreshSlot_ = 0;
}

void SparseRigidEntityTable::AddDynamicHandle(uint32_t handle) {
  auto &rec = entities_[handle];
  if (rec.dynamicListPos != gpu::Absent) return;
  rec.dynamicListPos = uint32_t(dynamicEmissionHandles_.size());
  dynamicEmissionHandles_.push_back(handle);
}

void SparseRigidEntityTable::RemoveDynamicHandle(uint32_t handle) {
  auto &rec = entities_[handle];
  if (rec.dynamicListPos == gpu::Absent) return;
  const uint32_t pos = rec.dynamicListPos;
  const uint32_t lastHandle = dynamicEmissionHandles_.back();
  dynamicEmissionHandles_[pos] = lastHandle;
  entities_[lastHandle].dynamicListPos = pos;
  dynamicEmissionHandles_.pop_back();
  rec.dynamicListPos = gpu::Absent;
}

bool SparseRigidEntityTable::IsRigidCandidate(const renderEntity_s &parms) {
  if (!parms.hModel) return false;
  if (parms.callback || parms.joints || parms.numJoints) return false;
  if (parms.weaponDepthHack || parms.modelDepthHack) return false;
  if (parms.suppressSurfaceInViewID || parms.allowSurfaceInViewID) return false;
  if (parms.xrayIndex != 0 && parms.xrayIndex != 1) return false;
  const idRenderModel *model = parms.hModel;
  if (model->IsDynamicModel() != DM_STATIC ||
      model->IsStaticWorldModel() ||
      !const_cast<idRenderModel *>(model)->IsLoaded() ||
      model->IsDefaultModel()) {
    return false;
  }
  return true;
}

uint32_t SparseRigidEntityTable::AllocateSlot() {
  if (!freeSlots_.empty()) {
    const uint32_t slot = freeSlots_.back();
    freeSlots_.pop_back();
    return slot;
  }
  if (nextFreshSlot_ < maxSlots_) {
    return nextFreshSlot_++;
  }
  return gpu::Absent;
}

void SparseRigidEntityTable::ReleaseSlot(uint32_t slotIndex) {
  if (slotIndex != gpu::Absent) {
    freeSlots_.push_back(slotIndex);
  }
}

void SparseRigidEntityTable::ObserveEntity(int entityHandle, const idRenderEntityLocal *def) {
  if (!worldEpoch_ || entityHandle < 0) return;
  const uint32_t handle = uint32_t(entityHandle);
  const auto *model = def ? def->ReadCleanParms().hModel : nullptr;
  if (model && model->IsDynamicModel() == DM_CONTINUOUS &&
      (dynamic_cast<const idRenderModelPrt *>(model) ||
       dynamic_cast<const idRenderModelBeam *>(model) || dynamic_cast<const idRenderModelSprite *>(model))) {
    particleOwners_.insert(handle);
  } else if (!particleOwners_.empty()) {
    particleOwners_.erase(handle);
  }
  if (!def) {
    if (handle >= entities_.size()) return;
    auto &rec = entities_[handle];
    if (!rec.live && !rec.publishedActive) return;
    rec.live = false;
    rec.generation = 0;
    ++dirtyObservations_;
    if (!rec.dirty) {
      rec.dirty = true;
      dirtyHandles_.push_back(handle);
    }
    return;
  }

  const renderEntity_t &parms = def->ReadCleanParms();
  gpu::Affine affine{};
  const bool validCandidate = IsRigidCandidate(parms) && ExtractRigidAffine(parms, affine);
  if (!validCandidate) {
    if (handle < entities_.size()) {
      auto &rec = entities_[handle];
      if (rec.live || rec.publishedActive) {
        rec.live = false;
        rec.generation = 0;
        ++dirtyObservations_;
        if (!rec.dirty) {
          rec.dirty = true;
          dirtyHandles_.push_back(handle);
        }
      }
    }
    return;
  }

  if (handle >= entities_.size()) {
    entities_.resize(size_t(handle) + 1);
  }
  auto &rec = entities_[handle];
  const RigidModelKey nextKey{
      parms.hModel,
      parms.customSkin,
      parms.customShader,
      parms.customSkin ? parms.customSkin->CleanMutationVersion() : 0u,
      parms.customShader ? parms.customShader->CleanMutationVersion() : 0u,
  };
  const bool castsShadow = !parms.noShadow && !parms.suppressShadowInViewID && !parms.suppressShadowInLightID;
  const bool noSelfShadow = parms.noSelfShadow;
  std::array<float, 12> shaderParms{};
  static_assert(MAX_ENTITY_SHADER_PARMS == 12, "shaderParms count");
  for (int i = 0; i < MAX_ENTITY_SHADER_PARMS; ++i) {
    shaderParms[size_t(i)] = std::isfinite(parms.shaderParms[i]) ? parms.shaderParms[i] : 0.0f;
  }
  const int timeGroup = (parms.timeGroup >= 0 && parms.timeGroup < 2) ? parms.timeGroup : 0;
  idSoundEmitter *refSound = parms.referenceSound;
  const auto *refShader = parms.referenceShader;
  const auto refRevision = refShader ? refShader->CleanMutationVersion() : 0;

  const bool referenceChanged = rec.referenceShader != refShader ||
                                rec.referenceShaderRevision != refRevision;
  if (referenceChanged) {
    rec.referenceUsesSound = refShader && refShader->UsesSoundExpressions();
    rec.referenceReadsClock = refShader && refShader->CleanReadsTime();
  }
  const bool parmsChanged = rec.shaderParms != shaderParms || rec.timeGroup != timeGroup ||
                            rec.referenceSound != refSound || referenceChanged;

  if (rec.live && rec.modelKey == nextKey && AffineEqual(rec.currentTransform, affine) &&
      rec.castsShadow == castsShadow && rec.noSelfShadow == noSelfShadow &&
      (!(rec.usesEmitterTint || rec.hasConditionalEmission || rec.hasGlass) || !parmsChanged)) {
    rec.shaderParms = shaderParms;
    rec.timeGroup = timeGroup;
    rec.referenceSound = refSound;
    rec.referenceShader = refShader;
    rec.referenceShaderRevision = refRevision;
    return; // True O(1) no-op.
  }

  const bool identityChanged = !rec.live || !(rec.modelKey == nextKey);
  if (identityChanged) {
    rec.generation = nextGeneration_++;
  }
  rec.materialInputsDirty |= identityChanged || parmsChanged;
  rec.live = true;
  rec.modelKey = nextKey;
  rec.currentTransform = affine;
  rec.castsShadow = castsShadow;
  rec.noSelfShadow = noSelfShadow;
  rec.shaderParms = shaderParms;
  rec.timeGroup = timeGroup;
  rec.referenceSound = refSound;
  rec.referenceShader = refShader;
  rec.referenceShaderRevision = refRevision;
  ++dirtyObservations_;

  if (!rec.dirty) {
    rec.dirty = true;
    dirtyHandles_.push_back(handle);
  }
}

void SparseRigidEntityTable::PrimeFromWorld(const idRenderWorldLocal &world) {
  if (!worldEpoch_) return;
  const int count = world.CleanEntityDefCount();
  if (count <= 0) return;
  if (size_t(count) > entities_.size()) {
    entities_.resize(size_t(count));
  }
  for (int handle = 0; handle < count; ++handle) {
    const idRenderEntityLocal *def = world.ReadCleanEntityDef(handle);
    if (def) {
      ObserveEntity(handle, def);
    }
  }
}

std::shared_ptr<const UnifiedRigidFrameUpdate> SparseRigidEntityTable::BuildFrameUpdate(
    const renderView_s *view,
    RigidModelCache &cache,
    UnifiedShadingCache &shading,
    UnifiedShadingAppend &outShading) {
  auto update = std::make_shared<UnifiedRigidFrameUpdate>();

  auto evaluateDynamicTint = [&](const EntityRecord &rec, const RigidModelEntry &model) -> std::array<float, 3> {
    if (!model.usesEmitterTint || !model.dynamicEmissiveMaterial || model.dynamicEmissiveStage < 0) {
      return {1.0f, 1.0f, 1.0f};
    }
    const float timeSec = view ? (float(view->time[rec.timeGroup]) * 0.001f) : 0.0f;
    const float *globalParms = view ? view->shaderParms : nullptr;
    std::array<float, 3> rgb{};
    if (EvaluateEmissiveStageRgb(model.dynamicEmissiveMaterial, model.dynamicEmissiveStage,
                                 rec.shaderParms.data(), globalParms, timeSec,
                                 rec.referenceSound, rgb)) {
      return rgb;
    }
    return model.dynamicEmissiveFallback;
  };

  // Merge dirtyHandles_, settlingHandles_, and any dynamic-emission entities whose live RGB changed.
  struct OwnerWork {
    uint32_t handle;
    bool materialPoll = false;
  };
  std::vector<OwnerWork> work;
  work.reserve(dirtyHandles_.size() + settlingHandles_.size() + 32);
  for (uint32_t h : dirtyHandles_) {
    if (h < entities_.size()) {
      work.push_back({h});
    }
  }
  for (uint32_t h : settlingHandles_) {
    if (h < entities_.size() && !entities_[h].dirty) {
      entities_[h].dirty = true;
      work.push_back({h});
    }
  }
  const std::array<bool, 2> clockChanged = {view && layeredTimes_[0] != view->time[0],
                                            view && layeredTimes_[1] != view->time[1]};
  static_assert(MAX_GLOBAL_SHADER_PARMS == 12);
  const bool globalsChanged = view && !std::equal(layeredGlobals_.begin(), layeredGlobals_.end(), view->shaderParms);
  if (view) {
    layeredTimes_ = {view->time[0], view->time[1]};
    std::copy_n(view->shaderParms, layeredGlobals_.size(), layeredGlobals_.data());
  }
  const auto layeredInputsChanged = [&](const EntityRecord &rec, const RigidModelEntry &model) {
    // Native amplitude follows the sound world and can change while both view clocks are held.
    return view && model.hasDynamicLayers && (rec.referenceUsesSound || globalsChanged ||
        ((model.hasClockLayers || rec.referenceReadsClock) && clockChanged[rec.timeGroup]));
  };
  for (uint32_t h : dynamicEmissionHandles_) {
    if (h >= entities_.size()) continue;
    auto &rec = entities_[h];
    if (rec.dirty || !rec.live || !rec.publishedActive) continue;

    const size_t bindingCount = rec.conditionalEmission ? rec.conditionalEmission->size() : 0;
    const auto *publishedModel = cache.FindPublishedModel(rec.modelKey, rec.publishedModelId, bindingCount);
    if (!publishedModel) {
      // Reconcile this owner through the existing dirty path without reading
      // conditional rows against an unverified recipe.
      rec.materialInputsDirty = true;
      rec.dirty = true;
      work.push_back({h});
      continue;
    }
    const auto &model = *publishedModel;
    if (layeredInputsChanged(rec, model)) {
      rec.dirty = true;
      work.push_back({h, true});
      continue;
    }
    if (model.hasUnitAlphaBody) {
      const uint64_t currentReference = rec.referenceShader ? rec.referenceShader->CleanMutationVersion() : 0;
      bool revoked = rec.referenceShaderRevision != currentReference;
      if (rec.conditionalEmission) {
        for (size_t i = 0; i < model.conditionalBindings.size() && !revoked; ++i) {
          const auto &binding = model.conditionalBindings[i];
          if (binding.unitAlphaImage && (*rec.conditionalEmission)[i].color[3] == 1.0f) {
            revoked = binding.material->CleanMutationVersion() != binding.revision ||
                !(NativeSourceProvider::PeekImageRevision(binding.unitAlphaImage) == binding.imageRevision);
          }
        }
      }
      if (revoked) {
        rec.referenceShaderRevision = currentReference;
        rec.referenceUsesSound = rec.referenceShader && rec.referenceShader->UsesSoundExpressions();
        rec.referenceReadsClock = rec.referenceShader && rec.referenceShader->CleanReadsTime();
        rec.materialInputsDirty = true;
        rec.dirty = true;
        work.push_back({h});
        continue;
      }
    }
    if (!model.usesEmitterTint) continue;
    const auto nextTint = evaluateDynamicTint(rec, model);
    if (std::abs(nextTint[0] - rec.publishedEmitterTint[0]) > 1e-4f ||
        std::abs(nextTint[1] - rec.publishedEmitterTint[1]) > 1e-4f ||
        std::abs(nextTint[2] - rec.publishedEmitterTint[2]) > 1e-4f) {
      rec.dirty = true;
      work.push_back({h});
    }
  }
  dirtyHandles_.clear();
  settlingHandles_.clear();

  std::shared_ptr<GlassOwners> nextGlass;
  const auto editGlass = [&]() -> GlassOwners & {
    if (!nextGlass) nextGlass = glass_ ? std::make_shared<GlassOwners>(*glass_)
                                      : std::make_shared<GlassOwners>();
    return *nextGlass;
  };
  for (const auto &item : work) {
    const uint32_t handle = item.handle;
    auto &rec = entities_[handle];
    rec.dirty = false;

    if (!rec.live) {
      screenOwners_.erase(handle);
      cardOwners_.erase(handle);
      spectrumOwners_.erase(handle);
      if (rec.hasGlass) editGlass().erase(handle);
      rec.hasGlass = false;
      RemoveDynamicHandle(handle);
      rec.usesEmitterTint = false;
      rec.hasConditionalEmission = false;
      rec.conditionalEmission.reset();
      if (rec.publishedActive && rec.slotIndex != gpu::Absent) {
        RigidSlotDelta delta{};
        delta.slotIndex = rec.slotIndex;
        delta.entityHandle = handle;
        delta.generation = 0;
        delta.active = false;
        delta.continuous = false;
        delta.visibilityMask = 0;
        update->slotDeltas.push_back(delta);

        ReleaseSlot(rec.slotIndex);
        rec.slotIndex = gpu::Absent;
        rec.publishedActive = false;
        rec.publishedModelId = gpu::Absent;
        rec.publishedGeneration = 0;
        rec.publishedMask = 0;
        if (activeCount_ > 0) --activeCount_;
      }
      continue;
    }

    const RigidModelEntry &model = cache.GetOrBuild(rec.modelKey, shading, update->modelAppends, outShading);
    rec.usesEmitterTint = model.usesEmitterTint;
    rec.hasConditionalEmission = !model.conditionalBindings.empty();
    if (model.glass && !item.materialPoll) {
      editGlass()[handle] = {rec.generation, rec.currentTransform, model.glass};
    } else if (!model.glass && rec.hasGlass) {
      editGlass().erase(handle);
    }
    rec.hasGlass = bool(model.glass);
    if (model.screens.empty()) screenOwners_.erase(handle);
    else screenOwners_.insert(handle);
    if (model.cardSurfaces.empty()) cardOwners_.erase(handle);
    else cardOwners_.insert(handle);
    if (model.spectrumMeshes.empty()) spectrumOwners_.erase(handle);
    else spectrumOwners_.insert(handle);
    if (!model.hasDrawables) {
      RemoveDynamicHandle(handle);
      // Non-drawable model (e.g. pure clip/flare/trigger): retire slot if previously active.
      if (rec.publishedActive && rec.slotIndex != gpu::Absent) {
        RigidSlotDelta delta{};
        delta.slotIndex = rec.slotIndex;
        delta.entityHandle = handle;
        delta.generation = 0;
        delta.active = false;
        delta.visibilityMask = 0;
        update->slotDeltas.push_back(delta);

        ReleaseSlot(rec.slotIndex);
        rec.slotIndex = gpu::Absent;
        rec.publishedActive = false;
        rec.publishedModelId = gpu::Absent;
        rec.publishedGeneration = 0;
        rec.publishedMask = 0;
        if (activeCount_ > 0) --activeCount_;
      }
      continue;
    }

    if (rec.slotIndex == gpu::Absent) {
      rec.slotIndex = AllocateSlot();
      if (rec.slotIndex == gpu::Absent) {
        if (!warnedSlotsFull_) {
          warnedSlotsFull_ = true;
          common->Warning("SparseRigidEntityTable slot capacity reached (%u slots)", maxSlots_);
        }
        continue;
      }
      ++activeCount_;
      peakActiveCount_ = std::max(peakActiveCount_, activeCount_);
    }

    if (model.usesEmitterTint || model.hasDynamicLayers || model.hasUnitAlphaBody) {
      AddDynamicHandle(handle);
    } else {
      RemoveDynamicHandle(handle);
    }

    const bool castsShadow = rec.castsShadow && !model.allNonCasting;
    const uint8_t mask = ComputeVisibilityMask(true, true, castsShadow, rec.noSelfShadow);
    const bool continuous = rec.publishedActive &&
                            rec.publishedGeneration == rec.generation &&
                            rec.publishedModelId == model.modelId;
    const gpu::Affine prevTransform = continuous ? rec.publishedTransform : rec.currentTransform;
    const bool moved = !continuous || !AffineEqual(prevTransform, rec.currentTransform);
    const std::array<float, 3> liveTint = model.usesEmitterTint
        ? evaluateDynamicTint(rec, model)
        : std::array<float, 3>{1.0f, 1.0f, 1.0f};

    bool rowsChanged = false;
    if (rec.hasConditionalEmission && (rec.materialInputsDirty || !continuous ||
                                       layeredInputsChanged(rec, model))) {
      const float time = view ? float(view->time[rec.timeGroup]) * .001f : 0.0f;
      auto referenceParms = rec.shaderParms;
      const bool useReference = view && model.hasDynamicLayers && rec.referenceShader;
      const bool referenceReady = !useReference || EvaluateReferenceShaderRgb(
          *rec.referenceShader, referenceParms.data(), view->shaderParms, time, rec.referenceSound);
      std::array<gpu::RigidConditionalEmission, gpu::RigidConditionalBindingsPerSlot> colors;
      size_t count = 0;
      for (const auto &binding : model.conditionalBindings) {
        std::array<float, 3> rgb{};
        auto value = binding.initial;
        if (binding.material->CleanMutationVersion() == binding.revision) {
          if (binding.unitAlphaImage) {
            if (view && NativeSourceProvider::PeekImageRevision(binding.unitAlphaImage) == binding.imageRevision &&
                (binding.staticArtwork || EvaluateUnitAlphaLightBody(*binding.material, rec.referenceShader,
                    rec.shaderParms.data(), view->shaderParms, rgb))) {
              if (binding.staticArtwork) rgb = {1.f, 1.f, 1.f};
              std::copy(rgb.begin(), rgb.end(), value.color);
              value.color[3] = 1.0f;
            }
          } else if (binding.layers.images[0] && view && (!binding.layers.dynamic || referenceReady)) {
            const auto &local = binding.layers.dynamic && useReference ? referenceParms : rec.shaderParms;
            value = EvaluateLayeredEmission(*binding.material, binding.layers, value,
                local.data(), view->shaderParms, time, rec.referenceSound,
                binding.alternateCondition, binding.alternateResponse, binding.artworkPower);
          } else if (!binding.stages.empty()) {
            EvaluateConditionalAdditive(*binding.material, binding.stages, rec.shaderParms.data(),
                                        value, binding.artworkPower);
          }
        }
        colors[count++] = value;
      }
      const auto end = colors.begin() + count;
      rowsChanged = !rec.conditionalEmission || !std::equal(
          colors.begin(), end, rec.conditionalEmission->begin(), rec.conditionalEmission->end());
      if (rowsChanged)
        rec.conditionalEmission = std::make_shared<const std::vector<gpu::RigidConditionalEmission>>(
            colors.begin(), end);
    } else if (!rec.hasConditionalEmission) {
      rowsChanged = bool(rec.conditionalEmission);
      rec.conditionalEmission.reset();
    }
    rec.materialInputsDirty = false;
    if (item.materialPoll && continuous && !moved && !rowsChanged &&
        mask == rec.publishedMask && liveTint == rec.publishedEmitterTint)
      continue;

    RigidSlotDelta delta{};
    delta.slotIndex = rec.slotIndex;
    delta.modelId = model.modelId;
    delta.entityHandle = handle;
    delta.generation = rec.generation;
    delta.active = true;
    delta.continuous = continuous;
    delta.visibilityMask = mask;
    delta.currentTransform = rec.currentTransform;
    delta.previousTransform = prevTransform;
    delta.geometryIndex = model.geometryIndex;
    delta.indexBase = model.indexBase;
    delta.indexCount = model.indexCount;
    delta.factBase = model.factBase;
    delta.primitiveCount = model.primitiveCount;
    delta.vertexHighwater = model.vertexHighwater;
    delta.uniformMaterial = model.uniformMaterial;
    delta.uniformStableMaterial = model.uniformStableMaterial;
    delta.uniformClass = model.uniformClass;
    delta.uniformFlags = model.uniformFlags;
    delta.mergedMultiSurface = model.mergedMultiSurface;
    delta.emitters = model.emitters;
    delta.emissionSource = model.sourceKey;
    delta.usesEmitterTint = model.usesEmitterTint;
    delta.emitterTint = liveTint;
    delta.conditionalEmission = rec.conditionalEmission;
    update->slotDeltas.push_back(delta);

    rec.publishedActive = true;
    rec.publishedModelId = model.modelId;
    rec.publishedGeneration = rec.generation;
    rec.publishedMask = mask;
    rec.publishedTransform = rec.currentTransform;
    rec.publishedEmitterTint = liveTint;

    if (moved) {
      // Queue one settling frame so previousTransform catches up to currentTransform when motion stops.
      settlingHandles_.push_back(handle);
    }
  }

  if (!update->modelAppends.empty() || !update->slotDeltas.empty()) {
    ++revision_;
  }
  if (nextGlass) glass_ = std::move(nextGlass);
  update->glass = glass_;
  update->revision = revision_;
  update->activeSlots = activeCount_;
  update->arenaVertexHighwater = cache.VertexHighwater();
  update->arenaIndexHighwater = cache.IndexHighwater();
  update->arenaFactHighwater = cache.TotalFactCount();
  update->totalMaterials = shading.TotalMaterials();
  update->totalImages = shading.TotalImages();
  return update;
}

const RigidModelEntry* SparseRigidEntityTable::FindDecalReceiver(int handle, const idRenderModel *source,
    const RigidModelCache &cache, uint32_t &instance, gpu::Affine *transform, uint64_t *generation) const {
  if (handle<0 || size_t(handle)>=entities_.size()) return nullptr;
  const auto &record=entities_[handle];
  if (!record.live || !record.publishedActive || record.slotIndex==gpu::Absent ||
      record.publishedGeneration!=record.generation || record.modelKey.model!=source) return nullptr;
  const auto *model=cache.FindPublishedModel(record.modelKey,record.publishedModelId,
      record.conditionalEmission ? record.conditionalEmission->size() : 0);
  if (model) {
    instance=record.slotIndex+2;
    if (transform) *transform=record.publishedTransform;
    if (generation) *generation=record.publishedGeneration;
  }
  return model;
}

const RigidModelEntry* SparseRigidEntityTable::FindWorldScreenOwner(int handle, const idRenderModel *source,
    const RigidModelCache &cache, uint32_t &instance, gpu::Affine &transform, uint64_t &generation) const {
  if (const auto *published = FindDecalReceiver(handle, source, cache, instance, &transform, &generation))
    return published;
  if (handle < 0 || size_t(handle) >= entities_.size()) return nullptr;
  const auto &record = entities_[handle];
  if (!record.live || record.modelKey.model != source) return nullptr;
  const auto *model = cache.FindModel(record.modelKey);
  if (!model || model->hasDrawables || model->screens.empty()) return nullptr;
  instance = gpu::Absent; // A marker-only owner does not require a geometry slot.
  transform = record.currentTransform;
  generation = record.generation;
  return model;
}

const RigidModelEntry* SparseRigidEntityTable::FindCardOwner(int handle,const idRenderModel *source,
    const RigidModelCache &cache,gpu::Affine &transform) const {
  uint32_t instance;
  if (const auto *published=FindDecalReceiver(handle,source,cache,instance,&transform))
    return published;
  if (handle<0 || size_t(handle)>=entities_.size()) return nullptr;
  const auto &record=entities_[handle];
  if (!record.live || record.modelKey.model!=source) return nullptr;
  const auto *model=cache.FindModel(record.modelKey);
  if (!model || model->hasDrawables || model->cardSurfaces.empty()) return nullptr;
  transform=record.currentTransform;
  return model;
}

const RigidModelEntry *SparseRigidEntityTable::FindSpectrumOwner(int handle,
    const idRenderModel *source, const RigidModelCache &cache, gpu::Affine &transform) const {
  if (handle < 0 || size_t(handle) >= entities_.size()) return nullptr;
  const auto &record = entities_[handle];
  if (!record.live || !record.generation || record.modelKey.model != source) return nullptr;
  const auto *model = cache.FindModel(record.modelKey);
  if (!model || model->spectrumMeshes.empty()) return nullptr;
  transform = record.currentTransform;
  return model;
}

} // namespace renderer_clean
