// SPDX-License-Identifier: GPL-3.0-or-later
// Typed CPU ownership boundary. No engine/native pointers or GPU wire header.
#pragma once
#include "SceneState.h"
#include "NativeSky.h"
#include "MaterialRegisters.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace renderer_clean {
struct NativeGeometryValidation;
struct NativeOwnedGeometryValidation;
class NativeRetainedScene;
}
namespace native_frontend {
struct Products;
struct ImageRevision {
  uint64_t identity = 0, revision = 0;
  bool Valid() const { return identity && revision; }
  bool operator==(const ImageRevision &b) const {
    return identity == b.identity && revision == b.revision;
  }
};
class SourceRevision;
struct Vertex {
  float position[3], normal[3], tangent[3], bitangent[3], uv[2], sign;
};
struct Geometry {
  struct SkinInfluence { uint32_t joints[4]; float weights[4]; };
  uint32_t skinJointCount = 0;
  std::vector<SkinInfluence> skinInfluences; // Immutable native bind weights.
  // Complete native surface ranges. Identity is (model SourceKey, ordinal)
  // within that immutable revision, never a dense world-instance index. Single
  // surface legacy products use the implicit full range without extra storage.
  struct SurfaceRange {
    uint32_t ordinal, firstVertex, vertexCount, firstIndex, indexCount;
  };
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<SurfaceRange> surfaces;
  std::vector<uint8_t>
      completedDrawVertexBytes; // Optional diagnostic, owned bytes.
};
struct Material {
  // stages/diffuseStage address the authored native declaration. A projected
  // ordinary material may select fewer stages without renumbering that source.
  uint32_t stages = 0, diffuseStage = 0, conditionRegister = 0;
  uint32_t selectedStages = 0; // Zero means all authored stages (legacy products).
  uint32_t SelectedStageCount() const { return selectedStages ? selectedStages : stages; }
  std::array<uint32_t, 4> colorRegisters{};
  MaterialRegisters registers;
  MaterialDeclaration declaration;
  uint32_t editorMaterialKey = 0; // Effective native declaration index + one, scoped to this game.
  // Native constant-register, static-world certificate for the unchanged
  // retained selective anchor predicate. False for unresolved/exported inputs.
  bool staticWorldAnchor = false;
  bool sky=false;
};
enum class Filter { Linear };
enum class Address { Repeat, Clamp };
struct Image {
  static bool ValidMipCount(uint32_t width, uint32_t height, uint64_t levels) {
    if (!width || !height || !levels)
      return false;
    uint32_t extent = width > height ? width : height, maximum = 1;
    while (extent > 1) {
      extent >>= 1;
      ++maximum;
    }
    return levels <= maximum;
  }
  uint32_t width = 0, height = 0;
  Filter filter = Filter::Linear;
  Address address = Address::Repeat;
  std::vector<uint8_t> rgba;
  std::string program;
  ImageRevision
      revision; // Completed native CPU-image owner/revision, if supplied.
  // Optional exact native BC payload. Empty for the accepted RGBA source path.
  struct Mip {
    uint32_t width = 0, height = 0, offset = 0, bytes = 0, rowPitch = 0;
  };
  enum class PackedFormat { None, BC1, BC3, Rgba8 } packedFormat = PackedFormat::None;
  enum class Encoding { Rgba, YCoCg, NormalWY, GreenAlpha } encoding = Encoding::Rgba;
  enum class Usage { Diffuse, Normal, Specular, Coverage, Emission } usage = Usage::Diffuse;
  bool nativeRmao = false;
  bool nativeBlackSpecular = false; // Exact native fast-path intrinsic; no authored specular stage.
  struct Sampler {
    bool minLinear = true, magLinear = true, mipLinear = true, repeat = true;
    float anisotropy = 1;
  } sampler;
  bool HasRetainedMaterialSampler() const {
    // Preserve authored addressing in the owned receipt. The audited RT
    // material readers use frac(uv) and one shared wrap sampler, including
    // for native-clamped ordinary images; this is prototype compatibility.
    const bool addressing = (address == Address::Repeat && sampler.repeat) ||
        (address == Address::Clamp && !sampler.repeat &&
         packedFormat != PackedFormat::None && usage != Usage::Coverage);
    return filter == Filter::Linear && addressing && sampler.minLinear &&
        sampler.magLinear && sampler.mipLinear &&
        std::isfinite(sampler.anisotropy) && sampler.anisotropy >= 1;
  }
  Sampler RetainedMaterialSampler() const {
    auto retained = sampler;
    retained.repeat = true;
    return retained;
  }
  std::vector<Mip> mips;
  std::vector<uint8_t> packed;
  std::string binaryName, resolvedBinaryPath;
  bool HasUnitBc3Alpha() const {
    if (packedFormat != PackedFormat::BC3 || encoding != Encoding::Rgba ||
        !ValidMipCount(width, height, mips.size())) return false;
    uint32_t w = width, h = height;
    for (const auto &mip : mips) {
      const uint64_t row = ((uint64_t(w) + 3) / 4) * 16;
      const uint64_t bytes = row * ((uint64_t(h) + 3) / 4);
      if (mip.width != w || mip.height != h || mip.rowPitch != row || mip.bytes != bytes ||
          uint64_t(mip.offset) + bytes > packed.size()) return false;
      for (uint64_t i = mip.offset; i < uint64_t(mip.offset) + bytes; i += 16) {
        const auto *block = packed.data() + i;
        const unsigned a0 = block[0], a1 = block[1];
        uint64_t selectors = 0;
        for (unsigned byte = 0; byte < 6; ++byte)
          selectors |= uint64_t(block[2 + byte]) << (8 * byte);
        for (unsigned texel = 0; texel < 16; ++texel, selectors >>= 3) {
          const unsigned selector = unsigned(selectors & 7);
          const bool unit = (selector == 0 && a0 == 255) || (selector == 1 && a1 == 255) ||
              (a0 == 255 && a1 == 255 && selector < 6) || (a0 <= a1 && selector == 7);
          if (!unit) return false;
        }
      }
      w = w > 1 ? w / 2 : 1;
      h = h > 1 ? h / 2 : 1;
    }
    return true;
  }
  uint64_t DynamicPayloadBytes() const {
    return uint64_t(rgba.size()) + packed.size() +
           uint64_t(mips.size()) * sizeof(Mip) + program.size() +
           binaryName.size() + resolvedBinaryPath.size();
  }
  uint64_t ReleasePixelStorage() const noexcept {
    const uint64_t freed = uint64_t(rgba.capacity()) + uint64_t(packed.capacity());
    // Pixel vectors are immutable after creation; releasing them after GPU
    // upload preserves all metadata (dimensions, revision, usage, encoding,
    // packedFormat, sampler, mip descriptors) for deduplication and reporting.
    auto *self = const_cast<Image *>(this);
    std::vector<uint8_t>{}.swap(self->rgba);
    std::vector<uint8_t>{}.swap(self->packed);
    return freed;
  }
};
// Geometry owns no material, image or predecessor. Image invalidation therefore
// cannot retain/replace unchanged geometry or unrelated image revisions.
class GeometryRevision {
  friend struct renderer_clean::NativeGeometryValidation;
  friend struct renderer_clean::NativeOwnedGeometryValidation;
  friend class renderer_clean::NativeRetainedScene;
  // Only native admission can certify decoded attributes, by original surface.
  // Bit 1: native indices validated; bit 2: complete retained vertex frame.
  std::vector<uint8_t> nativeValidation_;
  renderer_clean::SourceKey source_;
  Geometry geometry_;
  std::shared_ptr<const Geometry> retainedGeometry_;
  // Closed native construction, distinct from copied validation bits. Public
  // copies can have legitimate mutable wrapper aliases and lose this authority.
  bool privateNativeOrigin_ = false;
  GeometryRevision(renderer_clean::SourceKey source, Geometry &&geometry)
      : source_(source), geometry_(std::move(geometry)) {}
  GeometryRevision(const GeometryRevision &receipt,
                   std::shared_ptr<const Geometry> geometry)
      : nativeValidation_(receipt.nativeValidation_), source_(receipt.source_),
        retainedGeometry_(std::move(geometry)),
        privateNativeOrigin_(receipt.privateNativeOrigin_) {}

public:
  // Public copies retain the original deep-owned isolation contract. Only the
  // serial retained factory can share a privately sealed geometry backing.
  GeometryRevision(const GeometryRevision &other)
      : nativeValidation_(other.nativeValidation_), source_(other.source_),
        geometry_(other.Data()) {}
  GeometryRevision(GeometryRevision &&) noexcept = default;
  GeometryRevision &operator=(const GeometryRevision &other) {
    if(this!=&other)*this=GeometryRevision(other);
    return *this;
  }
  GeometryRevision &operator=(GeometryRevision &&) noexcept = default;
  static std::shared_ptr<const GeometryRevision>
  FromOwned(renderer_clean::SourceKey source, Geometry &&geometry) {
    if (!source.Valid() || geometry.vertices.empty() ||
        geometry.indices.empty())
      return {};
    try {
      return std::shared_ptr<const GeometryRevision>(
          new GeometryRevision(source, std::move(geometry)));
    } catch (const std::bad_alloc &) {
      return {};
    }
  }
  bool HasNativeValidation() const { return !nativeValidation_.empty(); }
  bool HasPrivateNativeOrigin() const { return privateNativeOrigin_; }
  // The third receipt bit marks an original loader-owned rigid payload.
  // Public copies lose private origin even though they retain validation bits.
  bool HasFileBinaryProducer() const {
    return privateNativeOrigin_ && !nativeValidation_.empty() && (nativeValidation_.front() & 4u);
  }
  bool NativeSurfaceValidated(uint32_t ordinal) const {
    return ordinal < nativeValidation_.size() &&
           (nativeValidation_[ordinal] & 2u) != 0;
  }
  bool NativeIndicesValidated(uint32_t ordinal) const {
    return ordinal < nativeValidation_.size() &&
           (nativeValidation_[ordinal] & 1u) != 0;
  }
  renderer_clean::SourceKey Source() const { return source_; }
  const Geometry &Data() const { return retainedGeometry_ ? *retainedGeometry_ : geometry_; }
};
struct SurfaceMaterial {
  uint32_t ordinal = 0;
  Material material;
  ImageRevision imageRevision;
  std::shared_ptr<const Image> image;
  std::shared_ptr<const renderer_clean::NativeSkyStage> sky;
  uint32_t preResolvedMaterial = UINT32_MAX;
  bool diagnosticOmitted =
      false; // Original ordinal retained; no fallback payload.
};
struct OpaqueSurface {
  uint32_t ordinal = 0;
  ImageRevision normalRevision, specularRevision;
  std::shared_ptr<const Image> normal, specular;
  // Optional native cutout coverage; this is not translucent transport.
  ImageRevision coverageRevision;
  std::shared_ptr<const Image> coverage;
  float alphaCutoff = 0;
  bool frontCutout = false;
  bool noEmitterShadow = false; // Keep native policy available for the material editor.
  bool cutoutShadow = false;
  ImageRevision emissionRevision;
  std::shared_ptr<const Image> emission;
  uint32_t emissionWidth = 0, emissionHeight = 0;
  std::array<float,3> emissionColor{}; // Current enabled, nonnegative native RGB.
  uint32_t emissionStage = UINT32_MAX; // Authored ordinal, never a base-stage ordinal.
  bool emissionEnabled = false;
  bool emissionRepeat = false;
  bool singleStageRow = false; // One animated stage using the layered transport.
  uint32_t emissionStageRow = UINT32_MAX;
  bool emissionLightCandidate = true; // Native capture fills the prototype's distinct promotion decision.
  // The second UV pair normally carries bump coordinates. Certified static
  // areas can instead store specular here when bump shares the first pair.
  std::array<float,6> normalUvMatrix{1,0,0,0,1,0};
  bool hasNormalUv = false;
  bool specularUsesSecondaryUv = false;
  bool animatedUv = false;
  float flowDomain = 0;
  uint32_t flowSlot = UINT32_MAX;
  std::array<float,6> primaryUvMatrix{1,0,0,0,1,0}; // Exact original winner/fallback; static bake or current MD5 dispatch.
  bool hasPrimaryUv = false;
  bool implicitSpecular = false; // Selected native default, not an authored specular stage.
};
struct SkinPose {
  renderer_clean::RootStamp stamp;
  renderer_clean::InstanceHandle handle;
  renderer_clean::SourceKey source;
  uint32_t jointCount = 0;
  int32_t nativeOwnerSpawn = -1;
  bool gameOwner = false;
  bool viewWeapon = false;
  int32_t viewId = 0;
  uint32_t collapsedViewmodelVertices = 0;
  std::vector<renderer_clean::gpu::Affine> joints; // Current * native inverse bind, padded as native SIMD.
};
struct Products {
  Geometry geometry;
  Material material;
  Image image;
  renderer_clean::InstanceSnapshot instance;
  uint32_t producerProcessId = 0;
  uint32_t modelLoads = 0, materialEvaluations = 0, imageLoads = 0,
           nativeWarnings = 0;
  bool mutableModelDestroyed = false, nativeServicesShutdown = false;
  // A root owns its current material/instance and shares only immutable source
  // bytes. Legacy/preparation products own geometry/image by value.
  std::shared_ptr<const SourceRevision> sourceRevision;
  std::shared_ptr<const GeometryRevision> geometryRevision;
  std::vector<SurfaceMaterial> surfaceMaterials;
  std::vector<OpaqueSurface> opaqueSurfaces;
  // Explicit current membership with no render payload; never inferred from
  // absent bytes, and never a substitute for unready geometry.
  bool completedEmptyStaticArea = false;
  // Captured native model family, independent of material history flags.
  bool nativeStaticArea = false;
  std::shared_ptr<const SkinPose> skinPose; // Current root only, never a bind-source cache.
  const Geometry &GeometryData() const;
  const Image &ImageData() const;
  // Read-only identity of a privately sealed constant area snapshot. A public
  // Products copy never inherits authority, even when its geometry is shared.
  bool HasPrivateOwnedAreaOrigin(const std::shared_ptr<const Products> &self) const noexcept {
    if(self.get()!=this)return false;
    const auto owner=ownedAreaOrigin_.owner.lock();
    return owner && owner.get()==this && !owner.owner_before(self) && !self.owner_before(owner);
  }
private:
  friend class renderer_clean::NativeRetainedScene;
  struct OwnedAreaOrigin {
    mutable std::weak_ptr<const Products> owner;
    OwnedAreaOrigin()=default;
    OwnedAreaOrigin(const OwnedAreaOrigin &) noexcept {} // Authority is not copied.
    OwnedAreaOrigin(OwnedAreaOrigin &&) noexcept {} // Nor moved to another object.
    OwnedAreaOrigin &operator=(const OwnedAreaOrigin &) noexcept {owner.reset();return *this;}
    OwnedAreaOrigin &operator=(OwnedAreaOrigin &&) noexcept {owner.reset();return *this;}
  };
  OwnedAreaOrigin ownedAreaOrigin_;
  // Retained factories call this only before the sealed object is published.
  // Weak self binding creates no predecessor/root ownership chain or cycle.
  void MarkPrivateOwnedAreaOrigin(const std::shared_ptr<const Products> &self) const {
    if(self.get()==this)ownedAreaOrigin_.owner=self;
  }
};
// Explicit caller-issued revision certificate, never a pointer/name lookup.
// Only a completed, deep-owned preparation product can back a certificate.
class SourceRevision {
  std::shared_ptr<const Products> owned_;
  ImageRevision image_;
  SourceRevision(std::shared_ptr<const Products> p, ImageRevision i)
      : owned_(std::move(p)), image_(i) {}

public:
  static std::shared_ptr<const SourceRevision>
  FromOwned(std::shared_ptr<const Products> p, ImageRevision image) {
    if (!p || p->sourceRevision || !p->instance.source.Valid() ||
        !image.Valid() || p->geometry.vertices.empty() ||
        p->geometry.indices.empty() || p->image.rgba.empty())
      return {};
    try {
      return std::shared_ptr<const SourceRevision>(
          new SourceRevision(std::move(p), image));
    } catch (const std::bad_alloc &) {
      return {};
    }
  }
  renderer_clean::SourceKey Source() const { return owned_->instance.source; }
  ImageRevision ImageKey() const { return image_; }
  const Geometry &GeometryData() const { return owned_->geometry; }
  const Image &ImageData() const { return owned_->image; }
};
inline const Geometry &Products::GeometryData() const {
  return geometryRevision ? geometryRevision->Data()
         : sourceRevision ? sourceRevision->GeometryData()
                          : geometry;
}
inline const Image &Products::ImageData() const {
  return sourceRevision ? sourceRevision->ImageData() : image;
}
// One bounded preloaded native source. Full ownership is transferred by value;
// the returned immutable product survives native model/service destruction.
std::shared_ptr<const Products> LoadPreloadedNative(const std::string &root);
static_assert(sizeof(Vertex) == 60, "Owned completed native CPU vertex");
} // namespace native_frontend
