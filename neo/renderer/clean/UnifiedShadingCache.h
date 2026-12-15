// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GpuContract.h"
#include "MaterialSurfaceClassifier.h"
#include "StaticWorldPrepare.h"
#include <cstdint>
#include <map>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

class idImage;
class idMaterial;

namespace renderer_clean {

struct UnifiedShadingAppend {
  uint32_t materialBase = 0;
  uint32_t imageBase = 0;
  std::vector<uint32_t> responses;        // 28 words per new material
  std::vector<uint32_t> coverage;         // 12 words per new material
  std::vector<uint32_t> skyMaterialFlags; // 1 word per new material
  std::vector<PreparedStaticTexture> textures;

  bool Empty() const noexcept {
    return responses.empty() && textures.empty();
  }
};

struct ResidentTextureInfo {
  uint32_t bindlessIndex = gpu::Absent;
  uint32_t width = 1;
  uint32_t height = 1;
  native_frontend::ImageRevision revision{};
  native_frontend::Image::Usage usage = native_frontend::Image::Usage::Diffuse;
  native_frontend::Image::Encoding encoding = native_frontend::Image::Encoding::Rgba;
  native_frontend::Image::PackedFormat packedFormat = native_frontend::Image::PackedFormat::None;
  bool nativeRmao = false;
  bool nativeBlackSpecular = false;
  bool repeat = true;
  bool valid = false;
};

struct UnifiedShadingStats {
  uint64_t totalMaterialsAdded = 0;
  uint64_t totalImagesAdded = 0;
};

// Shared monotonic texture & material deduplication table across static world,
// UnifiedRigidScene, and UnifiedSkinnedScene. Initialized once at map seal and
// used directly for static areas, rigid entities, and skinned entities so they
// never collide or re-upload resident images/materials.
class UnifiedShadingCache {
public:
  uint32_t RegisterAnimation(const idMaterial &);
  void ResolveFlow(const idMaterial &, ClassifiedSurfaceMaterial &);
  void EvaluateFlows(const float *globals, float seconds, std::vector<gpu::RigidConditionalEmission> &rows) const;
  // Existing RGB coverage modes in both primary and continuation traversal.
  enum class DiffuseKey : uint32_t { None = 0, Black = 0x40u, White = 0x100u };
  void InitializeEmpty(std::shared_ptr<const native_frontend::Image> neutralImage,
                       uint32_t maxBindlessImages,
                       uint32_t maxMaterials,
                       uint64_t maxImagePixels,
                       uint64_t maxImageBytes,
                       float samplerAnisotropy);

  void Initialize(const PreparedStaticWorld &staticWorld,
                  std::shared_ptr<const native_frontend::Image> neutralImage,
                  uint32_t maxBindlessImages,
                  uint32_t maxMaterials,
                  uint64_t maxImagePixels,
                  uint64_t maxImageBytes);

  void Reset();

  ResidentTextureInfo ResolveImage(const idImage *image,
                                   native_frontend::Image::Usage expectedUsage,
                                   native_frontend::Image::Encoding expectedEncoding,
                                   UnifiedShadingAppend &outShading,
                                   bool allowProjectedZeroBorder = false);

  ResidentTextureInfo ResolveDiffuse(const idImage *, UnifiedShadingAppend &);
  ResidentTextureInfo ResolveWeaponGuiLightImage(idImage *, UnifiedShadingAppend &);
  ResidentTextureInfo ResolveUnitAlphaLightBody(const idImage *, UnifiedShadingAppend &, bool staticArtwork);
  uint32_t EncodeUnitAlphaLightBody(const ResidentTextureInfo &, UnifiedShadingAppend &, bool staticArtwork);

  bool ResolveLayeredEmission(const LayeredEmissionRecipe &, UnifiedShadingAppend &,
                              gpu::RigidConditionalEmission &);

  std::array<uint32_t, 2> EncodeRigidInteractionSwitch(const RigidInteractionRecipe &,
      UnifiedShadingAppend &, ResidentTextureInfo &emissiveInfo);

  uint32_t EnsureNeutralTexture(UnifiedShadingAppend &outShading);

  uint32_t EncodeOrReuseMaterial(const std::vector<uint32_t> &response,
                                 const std::vector<uint32_t> &coverage,
                                 uint32_t skyFlag,
                                 UnifiedShadingAppend &outShading,
                                 bool forceUnique = false);

  // Allocates a unique terminal sky material record (flags = 0x40000 | 8).
  uint32_t EncodeSkyMaterial(UnifiedShadingAppend &outShading);

  // Encodes a classified Opaque or Cutout surface material into Response112 + Coverage48,
  // deduplicating textures and material records. Returns gpu::Absent if the surface
  // cannot be encoded (e.g. cutout missing decodable coverage, or capacity exhausted).
  uint32_t ResolveAndEncodeSurface(const ClassifiedSurfaceMaterial &cls,
                                   UnifiedShadingAppend &outShading,
                                   bool allowEmission = true,
                                   bool uniqueIfEmissive = false,
                                   bool allowEmissiveLightCandidate = true,
                                   ResidentTextureInfo *outEmissiveInfo = nullptr,
                                   bool *outUsedNeutralFallback = nullptr,
                                   bool useEntityEmitterTint = false,
                                  bool conditionalEmitter = false, bool layeredEmitter = false,
                                  bool animatedUv = false, bool skinnedDissolve = false,
                                  bool interactionSwitch = false, DiffuseKey key = DiffuseKey::None);

  // Releases CPU-side pixel byte buffers (packed, rgba, rgba32f) for all textures
  // in an append batch once cmd->writeTexture() has copied them to Vulkan staging.
  static uint64_t ReleaseTexturePixels(UnifiedShadingAppend &append) noexcept;

  float SamplerAnisotropy() const noexcept { return samplerAnisotropy_; }
  uint32_t TotalMaterials() const noexcept { return nextMaterialIndex_; }
  uint32_t TotalImages() const noexcept { return nextImageIndex_; }
  const UnifiedShadingStats &Stats() const noexcept { return stats_; }

private:
  struct Flow { const idMaterial *material; uint64_t identity, revision; };
  std::vector<Flow> flows_;
  uint32_t maxBindlessImages_ = 2048;

  uint32_t maxMaterials_ = 8192;
  uint64_t maxImagePixels_ = 0;
  uint64_t maxImageBytes_ = 0;
  float samplerAnisotropy_ = 1.0f;

  std::shared_ptr<const native_frontend::Image> neutralImage_;
  uint32_t neutralTextureIndex_ = gpu::Absent;
  uint32_t nextMaterialIndex_ = 0;
  uint32_t nextImageIndex_ = 0;

  // Persistent deduplication maps (CPU pixel buffers are NOT retained here).
  std::unordered_map<const idImage *, ResidentTextureInfo> nativeImageCache_;
  std::map<std::pair<uint64_t, uint64_t>, ResidentTextureInfo> revisionImageCache_;
  std::map<std::pair<std::vector<uint32_t>, std::vector<uint32_t>>, uint32_t> materialCache_;
  std::unordered_map<uint32_t, bool> unitAlphaLightImages_;
  std::map<std::pair<uint64_t, uint64_t>, ResidentTextureInfo> weaponGuiLightImages_;
  UnifiedShadingStats stats_{};
};

} // namespace renderer_clean
