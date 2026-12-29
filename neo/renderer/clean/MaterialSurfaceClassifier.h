// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GpuContract.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

class idMaterial;
class idImage;
class idSoundEmitter;

namespace renderer_clean {

// These native deforms spawn independent quads and retain the source mesh.
bool HasSurfaceParticleDeform(const idMaterial &material);
bool HasTransientCardDeform(const idMaterial &material);
bool IsRigidTransientMesh(const idMaterial &material);
bool HasTransientInteraction(const idMaterial &material);

enum class SurfaceClass : uint8_t {
  NonDrawn,
  Opaque,
  Cutout,
  Sky,
  DeferredEffect
};

// Purely structural classification of an idMaterial. Contains no material-name
// or image-name substring heuristics and no GPU handles.
struct ClassifiedSurfaceMaterial {
  SurfaceClass surfaceClass = SurfaceClass::NonDrawn;
  uint32_t editorMaterialKey = 0;

  const idImage *diffuse = nullptr;
  const idImage *normal = nullptr;   // nullptr when absent or intrinsic flatNormalMap
  const idImage *specular = nullptr; // includes fast-path black specular when implicit
  const idImage *coverage = nullptr;
  const idImage *emissive = nullptr;
  const idImage *additiveArtwork = nullptr; // Base colour, independent of the emission binding.
  unsigned additiveArtworkStages = 0;
  uint32_t artworkPower = 0;                     // Proven constant or independently bound power.
  const idImage *sky = nullptr;

  float flowDomain = 0;
  uint32_t flowSlot = gpu::Absent;
  int diffuseStage = -1;
  int normalStage = -1;
  int specularStage = -1;
  int coverageStage = -1;
  int alphaTestStage = -1;
  int emissiveStage = -1;
  int skyStage = -1;
  int normalMatrixStage = -1;

  bool castsShadow = false;
  bool noSelfShadow = false;
  bool twoSided = false;
  bool frontCutout = false;
  bool structuralCutout = false; // Only world and rigid geometry may opt into PT shadow coverage.
  bool implicitSpecular = false;
  bool emissiveEnabled = false;
  bool pureAdditiveEmitter = false;
  bool emissiveDynamic = false;
  bool emissiveLightCandidate = false;
  bool standaloneAlphaMask = false; // SL_AMBIENT BC3 RGBA alpha mask

  uint8_t cullType = 0; // cullType_t
  float alphaCutoff = 0.0f;
  std::array<float, 4> diffuseTint{1.0f, 1.0f, 1.0f, 1.0f};
  std::array<float, 3> emissiveColor{0.0f, 0.0f, 0.0f};
  std::array<float, 4> skyColor{1.0f, 1.0f, 1.0f, 1.0f};

  bool hasPrimaryUv = false;
  bool hasNormalUv = false;
  bool specularUsesSecondaryUv = false;
  std::array<float, 6> primaryUvMatrix{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  std::array<float, 6> normalUvMatrix{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};

  bool IsDrawableSolid() const noexcept {
    return surfaceClass == SurfaceClass::Opaque || surfaceClass == SurfaceClass::Cutout;
  }
};

// Deterministic per-idMaterial classifier cached by (material*, lifetimeIdentity, mutationVersion).
// Thread-confined to the serial frontend / joined capture thread.
class MaterialSurfaceClassifier {
public:
  const ClassifiedSurfaceMaterial &Classify(const idMaterial *material);
  static ClassifiedSurfaceMaterial ClassifyUncached(const idMaterial *material);
  void Clear();
  size_t CachedCount() const noexcept { return cache_.size(); }

private:
  struct CacheKey {
    const idMaterial *material = nullptr;
    uint64_t lifetimeIdentity = 0;
    uint64_t mutationVersion = 0;
    bool operator==(const CacheKey &other) const noexcept {
      return material == other.material &&
             lifetimeIdentity == other.lifetimeIdentity &&
             mutationVersion == other.mutationVersion;
    }
  };
  struct CacheKeyHash {
    size_t operator()(const CacheKey &k) const noexcept {
      size_t h = std::hash<const void *>{}(k.material);
      h ^= std::hash<uint64_t>{}(k.lifetimeIdentity) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
      h ^= std::hash<uint64_t>{}(k.mutationVersion) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
      return h;
    }
  };
  std::unordered_map<CacheKey, ClassifiedSurfaceMaterial, CacheKeyHash> cache_;
};

MaterialSurfaceClassifier &GlobalMaterialSurfaceClassifier();
bool FindOpaqueFlow(const idMaterial &, ClassifiedSurfaceMaterial &);
bool EvaluateFlow(const idMaterial &, const float *globals, float time, gpu::RigidConditionalEmission &);
bool CertifyMaterialMapInputs(const idMaterial &, ClassifiedSurfaceMaterial &);

struct OrdinaryGlassImage {
  const idImage *image = nullptr;
  std::array<float, 6> uv{1, 0, 0, 0, 1, 0};
};

struct OrdinaryGlassStages {
  OrdinaryGlassImage coverage, normal, filter, artwork;
  float alphaCutoff = 0, alphaScale = 1;
  bool valid = false;
  bool litDiffuse = false, litSpecular = false;
  bool filterOnly = false;
  bool frontOnly = false, backOnly = false;
};

OrdinaryGlassStages FindOrdinaryGlassStages(const idMaterial &material);
OrdinaryGlassStages FindSkinnedOpticalFilter(const idMaterial &material);
OrdinaryGlassStages FindOpaqueMirror(const idMaterial &material);
OrdinaryGlassStages FindOpaqueReceiverArtwork(const idMaterial &material);

struct ConditionalAdditiveStages {
  const idImage *image = nullptr;
  std::vector<int> stages;
};
// Rigid first slice: a standalone additive material with a common fixed image
// and conditions driven by native entity parms.
ConditionalAdditiveStages FindConditionalAdditiveStages(const idMaterial &material);
struct LayeredEmissionRecipe {
  std::vector<int> stages;
  std::vector<unsigned> stageLayers;
  std::array<const idImage *, 3> images{};
  bool dynamic = false;
  bool readsClock = false;
};
struct RigidInteractionRecipe {
  std::array<ClassifiedSurfaceMaterial, 2> branches;
  int alternateCondition = -1;
};
RigidInteractionRecipe FindRigidInteractionSwitch(const idMaterial &, const ClassifiedSurfaceMaterial &);
struct AnimatedUvRecipe {
  std::array<int, 4> stages{-1, -1, -1, -1};
  bool readsClock = false;
  bool Valid() const noexcept { return stages[0] >= 0; }
};
AnimatedUvRecipe FindAnimatedUvCutout(const idMaterial &, const ClassifiedSurfaceMaterial &);
bool EvaluateAnimatedUv(const idMaterial &, const AnimatedUvRecipe &, gpu::AreaAnimatedUv &,
                        const float *local, const float *globals, float time);

struct SkinnedDissolveRecipe {
  const idImage *image = nullptr;
  int enableParm = -1;
  int coreCutoff = -1;
  int bandCutoff = -1;
  uint32_t mask = gpu::Absent;
  std::array<float, 2> inset{};
};
SkinnedDissolveRecipe FindSkinnedDissolve(const idMaterial &, const ClassifiedSurfaceMaterial &);
bool EvaluateSkinnedDissolve(const idMaterial &, const SkinnedDissolveRecipe &,
                            const float *local, const float *globals, float time,
                            const idMaterial *reference, idSoundEmitter *sound,
                            gpu::RigidConditionalEmission &row);

const idImage *FindUnitAlphaLightBody(const idMaterial &, bool &staticArtwork);
bool EvaluateUnitAlphaLightBody(const idMaterial &, const idMaterial *, const float *local,
                                const float *globals, std::array<float, 3> &rgb);
LayeredEmissionRecipe FindLayeredEmission(const idMaterial &, const ClassifiedSurfaceMaterial &,
                                          bool allowFixedCutout = false);
bool EvaluateReferenceShaderRgb(const idMaterial &, float *ownerParms,
                                const float *globals, float time, idSoundEmitter *sound);
gpu::RigidConditionalEmission EvaluateLayeredEmission(
    const idMaterial &, const LayeredEmissionRecipe &, gpu::RigidConditionalEmission row,
    const float *local, const float *globals, float time, idSoundEmitter *sound = nullptr,
    int alternateCondition = -1, uint32_t alternateResponse = gpu::Absent,
    bool artworkPower = false);

float NativeAdditiveStageRgb(uint64_t drawStateBits, float value) noexcept;
bool EvaluateConditionalAdditive(const idMaterial &, const std::vector<int> &stages,
                                 const float *localParms, gpu::RigidConditionalEmission &,
                                 bool artworkPower = false) noexcept;

// Evaluates a classified emissive stage's live RGB (or {0,0,0} when its stage
// condition evaluates to zero) using the caller's real entity/global shader
// parameters, simulation time (seconds), and optional reference sound emitter.
bool EvaluateEmissiveStageRgb(const idMaterial *material,
                              int stageIndex,
                              const float *localParms,
                              const float *globalParms,
                              float timeSec,
                              idSoundEmitter *referenceSound,
                              std::array<float, 3> &outRgb) noexcept;

} // namespace renderer_clean
