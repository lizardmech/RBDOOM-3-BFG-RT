// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "UnifiedShadingCache.h"
#include "NativeSkyWobble.h"
#include "NativeSourceProvider.h"
#include "../RenderCommon.h"
#include "../BinaryImage.h"
#include <algorithm>
#include <cstring>

namespace renderer_clean {
namespace {

uint32_t PackWord(float v) noexcept {
  uint32_t out = 0;
  std::memcpy(&out, &v, sizeof(out));
  return out;
}

void PackFloat4(std::vector<uint32_t> &v, size_t offset,
                float x, float y, float z, float w) noexcept {
  v[offset + 0] = PackWord(x);
  v[offset + 1] = PackWord(y);
  v[offset + 2] = PackWord(z);
  v[offset + 3] = PackWord(w);
}

} // namespace

void UnifiedShadingCache::InitializeEmpty(
    std::shared_ptr<const native_frontend::Image> neutralImage,
    uint32_t maxBindlessImages,
    uint32_t maxMaterials,
    uint64_t maxImagePixels,
    uint64_t maxImageBytes,
    float samplerAnisotropy) {
  Reset();
  neutralImage_ = std::move(neutralImage);
  maxBindlessImages_ = maxBindlessImages;
  maxMaterials_ = maxMaterials;
  maxImagePixels_ = maxImagePixels;
  maxImageBytes_ = maxImageBytes;
  samplerAnisotropy_ = samplerAnisotropy >= 1.0f
      ? samplerAnisotropy
      : float(std::max(1, cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering")));
}

void UnifiedShadingCache::Initialize(const PreparedStaticWorld &staticWorld,
                                     std::shared_ptr<const native_frontend::Image> neutralImage,
                                     uint32_t maxBindlessImages,
                                     uint32_t maxMaterials,
                                     uint64_t maxImagePixels,
                                     uint64_t maxImageBytes) {
  const float aniso = staticWorld.hasSampler
      ? staticWorld.sampler.anisotropy
      : float(std::max(1, cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering")));
  InitializeEmpty(std::move(neutralImage), maxBindlessImages, maxMaterials,
                  maxImagePixels, maxImageBytes, aniso);

  nextImageIndex_ = uint32_t(staticWorld.textures.size());
  for (uint32_t i = 0; i < staticWorld.textures.size(); ++i) {
    const auto &tex = staticWorld.textures[i];
    if (!tex.source || !tex.source->revision.Valid()) continue;
    ResidentTextureInfo info;
    info.bindlessIndex = i;
    info.width = tex.source->width;
    info.height = tex.source->height;
    info.revision = tex.source->revision;
    info.usage = tex.source->usage;
    info.encoding = tex.source->encoding;
    info.packedFormat = tex.source->packedFormat;
    info.nativeRmao = tex.source->nativeRmao;
    info.nativeBlackSpecular = tex.source->nativeBlackSpecular;
    info.repeat = tex.source->RetainedMaterialSampler().repeat;
    info.valid = true;
    revisionImageCache_.emplace(
        std::make_pair(tex.source->revision.identity, tex.source->revision.revision), info);
    if (neutralImage_ && tex.source->revision == neutralImage_->revision) {
      neutralTextureIndex_ = i;
    }
  }

  const uint32_t staticMaterialCount = uint32_t(staticWorld.responses.size() / 28);
  nextMaterialIndex_ = staticMaterialCount;
  for (uint32_t m = 0; m < staticMaterialCount; ++m) {
    // Do not alias sky or emissive static rows (sky/emissive rows carry per-owner energy).
    const uint32_t flags = staticWorld.responses[size_t(m) * 28 + 14];
    if ((flags & (0x40000u | 8u)) != 0u) continue;
    std::vector<uint32_t> resp(staticWorld.responses.begin() + size_t(m) * 28,
                               staticWorld.responses.begin() + size_t(m + 1) * 28);
    std::vector<uint32_t> cov(staticWorld.coverage.begin() + size_t(m) * 12,
                              staticWorld.coverage.begin() + size_t(m + 1) * 12);
    materialCache_.try_emplace(std::make_pair(std::move(resp), std::move(cov)), m);
  }
}

void UnifiedShadingCache::ResolveFlow(const idMaterial &m, ClassifiedSurfaceMaterial &cls) {
  auto flow = cls;
  if (!FindOpaqueFlow(m,flow)) return;
  flow.flowSlot = RegisterAnimation(m);
  if (flow.flowSlot != gpu::Absent) cls = flow;
}

// Reserve a single tail row per declaration, independent of surface count.
uint32_t UnifiedShadingCache::RegisterAnimation(const idMaterial &m) {
  const auto identity = m.CleanLifetimeIdentity(), revision = m.CleanMutationVersion();
  size_t slot = 0;
  for (const auto &entry : flows_) {
    if (entry.material == &m && entry.identity == identity && entry.revision == revision) break;
    ++slot;
  }
  if (slot == gpu::FlowLimit) return gpu::Absent;
  if (slot == flows_.size()) flows_.push_back({&m,identity,revision});
  return uint32_t(slot);
}

void UnifiedShadingCache::EvaluateFlows(const float *globals, float seconds,
    std::vector<gpu::RigidConditionalEmission> &rows) const {
  rows.resize(flows_.size());
  for (size_t i=0;i<flows_.size();++i) {
    const auto &entry = flows_[i];
    const auto &m = *entry.material;
    rows[i] = {};
    if (m.CleanLifetimeIdentity()!=entry.identity || m.CleanMutationVersion()!=entry.revision ||
        !m.CleanMutationComplete()) continue;
    if (m.GetStage(0)->texture.texgen==TG_WOBBLESKY_CUBE) {
      idVec3 axes[3];
      EvaluateWobbleAxes(m.ConstantRegisters(),m.GetTexGenRegisters(),seconds,axes);
      for (int j=0;j<3;++j) for (int k=0;k<3;++k) rows[i].Layer(j)[k]=axes[j][k];
    } else {
      EvaluateFlow(m,globals,seconds,rows[i]);
    }
  }
}

void UnifiedShadingCache::Reset() {
  flows_.clear();
  neutralImage_.reset();
  neutralTextureIndex_ = gpu::Absent;
  nextMaterialIndex_ = 0;
  nextImageIndex_ = 0;
  nativeImageCache_.clear();
  revisionImageCache_.clear();
  unitAlphaLightImages_.clear();
  weaponGuiLightImages_.clear();
  materialCache_.clear();
  stats_ = {};
}

// A light lookup uses the native encoded texels, independently of the material
// cache's usage, addressing and mip contract. Only level zero is published.
ResidentTextureInfo UnifiedShadingCache::ResolveWeaponGuiLightImage(
    idImage *image, UnifiedShadingAppend &shading) {
  using I = native_frontend::Image;
  if (!image || image->IsDefaulted() || image->GetCubeFiles() != CF_2D ||
      (image->GetDeclaredFilter() != TF_DEFAULT && image->GetDeclaredFilter() != TF_LINEAR) ||
      (image->GetDeclaredRepeat() != TR_CLAMP && image->GetDeclaredRepeat() != TR_CLAMP_TO_ZERO))
    return {};

  auto revision = NativeSourceProvider::PeekImageRevision(image);
  if (!revision.identity) {
    NativeSourceProvider provider(0, 1);
    if (provider.Track(*image)) return {};
    revision = NativeSourceProvider::PeekImageRevision(image);
    if (!revision.identity) return {};
  }
  // Revision zero is the original authored image before the first invalidation.
  const auto key = std::make_pair(revision.identity, revision.revision);
  const auto [entry, inserted] = weaponGuiLightImages_.try_emplace(key);
  if (!inserted) return entry->second;
  if (nextImageIndex_ >= std::min(maxBindlessImages_, gpu::WorldScreenAtlasTexture)) return {};

  idStr generated = image->GetName();
  idImage::GetGeneratedName(generated, image->GetUsage(), CF_2D);
  idStr path;
  idBinaryImage::GetGeneratedFileName(path, generated);
  idFileLocal file = fileSystem->OpenFileRead(path);
  bimageFile_t header{};
  if (!file || file->Length() < int(sizeof(header)) || file->Length() > 1024 * 1024 ||
      file->Read(&header, sizeof(header)) != sizeof(header)) return {};
  idSwapClass<bimageFile_t> swap;
  swap.Big(header.headerMagic);
  swap.Big(header.textureType);
  swap.Big(header.format);
  swap.Big(header.colorFormat);
  swap.Big(header.width);
  swap.Big(header.height);
  swap.Big(header.numLevels);
  const bool rgb565 = header.format == FMT_RGB565;
  if ((header.headerMagic != BIMAGE_MAGIC && header.headerMagic != BIMAGE_MAGIC_BFG) ||
      header.textureType != DTT_2D || header.colorFormat != CFM_DEFAULT ||
      (!rgb565 && header.format != FMT_DXT5 && header.format != FMT_DXT1) ||
      header.width <= 0 || header.height <= 0 || header.width > 256 || header.height > 256 ||
      !I::ValidMipCount(header.width, header.height, header.numLevels)) return {};

  for (int level = 0; level < header.numLevels; ++level) {
    bimageImage_t mip{};
    if (file->Read(&mip, sizeof(mip)) != sizeof(mip)) return {};
    idSwapClass<bimageImage_t> mipSwap;
    mipSwap.Big(mip.level);
    mipSwap.Big(mip.destZ);
    mipSwap.Big(mip.width);
    mipSwap.Big(mip.height);
    mipSwap.Big(mip.dataSize);
    const int width = std::max(1, header.width >> level);
    const int height = std::max(1, header.height >> level);
    const int blockBytes = header.format == FMT_DXT1 ? 8 : 16;
    const int bytes = rgb565 ? width * height * 2 : ((width+3)/4) * ((height+3)/4) * blockBytes;
    if (mip.level != level || mip.destZ != 0 || mip.width != width || mip.height != height ||
        mip.dataSize != bytes || bytes > file->Length() - file->Tell() ||
        file->Seek(bytes, FS_SEEK_CUR) != 0) return {};
  }
  if (file->Tell() != file->Length() || file->Seek(0, FS_SEEK_SET) != 0) return {};
  idBinaryImage binary(generated);
  if (!binary.LoadFromGeneratedFile(file, FILE_NOT_FOUND_TIMESTAMP) ||
      binary.GetFileHeader().format != (rgb565 ? FMT_RGBA8 : header.format)) return {};
  const auto &mip = binary.GetImageHeader(0);

  auto source = std::make_shared<I>();
  source->width = uint32_t(header.width);
  source->height = uint32_t(header.height);
  source->revision = revision;
  source->packedFormat = rgb565 ? I::PackedFormat::Rgba8
      : header.format == FMT_DXT1 ? I::PackedFormat::BC1 : I::PackedFormat::BC3;
  const uint32_t pitch = rgb565 ? source->width*4 : ((source->width+3)/4) *
      (header.format == FMT_DXT1 ? 8u : 16u);
  const uint32_t rows = rgb565 ? source->height : (source->height+3)/4;
  const uint32_t bytes = pitch*rows;
  if (mip.dataSize < int(bytes)) return {};
  const auto *pixels = binary.GetImageData(0);
  source->packed.assign(pixels, pixels + bytes);
  source->mips.push_back({source->width, source->height, 0, bytes, pitch});

  ResidentTextureInfo info;
  info.width = source->width;
  info.height = source->height;
  info.revision = revision;
  info.packedFormat = source->packedFormat;
  info.bindlessIndex = nextImageIndex_;
  info.repeat = false;
  info.valid = true;
  PreparedStaticTexture tex;
  tex.source = std::move(source);
  tex.packed = true;
  shading.textures.push_back(std::move(tex));
  ++nextImageIndex_;
  ++stats_.totalImagesAdded;
  entry->second = info;
  return info;
}

ResidentTextureInfo UnifiedShadingCache::ResolveUnitAlphaLightBody(
    const idImage *image, UnifiedShadingAppend &shading, bool staticArtwork) {
  using I = native_frontend::Image;
  if (!image || (image->GetDeclaredRepeat() != TR_CLAMP &&
                 !(staticArtwork && image->GetDeclaredRepeat() == TR_REPEAT))) return {};
  const auto info = ResolveImage(image, I::Usage::Emission, I::Encoding::Rgba, shading);
  if (!info.valid || !info.revision.Valid() || info.packedFormat != I::PackedFormat::BC3 ||
      !(NativeSourceProvider::PeekImageRevision(image) == info.revision)) return {};
  if (const auto it = unitAlphaLightImages_.find(info.bindlessIndex); it != unitAlphaLightImages_.end())
    return it->second ? info : ResidentTextureInfo{};

  std::shared_ptr<const I> source;
  if (info.bindlessIndex >= shading.imageBase &&
      info.bindlessIndex - shading.imageBase < shading.textures.size()) {
    source = shading.textures[info.bindlessIndex - shading.imageBase].source;
  }
  // An already resident image without retained proof cannot be certified by
  // decoding it again: reloading would revoke the resident image revision.
  const bool certified = source && source->revision == info.revision && source->HasUnitBc3Alpha();
  unitAlphaLightImages_.emplace(info.bindlessIndex, certified);
  return certified ? info : ResidentTextureInfo{};
}

uint32_t UnifiedShadingCache::EncodeUnitAlphaLightBody(
    const ResidentTextureInfo &texture, UnifiedShadingAppend &shading, bool staticArtwork) {
  std::vector<uint32_t> response(28), coverage(12);
  for (unsigned word = 8; word < 12; ++word) response[word] = gpu::Absent;
  response[12] = texture.bindlessIndex;
  response[14] = gpu::MaterialUnitAlphaLightBody;
  response[23] = texture.width;
  response[24] = texture.height;
  // This unlit response has no editor key. classification0 selects the
  // reference lamp (0) or a static sRGB picture with clamp (1) / repeat (2).
  response[25] = staticArtwork ? (texture.repeat ? 2u : 1u) : 0u;
  coverage[0] = response[14];
  coverage[1] = coverage[2] = gpu::Absent;
  return EncodeOrReuseMaterial(response, coverage, 0u, shading, true);
}

uint32_t UnifiedShadingCache::EnsureNeutralTexture(UnifiedShadingAppend &outShading) {
  if (neutralTextureIndex_ != gpu::Absent) return neutralTextureIndex_;
  if (!neutralImage_ || nextImageIndex_ >= maxBindlessImages_) return gpu::Absent;
  PreparedStaticTexture tex;
  tex.source = neutralImage_;
  tex.packed = !neutralImage_->packed.empty();
  const uint32_t idx = nextImageIndex_++;
  outShading.textures.push_back(std::move(tex));
  neutralTextureIndex_ = idx;
  ++stats_.totalImagesAdded;
  return idx;
}

ResidentTextureInfo UnifiedShadingCache::ResolveImage(
    const idImage *image,
    native_frontend::Image::Usage expectedUsage,
    native_frontend::Image::Encoding expectedEncoding,
    UnifiedShadingAppend &outShading,
    bool allowProjectedZeroBorder) {
  ResidentTextureInfo invalid{};
  if (!image || image->IsDefaulted() ||
      (image->GetDeclaredRepeat()==TR_CLAMP_TO_ZERO && !allowProjectedZeroBorder)) return invalid;

  auto cached = nativeImageCache_.find(image);
  if (cached != nativeImageCache_.end()) {
    const auto &info = cached->second;
    if (info.valid && info.usage == expectedUsage && info.encoding == expectedEncoding) {
      return info;
    }
    return invalid;
  }

  {
    const auto rev = NativeSourceProvider::PeekImageRevision(image);
    if (rev.Valid()) {
      auto byRev = revisionImageCache_.find({rev.identity, rev.revision});
      if (byRev != revisionImageCache_.end()) {
        nativeImageCache_.emplace(image, byRev->second);
        const auto &info = byRev->second;
        if (info.valid && info.usage == expectedUsage && info.encoding == expectedEncoding) {
          return info;
        }
        return invalid;
      }
    }
  }

  if (nextImageIndex_ >= maxBindlessImages_) {
    nativeImageCache_.emplace(image, invalid);
    return invalid;
  }

  auto *mutableImage = const_cast<idImage *>(image);
  NativeSourceProvider tempProvider(0, 1);
  if (tempProvider.Track(*mutableImage) ||
      tempProvider.LoadImageCpu(*mutableImage, maxImagePixels_, maxImageBytes_, true, allowProjectedZeroBorder)) {
    nativeImageCache_.emplace(image, invalid);
    return invalid;
  }
  std::shared_ptr<const native_frontend::Image> ready = tempProvider.OwnReadyImage(image);
  const bool usableSampler = ready &&
      ready->filter == native_frontend::Filter::Linear &&
      ready->packedFormat != native_frontend::Image::PackedFormat::None &&
      ready->sampler.minLinear && ready->sampler.magLinear && ready->sampler.mipLinear &&
      ready->RetainedMaterialSampler().anisotropy == samplerAnisotropy_ &&
      !ready->packed.empty();
  if (!usableSampler) {
    nativeImageCache_.emplace(image, invalid);
    return invalid;
  }

  if (ready->revision.Valid()) {
    auto byRev = revisionImageCache_.find({ready->revision.identity, ready->revision.revision});
    if (byRev != revisionImageCache_.end()) {
      nativeImageCache_.emplace(image, byRev->second);
      const auto &info = byRev->second;
      if (info.valid && info.usage == expectedUsage && info.encoding == expectedEncoding) {
        return info;
      }
      return invalid;
    }
  }

  ResidentTextureInfo info;
  info.bindlessIndex = nextImageIndex_++;
  info.width = ready->width;
  info.height = ready->height;
  info.revision = ready->revision;
  info.usage = ready->usage;
  info.encoding = ready->encoding;
  info.packedFormat = ready->packedFormat;
  info.nativeRmao = ready->nativeRmao;
  info.nativeBlackSpecular = ready->nativeBlackSpecular;
  info.repeat = ready->RetainedMaterialSampler().repeat;
  info.valid = true;

  PreparedStaticTexture tex;
  tex.source = std::move(ready);
  tex.packed = true;
  outShading.textures.push_back(std::move(tex));
  ++stats_.totalImagesAdded;

  if (outShading.textures.back().source->revision.Valid()) {
    const auto rev = outShading.textures.back().source->revision;
    revisionImageCache_.emplace(std::make_pair(rev.identity, rev.revision), info);
  }
  nativeImageCache_.emplace(image, info);

  if (info.usage == expectedUsage && info.encoding == expectedEncoding) {
    return info;
  }
  return invalid;
}

uint32_t UnifiedShadingCache::EncodeOrReuseMaterial(const std::vector<uint32_t> &response,
                                                    const std::vector<uint32_t> &coverage,
                                                    uint32_t skyFlag,
                                                    UnifiedShadingAppend &outShading,
                                                    bool forceUnique) {
  if (!forceUnique) {
    auto key = std::make_pair(response, coverage);
    auto it = materialCache_.find(key);
    if (it != materialCache_.end()) {
      return it->second;
    }
    if (nextMaterialIndex_ >= maxMaterials_) {
      return gpu::Absent;
    }
    const uint32_t matIdx = nextMaterialIndex_++;
    materialCache_.emplace(std::move(key), matIdx);
    outShading.responses.insert(outShading.responses.end(), response.begin(), response.end());
    outShading.coverage.insert(outShading.coverage.end(), coverage.begin(), coverage.end());
    outShading.skyMaterialFlags.push_back(skyFlag);
    ++stats_.totalMaterialsAdded;
    return matIdx;
  }
  if (nextMaterialIndex_ >= maxMaterials_) {
    return gpu::Absent;
  }
  const uint32_t matIdx = nextMaterialIndex_++;
  outShading.responses.insert(outShading.responses.end(), response.begin(), response.end());
  outShading.coverage.insert(outShading.coverage.end(), coverage.begin(), coverage.end());
  outShading.skyMaterialFlags.push_back(skyFlag);
  ++stats_.totalMaterialsAdded;
  return matIdx;
}

uint32_t UnifiedShadingCache::EncodeSkyMaterial(UnifiedShadingAppend &outShading) {
  std::vector<uint32_t> response(28, 0u);
  std::vector<uint32_t> coverage(12, 0u);
  PackFloat4(response, 0, 1.0f, 1.0f, 1.0f, 1.0f);
  PackFloat4(response, 4, 1.0f, 1.0f, 1.0f, 1.0f);
  for (unsigned i = 8; i <= 12; ++i) response[i] = gpu::Absent;
  response[14] = 0x40000u | 8u;
  for (unsigned i = 15; i < 25; ++i) response[i] = 1u;
  coverage[0] = gpu::CandidateSkyAperture;
  coverage[1] = coverage[2] = gpu::Absent;
  for (unsigned i = 4; i < 8; ++i) coverage[i] = 1u;
  PackFloat4(coverage, 8, 1.0f, 1.0f, 1.0f, 1.0f);
  return EncodeOrReuseMaterial(response, coverage, 1u, outShading, true);
}

ResidentTextureInfo UnifiedShadingCache::ResolveDiffuse(const idImage *image, UnifiedShadingAppend &outShading) {
  using I = native_frontend::Image;
  auto info = ResolveImage(image, I::Usage::Diffuse, I::Encoding::YCoCg, outShading);
  if (!info.valid && image) info = ResolveImage(image, I::Usage::Diffuse, I::Encoding::Rgba, outShading);
  if (!info.valid && image) info = ResolveImage(image, I::Usage::Emission, I::Encoding::Rgba, outShading);
  return info;
}

uint32_t UnifiedShadingCache::ResolveAndEncodeSurface(const ClassifiedSurfaceMaterial &cls,
                                                      UnifiedShadingAppend &outShading,
                                                      bool allowEmission,
                                                      bool uniqueIfEmissive,
                                                      bool allowEmissiveLightCandidate,
                                                      ResidentTextureInfo *outEmissiveInfo,
                                                      bool *outUsedNeutralFallback,
                                                      bool useEntityEmitterTint,
                                                      bool conditionalEmitter, bool layeredEmitter, bool animatedUv,
                                                      bool skinnedDissolve, bool interactionSwitch, DiffuseKey key) {
  using I = native_frontend::Image;
  if (outEmissiveInfo) *outEmissiveInfo = {};
  if (outUsedNeutralFallback) *outUsedNeutralFallback = false;

  ResidentTextureInfo diffuseInfo = ResolveDiffuse(cls.diffuse, outShading);
  bool forceDebugAlbedo = false;
  const bool isCutout = (cls.surfaceClass == SurfaceClass::Cutout);
  if (!diffuseInfo.valid) {
    if (isCutout || interactionSwitch || skinnedDissolve) {
      return gpu::Absent;
    }
    const uint32_t neutralIdx = EnsureNeutralTexture(outShading);
    if (neutralIdx == gpu::Absent) return gpu::Absent;
    diffuseInfo.bindlessIndex = neutralIdx;
    diffuseInfo.width = 4;
    diffuseInfo.height = 4;
    diffuseInfo.encoding = I::Encoding::YCoCg;
    diffuseInfo.valid = true;
    forceDebugAlbedo = (cls.diffuse == nullptr && !cls.emissiveEnabled);
    if (outUsedNeutralFallback) *outUsedNeutralFallback = true;
  }

  ResidentTextureInfo coverageInfo{};
  if (key != DiffuseKey::None) {
    if (!isCutout || diffuseInfo.encoding != I::Encoding::Rgba) return gpu::Absent;
    coverageInfo = diffuseInfo;
  } else if (isCutout) {
    if (cls.standaloneAlphaMask) {
      coverageInfo = ResolveImage(cls.coverage, I::Usage::Emission, I::Encoding::Rgba, outShading);
      if (!coverageInfo.valid || coverageInfo.packedFormat != I::PackedFormat::BC3) {
        coverageInfo = ResolveImage(cls.coverage, I::Usage::Diffuse, I::Encoding::Rgba, outShading);
        if (!coverageInfo.valid || coverageInfo.packedFormat != I::PackedFormat::BC3) {
          coverageInfo = {};
        }
      }
    } else {
      coverageInfo = ResolveImage(cls.coverage, I::Usage::Coverage, I::Encoding::GreenAlpha, outShading);
      if (!coverageInfo.valid || coverageInfo.packedFormat != I::PackedFormat::BC1) {
        coverageInfo = ResolveImage(cls.coverage, I::Usage::Emission, I::Encoding::Rgba, outShading);
        if (!coverageInfo.valid || coverageInfo.packedFormat != I::PackedFormat::BC3) {
          coverageInfo = ResolveImage(cls.coverage, I::Usage::Diffuse, I::Encoding::Rgba, outShading);
          if (!coverageInfo.valid || coverageInfo.packedFormat != I::PackedFormat::BC3) {
            coverageInfo = {};
          }
        }
      }
    }
    if (!coverageInfo.valid) {
      return gpu::Absent;
    }
  }

  ResidentTextureInfo normalInfo = ResolveImage(cls.normal, I::Usage::Normal, I::Encoding::NormalWY, outShading);
  ResidentTextureInfo specularInfo = ResolveImage(cls.specular, I::Usage::Specular, I::Encoding::Rgba, outShading);
  if (skinnedDissolve && (!cls.diffuse || forceDebugAlbedo || !normalInfo.valid || !specularInfo.valid)) return gpu::Absent;
  if (interactionSwitch && (!diffuseInfo.repeat || !normalInfo.valid ||
      !normalInfo.repeat || !specularInfo.valid || !specularInfo.repeat))
    return gpu::Absent;
  ResidentTextureInfo emissiveInfo{};
  if (allowEmission && cls.emissiveEnabled && cls.emissive) {
    emissiveInfo = ResolveImage(cls.emissive, I::Usage::Emission, I::Encoding::Rgba, outShading);
    if (!emissiveInfo.valid) {
      emissiveInfo = ResolveImage(cls.emissive, I::Usage::Diffuse, I::Encoding::Rgba, outShading);
    }
    if (!emissiveInfo.valid) {
      emissiveInfo = ResolveImage(cls.emissive, I::Usage::Specular, I::Encoding::Rgba, outShading);
    }
  }

  std::vector<uint32_t> response(28, 0u);
  std::vector<uint32_t> coverage(12, 0u);
  PackFloat4(response, 0, cls.diffuseTint[0], cls.diffuseTint[1], cls.diffuseTint[2], 1.0f);
  PackFloat4(response, 4, 0.0f, 0.0f, 0.0f, 1.0f);
  for (unsigned i = 8; i <= 12; ++i) response[i] = gpu::Absent;
  for (unsigned i = 15; i < 25; ++i) response[i] = 1u;
  coverage[1] = coverage[2] = gpu::Absent;
  for (unsigned i = 4; i < 8; ++i) coverage[i] = 1u;
  PackFloat4(coverage, 8, 1.0f, 1.0f, 1.0f, 1.0f);

  response[8] = diffuseInfo.bindlessIndex;
  response[15] = diffuseInfo.width;
  response[16] = diffuseInfo.height;
  if (normalInfo.valid) {
    response[10] = normalInfo.bindlessIndex;
    response[19] = normalInfo.width;
    response[20] = normalInfo.height;
  }
  if (specularInfo.valid) {
    response[11] = specularInfo.bindlessIndex;
    response[21] = specularInfo.width;
    response[22] = specularInfo.height;
  }
  response[14] = (diffuseInfo.encoding == I::Encoding::YCoCg) ? 2u : 0u;
  if (forceDebugAlbedo) {
    response[14] |= 0x80u; // RT_SMOKE_MATERIAL_FORCE_DEBUG_ALBEDO
  }
  if (!cls.pureAdditiveEmitter) response[25] |= cls.editorMaterialKey << 16;
  response[26] = (2u << 18) | ((specularInfo.nativeRmao ? 1u : 2u) << 10);

  if (animatedUv) {
    if (diffuseInfo.encoding != I::Encoding::YCoCg || forceDebugAlbedo ||
        coverageInfo.encoding != I::Encoding::GreenAlpha || !normalInfo.valid || !specularInfo.valid)
      return gpu::Absent;
    response[14] |= gpu::MaterialAnimatedUv;
  }
  if (cls.flowSlot != gpu::Absent) {
    if (isCutout || forceDebugAlbedo || !normalInfo.valid || !specularInfo.valid ||
        (allowEmission && cls.emissiveEnabled && !emissiveInfo.valid)) return gpu::Absent;
    if (!cls.diffuse && outUsedNeutralFallback) *outUsedNeutralFallback = false;
    // Opaque responses have no alpha texture. Candidate traversal stays opaque.
    response[14] |= gpu::MaterialAnimatedUv;
    response[17] = cls.flowSlot;
  }
  const bool hasEmissive = emissiveInfo.valid;
  if (interactionSwitch) {
    if (!hasEmissive) return gpu::Absent;
    response[14] |= gpu::MaterialRigidInteractionSwitch;
  }
  if (hasEmissive) {
    PackFloat4(response, 4, cls.emissiveColor[0], cls.emissiveColor[1], cls.emissiveColor[2], 1.0f);
    response[12] = emissiveInfo.bindlessIndex;
    const bool lightCandidate = cls.emissiveLightCandidate && allowEmissiveLightCandidate;
    response[14] |= 8u | gpu::MaterialNativeAdditiveSrgb | (lightCandidate ? 0x20000u : 0u);
    if (!cls.pureAdditiveEmitter) {
      response[14] |= gpu::MaterialOpaqueEmitter;
    }
    if (conditionalEmitter) response[14] |= gpu::MaterialRigidConditionalEmitter;
    if (layeredEmitter) response[14] |= gpu::MaterialLayeredEmitter;
    if (useEntityEmitterTint) {
      response[14] |= gpu::MaterialRigidEmitterTint;
    }
    response[23] = emissiveInfo.width;
    response[24] = emissiveInfo.height;
    if (outEmissiveInfo) *outEmissiveInfo = emissiveInfo;
  }

  if (isCutout) {
    response[9] = coverageInfo.bindlessIndex;
    response[13] = PackWord(cls.alphaCutoff);
    response[14] |= 1u | uint32_t(key);
    response[17] = coverageInfo.width;
    response[18] = coverageInfo.height;
    const unsigned fields[12] = {14, 9, 8, 13, 17, 18, 15, 16, 0, 1, 2, 3};
    for (unsigned lane = 0; lane < 12; ++lane) {
      coverage[lane] = response[fields[lane]];
    }
  }

  if (skinnedDissolve) {
    response[14] |= gpu::MaterialSkinnedDissolve;
    coverage[0] |= gpu::MaterialSkinnedDissolve;
  }
  if (conditionalEmitter && hasEmissive) coverage[0] |= gpu::MaterialRigidConditionalEmitter;

  const bool useSecondarySpecUv = isCutout && cls.specularUsesSecondaryUv &&
                                  normalInfo.valid && specularInfo.valid &&
                                  !specularInfo.nativeBlackSpecular;
  if (useSecondarySpecUv) {
    response[14] |= gpu::MaterialSpecularSecondaryUv;
  }

  // Preserve the coverage row and all emitter bindings. Only the committed
  // material response uses the artwork as reflectance.
  if (cls.additiveArtwork && !cls.hasPrimaryUv && !animatedUv && !skinnedDissolve && !interactionSwitch) {
    auto artwork = cls.additiveArtwork == cls.emissive ? emissiveInfo : ResidentTextureInfo{};
    if (!artwork.valid) artwork = ResolveDiffuse(cls.additiveArtwork, outShading);
    if (!artwork.valid) artwork = ResolveImage(cls.additiveArtwork, I::Usage::Specular, I::Encoding::Rgba, outShading);
    if (artwork.valid && artwork.encoding == I::Encoding::Rgba && artwork.repeat) {
      response[8] = artwork.bindlessIndex;
      response[15] = artwork.width;
      response[16] = artwork.height;
      response[14] &= ~(2u | 0x80u); // Artwork uses neither YCoCg nor debug albedo.
      response[14] |= gpu::MaterialAdditiveArtwork;
      response[26] |= cls.artworkPower;
      response[25] |= cls.editorMaterialKey << 16;
      if (outUsedNeutralFallback) *outUsedNeutralFallback = false;
    }
  }

  // Two remapped surfaces can share their living response but select
  // different burn textures. Their per-instance rows key on material index.
  return EncodeOrReuseMaterial(response, coverage, 1u, outShading,
      skinnedDissolve || animatedUv || (uniqueIfEmissive && hasEmissive));
}

std::array<uint32_t, 2> UnifiedShadingCache::EncodeRigidInteractionSwitch(
    const RigidInteractionRecipe &recipe, UnifiedShadingAppend &shading,
    ResidentTextureInfo &emissiveInfo) {
  // Reserve the existing response budget for a complete pair. Both responses use
  // the same deduplicated image cache, including their shared emission image.
  if (recipe.alternateCondition < 0 || uint64_t(nextMaterialIndex_) + 2 > maxMaterials_ ||
      uint64_t(nextMaterialIndex_) + 2 > (1u << 24)) return {gpu::Absent, gpu::Absent};
  using I = native_frontend::Image;
  const auto &canonical = recipe.branches[0];
  const auto diffuse = ResolveDiffuse(canonical.diffuse, shading);
  const auto normal = ResolveImage(canonical.normal, I::Usage::Normal, I::Encoding::NormalWY, shading);
  const auto specular = ResolveImage(canonical.specular, I::Usage::Specular, I::Encoding::Rgba, shading);
  if (!diffuse.valid || !diffuse.repeat || !normal.valid || !normal.repeat ||
      !specular.valid || !specular.repeat) return {gpu::Absent, gpu::Absent};

  const auto encode = [&](const auto &branch, bool unique, ResidentTextureInfo *emission) {
    return ResolveAndEncodeSurface(branch, shading, true, unique, true, emission, nullptr,
                                  false, false, true, false, false, true);
  };
  // Only the canonical record carries lookup identity for this surface.
  const auto alternate = encode(recipe.branches[1], false, nullptr);
  if (alternate == gpu::Absent) return {gpu::Absent, gpu::Absent};
  const auto base = encode(recipe.branches[0], true, &emissiveInfo);
  return base == gpu::Absent ? std::array<uint32_t, 2>{gpu::Absent, gpu::Absent}
                             : std::array<uint32_t, 2>{base, alternate};
}

bool UnifiedShadingCache::ResolveLayeredEmission(const LayeredEmissionRecipe &recipe,
    UnifiedShadingAppend &shading, gpu::RigidConditionalEmission &row) {
  using I = native_frontend::Image;
  if (!recipe.images[0]) return false;
  for (unsigned layer = 0; layer < recipe.images.size() && recipe.images[layer]; ++layer) {
    const auto *image = recipe.images[layer];
    auto info = ResolveImage(image, I::Usage::Emission, I::Encoding::Rgba, shading);
    if (!info.valid) info = ResolveImage(image, I::Usage::Diffuse, I::Encoding::Rgba, shading);
    if (!info.valid) info = ResolveImage(image, I::Usage::Specular, I::Encoding::Rgba, shading);
    if (!info.valid || !info.repeat) return false;
    row.textures[layer] = info.bindlessIndex;
  }
  return true;
}

uint64_t UnifiedShadingCache::ReleaseTexturePixels(UnifiedShadingAppend &append) noexcept {
  uint64_t freed = 0;
  for (auto &tex : append.textures) {
    if (tex.source) {
      freed += tex.source->ReleasePixelStorage();
    }
    freed += uint64_t(tex.rgba32f.capacity()) * sizeof(float);
    std::vector<float>{}.swap(tex.rgba32f);
  }
  return freed;
}

} // namespace renderer_clean
