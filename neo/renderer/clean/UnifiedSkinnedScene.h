// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GpuContract.h"
#include "SkinnedTriangleTables.h"
#include "OrdinaryGlass.h"
#include "MaterialSurfaceClassifier.h"
#include "SceneState.h"
#include "StaticWorldPrepare.h"
#include "UnifiedRigidScene.h"
#include "UnifiedShadingCache.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class idRenderModel;
class idRenderModelMD5;
class idDeclSkin;
class idMaterial;
class idRenderEntityLocal;
class idRenderWorldLocal;
struct renderEntity_s;
struct renderView_s;

namespace renderer_clean {

// A viewer instance carries ONLY bit 6, never ordinary world or shadow bits.
inline constexpr uint8_t SkinnedRayMaskViewer = 0x40u;
inline constexpr uint8_t SkinnedRayMaskViewmodel = 0x80u;

struct UnifiedSkinnedArenaLimits {
  uint32_t maxBindVertices = 262144;
  uint32_t maxBindIndices = 2097152;
  uint32_t maxOutputVertices = 393216;
  uint32_t maxSlots = 256;
  uint32_t maxDispatches = 512;
  uint32_t maxJoints = 16384;
  uint32_t maxActiveTriangles = 393216; // sum over instances, including repeated models
  uint32_t maxMetadataTriangles = 393216; // distinct active variants
  uint64_t maxGpuBytes = 512ull << 20;
};

struct SkinnedBindKey {
  const idRenderModelMD5 *model = nullptr;
  SourceKey sourceKey{};

  bool operator==(const SkinnedBindKey &other) const noexcept {
    return model == other.model && sourceKey == other.sourceKey;
  }
};

struct SkinnedBindKeyHash {
  size_t operator()(const SkinnedBindKey &k) const noexcept {
    auto mix = [](size_t &h, size_t v) {
      h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    };
    size_t h = std::hash<const void *>{}(k.model);
    mix(h, std::hash<uint64_t>{}(k.sourceKey.asset));
    mix(h, std::hash<uint64_t>{}(k.sourceKey.reload));
    mix(h, std::hash<uint64_t>{}(k.sourceKey.topology));
    return h;
  }
};

struct SkinnedVariantKey {
  const idRenderModelMD5 *model = nullptr;
  SourceKey sourceKey{};
  const idDeclSkin *skin = nullptr;
  const idMaterial *customShader = nullptr;
  uint64_t skinVersion = 0;
  uint64_t customShaderVersion = 0;
  bool reflectionOnly = false;

  bool operator==(const SkinnedVariantKey &other) const noexcept {
    return model == other.model &&
           sourceKey == other.sourceKey &&
           skin == other.skin &&
           customShader == other.customShader &&
           skinVersion == other.skinVersion &&
           customShaderVersion == other.customShaderVersion && reflectionOnly == other.reflectionOnly;
  }
};

struct SkinnedVariantKeyHash {
  size_t operator()(const SkinnedVariantKey &k) const noexcept {
    auto mix = [](size_t &h, size_t v) {
      h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    };
    size_t h = std::hash<const void *>{}(k.model);
    mix(h, std::hash<uint64_t>{}(k.sourceKey.asset));
    mix(h, std::hash<uint64_t>{}(k.sourceKey.reload));
    mix(h, std::hash<const void *>{}(k.skin));
    mix(h, std::hash<const void *>{}(k.customShader));
    mix(h, std::hash<uint64_t>{}(k.skinVersion));
    mix(h, std::hash<uint64_t>{}(k.customShaderVersion));
    mix(h, k.reflectionOnly);
    return h;
  }
};

struct SkinnedBindSurface {
  uint32_t ordinal = 0;
  uint32_t firstVertex = 0;  // Model-local [0, totalVertices)
  uint32_t vertexCount = 0;
  const idMaterial *authoredShader = nullptr;
  std::vector<uint32_t> localIndices; // Already offset by firstVertex -> [0, totalVertices)
};

struct SkinnedBindEntry {
  uint32_t bindModelId = gpu::Absent;
  SourceKey sourceKey{};
  bool valid = false;
  uint32_t bindVertexBase = 0;
  uint32_t totalVertices = 0;
  uint32_t numJoints = 0;
  std::vector<SkinnedBindSurface> surfaces;
  std::string debugName;
};

struct SkinnedDispatchSpan {
  uint32_t localVertexOffset = 0;
  uint32_t vertexCount = 0;
  uint32_t eye = gpu::Absent;
  bool hasPrimaryUv = false;
  std::array<float, 6> primaryUvMatrix{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
};

struct SkinnedVariantEntry {
  uint32_t variantId = gpu::Absent;
  uint32_t bindModelId = gpu::Absent;
  bool hasDrawables = false;
  bool allNonCasting = false;
  uint32_t bindVertexBase = 0;
  uint32_t totalVertices = 0;
  uint32_t indexBase = 0;
  uint32_t indexCount = 0;
  uint32_t firstCutoutIndex = 0; // Non-zero iff mixed opaque + cutout (2 BLAS sections)
  uint32_t primitiveCount = 0;
  uint32_t uniformMaterial = gpu::Absent;
  std::vector<SkinnedDispatchSpan> dispatchSpans;
  // Index-only control islands never enter the BLAS. Pose the aperture and
  // its two controls from the same accepted matrix palette as the GPU.
  struct Eye {
    const idMaterial *material = nullptr;
    uint32_t imageIndex = gpu::Absent;
    uint32_t bindSurface = gpu::Absent;
    uint64_t revision = 0;
    int stage = -1;
    std::array<std::array<idDrawVert, 3>, 2> controls;
    std::vector<idDrawVert> aperture;
    std::vector<std::array<idDrawVert,3>> faces;
    struct Backing {
      uint32_t primitive, ordinal;
      std::array<idDrawVert,3> vertices;
    };
    std::vector<Backing> nearby;
    bool add = false;
    std::array<float,3> tint{};
  };
  std::vector<Eye> eyes;
  // Accepted bind surface ordinal -> primitive after opaque/cutout ordering.
  std::vector<gpu::DecalReceiverRange> overlayReceivers;
  SkinnedTriangleData triangles;
  struct DissolveSurface {
    const idMaterial *material = nullptr;
    SkinnedDissolveRecipe recipe;
    uint32_t materialIndex = gpu::Absent;
  };
  std::vector<DissolveSurface> dissolveSurfaces;
  std::vector<SkinnedGlassPane> opticalFilters;
  struct GuiMarker {
    const idMaterial *material;
    uint64_t materialRevision;
    uint32_t ordinal;
    std::array<idDrawVert,4> vertices;
    std::array<uint16_t,6> indices;
  };
  std::vector<GuiMarker> guiMarkers;
  struct CardSurface {
    const idMaterial *material;
    uint64_t materialRevision;
    std::vector<idDrawVert> vertices;
    std::vector<triIndex_t> indices;
  };
  std::vector<CardSurface> cards;
  bool usesEmitterTint = false;
  const idMaterial *dynamicEmissiveMaterial = nullptr;
  int dynamicEmissiveStage = -1;
  std::array<float, 3> dynamicEmissiveFallback{1.0f, 1.0f, 1.0f};
  std::string debugName;
};

struct SkinnedBindAppend {
  uint32_t bindModelId = gpu::Absent;
  uint32_t vertexBase = 0;
  uint32_t vertexCount = 0;
  std::vector<gpu::SkinBindVertex112> vertices;
  std::string debugName;
};

struct SkinnedIndexAppend {
  uint32_t indexBase = 0;
  uint32_t indexCount = 0;
  std::vector<uint32_t> indices; // Model-local indices [0, totalVertices)
};

struct ActiveSkinnedSlot {
  uint32_t slotIndex = 0;
  uint32_t entityHandle = 0;
  uint64_t generation = 0;
  uint32_t outputVertexBase = 0;
  uint32_t outputVertexCount = 0;
  uint32_t metadataBase = 0;
  uint32_t currentJointOffset = 0;
  uint32_t previousJointOffset = gpu::Absent;
  uint32_t jointCount = 0;
  uint8_t visibilityMask = 0;
  bool isViewmodel = false;
  bool continuous = false;
  gpu::Affine currentTransform{};
  gpu::Affine previousTransform{};
  std::array<float, 3> emitterTint{1.0f, 1.0f, 1.0f};
  std::vector<gpu::RigidConditionalEmission> dissolveRows;
  std::vector<std::array<float, 8>> eyePlanes;
  std::vector<uint8_t> eyeOnReceiver;
  std::shared_ptr<const SkinnedVariantEntry> variant;
};

struct UnifiedSkinnedFrameUpdate {
  uint64_t revision = 0;
  uint64_t frameIndex = 0;
  uint32_t bindVertexHighwater = 0;
  uint32_t bindIndexHighwater = 0;
  uint32_t outputVertexHighwater = 0;
  SkinnedTriangleLayout triangles;
  uint32_t activeDispatchCount = 0;
  float viewmodelNearPlane = 0.0f;
  std::vector<SkinnedBindAppend> bindAppends;
  std::vector<SkinnedIndexAppend> indexAppends;
  std::vector<ActiveSkinnedSlot> activeSlots;
  std::vector<uint32_t> eyeSlots;
  std::vector<uint32_t> overlaySlots; // dense indices in this accepted frame
  // Cards need the current pose even when the variant has no ray geometry.
  struct CardPose {
    std::shared_ptr<const SkinnedVariantEntry> variant;
    uint32_t entityHandle, jointOffset, jointCount;
    gpu::Affine transform;
    bool isViewmodel;
  };
  std::vector<CardPose> cardPoses;
  std::vector<gpu::Affine> cardJoints;
  std::vector<uint32_t> deactivatedSlots;
  std::vector<gpu::Affine> currentJoints;
  std::vector<gpu::Affine> previousJoints;
};

struct UnifiedSkinnedStats {
  uint64_t bindModelsCached = 0;
  uint64_t bindModelsValid = 0;
  uint64_t bindCacheHits = 0;
  uint64_t bindCacheMisses = 0;
  uint64_t variantsCached = 0;
  uint64_t variantsDrawable = 0;
  uint64_t variantsEmpty = 0;
  uint64_t variantCacheHits = 0;
  uint64_t variantCacheMisses = 0;
  uint64_t bindAppends = 0;
  uint64_t indexAppends = 0;
  uint64_t dirtyObservations = 0;
  uint64_t slotsRetired = 0;
  uint32_t activeSlots = 0;
  uint32_t peakActiveSlots = 0;
  uint32_t bindVertices = 0;
  uint32_t bindIndices = 0;
  uint32_t outputHighwater = 0;
  uint32_t peakOutputHighwater = 0;
};

// Two-tier immutable cache:
// 1. Bind mesh cache keyed by (idRenderModelMD5*, SourceKey): uploads SkinBindVertex112 ONCE.
// 2. Variant cache keyed by (model, customSkin, customShader): classifies each surface
//    independently via MaterialSurfaceClassifier, deduplicates GPU index subsets by
//    (bindModelId, orderedSurfaceOrdinals), and pre-builds triangle facts/policies.
class SkinnedModelCache {
public:
  void Initialize(uint64_t worldEpoch, const UnifiedSkinnedArenaLimits &limits);
  void Reset();

  std::shared_ptr<const SkinnedVariantEntry> GetOrBuildVariant(
      const SkinnedVariantKey &key,
      UnifiedShadingCache &shading,
      std::vector<SkinnedBindAppend> &outBindAppends,
      std::vector<SkinnedIndexAppend> &outIndexAppends,
      UnifiedShadingAppend &outShading);

  const UnifiedSkinnedArenaLimits &Limits() const noexcept { return limits_; }
  uint32_t BindVertexHighwater() const noexcept { return bindVertexHighwater_; }
  uint32_t BindIndexHighwater() const noexcept { return bindIndexHighwater_; }
  const UnifiedSkinnedStats &Stats() const noexcept { return stats_; }

private:
  const SkinnedBindEntry &GetOrBuildBind(const SkinnedBindKey &key,
                                         std::vector<SkinnedBindAppend> &outBindAppends);

  uint64_t worldEpoch_ = 0;
  UnifiedSkinnedArenaLimits limits_{};
  uint32_t bindVertexHighwater_ = 0;
  uint32_t bindIndexHighwater_ = 0;
  uint32_t nextBindModelId_ = 0;
  uint32_t nextVariantId_ = 0;
  uint64_t nextSourceAsset_ = 1;
  bool warnedCapacity_ = false;

  std::unordered_map<SkinnedBindKey, uint32_t, SkinnedBindKeyHash> bindKeyToIndex_;
  std::vector<SkinnedBindEntry> bindEntries_;

  struct IndexSlice {
    uint32_t indexBase = 0;
    uint32_t indexCount = 0;
  };
  std::map<std::pair<uint32_t, std::vector<uint32_t>>, IndexSlice> indexSliceCache_;

  std::unordered_map<SkinnedVariantKey, uint32_t, SkinnedVariantKeyHash> variantKeyToIndex_;
  std::vector<std::shared_ptr<SkinnedVariantEntry>> variantEntries_;
  UnifiedSkinnedStats stats_{};
};

// Event-driven sparse skinned entity table fed strictly from UpdateEntityDef and
// FreeEntityDef (plus one-time PrimeFromWorld at map load / save restore).
// Dynamically pools TLAS instance slots and compact output vertex blocks with
// deferred GPU-fence retirement.
class SparseSkinnedEntityTable {
public:
  void Initialize(uint64_t worldEpoch,
                  uint32_t maxSlots,
                  uint32_t maxOutputVertices,
                  uint32_t retirementDelayFrames);
  void Reset();

  static bool IsSkinnedCandidate(const renderEntity_s &parms);

  void ObserveEntity(int entityHandle, const idRenderEntityLocal *def);
  void PrimeFromWorld(const idRenderWorldLocal &world);

  // Advances deferred slot/output-range recycling once GPU submissions have retired.
  void RetireCompleted(uint64_t completedFrameIndex);

  std::shared_ptr<const UnifiedSkinnedFrameUpdate> BuildFrameUpdate(
      const idRenderWorldLocal &world,
      const renderView_s &view,
      SkinnedModelCache &cache,
      UnifiedShadingCache &shading,
      UnifiedShadingAppend &outShading,
      bool viewerReflections);

  uint32_t ActiveCount() const noexcept { return activeCount_; }
  uint32_t PeakActiveCount() const noexcept { return peakActiveCount_; }
  uint32_t OutputHighwater() const noexcept { return outputHighwater_; }
  uint32_t PeakOutputHighwater() const noexcept { return peakOutputHighwater_; }
  uint64_t DirtyObservations() const noexcept { return dirtyObservations_; }
  uint64_t SlotsRetired() const noexcept { return slotsRetired_; }
  uint32_t LiveCandidateCount() const noexcept { return uint32_t(liveHandles_.size()); }

private:
  struct OutputBlock {
    uint32_t offset = 0;
    uint32_t count = 0;
  };

  struct RetiredAllocation {
    uint64_t retireAfterFrame = 0;
    uint32_t slotIndex = gpu::Absent;
    uint32_t outputOffset = gpu::Absent;
    uint32_t outputCount = 0;
  };

  struct EntityRecord {
    bool live = false;
    uint32_t liveListPos = gpu::Absent;
    uint32_t slotIndex = gpu::Absent;
    uint32_t outputOffset = gpu::Absent;
    uint32_t outputCount = 0;
    uint64_t generation = 0;

    bool publishedActive = false;
    uint32_t publishedVariantId = gpu::Absent;
    uint64_t publishedGeneration = 0;
    uint32_t publishedOutputBase = gpu::Absent;
    gpu::Affine publishedTransform{};
    std::vector<gpu::Affine> publishedJoints;
  };

  void AddLiveHandle(uint32_t handle);
  void RemoveLiveHandle(uint32_t handle);

  uint32_t AllocateSlot();
  uint32_t AllocateOutputRange(uint32_t vertexCount, uint32_t &outAllocatedCount);
  void QueueRetire(uint32_t slotIndex, uint32_t outputOffset, uint32_t outputCount);
  void ReturnOutputRange(uint32_t offset, uint32_t count);
  void RecomputeOutputHighwater();
  void DeactivateRecord(EntityRecord &rec, std::vector<uint32_t> &deactivatedSlots);

  uint64_t worldEpoch_ = 0;
  uint32_t maxSlots_ = 0;
  uint32_t maxOutputVertices_ = 0;
  uint32_t retirementDelay_ = 4;
  uint64_t frameCounter_ = 0;
  uint32_t lastJointCount_ = 0;
  uint64_t revision_ = 0;
  uint64_t nextGeneration_ = 1;
  uint32_t activeCount_ = 0;
  uint32_t peakActiveCount_ = 0;
  uint32_t outputHighwater_ = 0;
  uint32_t peakOutputHighwater_ = 0;
  uint64_t dirtyObservations_ = 0;
  uint64_t slotsRetired_ = 0;
  bool warnedSlotsFull_ = false;
  bool warnedOutputFull_ = false;
  bool warnedTrianglesFull_ = false;

  std::vector<EntityRecord> entities_;
  std::vector<uint32_t> liveHandles_;
  std::vector<uint32_t> pendingDeactivations_;
  std::vector<uint32_t> freeSlots_;
  uint32_t nextFreshSlot_ = 0;

  std::vector<OutputBlock> freeOutputBlocks_;
  uint32_t nextFreshOutputVertex_ = 0;
  std::deque<RetiredAllocation> retiredQueue_;
};

} // namespace renderer_clean
