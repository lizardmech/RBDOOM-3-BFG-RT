// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "UnifiedSkinnedScene.h"
#include "CompiledDecalGeometry.h"
#include "MaterialSurfaceClassifier.h"
#include "NativeAdmission.h"
#include "../../d3xp/Game_local.h"
#include "../Model_local.h"
#include "../RenderCommon.h"
#include "../RenderWorld_local.h"
#include "../GLState.h"
#include "SkinnedFan.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace renderer_clean {
namespace {

#include "SkinnedEye.inl"

uint32_t HashStableSkinnedSurface(uint64_t worldEpoch, SourceKey source, uint32_t ordinal, const char *declName) noexcept {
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

bool ExtractSkinnedAffine(const renderEntity_t &parms, gpu::Affine &out) noexcept {
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(parms.origin[i])) return false;
    for (int j = 0; j < 3; ++j) {
      if (!std::isfinite(parms.axis[i][j])) return false;
    }
  }
  const idVec3 c0 = parms.axis[0];
  const idVec3 c1 = parms.axis[1];
  const idVec3 c2 = parms.axis[2];
  if (!(c0.LengthSqr() > 1e-8f && c1.LengthSqr() > 1e-8f && c2.LengthSqr() > 1e-8f)) {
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

// A view suppression by itself does not prove ownership. Match both the
// native renderer slot and the live viewer (or an attachment bound to it).
bool ViewerWorldPose(const idRenderWorldLocal &world, const renderEntity_t &parms,
                     int handle, const idEntity *viewer) {
  const int n = parms.entityNum;
  if (!viewer || gameRenderWorld != &world || parms.weaponDepthHack || parms.allowSurfaceInViewID ||
      n < 0 || n >= MAX_GENTITIES || gameLocal.spawnIds[n] < 0) return false;
  auto *entity = gameLocal.entities[n];
  return entity && !entity->IsHidden() && entity->GetModelDefHandle() == handle &&
      entity->GetRenderEntity()->hModel == parms.hModel &&
      (entity == viewer || entity->GetBindMaster() == viewer);
}

uint8_t ComputeSkinnedVisibilityMask(bool isViewmodel,
                                     bool castsShadow,
                                     bool noSelfShadow) noexcept {
  if (isViewmodel) {
    return SkinnedRayMaskViewmodel;
  }
  uint8_t mask = RigidRayMaskWorldDefault;
  if (!castsShadow) mask &= static_cast<uint8_t>(~RigidRayMaskShadow);
  if (noSelfShadow) mask &= static_cast<uint8_t>(~RigidRayMaskSelfShadow);
  return mask;
}

uint32_t AlignVertexBlock(uint32_t count) noexcept {
  // Align to 16 vertices (256-byte boundary for HOT48 / compact streams).
  return (count + 15u) & ~15u;
}

} // namespace

// -----------------------------------------------------------------------------
// SkinnedModelCache
// -----------------------------------------------------------------------------

void SkinnedModelCache::Initialize(uint64_t worldEpoch, const UnifiedSkinnedArenaLimits &limits) {
  Reset();
  worldEpoch_ = worldEpoch;
  limits_ = limits;
}

void SkinnedModelCache::Reset() {
  worldEpoch_ = 0;
  bindVertexHighwater_ = 0;
  bindIndexHighwater_ = 0;
  nextBindModelId_ = 0;
  nextVariantId_ = 0;
  nextSourceAsset_ = 1;
  warnedCapacity_ = false;
  bindKeyToIndex_.clear();
  bindEntries_.clear();
  indexSliceCache_.clear();
  variantKeyToIndex_.clear();
  variantEntries_.clear();
  stats_ = {};
}

const SkinnedBindEntry &SkinnedModelCache::GetOrBuildBind(
    const SkinnedBindKey &key,
    std::vector<SkinnedBindAppend> &outBindAppends) {
  auto found = bindKeyToIndex_.find(key);
  if (found != bindKeyToIndex_.end()) {
    ++stats_.bindCacheHits;
    return bindEntries_[found->second];
  }

  ++stats_.bindCacheMisses;
  const uint32_t entryIdx = uint32_t(bindEntries_.size());
  bindEntries_.emplace_back();
  bindKeyToIndex_.emplace(key, entryIdx);
  ++stats_.bindModelsCached;

  auto &entry = bindEntries_[entryIdx];
  if (!key.model) return entry;

  auto *mutableModel = const_cast<idRenderModelMD5 *>(key.model);
  if (!mutableModel->EnsureCleanBindSurfaces()) return entry;

  const int surfaceCount = key.model->CleanBindSurfaceCount();
  const int numJoints = key.model->NumJoints();
  if (surfaceCount <= 0 || numJoints <= 0) return entry;

  uint64_t totalVerts = 0;
  for (int ordinal = 0; ordinal < surfaceCount; ++ordinal) {
    const NativeSurfaceView surf = key.model->ReadCleanBindSurface(ordinal);
    const NativeTriangleView tri = surf.Geometry();
    if (!tri || !tri.Vertices() || !tri.Indices() || tri.NumVerts() <= 0 || tri.NumIndexes() <= 0) {
      continue;
    }
    totalVerts += uint64_t(tri.NumVerts());
  }
  if (totalVerts == 0 || totalVerts > limits_.maxBindVertices - bindVertexHighwater_) {
    if (totalVerts > 0 && !warnedCapacity_) {
      warnedCapacity_ = true;
      common->Warning("UnifiedSkinnedCache bind vertex capacity reached (%u+%llu/%u)",
                      bindVertexHighwater_, (unsigned long long)totalVerts, limits_.maxBindVertices);
    }
    return entry;
  }

  SkinnedBindAppend append;
  append.bindModelId = nextBindModelId_++;
  append.vertexBase = bindVertexHighwater_;
  append.vertexCount = uint32_t(totalVerts);
  append.debugName = key.model->Name();
  append.vertices.reserve(size_t(totalVerts));

  entry.bindModelId = append.bindModelId;
  entry.sourceKey = key.sourceKey.Valid() ? key.sourceKey : SourceKey{nextSourceAsset_++, 1, 1};
  entry.bindVertexBase = append.vertexBase;
  entry.totalVertices = uint32_t(totalVerts);
  entry.numJoints = uint32_t(numJoints);
  entry.debugName = append.debugName;
  entry.surfaces.reserve(size_t(surfaceCount));

  uint32_t localVertOffset = 0;
  for (int ordinal = 0; ordinal < surfaceCount; ++ordinal) {
    const NativeSurfaceView surf = key.model->ReadCleanBindSurface(ordinal);
    const NativeTriangleView tri = surf.Geometry();
    SkinnedBindSurface bs;
    bs.ordinal = uint32_t(ordinal);
    bs.authoredShader = surf.Shader();
    bs.firstVertex = localVertOffset;

    if (!tri || !tri.Vertices() || !tri.Indices() ||
        tri.NumVerts() <= 0 || tri.NumIndexes() <= 0 || (tri.NumIndexes() % 3) != 0) {
      entry.surfaces.push_back(std::move(bs));
      continue;
    }

    const int nVerts = tri.NumVerts();
    const int nIdx = tri.NumIndexes();
    const idDrawVert *verts = tri.Vertices();
    const triIndex_t *idxs = tri.Indices();

    bs.vertexCount = uint32_t(nVerts);
    bs.localIndices.reserve(size_t(nIdx));

    for (int v = 0; v < nVerts; ++v) {
      const idDrawVert &dv = verts[v];
      gpu::SkinBindVertex112 wire{};
      wire.position[0] = std::isfinite(dv.xyz.x) ? dv.xyz.x : 0.0f;
      wire.position[1] = std::isfinite(dv.xyz.y) ? dv.xyz.y : 0.0f;
      wire.position[2] = std::isfinite(dv.xyz.z) ? dv.xyz.z : 0.0f;
      wire.position[3] = 1.0f;

      const idVec3 n = dv.GetNormal();
      wire.normal[0] = std::isfinite(n.x) ? n.x : 0.0f;
      wire.normal[1] = std::isfinite(n.y) ? n.y : 0.0f;
      wire.normal[2] = std::isfinite(n.z) ? n.z : 1.0f;
      wire.normal[3] = 0.0f;

      const idVec3 t = dv.GetTangent();
      const float sign = dv.GetBiTangentSign();
      wire.tangent[0] = std::isfinite(t.x) ? t.x : 1.0f;
      wire.tangent[1] = std::isfinite(t.y) ? t.y : 0.0f;
      wire.tangent[2] = std::isfinite(t.z) ? t.z : 0.0f;
      wire.tangent[3] = (sign >= 0.0f) ? 1.0f : -1.0f;

      const idVec2 uv = dv.GetTexCoord();
      const float u = std::isfinite(uv.x) ? uv.x : 0.0f;
      const float vv = std::isfinite(uv.y) ? uv.y : 0.0f;
      wire.uv[0] = wire.uv[2] = u;
      wire.uv[1] = wire.uv[3] = vv;

      for (unsigned k = 0; k < 4; ++k) {
        const uint32_t j = dv.color[k];
        const float w = float(dv.color2[k]) / 255.0f;
        wire.color[k] = float(j) / 255.0f;
        wire.joints[k] = (j < uint32_t(numJoints)) ? j : 0u;
        wire.weights[k] = (j < uint32_t(numJoints)) ? w : 0.0f;
      }
      append.vertices.push_back(wire);
    }

    for (int j = 0; j < nIdx; ++j) {
      const uint32_t idx = (idxs[j] < uint32_t(nVerts)) ? uint32_t(idxs[j]) : 0u;
      bs.localIndices.push_back(localVertOffset + idx);
    }

    localVertOffset += uint32_t(nVerts);
    entry.surfaces.push_back(std::move(bs));
  }

  bindVertexHighwater_ += append.vertexCount;
  entry.valid = true;
  outBindAppends.push_back(std::move(append));

  ++stats_.bindModelsValid;
  ++stats_.bindAppends;
  stats_.bindVertices = bindVertexHighwater_;
  return entry;
}

std::shared_ptr<const SkinnedVariantEntry> SkinnedModelCache::GetOrBuildVariant(
    const SkinnedVariantKey &key,
    UnifiedShadingCache &shading,
    std::vector<SkinnedBindAppend> &outBindAppends,
    std::vector<SkinnedIndexAppend> &outIndexAppends,
    UnifiedShadingAppend &outShading) {
  auto found = variantKeyToIndex_.find(key);
  if (found != variantKeyToIndex_.end()) {
    ++stats_.variantCacheHits;
    return variantEntries_[found->second];
  }

  ++stats_.variantCacheMisses;
  const uint32_t entryIdx = uint32_t(variantEntries_.size());
  auto entry = std::make_shared<SkinnedVariantEntry>();
  variantEntries_.push_back(entry);
  variantKeyToIndex_.emplace(key, entryIdx);
  ++stats_.variantsCached;

  const SkinnedBindKey bindKey{key.model, key.sourceKey};
  const SkinnedBindEntry &bind = GetOrBuildBind(bindKey, outBindAppends);
  if (!bind.valid || bind.surfaces.empty()) {
    ++stats_.variantsEmpty;
    return entry;
  }

  auto &classifier = GlobalMaterialSurfaceClassifier();

  struct AdmittedSurface {
    const idMaterial *receiver = nullptr;
    uint32_t eye = gpu::Absent;
    uint32_t ordinal = 0;
    uint32_t firstVertex = 0;
    uint32_t vertexCount = 0;
    uint32_t materialIndex = gpu::Absent;
    uint32_t stableMaterialId = 0;
    uint32_t triangleClass = 2u;
    uint32_t candidateFlags = 2u;
    bool isCutout = false;
    bool castsShadow = false;
    bool hasPrimaryUv = false;
    std::array<float, 6> primaryUvMatrix{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    const std::vector<uint32_t> *indices = nullptr;
  };

  std::vector<AdmittedSurface> opaqueSurfaces;
  std::vector<AdmittedSurface> cutoutSurfaces;
  std::deque<std::vector<uint32_t>> apertureIndices;
  opaqueSurfaces.reserve(bind.surfaces.size());

  bool anyCastingSurface = false;
  bool anyPrimaryUv = false;

  for (const auto &surf : bind.surfaces) {
    if (!surf.authoredShader || surf.localIndices.empty()) continue;
    const idMaterial *effective = R_RemapShaderBySkin(surf.authoredShader, key.skin, key.customShader);
    if (!effective || (key.reflectionOnly && effective->SuppressInSubview())) continue;

    if (IsScreenMarker(effective)) {
      const auto mesh = key.model->ReadCleanBindSurface(surf.ordinal).Geometry();
      if (mesh && mesh.Vertices() && mesh.Indices() && mesh.NumVerts()==4 && mesh.NumIndexes()==6) {
        SkinnedVariantEntry::GuiMarker marker{effective,effective->CleanMutationVersion(),surf.ordinal};
        std::copy_n(mesh.Vertices(),marker.vertices.size(),marker.vertices.begin());
        std::copy_n(mesh.Indices(),marker.indices.size(),marker.indices.begin());
        entry->guiMarkers.push_back(marker);
      }
      continue;
    }

    if (effective->Deform() == DFRM_EYEBALL) {
      SkinnedVariantEntry::Eye eye;
      std::vector<uint32_t> aperture;
      const auto mesh = key.model->ReadCleanBindSurface(surf.ordinal).Geometry();
      AdmittedSurface item;
      if (!PrepareSkinnedEye(*effective, mesh, bind.numJoints, surf.firstVertex, shading,
            outShading, eye, aperture, item.materialIndex, item.candidateFlags)) continue;
      item.ordinal = surf.ordinal;
      item.firstVertex = surf.firstVertex;
      item.vertexCount = surf.vertexCount;
      item.stableMaterialId = HashStableSkinnedSurface(worldEpoch_, bind.sourceKey, surf.ordinal, effective->GetName());
      item.triangleClass = 2u | gpu::CompiledFrontCutout;
      item.isCutout = true;
      item.eye = uint32_t(entry->eyes.size());
      entry->eyes.push_back(std::move(eye));
      item.indices = &apertureIndices.emplace_back(std::move(aperture));
      anyPrimaryUv = true;
      cutoutSurfaces.push_back(std::move(item));
      continue;
    }

    const ClassifiedSurfaceMaterial &cls = classifier.Classify(effective);
    const bool posedTranslucency = HasTransientInteraction(*effective) ||
        (cls.pureAdditiveEmitter && !effective->SurfaceCastsShadow() && effective->Deform() == DFRM_NONE);
    if (HasTransientCardDeform(*effective) || posedTranslucency) {
      const bool spawnsParticles = HasSurfaceParticleDeform(*effective);
      const auto mesh = key.model->ReadCleanBindSurface(surf.ordinal).Geometry();
      if (mesh && mesh.Vertices() && mesh.Indices() && mesh.NumVerts() > 0 &&
          mesh.NumVerts() <= 4096 && mesh.NumIndexes() > 0 &&
          ((spawnsParticles || posedTranslucency) ?
              mesh.NumIndexes()%3==0 && mesh.NumIndexes()<=4096*3 :
              mesh.NumVerts()<=256 && mesh.NumVerts()%4==0 && mesh.NumIndexes()==mesh.NumVerts()/4*6)) {
        entry->cards.push_back({effective,effective->CleanMutationVersion(),
            {mesh.Vertices(),mesh.Vertices()+mesh.NumVerts()},
            {mesh.Indices(),mesh.Indices()+mesh.NumIndexes()}});
      }
      if (!spawnsParticles) continue;
    }

    // Per-surface independent classification: NonDrawn, Sky, DeferredEffect are
    // omitted cleanly and NEVER veto valid Opaque/Cutout sibling surfaces.
    if (!cls.IsDrawableSolid()) {
      const auto filter = FindSkinnedOpticalFilter(*effective);
      const auto mesh = key.model->ReadCleanBindSurface(surf.ordinal).Geometry();
      std::vector<GlassPane> optical;
      if (filter.valid && mesh && mesh.NumIndexes() <= 384 &&
          AppendGlassPane(optical, surf.ordinal, mesh, filter, shading, outShading)) {
        auto &lens = entry->opticalFilters.emplace_back();
        lens.pane = std::move(optical.front());
        lens.influences.reserve(mesh.NumIndexes());
        for (int i = 0; i < mesh.NumIndexes(); ++i) {
          const auto &vertex = mesh.Vertices()[mesh.Indices()[i]];
          auto &influence = lens.influences.emplace_back();
          for (size_t k = 0; k < 4; ++k) {
            const bool validJoint = vertex.color[k] < bind.numJoints;
            influence.joints[k] = validJoint ? vertex.color[k] : 0;
            influence.weights[k] = validJoint ? vertex.color2[k] : 0;
          }
        }
        if (cvarSystem->GetCVarBool("r_cleanNativeCoverage"))
          common->Printf("PT skinned optical filter admitted: model=%s ordinal=%u material=%s\n",
              key.model->Name(), surf.ordinal, effective->GetName());
      }
      continue;
    }

    const bool useEntityTint = cls.emissiveEnabled && cls.emissiveDynamic;
    uint32_t materialIndex = gpu::Absent;
    bool animatedCoverage = false;
    // Unified MD5 BLAS geometry already exposes candidates, including its
    // nominally opaque section. Leave that section and its ordinal order intact.
    const auto knownDissolve = std::find_if(entry->dissolveSurfaces.begin(), entry->dissolveSurfaces.end(),
        [effective](const auto &surface) { return surface.material == effective; });
    if (knownDissolve != entry->dissolveSurfaces.end()) {
      materialIndex = knownDissolve->materialIndex;
      animatedCoverage = true;
    } else if (entry->dissolveSurfaces.size() < gpu::SkinnedDissolveBindingsPerSlot) {
      auto recipe = FindSkinnedDissolve(*effective, cls);
      if (recipe.image) {
        using Image = native_frontend::Image;
        const auto mask = shading.ResolveImage(recipe.image, Image::Usage::Emission, Image::Encoding::Rgba, outShading);
        if (mask.valid && mask.packedFormat == Image::PackedFormat::BC3 && mask.width && mask.height) {
          // The death image can differ in format and size from live coverage.
          // Keep the living response intact and bind the mask only while burning.
          recipe.mask = mask.bindlessIndex;
          if (recipe.image->GetDeclaredRepeat() == TR_CLAMP)
            recipe.inset = {0.5f / mask.width, 0.5f / mask.height};
          materialIndex = shading.ResolveAndEncodeSurface(cls, outShading, false, false, false,
                           nullptr, nullptr, false, false, false, false, true);
        }
        if (materialIndex != gpu::Absent) {
          animatedCoverage = true;
          entry->dissolveSurfaces.push_back({effective, recipe, materialIndex});
          if (cvarSystem->GetCVarBool("r_cleanNativeCoverage"))
            common->Printf("PT skinned dissolve admitted: model=%s ordinal=%u material=%s clamp=%d band=%d\n",
                key.model->Name(), surf.ordinal, effective->GetName(), recipe.image->GetDeclaredRepeat()==TR_CLAMP,
                recipe.coreCutoff!=recipe.bandCutoff);
        }
      }
    }
    if (!animatedCoverage) {
      materialIndex = shading.ResolveAndEncodeSurface(
          cls, outShading, true, false, false, nullptr, nullptr, useEntityTint);
    }
    if (materialIndex == gpu::Absent) continue;
    if (useEntityTint && !entry->usesEmitterTint && cls.emissiveStage >= 0) {
      entry->usesEmitterTint = true;
      entry->dynamicEmissiveMaterial = effective;
      entry->dynamicEmissiveStage = cls.emissiveStage;
      entry->dynamicEmissiveFallback = cls.emissiveColor;
    }

    const bool isCutout = (cls.surfaceClass == SurfaceClass::Cutout);
    // MD5 meshes do not duplicate reversed back-sides for ShouldCreateBackSides(),
    // so only genuinely front-sided single-sheet cutouts enable front-cutout culling.
    const bool frontCutout = isCutout && cls.frontCutout;
    const bool noEmitterShadow = !cls.castsShadow;
    const uint32_t candidateFlags = (isCutout || animatedCoverage ? 3u : 2u) |
        (animatedCoverage ? gpu::MaterialSkinnedDissolve : 0u) |
        (noEmitterShadow ? gpu::CandidateNoEmitterShadow : 0u);
    const uint32_t triangleClass = 2u | (frontCutout ? gpu::CompiledFrontCutout : 0u);

    AdmittedSurface item;
    item.ordinal = surf.ordinal;
    item.firstVertex = surf.firstVertex;
    item.vertexCount = surf.vertexCount;
    item.materialIndex = materialIndex;
    item.stableMaterialId = HashStableSkinnedSurface(worldEpoch_, bind.sourceKey, surf.ordinal, effective->GetName());
    item.receiver = effective;
    item.triangleClass = triangleClass;
    item.candidateFlags = candidateFlags;
    item.isCutout = isCutout;
    item.castsShadow = cls.castsShadow;
    item.hasPrimaryUv = cls.hasPrimaryUv;
    item.primaryUvMatrix = cls.primaryUvMatrix;
    item.indices = &surf.localIndices;

    anyCastingSurface |= cls.castsShadow;
    anyPrimaryUv |= cls.hasPrimaryUv;
    if (isCutout) cutoutSurfaces.push_back(std::move(item));
    else opaqueSurfaces.push_back(std::move(item));
  }

  if (opaqueSurfaces.empty() && cutoutSurfaces.empty()) {
    ++stats_.variantsEmpty;
    return entry;
  }

  // Order opaque surfaces first, cutout surfaces second so mixed models naturally
  // split into 2 hardware sections (section 0 opaque, section 1 cutout).
  std::vector<AdmittedSurface> ordered;
  ordered.reserve(opaqueSurfaces.size() + cutoutSurfaces.size());
  uint32_t opaqueIndexCount = 0;
  for (auto &s : opaqueSurfaces) {
    opaqueIndexCount += uint32_t(s.indices->size());
    ordered.push_back(std::move(s));
  }
  uint32_t cutoutIndexCount = 0;
  for (auto &s : cutoutSurfaces) {
    cutoutIndexCount += uint32_t(s.indices->size());
    ordered.push_back(std::move(s));
  }
  const uint32_t totalIndices = opaqueIndexCount + cutoutIndexCount;
  const uint32_t totalPrims = totalIndices / 3u;
  if (totalIndices == 0 || totalPrims == 0) {
    ++stats_.variantsEmpty;
    return entry;
  }

  std::vector<uint32_t> ordinalKey;
  ordinalKey.reserve(ordered.size());
  // A remap can turn a full bind surface into an aperture-only index slice.
  for (const auto &s : ordered) ordinalKey.push_back(s.ordinal | (s.eye != gpu::Absent ? 0x80000000u : 0u));

  uint32_t indexBase = 0;
  auto sliceKey = std::make_pair(bind.bindModelId, std::move(ordinalKey));
  auto sliceIt = indexSliceCache_.find(sliceKey);
  if (sliceIt != indexSliceCache_.end()) {
    indexBase = sliceIt->second.indexBase;
  } else {
    if (totalIndices > limits_.maxBindIndices - bindIndexHighwater_) {
      if (!warnedCapacity_) {
        warnedCapacity_ = true;
        common->Warning("UnifiedSkinnedCache bind index capacity reached (%u+%u/%u)",
                        bindIndexHighwater_, totalIndices, limits_.maxBindIndices);
      }
      ++stats_.variantsEmpty;
      return entry;
    }
    SkinnedIndexAppend idxAppend;
    idxAppend.indexBase = bindIndexHighwater_;
    idxAppend.indexCount = totalIndices;
    idxAppend.indices.reserve(totalIndices);
    for (const auto &s : ordered) {
      idxAppend.indices.insert(idxAppend.indices.end(), s.indices->begin(), s.indices->end());
    }
    indexBase = idxAppend.indexBase;
    bindIndexHighwater_ += totalIndices;
    indexSliceCache_.emplace(std::move(sliceKey), IndexSlice{indexBase, totalIndices});
    outIndexAppends.push_back(std::move(idxAppend));
    ++stats_.indexAppends;
    stats_.bindIndices = bindIndexHighwater_;
  }

  entry->variantId = nextVariantId_++;
  entry->bindModelId = bind.bindModelId;
  entry->hasDrawables = true;
  entry->allNonCasting = !anyCastingSurface;
  entry->bindVertexBase = bind.bindVertexBase;
  entry->totalVertices = bind.totalVertices;
  entry->indexBase = indexBase;
  entry->indexCount = totalIndices;
  entry->firstCutoutIndex = (opaqueIndexCount > 0 && cutoutIndexCount > 0) ? opaqueIndexCount : 0u;
  entry->primitiveCount = totalPrims;
  entry->uniformMaterial = ordered.front().materialIndex;
  entry->debugName = bind.debugName;

  if (!anyPrimaryUv) {
    SkinnedDispatchSpan span;
    span.localVertexOffset = 0;
    span.vertexCount = bind.totalVertices;
    span.hasPrimaryUv = false;
    entry->dispatchSpans.push_back(span);
  } else {
    entry->dispatchSpans.reserve(ordered.size());
    for (const auto &s : ordered) {
      SkinnedDispatchSpan span;
      span.localVertexOffset = s.firstVertex;
      span.vertexCount = s.vertexCount;
      span.eye = s.eye;
      span.hasPrimaryUv = s.hasPrimaryUv;
      span.primaryUvMatrix = s.primaryUvMatrix;
      entry->dispatchSpans.push_back(span);
    }
  }

  entry->triangles.primaryFacts.reserve(totalPrims);
  entry->triangles.candidatePolicies.reserve(totalPrims);
  entry->triangles.routeTriangles.reserve(size_t(totalPrims) * 9u);

  std::vector<gpu::DecalReceiverRange> eyeReceivers;
  uint32_t localPrim = 0;
  for (const auto &s : ordered) {
    const uint32_t surfPrims = uint32_t(s.indices->size() / 3u);
    const auto fans = (s.candidateFlags & (1u | gpu::CandidateNoEmitterShadow)) == 0
        ? SkinnedFanMasks(*s.indices, s.firstVertex, s.vertexCount) : std::vector<uint32_t>{};
    if (const auto *shader = s.receiver) {
      const gpu::DecalReceiverRange range{s.ordinal, localPrim, surfPrims, shader->CleanMutationVersion(), shader};
      // noOverlays forbids projected wounds. An authored eyeball is part of
      // this skin and still needs its own opaque backing, including in mirrors.
      if (shader->AllowOverlays()) entry->overlayReceivers.push_back(range);
      if (!entry->eyes.empty() && !s.isCutout && shader->Coverage() == MC_OPAQUE)
        eyeReceivers.push_back(range);
    }
    for (uint32_t t = 0; t < surfPrims; ++t, ++localPrim) {
      entry->triangles.primaryFacts.push_back({s.materialIndex, s.stableMaterialId, s.triangleClass, localPrim});
      entry->triangles.candidatePolicies.push_back({s.materialIndex, s.triangleClass | (fans.empty() ? 0u : fans[t]),
                                          s.candidateFlags, localPrim});
      entry->triangles.routeTriangles.push_back(localPrim);
      entry->triangles.routeTriangles.push_back(UINT32_MAX);
      entry->triangles.routeTriangles.push_back(s.stableMaterialId);
      entry->triangles.routeTriangles.push_back(s.materialIndex);
      entry->triangles.routeTriangles.push_back(s.triangleClass);
      entry->triangles.routeTriangles.push_back(0u);
      entry->triangles.routeTriangles.push_back(0u);
      entry->triangles.routeTriangles.push_back(0u);
      entry->triangles.routeTriangles.push_back(0u);
    }
  }

  // Cold only. Aperture and sclera are independently triangulated and
  // skinned. Retain a bounded set of nearby, opaque receivers from
  // this exact remapped variant. The current pose must still prove support.
  for (auto &eye : entry->eyes) {
    idBounds bounds;
    bounds.Clear();
    for (const auto &v : eye.aperture) bounds.AddPoint(v.xyz);
    bounds.ExpandSelf(.125f);
    constexpr size_t maxNearby=decal_geometry::MaxPosedEyeCandidates;
    for (const auto &range : eyeReceivers) {
      if (range.first+range.count>opaqueIndexCount/3) continue;
      const auto mesh=key.model->ReadCleanBindSurface(int(range.ordinal)).Geometry();
      if (!mesh || !mesh.Vertices() || !mesh.Indices() || mesh.NumIndexes()!=int(3*range.count)) continue;
      for (uint32_t t=0;t<range.count;++t) {
        const auto *indices=mesh.Indices()+3*t;
        if (unsigned(indices[0])>=unsigned(mesh.NumVerts()) || unsigned(indices[1])>=unsigned(mesh.NumVerts()) ||
            unsigned(indices[2])>=unsigned(mesh.NumVerts())) continue;
        idBounds face;
        face.Clear();
        for (int k=0;k<3;++k) face.AddPoint(mesh.Vertices()[indices[k]].xyz);
        if (!bounds.IntersectsBounds(face)) continue;
        eye.nearby.push_back({range.first+t,range.ordinal,
            {mesh.Vertices()[indices[0]],mesh.Vertices()[indices[1]],mesh.Vertices()[indices[2]]}});
        if (eye.nearby.size()>maxNearby) break;
      }
      if (eye.nearby.size()>maxNearby) { eye.nearby.clear(); break; }
    }
    if (eye.nearby.empty()) continue;
    using namespace decal_geometry;
    const auto triangle=[](const std::array<idDrawVert,3> &corners) {
      Triangle face;
      for (int i=0;i<3;++i) {
        const auto &p=corners[i].xyz;
        face[i]={p.x,p.y,p.z};
      }
      return face;
    };
    std::vector<EyeReceiver> receivers;
    receivers.reserve(eye.nearby.size());
    for (const auto &candidate : eye.nearby) {
      Chart chart;
      if (Chart::FromTriangle(triangle(candidate.vertices),chart))
        receivers.push_back({candidate.primitive,candidate.ordinal,chart});
    }
    EyeSupport bindSupport;
    bool valid=true;
    for (const auto &corners : eye.faces) {
      const auto face=triangle(corners);
      Chart chart;
      if (!Chart::FromTriangle(face,chart)) { valid=false; break; }
      bindSupport.Observe(face,chart,receivers);
    }
    if (valid) eye.bindSurface=bindSupport.Resolve();
    if (cvarSystem->GetCVarBool("r_cleanNativeCoverage"))
      common->Printf("PT iris bind: model=%s material=%s backing=%u nearby=%u reflectionOnly=%d\n",
          key.model->Name(), eye.material->GetName(), eye.bindSurface, unsigned(eye.nearby.size()), key.reflectionOnly);
  }

  ++stats_.variantsDrawable;
  return entry;
}

// -----------------------------------------------------------------------------
// SparseSkinnedEntityTable
// -----------------------------------------------------------------------------

void SparseSkinnedEntityTable::Initialize(uint64_t worldEpoch,
                                          uint32_t maxSlots,
                                          uint32_t maxOutputVertices,
                                          uint32_t retirementDelayFrames) {
  Reset();
  worldEpoch_ = worldEpoch;
  maxSlots_ = maxSlots;
  maxOutputVertices_ = maxOutputVertices;
  retirementDelay_ = std::max(1u, retirementDelayFrames);
  freeSlots_.reserve(maxSlots);
}

void SparseSkinnedEntityTable::Reset() {
  worldEpoch_ = 0;
  maxSlots_ = 0;
  maxOutputVertices_ = 0;
  retirementDelay_ = 4;
  frameCounter_ = 0;
  lastJointCount_ = 0;
  revision_ = 0;
  nextGeneration_ = 1;
  activeCount_ = 0;
  peakActiveCount_ = 0;
  outputHighwater_ = 0;
  peakOutputHighwater_ = 0;
  dirtyObservations_ = 0;
  slotsRetired_ = 0;
  warnedSlotsFull_ = false;
  warnedOutputFull_ = false;
  warnedTrianglesFull_ = false;
  entities_.clear();
  liveHandles_.clear();
  pendingDeactivations_.clear();
  freeSlots_.clear();
  nextFreshSlot_ = 0;
  freeOutputBlocks_.clear();
  nextFreshOutputVertex_ = 0;
  retiredQueue_.clear();
}

bool SparseSkinnedEntityTable::IsSkinnedCandidate(const renderEntity_s &parms) {
  if (!parms.hModel) return false;
  if (!parms.joints || parms.numJoints <= 0) return false;
  if (parms.modelDepthHack) return false;
  if (parms.xrayIndex != 0 && parms.xrayIndex != 1) return false;
  const idRenderModel *model = parms.hModel;
  if (model->IsDynamicModel() != DM_CACHED ||
      !NativeMd5Model(model) ||
      model->IsDefaultModel() ||
      !const_cast<idRenderModel *>(model)->IsLoaded()) {
    return false;
  }
  if (parms.numJoints != model->NumJoints()) return false;
  return true;
}

void SparseSkinnedEntityTable::AddLiveHandle(uint32_t handle) {
  auto &rec = entities_[handle];
  if (rec.liveListPos != gpu::Absent) return;
  rec.liveListPos = uint32_t(liveHandles_.size());
  liveHandles_.push_back(handle);
}

void SparseSkinnedEntityTable::RemoveLiveHandle(uint32_t handle) {
  auto &rec = entities_[handle];
  if (rec.liveListPos == gpu::Absent) return;
  const uint32_t pos = rec.liveListPos;
  const uint32_t lastHandle = liveHandles_.back();
  liveHandles_[pos] = lastHandle;
  entities_[lastHandle].liveListPos = pos;
  liveHandles_.pop_back();
  rec.liveListPos = gpu::Absent;
}

uint32_t SparseSkinnedEntityTable::AllocateSlot() {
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

uint32_t SparseSkinnedEntityTable::AllocateOutputRange(uint32_t vertexCount, uint32_t &outAllocatedCount) {
  const uint32_t aligned = AlignVertexBlock(vertexCount);
  if (aligned == 0) {
    outAllocatedCount = 0;
    return gpu::Absent;
  }
  // Best-fit over coalesced free blocks to minimize fragmentation.
  size_t bestIdx = SIZE_MAX;
  uint32_t bestSize = UINT32_MAX;
  for (size_t i = 0; i < freeOutputBlocks_.size(); ++i) {
    const auto &blk = freeOutputBlocks_[i];
    if (blk.count >= aligned && blk.count < bestSize) {
      bestSize = blk.count;
      bestIdx = i;
      if (bestSize == aligned) break;
    }
  }
  if (bestIdx != SIZE_MAX) {
    const uint32_t offset = freeOutputBlocks_[bestIdx].offset;
    if (freeOutputBlocks_[bestIdx].count == aligned) {
      freeOutputBlocks_.erase(freeOutputBlocks_.begin() + ptrdiff_t(bestIdx));
    } else {
      freeOutputBlocks_[bestIdx].offset += aligned;
      freeOutputBlocks_[bestIdx].count -= aligned;
    }
    outAllocatedCount = aligned;
    RecomputeOutputHighwater();
    return offset;
  }
  if (aligned <= maxOutputVertices_ - nextFreshOutputVertex_) {
    const uint32_t offset = nextFreshOutputVertex_;
    nextFreshOutputVertex_ += aligned;
    outAllocatedCount = aligned;
    RecomputeOutputHighwater();
    return offset;
  }
  outAllocatedCount = 0;
  return gpu::Absent;
}

void SparseSkinnedEntityTable::ReturnOutputRange(uint32_t offset, uint32_t count) {
  if (offset == gpu::Absent || count == 0) return;
  auto it = std::lower_bound(freeOutputBlocks_.begin(), freeOutputBlocks_.end(), offset,
                             [](const OutputBlock &b, uint32_t off) { return b.offset < off; });
  it = freeOutputBlocks_.insert(it, OutputBlock{offset, count});
  // Coalesce with next block.
  if (it + 1 != freeOutputBlocks_.end() && it->offset + it->count == (it + 1)->offset) {
    it->count += (it + 1)->count;
    freeOutputBlocks_.erase(it + 1);
  }
  // Coalesce with previous block.
  if (it != freeOutputBlocks_.begin()) {
    auto prev = it - 1;
    if (prev->offset + prev->count == it->offset) {
      prev->count += it->count;
      freeOutputBlocks_.erase(it);
      it = prev;
    }
  }
  // Trim trailing free block against highwater bump pointer.
  if (!freeOutputBlocks_.empty()) {
    auto &tail = freeOutputBlocks_.back();
    if (tail.offset + tail.count == nextFreshOutputVertex_) {
      nextFreshOutputVertex_ = tail.offset;
      freeOutputBlocks_.pop_back();
    }
  }
  RecomputeOutputHighwater();
}

void SparseSkinnedEntityTable::RecomputeOutputHighwater() {
  outputHighwater_ = nextFreshOutputVertex_;
  peakOutputHighwater_ = std::max(peakOutputHighwater_, outputHighwater_);
}

void SparseSkinnedEntityTable::QueueRetire(uint32_t slotIndex, uint32_t outputOffset, uint32_t outputCount) {
  if (slotIndex == gpu::Absent && outputOffset == gpu::Absent) return;
  retiredQueue_.push_back({frameCounter_ + retirementDelay_, slotIndex, outputOffset, outputCount});
  ++slotsRetired_;
}

void SparseSkinnedEntityTable::RetireCompleted(uint64_t completedFrameIndex) {
  while (!retiredQueue_.empty() && retiredQueue_.front().retireAfterFrame <= completedFrameIndex) {
    const auto item = retiredQueue_.front();
    retiredQueue_.pop_front();
    if (item.slotIndex != gpu::Absent) {
      freeSlots_.push_back(item.slotIndex);
    }
    if (item.outputOffset != gpu::Absent && item.outputCount > 0) {
      ReturnOutputRange(item.outputOffset, item.outputCount);
    }
  }
}

void SparseSkinnedEntityTable::DeactivateRecord(EntityRecord &rec, std::vector<uint32_t> &deactivatedSlots) {
  if (rec.slotIndex != gpu::Absent) {
    if (rec.publishedActive) {
      deactivatedSlots.push_back(rec.slotIndex);
    }
    QueueRetire(rec.slotIndex, rec.outputOffset, rec.outputCount);
    rec.slotIndex = gpu::Absent;
    rec.outputOffset = gpu::Absent;
    rec.outputCount = 0;
    if (activeCount_ > 0) --activeCount_;
  }
  rec.publishedActive = false;
  rec.publishedVariantId = gpu::Absent;
  rec.publishedGeneration = 0;
  rec.publishedOutputBase = gpu::Absent;
  rec.publishedJoints.clear();
}

void SparseSkinnedEntityTable::ObserveEntity(int entityHandle, const idRenderEntityLocal *def) {
  if (!worldEpoch_ || entityHandle < 0) return;
  const uint32_t handle = uint32_t(entityHandle);

  if (!def) {
    if (handle >= entities_.size()) return;
    auto &rec = entities_[handle];
    if (!rec.live && rec.slotIndex == gpu::Absent) return;
    rec.live = false;
    rec.generation = 0;
    RemoveLiveHandle(handle);
    DeactivateRecord(rec, pendingDeactivations_);
    ++dirtyObservations_;
    return;
  }

  const renderEntity_t &parms = def->ReadCleanParms();
  if (!IsSkinnedCandidate(parms)) {
    if (handle < entities_.size()) {
      auto &rec = entities_[handle];
      if (rec.live || rec.slotIndex != gpu::Absent) {
        rec.live = false;
        rec.generation = 0;
        RemoveLiveHandle(handle);
        DeactivateRecord(rec, pendingDeactivations_);
        ++dirtyObservations_;
      }
    }
    return;
  }

  if (handle >= entities_.size()) {
    entities_.resize(size_t(handle) + 1);
  }
  auto &rec = entities_[handle];
  if (!rec.live) {
    rec.live = true;
    rec.generation = nextGeneration_++;
    AddLiveHandle(handle);
  }
  ++dirtyObservations_;
}

void SparseSkinnedEntityTable::PrimeFromWorld(const idRenderWorldLocal &world) {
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

std::shared_ptr<const UnifiedSkinnedFrameUpdate> SparseSkinnedEntityTable::BuildFrameUpdate(
    const idRenderWorldLocal &world,
    const renderView_s &view,
    SkinnedModelCache &cache,
    UnifiedShadingCache &shading,
    UnifiedShadingAppend &outShading,
    bool viewerReflections) {
  ++frameCounter_;
  RetireCompleted(frameCounter_);

  auto update = std::make_shared<UnifiedSkinnedFrameUpdate>();
  update->frameIndex = frameCounter_;
  update->deactivatedSlots.swap(pendingDeactivations_);

  const auto &limits = cache.Limits();
  // Each frame owns both pose streams. Use only the previous count as
  // a sizing hint to avoid repeatedly moving both joint arrays as actors
  // append. Never carry over transforms or change admission on growth.
  const size_t expected = std::min<size_t>(limits.maxJoints, lastJointCount_);
  update->currentJoints.reserve(expected);
  update->previousJoints.reserve(expected);

  uint32_t totalDispatches = 0;

  // Aligned scratch for SIMD TransformJoints inside idRenderModelMD5::CleanSkinMatrices.
  static constexpr uint32_t kStackJoints = 256;
  alignas(16) idJointMat stackJoints[kStackJoints];
  std::vector<gpu::Affine> heapJoints;

  const int local = viewerReflections ? gameLocal.GetLocalClientNum() : -1;
  const auto *viewer = local >= 0 && local < MAX_GENTITIES && view.viewID == local + 1
      ? gameLocal.entities[local] : nullptr;

  // Iterate ONLY live skinned entity handles (O(live skinned), zero static area walks).
  for (size_t idx = 0; idx < liveHandles_.size(); ++idx) {
    const uint32_t handle = liveHandles_[idx];
    auto &rec = entities_[handle];
    const idRenderEntityLocal *def = world.ReadCleanEntityDef(int(handle));
    if (!def) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    const renderEntity_t &initialParms = def->ReadCleanParms();
    if (!IsSkinnedCandidate(initialParms)) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    // The first-person body is an exception only for reflected visibility.
    if (initialParms.allowSurfaceInViewID != 0 && initialParms.allowSurfaceInViewID != view.viewID) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }
    const bool reflectionOnly = initialParms.suppressSurfaceInViewID != 0 &&
        initialParms.suppressSurfaceInViewID == view.viewID;
    if (reflectionOnly && !ViewerWorldPose(world, initialParms, int(handle), viewer)) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    // Evaluate entity animation callback so parms.joints reflects view.time[timeGroup].
    if (initialParms.callback == idEntity::ModelCallback) {
      if (gameLocal.inCinematic && gameLocal.skipCinematic) {
        DeactivateRecord(rec, update->deactivatedSlots);
        continue;
      }
      const int entNum = initialParms.entityNum;
      if (entNum < 0 || entNum >= MAX_GENTITIES || !gameLocal.entities[entNum]) {
        DeactivateRecord(rec, update->deactivatedSlots);
        continue;
      }
      idEntity::ModelCallbackReadOnly(&initialParms, &view);
    } else if (initialParms.callback != nullptr) {
      // Unknown custom model callback; skip cleanly.
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    // Re-read definition after callback in case model/joints/skin changed.
    def = world.ReadCleanEntityDef(int(handle));
    if (!def) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }
    const renderEntity_t &parms = def->ReadCleanParms();
    if (!IsSkinnedCandidate(parms) ||
        (parms.allowSurfaceInViewID && parms.allowSurfaceInViewID != view.viewID) ||
        reflectionOnly != (parms.suppressSurfaceInViewID != 0 && parms.suppressSurfaceInViewID == view.viewID) ||
        (reflectionOnly && !ViewerWorldPose(world, parms, int(handle), viewer))) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    gpu::Affine affine{};
    if (!ExtractSkinnedAffine(parms, affine)) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    const auto *model = static_cast<const idRenderModelMD5 *>(parms.hModel);
    auto *mutableModel = const_cast<idRenderModelMD5 *>(model);
    if (!mutableModel->EnsureCleanBindSurfaces()) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    const SkinnedVariantKey variantKey{
        model,
        model->CompletedCleanSourceKey(),
        parms.customSkin,
        parms.customShader,
        parms.customSkin ? parms.customSkin->CleanMutationVersion() : 0u,
        parms.customShader ? parms.customShader->CleanMutationVersion() : 0u,
        reflectionOnly,
    };

    auto variant = cache.GetOrBuildVariant(
        variantKey, shading, update->bindAppends, update->indexAppends, outShading);
    if (!variant || (!variant->hasDrawables && variant->cards.empty())) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    const uint32_t jointCount = uint32_t(parms.numJoints);
    const uint32_t paddedJoints = uint32_t(SIMD_ROUND_JOINTS(int(jointCount)));
    if (paddedJoints > limits.maxJoints - uint32_t(update->currentJoints.size()) ||
        uint32_t(variant->dispatchSpans.size()) > limits.maxDispatches - totalDispatches) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    uint32_t metadataBase = 0;
    if (!update->triangles.Plan(&variant->triangles, variant->primitiveCount,
                                limits.maxActiveTriangles, limits.maxMetadataTriangles, metadataBase)) {
      if (!warnedTrianglesFull_) {
        warnedTrianglesFull_ = true;
        common->Warning("MD5 triangle capacity reached: active %u/%u, metadata %u/%u, requested %u",
                        update->triangles.instanceTriangles, limits.maxActiveTriangles,
                        update->triangles.extent, limits.maxMetadataTriangles, variant->primitiveCount);
      }
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    // Compute final skinning matrices (current * inverseBind).
    idJointMat *dstJoints = nullptr;
    if (paddedJoints <= kStackJoints) {
      dstJoints = stackJoints;
    } else {
      heapJoints.resize(paddedJoints);
      dstJoints = reinterpret_cast<idJointMat *>(heapJoints.data());
    }
    if (!model->CleanSkinMatrices(parms.joints, int(jointCount), dstJoints)) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    static_assert(sizeof(gpu::Affine) == sizeof(idJointMat), "gpu::Affine matches idJointMat");
    const auto *computedAffines = reinterpret_cast<const gpu::Affine *>(dstJoints);
    bool finiteJoints = true;
    for (uint32_t j = 0; j < paddedJoints && finiteJoints; ++j) {
      for (const float *row : {computedAffines[j].row0, computedAffines[j].row1, computedAffines[j].row2}) {
        for (int k = 0; k < 4; ++k) {
          if (!std::isfinite(row[k])) {
            finiteJoints = false;
            break;
          }
        }
      }
    }
    if (!finiteJoints) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    const bool isViewmodel = (parms.weaponDepthHack != 0);
    if (isViewmodel) {
      const float zNear = r_znear.GetFloat() * (view.cramZNear ? 0.25f : 1.0f);
      if (std::isfinite(zNear) && zNear > 0.0f) update->viewmodelNearPlane = zNear;
    }

    if (!reflectionOnly && !variant->cards.empty() &&
        paddedJoints <= limits.maxJoints - uint32_t(update->cardJoints.size())) {
      const auto offset = uint32_t(update->cardJoints.size());
      update->cardJoints.insert(update->cardJoints.end(), computedAffines, computedAffines + paddedJoints);
      update->cardPoses.push_back({variant, handle, offset, jointCount, affine, isViewmodel});
    }
    if (!variant->hasDrawables) {
      DeactivateRecord(rec, update->deactivatedSlots);
      continue;
    }

    // Allocate or reallocate slot / output vertex block if needed.
    const uint32_t neededOutputAligned = AlignVertexBlock(variant->totalVertices);
    if (rec.slotIndex != gpu::Absent && rec.outputCount != neededOutputAligned) {
      // Bind mesh vertex count changed (e.g. weapon switch on the same entity handle):
      // retire the old slot/output range cleanly and allocate fresh ones.
      DeactivateRecord(rec, update->deactivatedSlots);
      rec.generation = nextGeneration_++;
    }
    if (rec.slotIndex == gpu::Absent) {
      const uint32_t newSlot = AllocateSlot();
      if (newSlot == gpu::Absent) {
        if (!warnedSlotsFull_) {
          warnedSlotsFull_ = true;
          common->Warning("SparseSkinnedEntityTable slot capacity reached (%u slots)", maxSlots_);
        }
        continue;
      }
      uint32_t allocCount = 0;
      const uint32_t newOutput = AllocateOutputRange(variant->totalVertices, allocCount);
      if (newOutput == gpu::Absent) {
        freeSlots_.push_back(newSlot);
        if (!warnedOutputFull_) {
          warnedOutputFull_ = true;
          common->Warning("SparseSkinnedEntityTable output vertex arena full (%u/%u)",
                          outputHighwater_, maxOutputVertices_);
        }
        continue;
      }
      rec.slotIndex = newSlot;
      rec.outputOffset = newOutput;
      rec.outputCount = allocCount;
      ++activeCount_;
      peakActiveCount_ = std::max(peakActiveCount_, activeCount_);
    }

    const bool castsShadow = !parms.noShadow &&
                             !(parms.suppressShadowInViewID && parms.suppressShadowInViewID == view.viewID) &&
                             !parms.suppressShadowInLightID &&
                             !variant->allNonCasting;
    const uint8_t mask = reflectionOnly ? SkinnedRayMaskViewer :
        ComputeSkinnedVisibilityMask(isViewmodel, castsShadow, parms.noSelfShadow);

    // Reset temporal continuity ONLY for this instance on spawn, model change, or skin/variant change.
    const bool continuous = rec.publishedActive &&
                            rec.publishedGeneration == rec.generation &&
                            rec.publishedVariantId == variant->variantId &&
                            rec.publishedOutputBase == rec.outputOffset &&
                            rec.publishedJoints.size() == paddedJoints;

    const uint32_t jointOffset = uint32_t(update->currentJoints.size());
    update->currentJoints.insert(update->currentJoints.end(), computedAffines, computedAffines + paddedJoints);
    if (continuous) {
      update->previousJoints.insert(update->previousJoints.end(),
                                    rec.publishedJoints.begin(), rec.publishedJoints.end());
    } else {
      update->previousJoints.insert(update->previousJoints.end(), computedAffines, computedAffines + paddedJoints);
    }

    ActiveSkinnedSlot active;
    active.slotIndex = rec.slotIndex;
    active.entityHandle = handle;
    active.generation = rec.generation;
    active.outputVertexBase = rec.outputOffset;
    active.outputVertexCount = variant->totalVertices;
    active.currentJointOffset = jointOffset;
    active.previousJointOffset = continuous ? jointOffset : gpu::Absent;
    active.jointCount = paddedJoints;
    active.visibilityMask = mask;
    active.isViewmodel = isViewmodel;
    active.continuous = continuous;
    active.currentTransform = affine;
    active.previousTransform = continuous ? rec.publishedTransform : affine;
    if (variant->usesEmitterTint && variant->dynamicEmissiveMaterial && variant->dynamicEmissiveStage >= 0) {
      const int tg = (parms.timeGroup >= 0 && parms.timeGroup < 2) ? parms.timeGroup : 0;
      const float timeSec = float(view.time[tg]) * 0.001f;
      std::array<float, 3> rgb{};
      if (EvaluateEmissiveStageRgb(variant->dynamicEmissiveMaterial, variant->dynamicEmissiveStage,
                                   parms.shaderParms, view.shaderParms, timeSec,
                                   parms.referenceSound, rgb)) {
        active.emitterTint = rgb;
      } else {
        active.emitterTint = variant->dynamicEmissiveFallback;
      }
    }
    if (!variant->dissolveSurfaces.empty() &&
        r_offsetFactor.GetFloat() == 0.0f && r_offsetUnits.GetFloat() <= -1.0f) {
      const int tg = (parms.timeGroup >= 0 && parms.timeGroup < 2) ? parms.timeGroup : 0;
      const float timeSec = float(view.time[tg]) * 0.001f;
      for (const auto &surface : variant->dissolveSurfaces) {
        gpu::RigidConditionalEmission row;
        if (EvaluateSkinnedDissolve(*surface.material, surface.recipe, parms.shaderParms,
                                  view.shaderParms, timeSec, parms.referenceShader,
                                  parms.referenceSound, row)) {
          row.materialIndex = surface.materialIndex;
          active.dissolveRows.push_back(row);
        }
      }
    }
    if (!variant->eyes.empty()) {
      const int tg = (parms.timeGroup >= 0 && parms.timeGroup < 2) ? parms.timeGroup : 0;
      active.eyePlanes.reserve(variant->eyes.size());
      active.eyeOnReceiver.resize(variant->eyes.size());
      if (!isViewmodel) update->eyeSlots.push_back(uint32_t(update->activeSlots.size()));
      for (const auto &eye : variant->eyes) {
        active.eyePlanes.push_back(PoseEyePlanes(eye, dstJoints, parms, view, float(view.time[tg]) * 0.001f));
      }
    }
    active.metadataBase = metadataBase;
    active.variant = variant;
    if (def->overlays && !isViewmodel && !reflectionOnly && !variant->overlayReceivers.empty())
      update->overlaySlots.push_back(uint32_t(update->activeSlots.size()));
    update->activeSlots.push_back(std::move(active));

    // Alias the existing immutable cache owner. No new allocation or geometry copy.
    update->triangles.Include({variant, &variant->triangles}, metadataBase, variant->primitiveCount);
    totalDispatches += uint32_t(variant->dispatchSpans.size());

    rec.publishedActive = true;
    rec.publishedVariantId = variant->variantId;
    rec.publishedGeneration = rec.generation;
    rec.publishedOutputBase = rec.outputOffset;
    rec.publishedTransform = affine;
    rec.publishedJoints.assign(computedAffines, computedAffines + paddedJoints);
  }

  if (!update->bindAppends.empty() || !update->indexAppends.empty() ||
      !update->activeSlots.empty() || !update->deactivatedSlots.empty()) {
    ++revision_;
  }
  update->revision = revision_;
  update->bindVertexHighwater = cache.BindVertexHighwater();
  update->bindIndexHighwater = cache.BindIndexHighwater();
  update->outputVertexHighwater = outputHighwater_;
  update->activeDispatchCount = totalDispatches;
  lastJointCount_ = uint32_t(update->currentJoints.size());
  return update;
}

} // namespace renderer_clean
