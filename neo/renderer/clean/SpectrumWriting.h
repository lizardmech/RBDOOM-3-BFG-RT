// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GpuContract.h"
#include "NativeSurfaceView.h"

#include <memory>
#include <vector>

class idMaterial;
class idRenderEntityLocal;
class idRenderModel;

namespace renderer_clean {

struct SpectrumVertex {
  std::array<float, 3> position, normal;
  std::array<float, 2> uv;
  uint32_t color;
};
static_assert(sizeof(SpectrumVertex) == 36);

// Membership is deliberately separate from ray-scene geometry. Native
// front/back copies are disjoint proposals, with each half-space accepted
// only by the corresponding side in the sampler.
struct SpectrumSpillTriangle {
  std::array<float, 3> position0;
  float cumulativeArea;
  std::array<float, 3> position1;
  uint32_t color0;
  std::array<float, 3> position2;
  uint32_t color1;
  std::array<float, 3> normal0;
  uint32_t color2;
  std::array<float, 3> normal1;
  float uv2x;
  std::array<float, 3> normal2;
  float uv2y;
  std::array<float, 2> uv0, uv1;
};
static_assert(sizeof(SpectrumSpillTriangle) == gpu::SpectrumSpillTriangleRows * sizeof(gpu::Uint4));

struct SpectrumMesh {
  const idMaterial *material = nullptr;
  uint64_t revision = 0;
  std::array<float, 3> mins{}, maxs{};
  std::vector<SpectrumVertex> vertices;
  std::vector<uint16_t> indices;
  std::vector<SpectrumSpillTriangle> spillTriangles;
};
using SpectrumMeshes = std::vector<std::shared_ptr<const SpectrumMesh>>;

struct SpectrumArea {
  const idRenderEntityLocal *owner = nullptr;
  const idRenderModel *model = nullptr;
  SpectrumMeshes meshes;
};

// Mirrors the constant data in SpectrumWriting.slang.
struct SpectrumLightBinding {
  std::array<float, 4> s, t, falloff, projectedS, projectedT;
  std::array<float, 4> origin, rgb;
  std::array<uint32_t, 4> images;
};
struct SpectrumLight {
  SpectrumLightBinding binding;
  std::array<float, 3> mins, maxs;
  int spectrum;
  bool specular;
};

struct SpectrumLobe {
  std::array<float, 4> s{1,0,0,0}, t{0,1,0,0}, rgb{};
  std::array<uint32_t, 4> image{gpu::Absent,0,0,0};
};
struct SpectrumDraw {
  std::shared_ptr<const SpectrumMesh> mesh;
  gpu::Affine transform;
  SpectrumLobe diffuse, specular;
  uint32_t light, cull;
};
struct SpectrumFrame {
  static constexpr uint32_t MaxLights = gpu::SpectrumSpillMaxLights, MaxDraws = gpu::SpectrumSpillMaxDraws;
  static constexpr uint32_t MaxIndices = 65536;
  std::vector<SpectrumDraw> draws;
  std::vector<gpu::Uint4> spillRows;
};

std::shared_ptr<const SpectrumMesh> CaptureSpectrumMesh(const idMaterial &, NativeTriangleView);

} // namespace renderer_clean
