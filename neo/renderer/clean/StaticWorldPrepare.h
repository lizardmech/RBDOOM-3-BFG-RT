// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeAdmission.h"
#include <atomic>
namespace renderer_clean {
namespace connected::private_detail { struct PreparedUvTestAccess; }
namespace connected::detail { struct UvCategory89Access; }
struct PreparedCurrentUvFactory;
struct RigidArenaLimits {
  uint32_t vertices = 0, indices = 0, sources = 0;
  uint64_t bytes = 0; // Dedicated compact/index/HOT48 scope, not whole-game VRAM.
  bool Enabled() const { return vertices || indices || sources || bytes; }
};
// Explicit preparation capacities, independent of native capture and GPU
// live-plus-retired budgets. No production defaults or loading/retry policy.
struct StaticPrepareLimits {
  uint64_t members = 0, vertices = 0, indices = 0, surfaces = 0, materials = 0,
           textures = 0, imagePixels = 0, payloadBytes = 0;
  RigidArenaLimits rigidArena;
  uint32_t rgbaMaterialVersions = 0; // Opt-in live immutable current-color payload/version capacity.
  struct SkinCapacity {
    uint32_t vertices=0, indices=0, surfaces=0, joints=0;
    uint64_t bytes=0;
    bool Enabled() const {return vertices||indices||surfaces||joints||bytes;}
  } skin;
};
struct Md5Counts {
  uint64_t vertices=0, indices=0, surfaces=0, joints=0;
};
struct Md5Demand {
  RootStamp stamp;
  // Current owners include repeated instances. Bind counts deduplicate explicit
  // source revisions, not native pointers/names. They exclude retired sources.
  Md5Counts current, bind;
  uint64_t owners=0, sources=0;
  bool complete=false;
};
struct Md5BufferPlan {
  gpu::CompactPool pool;
  uint64_t bindBytes=0, indexBytes=0, perSlotBytes=0, totalBytes=0,
           largestBufferBytes=0, allocations=0;
  uint32_t slots=0;
};
struct SceneDemandLimit {
  const char *name;
  uint64_t required=0, allowed=0;
  bool upperBound=false; // A shortfall is advisory until exact packing checks.
};
struct SceneDemand {
  RootStamp stamp;
  uint32_t gpuSlots=0;
  bool complete=false; // Count completeness, never a render/admission certificate.
  uint64_t members=0, emptyMembers=0, staticMembers=0, rigidMembers=0,
      md5Owners=0, sourceRevisions=0, vertices=0, indices=0, nativeIndices=0,
      nativeSurfaces=0, selectedSurfaces=0, omittedSurfaces=0,
      instances=0, geometries=0, materialsUpper=0, textures=0,
      imagePixels=0, maxImagePixels=0, imageBytes=0, rgbaConversionBytes=0,
      nativeImageRevisions=0, sourceImagePayloadBytes=0, maxSourceImagePayloadBytes=0,
      portalAreas=0, portalAdjacencies=0,
      nativeLights=0, activeAnalyticLights=0, eligibleAnalyticLights=0,
      emissiveMaterials=0, emissiveTrianglesUpper=0, skySources=0, skyBytes=0;
  // Exact requested append-arena reservation and active cold upload extents;
  // no AS/device alignment, retired prefixes, staging or whole-game accounting.
  uint64_t rigidReservedBytes=0, rigidMinimumBytes=0,
      geometryUploadBytes=0, lightMinimumBytes=0, emissionReservedBytes=0,
      sceneVersionBytes=0;
  std::vector<SceneDemandLimit> limits;
};
// Count-only cold preflight: walks immutable products, allocates small dedup
// metadata only, no geometry/image payload copies, packing or GPU work. Reports
// every capacity dimension even when several fail. Exact and conservative
// upper-bound demands are labelled; existing admission/packing stays authoritative.
AdmissionError MeasureSceneDemand(const OwnedNativeRoot &,const StaticPrepareLimits &,
                                  uint32_t gpuSlots,SceneDemand &);
// No payload copies/GPU work. A count error still returns the complete current
// root demand; incomplete native products never become a valid measurement.
AdmissionError MeasureMd5Demand(const OwnedNativeRoot &,const StaticPrepareLimits &,Md5Demand &);
// Exact requested buffer byte sizes, excluding driver alignment, BLAS/TLAS,
// staging, native assets and other renderer allocations. Actual GPU requirements
// remain separately charged and checked by the owner.
AdmissionError PlanMd5Buffers(const StaticPrepareLimits::SkinCapacity &,uint32_t slots,Md5BufferPlan &);
bool Md5CompactLayout(uint32_t physical,uint32_t current,uint32_t previous,gpu::CompactPool &);
struct RigidSourceBatch;
struct UnifiedShadingAppend;
struct PreparedSkinBind {
  SourceKey source;
  std::shared_ptr<const native_frontend::GeometryRevision> geometry;
  std::vector<gpu::SkinBindVertex112> vertices;
  std::vector<std::array<float,4>> uvBounds; // Immutable per-surface min U/V, max U/V; worker-computed once.
};
struct PreparedStaticTexture {
  std::shared_ptr<const native_frontend::Image> source;
  float tint[4]{1,1,1,1};
  bool packed=false;
  std::vector<float>
      rgba32f; // Accepted RGBA path: evaluated tint baked before decoding.
};
struct PreparedStaticWorld;
// A complete current tail, never a chain of earlier colors. The fixed catalogue
// owns source geometry and the immutable material/image prefix independently.
struct PreparedRgbaMaterialData;
struct PreparedRgbaMaterialWitness;
struct PreparedRgbaMaterialFactory;
class PreparedRgbaMaterialPayload final {
  friend struct PreparedRgbaMaterialFactory;
  explicit PreparedRgbaMaterialPayload(PreparedRgbaMaterialData &&);
public:
  PreparedRgbaMaterialPayload(const PreparedRgbaMaterialPayload&)=delete;
  PreparedRgbaMaterialPayload& operator=(const PreparedRgbaMaterialPayload&)=delete;
  const std::shared_ptr<const PreparedStaticWorld> catalogue;
  const uint32_t fixedMaterialCount,fixedImageCount;
  const std::vector<uint32_t> responses,coverage,skyMaterialFlags;
  const std::vector<PreparedStaticTexture> textures;
  const native_frontend::Image::Sampler sampler;
  const bool hasSampler;
  const uint64_t ownedPayloadBytes;
};
class PreparedRgbaMaterialVersion final {
  friend struct PreparedRgbaMaterialFactory;
  const std::shared_ptr<const PreparedRgbaMaterialWitness> witness_;
  PreparedRgbaMaterialVersion(RootStamp,std::shared_ptr<const PreparedRgbaMaterialPayload>,
      std::shared_ptr<const PreparedRgbaMaterialWitness>,uint64_t);
public:
  PreparedRgbaMaterialVersion(const PreparedRgbaMaterialVersion&)=delete;
  PreparedRgbaMaterialVersion& operator=(const PreparedRgbaMaterialVersion&)=delete;
  const RootStamp stamp;
  const std::shared_ptr<const PreparedRgbaMaterialPayload> payload;
  const uint64_t ownedPayloadBytes; // Wrapper + exact private binding witness; payload is separate.
};
struct PreparedStaticMember {
  InstanceSnapshot instance;
  uint32_t firstVertex = 0, vertexCount = 0, firstIndex = 0, indexCount = 0,
           firstTriangle = 0, triangleCount = 0, firstGeometry = 0,
           geometryCount = 0;
  // Source owns complete native values; never a native engine pointer.
  std::shared_ptr<const native_frontend::Products> certificate;
};
struct PreparedStaticDraw {
  uint32_t parent = 0, surface = 0, firstIndex = 0, indexCount = 0,
           firstTriangle = 0, material = 0, stableMaterial = 0;
  bool rigid = false;
  uint32_t mergedSkinVertices = 0;
  uint32_t firstSkinSectionIndices = 0; // Two frozen ranges in one resident draw.
};
struct PreparedStaticWorld {
  enum class CertificateFallback : uint32_t {
    None=0,Disabled,FixedGraph,NativeShape,Geometry,ImageValue,MaterialSource,UnsupportedShading,Capacity
  };
  struct CertificatePreparation {
    uint32_t sourceRemapped=0,originalCurrent=0,detached=0,sourceWitness=0;
    InstanceHandle firstFallback;
    CertificateFallback fallbackReason=CertificateFallback::None;
  };
  std::vector<uint32_t> compiledSharedDraws; // Shared rigid range refers to earlier immutable draws.
  uint32_t unifiedSkinDrawBase = gpu::Absent;
  uint32_t unifiedSkinGeomBase = gpu::Absent;
  uint32_t unifiedSkinSlots = 0;
  bool CompiledSplitRayMasks() const noexcept { return unifiedSkinSlots != 0; }
  uint32_t CompiledSkinDrawCount() const noexcept { return unifiedSkinSlots; }
  CertificatePreparation certificatePreparation; // Copied diagnostics, never authority.
private:
  friend struct PreparedRgbaMaterialFactory;
  friend struct PreparedCurrentUvFactory;
  friend struct connected::private_detail::PreparedUvTestAccess;
  std::shared_ptr<const PreparedRgbaMaterialVersion> rgbaReceipt_;
  struct CurrentUvOwner {
    std::shared_ptr<const native_frontend::Products> source;
    std::shared_ptr<const native_frontend::Products> geometryOwner;
    InstanceHandle handle;SourceKey key;
    size_t first=0,count=0,sourceMember=0,materialFirst=0,materialCount=0;
    uint64_t detachedBytes=0;
    bool detached=false;
  };
  struct CurrentRemapSurface {std::shared_ptr<const native_frontend::Products> source;size_t member=0;uint32_t ordinal=0,material=0;};
  struct CurrentUvSurface {
    uint32_t ordinal=0;
    bool hasPrimaryUv=false,hasNormalUv=false;
    std::array<float,6> primaryUvMatrix{},normalUvMatrix{};
  };
  // Factory-only current values over exact persistent source certificates.
  // No original current-Product/pose owner or predecessor/native pointer.
  // New detached value certificates own deep current values and alias only
  // fixed geometry/image roles bound to the retained source catalogue.
  bool currentUvWitness_=false;
  std::shared_ptr<const PreparedStaticWorld> currentUvCatalogue_;
  std::vector<CurrentUvOwner> currentUvOwners_;
  std::vector<CurrentUvSurface> currentUvSurfaces_;
  std::vector<CurrentRemapSurface> currentRemapSurfaces_;
public:
  bool HasCurrentUvWitness() const noexcept {return currentUvWitness_;}
  bool CurrentUvWitnessBindingValid() const noexcept;
  uint64_t CurrentUvWitnessBytes() const noexcept;
  static uint64_t CurrentUvWitnessBound(uint64_t owners,uint64_t surfaces,uint64_t remapSurfaces=0) noexcept;
  // Copying a public view preserves its factory witness; public flags or the
  // optional tail cannot remove the required current recipe proof.
  const PreparedRgbaMaterialVersion *RgbaMaterialReceipt() const noexcept {return rgbaReceipt_.get();}
  std::shared_ptr<const PreparedRgbaMaterialVersion> rgbaMaterials;
  struct UvPlanes {std::vector<std::array<float,2>> primary,normal;};
  struct UvMember {
    SourceKey source;
    uint32_t parent=0, vertexBase=0, vertexCount=0,sourceVertexBase=0;
    uint32_t pool=0; // 0 static, 2 independently addressed rigid, 3 skin normal UV.
    std::shared_ptr<const UvPlanes> planes;
  };
  struct UvDraw {uint32_t draw=0,vertexBase=0,vertexCount=0,indexBase=0;};
  struct MaterialUvs {
    RootStamp stamp;
    bool staticPool=false,rigidPool=false;
    uint32_t rigidVertices=0;
    std::vector<UvMember> members;
    std::vector<UvDraw> draws;
    std::vector<uint32_t> indices;
    uint64_t copiedBytes=0;
    uint64_t preparationUs=0;
    uint32_t allocatedPlanes=0,reusedPlanes=0;
  };
  std::shared_ptr<const MaterialUvs> materialUvs; // Current worker result; never a source freshness certificate.
  std::vector<std::shared_ptr<const PreparedSkinBind>> skinSources;
  // Extended source catalogues contain metadata and flat immutable append
  // batches only. Never chain prior catalogue versions or recopy old geometry.
  std::shared_ptr<const PreparedStaticWorld> baseStorage;
  std::vector<std::shared_ptr<const RigidSourceBatch>> rigidBatches;
  // A membership version owns only instance/route tables. Immutable source
  // bytes and BLAS addresses remain in this explicitly preloaded catalogue.
  std::shared_ptr<const PreparedStaticWorld> catalogue;
  std::vector<uint32_t> sourceDraws;
  bool objectLocalRigid = false;
  bool rgbaColorVersions = false; // Opt-in recipe identity includes RGBA color bits.
  bool externalMaterials = false; // Source-only pack, never a standalone scene.
  bool preEncodedMaterials = false; // Materials/textures pre-resolved by UnifiedShadingCache.
  uint32_t rigidCount = 0;
  std::vector<PreparedStaticDraw>
      draws; // GPU children; native membership stays complete.
  RootStamp stamp;
  gpu::SceneCounts geometryCounts{}; // Lights/history are joined by GPU owner.
  gpu::CompactPool compact;
  std::vector<uint32_t> raw, indices, responses, coverage;
  std::vector<uint32_t> skyMaterialFlags;
  std::vector<gpu::TriangleFact> facts;
  std::vector<gpu::CandidatePolicy> policies;
  std::vector<gpu::SceneInstance> instances;
  std::vector<gpu::SceneGeometry> geometries;
  std::vector<gpu::CandidateRoute> routes;
  std::vector<gpu::AlphaRoute> alpha;
  std::vector<PreparedStaticMember> members;
  std::vector<PreparedStaticTexture> textures;
  native_frontend::Image::Sampler sampler;
  bool hasSampler = false;
  uint64_t ownedPayloadBytes = 0;
};
struct RigidSourceBatch {
  std::shared_ptr<const PreparedStaticWorld> packed;
  std::vector<uint32_t> indices; // Global arena indices, new payload only.
  uint32_t vertexBase = 0, indexBase = 0, triangleBase = 0;
  uint64_t ownedBytes = 0;
};
AdmissionError CheckRigidArena(const RootStamp &, const RigidArenaLimits &,
                               uint64_t vertices, uint64_t indices,
                               uint64_t sources = 0, bool includeNormalUv = false);
gpu::CompactPool RigidArenaPool(const RigidArenaLimits &, uint32_t extent, bool includeNormalUv = false);
// Caller supplies completed native owned products. No native services/loads,
// GPU calls, mutation of old versions or automatic arena growth.
AdmissionError PrepareRigidSources(
    const OwnedNativeRoot &, std::shared_ptr<const PreparedStaticWorld>,
    const StaticPrepareLimits &, std::shared_ptr<const PreparedStaticWorld> &);
// No service initialization, native loads, GPU allocation/submission or waits.
// Failure clears output and returns a root/entity/actionable structured error.
AdmissionError PrepareStaticWorld(const OwnedNativeRoot &,
                                  const StaticPrepareLimits &,
                                  std::shared_ptr<const PreparedStaticWorld> &,
                                  bool objectLocalRigid = false,
                                  const PreparedStaticWorld *reuseMaterials = nullptr);
// The compiled map diagnostic has no current material updates. Its immutable
// compact geometry already contains the final baked UVs.
// Cold material-only override for a shared fixed rigid draw. Geometry and
// coverage stay with the canonical source; no variant data enters warm rows.
struct CompiledPropBinding {
  native_frontend::SurfaceMaterial surface;
  native_frontend::OpaqueSurface ordinary;
  struct Range {
    native_frontend::SurfaceMaterial surface;
    native_frontend::OpaqueSurface ordinary;
  };
  std::vector<Range> ordered{};
};
AdmissionError PrepareCompiledStaticWorld(const OwnedNativeRoot &,const StaticPrepareLimits &,
    const std::vector<uint32_t>& sourceMembers,std::vector<uint32_t>& moverDraws,
    std::shared_ptr<const PreparedStaticWorld> &,bool allowMergedRigid = false,
    const std::vector<CompiledPropBinding>& variantBindings = {},
    const std::vector<uint32_t>& moverVariants = {},
    uint32_t reservedRigidSlots = 0,
    uint32_t reservedSkinSlots = 0,
    UnifiedShadingAppend *preEncodedShading = nullptr,
    const native_frontend::Image::Sampler *preEncodedSampler = nullptr);
// Explicit source/revision/effective-state equality; never a native-pointer or
// root-stamp substitute. Allows unchanged static preparation to be shared.
// Read-only exact feature domain, shared with the backend's immutable policy snapshot.
bool RgbaMaterialReceiptEligible(const OwnedNativeRoot &) noexcept;
namespace connected { class FramePreparation; }
// Optional private result of independent structural work over sealed native
// area records. No native freshness, floating-point or GPU-history authority.
// The bounded first 64 rows are an optimization cohort, never an admission cap.
class OwnedAreaPreparationReceipt final {
  friend class connected::FramePreparation;
  std::weak_ptr<const OwnedNativeRoot> root_;
  std::weak_ptr<const PreparedStaticWorld> prepared_;
  uint64_t rows_=0;
  mutable std::atomic<uint64_t> consumed_{0};
public:
  OwnedAreaPreparationReceipt()=default; // Empty public construction grants nothing.
  OwnedAreaPreparationReceipt(const OwnedAreaPreparationReceipt&)=delete;
  OwnedAreaPreparationReceipt& operator=(const OwnedAreaPreparationReceipt&)=delete;
  bool Covers(const OwnedNativeRoot &,const PreparedStaticWorld &,size_t) const noexcept;
  uint64_t Rows() const noexcept {return rows_;}
  uint64_t ConsumedRows() const noexcept {return consumed_.load(std::memory_order_relaxed);}
};
// Pure integer/index/owner checks only. Public result cannot mint a receipt.
bool ValidateOwnedAreaStructure(const std::shared_ptr<const native_frontend::Products>&,
                                bool filteredStaticDiagnostic) noexcept;
bool StaticPreparationMatches(const OwnedNativeRoot &,const PreparedStaticWorld &);
bool StaticPreparationMatchesWithOwnedArea(const OwnedNativeRoot &,
                              const PreparedStaticWorld &,
                              const OwnedAreaPreparationReceipt *area);
// Same immutable geometry and selected surface ranges; shading remains a
// separate exact resident-cohort check, never implied by source identity alone.
bool RgbaMaterialSourcesMatch(const PreparedStaticWorld &,const PreparedStaticWorld *,
    const std::vector<std::shared_ptr<const RigidSourceBatch>> &,
    const std::vector<std::shared_ptr<const RigidSourceBatch>> *additional=nullptr);
bool StaticPreparationGeometryMatches(const OwnedNativeRoot &,
                                      const PreparedStaticWorld &);
// Same complete membership, source revisions and exact resident response recipe;
// only evaluated UVs/rigid transforms may differ. No source-selection sweep.
bool StaticPreparationUvVariantMatches(const OwnedNativeRoot &,const PreparedStaticWorld &);
AdmissionError PrepareStaticUvVariant(const OwnedNativeRoot &,
    std::shared_ptr<const PreparedStaticWorld>,const StaticPrepareLimits &,
    std::shared_ptr<const PreparedStaticWorld> &);
// Exclusive numeric output for the normal warm non-RGBA UV-only category.
// Only the contained source-job adapter constructs/consumes this private draft;
// public preparation and all unmatched/unsupported inputs retain the serial API.
class PreparedStaticUvDraft final {
  friend struct connected::detail::UvCategory89Access;
  std::shared_ptr<const OwnedNativeRoot> root_;
  std::shared_ptr<const PreparedStaticWorld> previous_;
  StaticPrepareLimits limits_;
  uint64_t projectedBaseBytes_=0,uvBytes_=0;
  std::shared_ptr<PreparedStaticWorld::MaterialUvs> uvs_;
  struct FillTask {
    const native_frontend::Products *product=nullptr; // Pinned by root_, never native input.
    std::shared_ptr<PreparedStaticWorld::UvPlanes> planes;
  };
  struct LaneState {bool completed=false,success=false;uint64_t vertices=0;};
  std::vector<FillTask> tasks_;
  std::array<LaneState,2> lanes_{}; // One writer per contained numeric lane.
  uint64_t startedNs_=0;
  AdmissionError error_;
  PreparedStaticUvDraft(std::shared_ptr<const OwnedNativeRoot>,
      std::shared_ptr<const PreparedStaticWorld>,const StaticPrepareLimits &,uint64_t);
  static AdmissionError Build(std::shared_ptr<const OwnedNativeRoot>,
      std::shared_ptr<const PreparedStaticWorld>,const StaticPrepareLimits &,
      std::unique_ptr<PreparedStaticUvDraft> &);
  static bool Fill(PreparedStaticUvDraft &,uint32_t lane,uint32_t lanes,uint64_t &numericVertices) noexcept;
  static AdmissionError Metadata(std::shared_ptr<const OwnedNativeRoot>,
      std::shared_ptr<const PreparedStaticWorld>,const StaticPrepareLimits &,
      std::shared_ptr<PreparedStaticWorld> &);
  static AdmissionError Finish(std::shared_ptr<const OwnedNativeRoot>,
      std::shared_ptr<const PreparedStaticWorld>,const StaticPrepareLimits &,
      const std::shared_ptr<PreparedStaticWorld> &,std::unique_ptr<PreparedStaticUvDraft> &,
      std::shared_ptr<const PreparedStaticWorld> &);
  static AdmissionError FinishSerial(std::shared_ptr<const OwnedNativeRoot>,
      std::shared_ptr<const PreparedStaticWorld>,const StaticPrepareLimits &,
      const std::shared_ptr<PreparedStaticWorld> &,std::shared_ptr<const PreparedStaticWorld> &);
public:
  ~PreparedStaticUvDraft()=default;
  PreparedStaticUvDraft(const PreparedStaticUvDraft&)=delete;
  PreparedStaticUvDraft& operator=(const PreparedStaticUvDraft&)=delete;
  PreparedStaticUvDraft(PreparedStaticUvDraft&&)=default;
  PreparedStaticUvDraft& operator=(PreparedStaticUvDraft&&)=default;
  static uint64_t RequiredBytes(uint64_t owners=0) noexcept;
  // Checked conservative reservation only, never current validity/authority.
  static bool Projection(const std::shared_ptr<const OwnedNativeRoot> &,
      const std::shared_ptr<const PreparedStaticWorld> &,const StaticPrepareLimits &,
      uint64_t &baseBytes,uint64_t &uvUpperBytes) noexcept;
  bool Matches(const std::shared_ptr<const OwnedNativeRoot> &,
      const std::shared_ptr<const PreparedStaticWorld> &,const StaticPrepareLimits &) const noexcept;
  uint64_t ProjectedBaseBytes() const noexcept {return projectedBaseBytes_;}
  uint64_t UvBytes() const noexcept {return uvBytes_;}
  uint64_t TaskCount() const noexcept {return tasks_.size();}
};
AdmissionError PrepareNativeSky(const OwnedNativeRoot &,const PreparedStaticWorld &,uint64_t,std::shared_ptr<const PreparedSky> &);
// Reuses only the certificate computed during this exact call when rebuilding
// an existing sky. A matching owner is returned unchanged even if it exceeds
// limit; callers must check its ownedBytes against their current budget, as
// FramePreparation does. Backend publication still validates its current root.
AdmissionError RefreshNativeSky(const OwnedNativeRoot &,const PreparedStaticWorld &,uint64_t,std::shared_ptr<const PreparedSky> &);
bool NativeSkyMatches(const OwnedNativeRoot &,const PreparedStaticWorld &,const PreparedSky &);
AdmissionError PrepareNativeEmission(const OwnedNativeRoot &,const PreparedStaticWorld &,
                                     uint64_t byteLimit,std::shared_ptr<const PreparedEmission> &);
bool NativeEmissionMatches(const OwnedNativeRoot &,const PreparedStaticWorld &,const PreparedEmission &);
AdmissionError PrepareStaticMembership(
    const OwnedNativeRoot &, std::shared_ptr<const PreparedStaticWorld>,
    const StaticPrepareLimits &, std::shared_ptr<const PreparedStaticWorld> &,
    const PreparedStaticWorld *previousUvs=nullptr);
// Explicit same-RGBA-cohort current RGB delivery. Source append, when required,
// precedes this call; only its fixed catalogue is a material prefix.
AdmissionError PrepareStaticRgbaMaterialVariant(const OwnedNativeRoot &,
    std::shared_ptr<const PreparedStaticWorld>,const StaticPrepareLimits &,
    std::shared_ptr<const PreparedStaticWorld> &,const PreparedStaticWorld *previous=nullptr);
} // namespace renderer_clean
