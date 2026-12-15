// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>
namespace renderer_clean {
class NativeSkyGpuImage;
struct SkySettings {
  uint32_t sources=0,versions=0;
  uint64_t gpuBytes=0;
  float brightness=0;
  bool environment=false,material=false,cached=false,sourceResponse=false,visibility=false,activity=false;
  uint32_t approximation=0;
  bool Enabled()const{return sources!=0;}
  bool Valid()const{return sources && sources<=16 && versions>=sources && gpuBytes &&
      std::isfinite(brightness) && brightness>=0 && approximation<=3;}
};
struct NativeSkyImage {
  uint64_t identity=0,revision=0,nativeDevice=0,copySerial=0,bytes=0;
  uint32_t size=0,format=0;
  std::shared_ptr<const NativeSkyGpuImage> gpu; // Opaque immutable ownership; workers never call GPU APIs.
};
struct NativeSkyStage {
  uint32_t stage=0,vertexMode=0,wobbleRow=0; // One-based, zero keeps the fixed axes.
  bool enabled=false;
  std::array<float,4> color{};
  std::array<float,12> rows{},localRows{};
  std::shared_ptr<const NativeSkyImage> image;
};
struct PreparedSky {
  uint64_t signature=0,visibilityGeometry=0,visibilityMaterial=0,staticGeometry=0,staticMaterial=0,radiance=0,ownedBytes=0;
  SkySettings settings;
  std::vector<std::array<uint32_t,32>> records; // Exact retained 128-byte records.
  struct Response {uint32_t material;std::array<float,4> color;};
  std::vector<Response> responses;
  std::vector<std::shared_ptr<const NativeSkyImage>> cubes;
};
}
