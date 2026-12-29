// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeOwnedProducts.h"
#include "NativeLights.h"
namespace renderer_clean {
struct EmissionSettings {
  uint32_t triangles=0, combinedLights=0;
  float scale=0, blackFloor=0, uniformMixture=0;
  bool Enabled() const {return triangles!=0;}
  bool Valid() const {
    return triangles && combinedLights && triangles<=combinedLights &&
      std::isfinite(scale) && scale>=0 && scale<=32 &&
      std::isfinite(blackFloor) && blackFloor>=0 && blackFloor<=1 &&
      std::isfinite(uniformMixture) && uniformMixture>=0 && uniformMixture<=1;
  }
};
struct EmissionMaterialUpdate {
  uint32_t material=0, stage=0;
  InstanceHandle owner;
  SourceKey source;
  uint32_t surface=0;
  native_frontend::ImageRevision image;
  std::array<float,4> color{0,0,0,1};
};
// Frozen, object-local endpoint inputs. Canonical primitives address the
// admitted BLAS, while surface/primitive address the original native model.
struct RigidEmissionTriangle {
  std::array<std::array<float,3>,3> points{};
  std::array<std::array<float,2>,3> uv{};
  std::array<float,3> color{};
  uint32_t surface=0, primitive=0, canonical=0;
  uint32_t material=0, stableMaterial=0, texture=0, width=0, height=0;
  float flowDomain=0;
  uint32_t flowSlot=gpu::Absent;
  bool reverseNormal=false;
  bool embedded=false;
  bool usesEntityRgb=false;
  uint32_t conditionalBinding=gpu::Absent;
  bool layered=false;
  bool emissionRepeat=false;
  uint8_t panelStages=0; // Certified image lanes in a layered emitter row.
  uint16_t editorMaterialKey=0;
};
struct EmissionTriangle {
  InstanceHandle owner;
  SourceKey source;
  uint32_t surface=0, primitive=0;
  bool rigid=false;
  bool emissionRepeat=false;
  uint8_t panelStages=0; // Certified image lanes in a layered emitter row.
  uint16_t editorMaterialKey=0;
  SphereLightRecord record{}; // Exact retained 112-byte unified light record.
  std::array<uint32_t,36> replay{}; // Retained 144-byte source triangle.
  std::array<uint32_t,16> geometry{}; // Retained 64-byte canonical geometry.
};
bool BuildRigidEmissionTriangle(const RigidEmissionTriangle &, const gpu::Affine &,
                               const InstanceHandle &, const SourceKey &, uint32_t custom,
                               EmissionTriangle &, const std::array<float,3> &entityRgb = {1,1,1},
                               bool allowZeroRadiance = false);
struct PreparedEmission {
  uint64_t signature=0, materialSignature=0, ownedBytes=0;
  uint32_t staticTriangles=0, rigidTriangles=0; // Actual active records, not source bounds.
  EmissionSettings settings;
  std::vector<EmissionMaterialUpdate> materials;
  std::vector<EmissionTriangle> triangles;
};
bool NormalizeEmissionDistribution(PreparedEmission &);
struct CombinedEmissionLights {
  SphereLightTable packed;
  std::vector<uint32_t> replay,geometry,cdf,lookup;
  uint32_t emissiveCount=0,cdfCount=0,lookupCapacity=0;
};
// The prefix has the same extent in all publications of this map. The
// analytic vectors own the suffix only; their values address the full tables.
inline void RebaseFixedAnalyticHistory(SphereLightTable &analytic,uint32_t prefix) {
  auto rebase=[prefix](uint32_t &id){if(id!=UINT32_MAX)id+=prefix;};
  for(auto &record:analytic.records)rebase(record.previousIndex);
  for(auto &id:analytic.previousToCurrent)rebase(id);
  for(auto &id:analytic.currentToPrevious)rebase(id);
}
bool PackCombinedEmissionLights(const PreparedEmission *,const PreparedEmission *,
                                const SphereLightTable &,CombinedEmissionLights &);
// The previous inputs must describe the same last successfully submitted
// owner. An absent or incompatible predecessor uses the ordinary checked join.
bool PackCombinedEmissionLightsWithOrdinalMatch(const PreparedEmission *,const PreparedEmission *,
                                                const SphereLightTable &,CombinedEmissionLights &,
                                                const RootStamp &currentStamp,const RootStamp &previousStamp,
                                                bool *usedOrdinal=nullptr);
}
