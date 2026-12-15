// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "SpectrumWriting.h"

#include <array>
#include <cstdint>
#include <vector>

namespace renderer_clean {

struct TransientCardVertex {
  std::array<float,3> position;
  std::array<float,2> uv;
  std::array<float,4> color;
  std::array<float,3> normal, tangent;
  float handedness;
  std::array<float,2> bumpUv;
};

struct TransientCardDraw {
  uint32_t firstVertex, vertexCount, image, flags;
  float sort, depth, depthHack, alphaTest, stageAlpha;
  uint32_t bumpImage = UINT32_MAX, bumpAddress = 0;
  std::array<float,4> bumpS{1,0,0,0}, bumpT{0,1,0,0};
};

struct TransientCardFrame {
  static constexpr uint32_t DrawLimit = 1024;
  // Mesh stages expand every indexed triangle. They must not consume the
  // upload space for all later particle snapshots before generation starts.
  static constexpr uint32_t MeshVertexLimit = DrawLimit * 6;
  static constexpr uint32_t ParticleQuadLimit = 4 * DrawLimit;
  static constexpr uint32_t ParticleVertexLimit = ParticleQuadLimit * 6;
  static constexpr uint32_t VertexLimit = MeshVertexLimit + ParticleVertexLimit;
  size_t particleVertices = 0;
  // Matched to TransientCards.slang.
  enum Flags : uint32_t {
    Alpha = 1, Repeat = 2, Front = 8, Back = 16, Weapon = 32, AlphaAdd = 64, AlphaTest = 128, BlackBorder = 256,
    InverseRgb = 512, WriteMaskAlpha = 1024, DstAlphaAdd = 2048, PreserveAlpha = 4096,
    Extended = 8192, LitDiffuse = 16384, LitSpecular = 32768, DiffuseYCoCg = 65536
  };
  static constexpr uint32_t CalibratedEmission = 1u << 17; // Consumed by the CPU draw setup.

  float nativeNear = 0.f;
  std::vector<TransientCardVertex> vertices;
  std::vector<TransientCardDraw> draws;
  std::vector<SpectrumLight> lights; // Native projected point-light records, local to this compositor.
  std::array<float,3> litMins{}, litMaxs{};
  bool hasLitGeometry = false;
};

static_assert(sizeof(TransientCardVertex) == 72);

}
