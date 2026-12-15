// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GpuContract.h"
#include "SceneState.h"
#include "StaticWorldPrepare.h"
#include "UnifiedShadingCache.h"
#include "OrdinaryGlass.h"
#include "SpectrumWriting.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class idRenderModel;
class idDeclSkin;
class idMaterial;
class idImage;
class idSoundEmitter;
class idRenderEntityLocal;
class idRenderWorldLocal;
struct renderEntity_s;
struct renderView_s;

namespace renderer_clean {

struct TransientCardFrame;

// Receiver-gated mirror picture uses the same stable identity as the primary hit.
inline constexpr uint32_t GlassOpaqueMirror = 512u;
bool AppendOpaqueMirror(std::vector<GlassPane> &panes, uint64_t epoch, SourceKey source,
    uint32_t ordinal, NativeTriangleView mesh, const idMaterial &material,
    UnifiedShadingCache &cache, UnifiedShadingAppend &shading, ClassifiedSurfaceMaterial &cls);

// TLAS visibility mask bits (shared with upt_primary_pass.slang and upt04_backend_rayquery.slang).
// Bit 7 (0x80) is reserved for first-person viewmodel rays.
inline constexpr uint8_t RigidRayMaskVisible = 0x01u;
inline constexpr uint8_t RigidRayMaskShadow = 0x02u;
inline constexpr uint8_t RigidRayMaskSelfShadow = 0x04u;
inline constexpr uint8_t RigidRayMaskWorldDefault = 0x7fu;

struct UnifiedRigidArenaLimits {
  uint32_t maxVertices = 1048576;
  uint32_t maxIndices = 3145728;
  uint32_t maxFacts = 1048576;
  uint32_t maxModels = 1024;
  uint32_t maxSlots = 2048;
  uint64_t arenaBytes = 256ull << 20;
  uint32_t maxBindlessImages = 2048;
  uint32_t maxMaterials = 8192;
};

struct RigidModelKey {
  const idRenderModel *model = nullptr;
  const idDeclSkin *skin = nullptr;
  const idMaterial *customShader = nullptr;
  uint64_t skinVersion = 0;
  uint64_t customShaderVersion = 0;

  bool operator==(const RigidModelKey &other) const noexcept {
    return model == other.model &&
           skin == other.skin &&
           customShader == other.customShader &&
           skinVersion == other.skinVersion &&
           customShaderVersion == other.customShaderVersion;
  }
};

struct RigidModelKeyHash {
  size_t operator()(const RigidModelKey &k) const noexcept {
    auto mix = [](size_t &h, size_t v) {
      h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    };
    size_t h = std::hash<const void *>{}(k.model);
    mix(h, std::hash<const void *>{}(k.skin));
    mix(h, std::hash<const void *>{}(k.customShader));
    mix(h, std::hash<uint64_t>{}(k.skinVersion));
    mix(h, std::hash<uint64_t>{}(k.customShaderVersion));
    return h;
  }
};

struct RigidConditionalBinding {
  const idMaterial *material = nullptr;
  uint64_t revision = 0;
  uint32_t materialIndex = gpu::Absent;
  std::vector<int> stages;
  LayeredEmissionRecipe layers;
  gpu::RigidConditionalEmission initial;
  const idImage *unitAlphaImage = nullptr;
  native_frontend::ImageRevision imageRevision{};
  int alternateCondition = -1;
  uint32_t alternateResponse = gpu::Absent;
  bool artworkPower = false;
  bool staticArtwork = false;
};

class NativeTriangleView;

struct WorldScreenSurface {
  const idMaterial *marker = nullptr;
  uint64_t markerRevision = 0;
  uint32_t firstPrimitive = 0, primitiveCount = 0;
  int guiSlot = 0;
  std::array<float, 3> origin{}, u{}, v{}, normal{};
  std::array<float, 4> bounds{0.f, 0.f, 1.f, 1.f};
  std::vector<std::array<uint32_t, 2>> backingRanges; // First primitive and count, sorted.
  float recess = 0.f;
  std::array<std::array<float,3>,4> footprint{};
};

bool IsScreenMarker(const idMaterial *material);
bool BuildPlanarScreen(const idMaterial &material, const srfTriangles_t &tri, WorldScreenSurface &screen);

// A standalone movie replaces the appearance of an already admitted opaque panel.
bool CertifyStandaloneVideo(const idMaterial &material, const NativeTriangleView &mesh,
    uint32_t firstPrimitive, uint32_t primitiveCount, WorldScreenSurface &screen);

struct RigidModelEntry {
  uint32_t modelId = gpu::Absent;
  SourceKey sourceKey;
  bool hasDrawables = false;
  bool allNonCasting = false;
  bool mergedMultiSurface = false;
  uint32_t vertexBase = 0;
  uint32_t vertexCount = 0;
  uint32_t indexBase = 0;
  uint32_t indexCount = 0;
  uint32_t factBase = 0;
  uint32_t primitiveCount = 0;
  uint32_t vertexHighwater = 0;
  uint32_t geometryIndex = gpu::Absent;
  uint32_t uniformMaterial = gpu::Absent;
  uint32_t uniformStableMaterial = 0;
  uint32_t uniformClass = 1;
  uint32_t uniformFlags = 0;
  std::string debugName;
  bool usesEmitterTint = false;
  bool hasDynamicLayers = false;
  bool hasClockLayers = false;
  bool hasUnitAlphaBody = false;
  const idMaterial *dynamicEmissiveMaterial = nullptr;
  int dynamicEmissiveStage = -1;
  std::array<float, 3> dynamicEmissiveFallback{1.0f, 1.0f, 1.0f};
  std::vector<RigidConditionalBinding> conditionalBindings;
  std::vector<gpu::DecalReceiverRange> decalReceiverRanges;
  std::vector<WorldScreenSurface> screens;
  struct CardSurface {
    uint32_t ordinal;
    const idMaterial *material;
    uint64_t revision;
  };
  std::vector<CardSurface> cardSurfaces;
  SpectrumMeshes spectrumMeshes;
  std::shared_ptr<const std::vector<RigidEmissionTriangle>> emitters;
  std::shared_ptr<const std::vector<GlassPane>> glass;
};

struct RigidModelGpuAppend {
  uint32_t modelId = gpu::Absent;
  uint32_t vertexBase = 0;
  uint32_t vertexCount = 0;
  uint32_t indexBase = 0;
  uint32_t indexCount = 0;
  uint32_t factBase = 0;
  uint32_t primitiveCount = 0;
  bool mergedMultiSurface = false;
  std::vector<float> positions;       // vertexCount * 3
  std::vector<float> uvs;             // vertexCount * 2
  std::vector<float> normalUvs;       // vertexCount * 2
  std::vector<uint32_t> normals;      // vertexCount
  std::vector<uint32_t> tangents;     // vertexCount
  std::vector<uint32_t> bitangents;   // vertexCount
  std::vector<uint32_t> indices;      // indexCount (already offset by vertexBase)
  std::vector<gpu::TriangleFact> facts;
  std::vector<gpu::CandidatePolicy> policies;
  gpu::SceneGeometry geometry{};
  std::string debugName;
};

using RigidShadingAppend = UnifiedShadingAppend;

struct RigidSlotDelta {
  uint32_t slotIndex = 0;
  uint32_t modelId = gpu::Absent;
  uint32_t entityHandle = 0;
  uint64_t generation = 0;
  bool active = false;
  bool continuous = false;
  uint8_t visibilityMask = 0;
  gpu::Affine currentTransform{};
  gpu::Affine previousTransform{};
  uint32_t geometryIndex = gpu::Absent;
  uint32_t indexBase = 0;
  uint32_t indexCount = 0;
  uint32_t factBase = 0;
  uint32_t primitiveCount = 0;
  uint32_t vertexHighwater = 0;
  uint32_t uniformMaterial = gpu::Absent;
  uint32_t uniformStableMaterial = 0;
  uint32_t uniformClass = 1;
  uint32_t uniformFlags = 0;
  bool mergedMultiSurface = false;
  std::shared_ptr<const std::vector<RigidEmissionTriangle>> emitters;
  SourceKey emissionSource;
  bool usesEmitterTint = false;
  std::array<float, 3> emitterTint{1.0f, 1.0f, 1.0f};
  std::shared_ptr<const std::vector<gpu::RigidConditionalEmission>> conditionalEmission;

  std::array<float, 3> EmitterRgb(uint32_t binding) const {
    if (binding == gpu::Absent) return emitterTint;
    if (!conditionalEmission || binding >= conditionalEmission->size()) return {};
    return (*conditionalEmission)[binding].TotalRgb();
  }
};

struct AreaEmissionOverride {
  uint32_t materialIndex = gpu::Absent;
  std::array<float, 3> color{0.0f, 0.0f, 0.0f};
};

struct UnifiedRigidFrameUpdate {
  uint64_t revision = 0;
  uint32_t activeSlots = 0;
  std::shared_ptr<const TransientCardFrame> cards;
  std::shared_ptr<const SpectrumFrame> spectrum;
  uint32_t arenaVertexHighwater = 0;
  uint32_t arenaIndexHighwater = 0;
  uint32_t arenaFactHighwater = 0;
  uint32_t totalMaterials = 0;
  uint32_t totalImages = 0;
  std::array<uint64_t, gpu::WorldScreenTiles> worldScreenLeases{};
  std::array<gpu::Uint4, gpu::WorldScreenRowCount> worldScreenRows{};
  std::shared_ptr<const std::vector<gpu::Uint4>> worldScreenLightRows;
  std::vector<RigidModelGpuAppend> modelAppends;
  RigidShadingAppend shadingAppend;
  std::vector<RigidSlotDelta> slotDeltas;
  std::shared_ptr<const GlassOwners> glass, areaGlass;
  std::vector<AreaEmissionOverride> areaEmissionOverrides;
  std::shared_ptr<const std::vector<gpu::RigidConditionalEmission>> areaLayers, areaArtwork;
  std::shared_ptr<const std::vector<gpu::AreaAnimatedUv>> areaUvs;
  std::vector<gpu::RigidConditionalEmission> flowRows;
  std::shared_ptr<const std::vector<gpu::Uint4>> decalValues;
  std::shared_ptr<const std::map<uint32_t,gpu::Uint4>> rigidDecalRows;
  // Relative row offsets within the projected tail. Row zero records chart count.
  std::shared_ptr<const std::vector<gpu::Uint4>> projectedDecals;
};

struct UnifiedRigidStats {
  uint64_t modelsCached = 0;
  uint64_t modelsDrawable = 0;
  uint64_t modelsEmpty = 0;
  uint64_t cacheHits = 0;
  uint64_t cacheMisses = 0;
  uint64_t lazyAppends = 0;
  uint64_t dirtyObservations = 0;
  uint64_t totalMaterialsAdded = 0;
  uint64_t totalImagesAdded = 0;
  uint32_t activeSlots = 0;
  uint32_t peakActiveSlots = 0;
  uint32_t arenaVertices = 0;
  uint32_t arenaIndices = 0;
  uint32_t arenaFacts = 0;
};

// Immutable first-sight cache keyed by (hModel, customSkin, customShader).
// Delegates texture and material deduplication to the shared UnifiedShadingCache.
class RigidModelCache {
public:
  void Initialize(uint64_t worldEpoch,
                  uint32_t rigidGeometryBase,
                  uint32_t staticFactCount,
                  const UnifiedRigidArenaLimits &limits);

  void Reset();

  const RigidModelEntry &GetOrBuild(const RigidModelKey &key,
                                    UnifiedShadingCache &shading,
                                    std::vector<RigidModelGpuAppend> &outAppends,
                                    UnifiedShadingAppend &outShading);

  const RigidModelEntry *FindModel(const RigidModelKey &key) const noexcept {
    const auto found = keyToIndex_.find(key);
    return found == keyToIndex_.end() ? nullptr : &entries_[found->second];
  }

  // Warm owners resolve through the CPU cache key, then verify their published
  // GPU model and owner-local material row extent before using the recipe.
  const RigidModelEntry *FindPublishedModel(const RigidModelKey &key, uint32_t gpuModelId,
                                           size_t bindingCount) const noexcept {
    const auto *entry = FindModel(key);
    if (!entry || !entry->hasDrawables || entry->modelId != gpuModelId ||
        entry->conditionalBindings.size() != bindingCount ||
        bindingCount > gpu::RigidConditionalBindingsPerSlot) return nullptr;
    return entry;
  }

  const UnifiedRigidArenaLimits &Limits() const noexcept { return limits_; }
  uint32_t VertexHighwater() const noexcept { return vertexHighwater_; }
  uint32_t IndexHighwater() const noexcept { return indexHighwater_; }
  uint32_t FactHighwater() const noexcept { return factHighwater_; }
  uint32_t TotalFactCount() const noexcept { return staticFactCount_ + factHighwater_; }
  const UnifiedRigidStats &Stats() const noexcept { return stats_; }
  const std::vector<RigidModelEntry> &Entries() const noexcept { return entries_; }

private:
  friend struct RigidModelCacheTestAccess;

  uint64_t worldEpoch_ = 0;
  uint32_t rigidGeometryBase_ = 0;
  uint32_t staticFactCount_ = 0;
  UnifiedRigidArenaLimits limits_{};

  uint32_t vertexHighwater_ = 0;
  uint32_t indexHighwater_ = 0;
  uint32_t factHighwater_ = 0;
  uint32_t nextModelId_ = 0;
  uint64_t nextSourceAsset_ = 1;
  bool warnedCapacity_ = false;

  std::unordered_map<RigidModelKey, uint32_t, RigidModelKeyHash> keyToIndex_;
  std::vector<RigidModelEntry> entries_;
  UnifiedRigidStats stats_{};
};

// O(1) dirty-tracked sparse rigid entity table fed strictly from UpdateEntityDef
// and FreeEntityDef (plus a one-time PrimeFromWorld over entityDefs[] at map load
// or save-game restore).
bool ExtractRigidAffine(const renderEntity_s &parms, gpu::Affine &out) noexcept;

class SparseRigidEntityTable {
public:
  void Initialize(uint64_t worldEpoch, uint32_t maxSlots);
  void Reset();

  static bool IsRigidCandidate(const renderEntity_s &parms);

  // O(1) dirty marking from UpdateEntityDef / FreeEntityDef.
  void ObserveEntity(int entityHandle, const idRenderEntityLocal *def);

  // One-time initial prime over already-populated entityDefs[] at map load / save restore.
  void PrimeFromWorld(const idRenderWorldLocal &world);

  // Drains dirty handles, settling slots, and evaluates live dynamic emissives.
  std::shared_ptr<const UnifiedRigidFrameUpdate> BuildFrameUpdate(
      const renderView_s *view,
      RigidModelCache &cache,
      UnifiedShadingCache &shading,
      UnifiedShadingAppend &outShading);

  const RigidModelEntry* FindDecalReceiver(int handle, const idRenderModel *model,
      const RigidModelCache &cache, uint32_t &instance, gpu::Affine *transform = nullptr, uint64_t *generation = nullptr) const;

  const RigidModelEntry* FindWorldScreenOwner(int handle, const idRenderModel *model,
      const RigidModelCache &cache, uint32_t &instance, gpu::Affine &transform, uint64_t &generation) const;

  const std::set<uint32_t> &ScreenOwners() const noexcept { return screenOwners_; }
  const std::set<uint32_t> &CardOwners() const noexcept { return cardOwners_; }
  const std::set<uint32_t> &SpectrumOwners() const noexcept { return spectrumOwners_; }
  const RigidModelEntry *FindSpectrumOwner(int handle, const idRenderModel *source,
      const RigidModelCache &cache, gpu::Affine &transform) const;
  const std::set<uint32_t> &ParticleOwners() const noexcept { return particleOwners_; }
  const RigidModelEntry *FindCardOwner(int handle,const idRenderModel *source,
      const RigidModelCache &cache,gpu::Affine &transform) const;

  uint32_t ActiveCount() const noexcept { return activeCount_; }
  uint32_t PeakActiveCount() const noexcept { return peakActiveCount_; }
  uint64_t DirtyObservations() const noexcept { return dirtyObservations_; }
  uint32_t MaxSlots() const noexcept { return maxSlots_; }

private:
  struct EntityRecord {
    bool live = false;
    bool dirty = false;
    uint32_t slotIndex = gpu::Absent;
    uint64_t generation = 0;
    RigidModelKey modelKey;
    gpu::Affine currentTransform{};
    bool castsShadow = true;
    bool noSelfShadow = false;
    std::array<float, 12> shaderParms{};
    int timeGroup = 0;
    idSoundEmitter *referenceSound = nullptr;
    const idMaterial *referenceShader = nullptr;
    uint64_t referenceShaderRevision = 0;
    bool referenceUsesSound = false;
    bool referenceReadsClock = false;
    bool usesEmitterTint = false;
    bool hasConditionalEmission = false;
    bool materialInputsDirty = true;
    bool hasGlass = false;
    std::shared_ptr<const std::vector<gpu::RigidConditionalEmission>> conditionalEmission;
    uint32_t dynamicListPos = gpu::Absent;
    std::array<float, 3> publishedEmitterTint{1.0f, 1.0f, 1.0f};
    // Published state on the previous frame (for continuity & motion vectors).
    bool publishedActive = false;
    uint32_t publishedModelId = gpu::Absent;
    uint64_t publishedGeneration = 0;
    uint8_t publishedMask = 0;
    gpu::Affine publishedTransform{};
  };

  void AddDynamicHandle(uint32_t handle);
  void RemoveDynamicHandle(uint32_t handle);
  uint32_t AllocateSlot();
  void ReleaseSlot(uint32_t slotIndex);

  uint64_t worldEpoch_ = 0;
  uint32_t maxSlots_ = 0;
  uint64_t revision_ = 0;
  uint64_t nextGeneration_ = 1;
  uint32_t activeCount_ = 0;
  uint32_t peakActiveCount_ = 0;
  uint64_t dirtyObservations_ = 0;
  bool warnedSlotsFull_ = false;

  std::vector<EntityRecord> entities_;
  std::set<uint32_t> screenOwners_, cardOwners_, particleOwners_, spectrumOwners_;
  std::shared_ptr<const GlassOwners> glass_;
  std::vector<uint32_t> dirtyHandles_;
  std::vector<uint32_t> settlingHandles_;
  std::vector<uint32_t> dynamicEmissionHandles_;
  std::array<int, 2> layeredTimes_{};
  std::array<float, 12> layeredGlobals_{};
  std::vector<uint32_t> freeSlots_;
  uint32_t nextFreshSlot_ = 0;
};

} // namespace renderer_clean
