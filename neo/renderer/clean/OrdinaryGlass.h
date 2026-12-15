// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GpuContract.h"
#include "MaterialSurfaceClassifier.h"
#include "NativeSurfaceView.h"
#include "UnifiedShadingCache.h"

class idRenderEntityLocal;

namespace renderer_clean {

struct GlassVertex {
  std::array<float, 3> position;
  std::array<float, 2> uv;
  std::array<float, 3> normal;
  std::array<float, 3> tangent;
  float handedness;
};

struct GlassPane {
  uint32_t ordinal = 0;
  uint32_t receiverMaterial = 0;
  uint32_t mask = gpu::Absent, normal = gpu::Absent, filter = gpu::Absent;
  uint32_t flags = 0;
  uint32_t artwork = gpu::Absent;
  std::array<float, 6> maskUv{}, normalUv{}, filterUv{}, artworkUv{};
  float alphaCutoff = 0, alphaScale = 1;
  std::array<float, 3> min{}, max{};
  std::vector<GlassVertex> vertices;
};

struct SkinnedGlassPane {
  GlassPane pane;
  struct Influence {
    std::array<uint8_t, 4> joints, weights;
  };
  std::vector<Influence> influences;
};

struct GlassOwner {
  uint64_t generation = 0;
  gpu::Affine transform{};
  std::shared_ptr<const std::vector<GlassPane>> panes;
  const idRenderEntityLocal *areaOwner = nullptr;
  const idRenderModel *areaModel = nullptr;
};

using GlassOwners = std::map<uint32_t, GlassOwner>;

bool AppendGlassPane(std::vector<GlassPane> &panes, uint32_t ordinal,
    NativeTriangleView mesh, const OrdinaryGlassStages &stages,
    UnifiedShadingCache &cache, UnifiedShadingAppend &shading);

} // namespace renderer_clean
