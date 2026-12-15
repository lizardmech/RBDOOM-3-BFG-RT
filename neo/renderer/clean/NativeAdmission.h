// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeLights.h"
#include "NativeSurfaceView.h"
#include "NativeCaptureProfile.h"
#include "NativeOwnedProducts.h"
#include "NativeImageLeaseAudit.h"
#include "NativeEmission.h"
#include "NativePortal.h"
#include "PrototypeMaterialSelection.h"
#include <cstddef>
#include <climits>
#include <utility>

class idMaterial;
class idImage;
class idRenderModel;
class idRenderEntityLocal;
struct renderEntity_s;
struct modelSurface_t;
struct renderView_s;
namespace renderer_clean {
namespace casing_diag { struct Snapshot; }
struct AdmissionError;
int NativeSurfaceCount(const idRenderModel *);
NativeSurfaceView NativeSurface(const idRenderModel *, int ordinal);
bool NativeMd5Model(const idRenderModel *);
bool NativeMd5CaptureEnabled();
class NativeSourceProvider;
// The compiled imp map owns the geometry. This checks the live skeleton
// source and its provider without taking a new borrow of the bind triangles.
struct SealedNativeSkinSource {
  const NativeSourceProvider &provider;
  int jointCount;
  bool Matches(const idRenderModel *,SourceKey) const;
};
AdmissionError CaptureNativeSkinPose(const idRenderEntityLocal &, const renderView_s &,
                                     RootStamp, InstanceHandle, SourceKey, uint64_t maxJoints,
                                     bool requireGameOwner, std::shared_ptr<const native_frontend::SkinPose> &,
                                     bool rootView = false,const SealedNativeSkinSource *seal = nullptr,
                                     uint32_t collapsedViewmodelVertices = 0);
// Structural registration is global; current capture additionally requires the
// explicit root-view certificate and matching positive native view identity.
bool NativeViewWeaponCandidate(const renderEntity_s &);
bool NativeViewWeaponMatches(const renderEntity_s &, int viewId, bool rootView);
bool NativeViewWeaponOutside(const renderEntity_s &, const renderView_s &, bool rootView);
bool NativeSkinReady(const renderEntity_s &);
const idMaterial *NativeEffectiveMaterial(const renderEntity_s &, const idMaterial *source);
// Borrowed selected image dependencies, consumed only under the native serial
// lease. Authored stage ordinals are provenance, not a complete image inventory
// (native fast-path defaults need not have an authored stage).
enum class NativeImageRole : unsigned { Diffuse, Normal, Specular, Coverage, Emission, Sky, Count };
using NativeMaterialImages = std::array<const idImage *,unsigned(NativeImageRole::Count)>;
const char *NativeImageRoleName(unsigned);
NativeMaterialImages NativeSelectedMaterialImages(const renderEntity_s &,const idMaterial *,
    const PrototypeMaterialSelection &,bool ordinary,bool emission,bool sky);
// First authored bump matrix and original live primary winner/fallback.
// Current frame-owned attribute/deformation versions deliver their coordinates.
// With null registers, helpers accept structural registration only;
// it must be called again with the actual view/entity registers at admission.
bool NativeStaticNormalUv(const renderEntity_s &,const idMaterial *,const float *,uint64_t,
                          std::array<float,6> &,bool &,const PrototypeMaterialSelection *selection=nullptr);
bool NativeStaticPrimaryUv(const renderEntity_s &,const idMaterial *,const float *,uint64_t,
                          std::array<float,6> &,bool &,const PrototypeMaterialSelection *selection=nullptr);
}

struct StaticGpuPlan;
namespace renderer_clean {
namespace casing_diag { struct Snapshot; }
struct PreparedStaticWorld;
// Native R_SetupDrawSurfShader bypasses references for constant registers.
// Nonconstant reference-driven evaluation remains explicitly unsupported.
bool NativeMaterialNeedsReferenceEvaluation(const renderEntity_s &,
                                            const idMaterial *);
// Narrow current-state projection: ordinary diffuse/bump/specular plus only
// alpha-test ambient auxiliaries directly disabled by current entity parm7.
// No name inference, time/view approximation, active-effect or shader change.
bool NativeDormantAlphaStage(const renderEntity_s &,const idMaterial *,int stage);
int NativeMaterialStageCount(const renderEntity_s &,const idMaterial *,const PrototypeMaterialSelection *selection=nullptr);
bool NativeDormantAlphaMaterial(const renderEntity_s &,const idMaterial *);
bool NativeEmissionEnabled();
int NativeEmissionStage(const idMaterial *); // One ordinary opaque additive stage.
int NativeSkyStageIndex(const idMaterial *);
SkySettings CaptureNativeSkyControls(SkySettings capacity);
enum class AdmissionCode {
  Ok,
  IncompleteScene,
  InvalidRoot,
  MissingGeometry,
  MissingMaterial,
  MissingImage,
  UnsupportedEntity,
  UnsupportedGeometry,
  UnsupportedMaterial,
  UnsupportedImage,
  InvalidEvaluation,
  InvalidIdentity,
  CapacityUnconfigured,
  CapacityExceeded,
  CapacityExhausted,
  ByteOverflow,
  AllocationExhausted,
  StaleCurrentRoot,
  GpuBudgetExceeded,
  SourceRevisionUnready
};
struct AdmissionError {
  AdmissionCode code = AdmissionCode::Ok;
  RootStamp root;
  InstanceHandle entity;
  uint64_t observed = 0, limit = 0;
  const char *reason = "", *action = "";
  // Optional host count diagnostic. observed is the cumulative requirement;
  // these distinguish its prior use and this candidate's increment.
  uint64_t used = 0, additional = 0;
  bool countCapacity = false;
  // Error-only owned provenance. Never borrow names from a rejected root or
  // access native services on a worker. Empty errors allocate nothing.
  std::shared_ptr<const std::string> context;
  explicit operator bool() const { return code != AdmissionCode::Ok; }
};
const char *AdmissionCodeName(AdmissionCode code);
void FormatAdmissionError(const AdmissionError &, char *output,
                          size_t capacity);

struct NativeAdmissionLimits {
  // No production defaults. All capacities are supplied by the caller.
  // Entity count is per root; vertex/index/image/register caps are per entity.
  uint64_t maxEntities = 0, maxVertices = 0, maxIndices = 0, maxImagePixels = 0,
           maxRegisters = 0;
  uint64_t ownedPayloadLimitBytes = 0, retainedOwnedPayloadBytes = 0;
  // Retained includes shared source preparation owners, counted once by the
  // caller. Root payload counts newly owned bytes, not shared bytes again.
  uint32_t availableRootSlots = 0;
  uint64_t maxSurfaceBindings =
      0; // Explicit per-root opt-in; zero retains homogeneous path.
  bool allowOrdinaryOpaque = false; // Explicit BC diffuse/bump/specular subset.
  uint64_t maxNativeLights = 0;     // Zero keeps the existing fail-closed gate.
  PreviousSphereSettings previousSphere;
  bool unlinkedNativeLightEvaluation = false; // Explicit caller authority;
  uint64_t maxSkinJoints = 0; // Explicit opt-in native MD5 pose capacity per owner.
  bool allowOrdinaryEmission = false;
  EmissionSettings emission;
  bool allowNativeSky=false;
  SkySettings sky;
  // Explicit checked native expression opt-in. Zero keeps the legacy evaluator;
  // the per-table bound counts stored samples including the wrap sentinel.
  // Appended to preserve existing aggregate-prefix capacity initialization.
  uint64_t maxNativeTableSamples = 0;
  bool ValidNativeTableCapacity() const noexcept {
    return !maxNativeTableSamples || (maxNativeTableSamples>=2 && maxNativeTableSamples<=uint64_t(INT_MAX));
  }
  // Linked lights require a root-matching captured NativeGameLightSet instead.
};
struct ResolvedNativeEntity {
  std::shared_ptr<const native_frontend::SkinPose> skinPose;
  const renderEntity_s *entity = nullptr;
  NativeSurfaceView surface;
  const idMaterial *effectiveMaterial = nullptr;
  const float *evaluatedRegisters = nullptr;
  uint64_t registerCount = 0;
  // Draft-only scalar result of the checked native evaluator (Complete is 0).
  // Never an owned Product/current-table cache; inspected at ordered admission.
  uint8_t checkedEvaluationStatus = 0;
  RootStamp evaluationRoot;
  int64_t evaluationTimeMilliseconds = 0;
  // Ready CPU image is explicitly supplied, never loaded/retried here.
  const idImage *imageIdentity = nullptr;
  RootStamp imageRoot; // Caller certifies this ready product is current here.
  std::shared_ptr<const native_frontend::Image> readyImage;
  InstanceSnapshot instance;
  native_frontend::ImageRevision requiredImageRevision;
  std::shared_ptr<const native_frontend::SourceRevision> readySourceRevision;
  const ResolvedNativeEntity *surfaceBindings = nullptr;
  uint64_t surfaceBindingCount = 0;
  std::shared_ptr<const native_frontend::GeometryRevision>
      readyGeometryRevision;
  const idImage *normalIdentity = nullptr, *specularIdentity = nullptr;
  native_frontend::ImageRevision requiredNormalRevision,
      requiredSpecularRevision;
  std::shared_ptr<const native_frontend::Image> readyNormal, readySpecular;
  const idImage *coverageIdentity = nullptr;
  native_frontend::ImageRevision requiredCoverageRevision;
  std::shared_ptr<const native_frontend::Image> readyCoverage;
  const idImage *emissionIdentity = nullptr;
  native_frontend::ImageRevision requiredEmissionRevision;
  std::shared_ptr<const native_frontend::Image> readyEmission;
  const idImage *skyIdentity=nullptr;
  std::shared_ptr<const NativeSkyImage> readySky;
  bool completedEmptyStaticArea = false;
  bool diagnosticSurfaceOmitted =
      false; // Only with completeDiagnosticSelection.
};
struct ResolvedNativeRoot {
  RootStamp stamp;
  int64_t viewTimeMilliseconds = 0;
  bool completeSupportedScene =
      false; // NOT raster visibility/culling membership.
  const ResolvedNativeEntity *entities = nullptr;
  uint64_t entityCount = 0;
  const NativeSphereLight *lights = nullptr;
  uint64_t lightCount = 0;
  std::shared_ptr<const NativePortalDomain> portalDomain;
  bool completeDiagnosticSelection =
      false; // Explicit selected subset: finite diagnostic or approved core preview.
  bool rootView = false; // Caller-certified root RenderScene, never a subview.
  int32_t viewId = 0;
  // Native renderView has two independent clocks. Explicitly certified by the
  // serial caller; old direct callers still certify only time group zero.
  int64_t alternateViewTimeMilliseconds = 0;
  bool alternateViewTimeValid = false;
  // Approved core preview only: preserve base geometry while omitting native
  // GUI layers. Material GUI/subview surfaces remain unsupported.
  bool omitEntityGuiLayers = false;
};
// The same untrusted owned-light row checks used by ordinary native admission.
// Adds only the checked light payload extent to bytes; does not certify a scene.
AdmissionError ValidateNativeLightRows(RootStamp,const NativeSphereLight *,uint64_t,
    const NativePortalDomain *,const NativeAdmissionLimits &,uint64_t &bytes);
struct NativeCameraSnapshot {
  bool valid = false, cramZNear = false, flipProjection = false;
  float origin[3]{}, axes[3][3]{}, fovX = 0, fovY = 0, stereoSeparation = 0;
  int32_t viewId = 0, eye = 0, flags = 0, time[2]{};
  uint32_t scriptCamera = 0;
  uint64_t scriptPlayback = 0;
  int32_t scriptSegment = 0;
};
// Optional retained-capture logical allocation. Copying an owned root reserves
// its own dense backing before the root's vectors are copied. Reference roots
// have an empty lease and retain their original behavior. Reservations survive
// the serial store and release on the actual last reader, including workers.
struct NativeRetainedBudgetObservation {
  virtual ~NativeRetainedBudgetObservation() = default;
  virtual uint64_t LogicalBytes() const noexcept = 0;
  virtual uint32_t LiveVersions() const noexcept = 0;
};
struct NativeRetainedRootReservation {
  virtual ~NativeRetainedRootReservation() = default;
  virtual std::shared_ptr<const NativeRetainedRootReservation> Clone() const = 0;
};
class NativeRetainedRootLease {
  std::shared_ptr<const NativeRetainedRootReservation> owner_;
public:
  NativeRetainedRootLease() = default;
  explicit NativeRetainedRootLease(std::shared_ptr<const NativeRetainedRootReservation> p)
      : owner_(std::move(p)) {}
  NativeRetainedRootLease(const NativeRetainedRootLease &b)
      : owner_(b.owner_ ? b.owner_->Clone() : nullptr) {}
  NativeRetainedRootLease(NativeRetainedRootLease &&) noexcept = default;
  NativeRetainedRootLease &operator=(const NativeRetainedRootLease &b) {
    if(this != &b) { auto p=b.owner_ ? b.owner_->Clone() : nullptr; owner_=std::move(p); }
    return *this;
  }
  NativeRetainedRootLease &operator=(NativeRetainedRootLease &&) noexcept = default;
  void Swap(NativeRetainedRootLease &b) noexcept { owner_.swap(b.owner_); }
};
struct OwnedNativeRoot {
  NativeRetainedRootLease retainedLease; // First: preflight before dense copy allocations.
  std::shared_ptr<const casing_diag::Snapshot> casingDiagnostic; // Optional immutable diagnostic only.
  bool filteredStaticDiagnostic = false; // Historical name: selected-subset receipt, never full-world completeness.
  RootSnapshot snapshot;
  std::vector<std::shared_ptr<const native_frontend::Products>> products;
  std::vector<NativeSphereLight> lights;
  uint64_t ownedPayloadBytes = 0;
  // Informational metadata count; snapshot.requiredLightCount stays global.
  uint32_t currentEligibleLightCount = 0;
  std::shared_ptr<const NativePortalDomain> portalDomain;
  // Optional production CPU preparation. Creation stamp belongs to the
  // immutable product; snapshot.stamp is always this current as-of-view root.
  std::shared_ptr<const PreparedStaticWorld> preparedStatic;
  NativeCameraSnapshot camera; // Actual as-of-view values; no native pointers.
  // Single GPU consumer, CPU-only plan finalized before handoff. Workers never
  // mutate the plan after publication. The geometry/material products are shared.
  std::shared_ptr<StaticGpuPlan> preparedGpuInput;
  std::shared_ptr<const SphereLightTable> preparedLights;
  EmissionSettings emission;
  std::shared_ptr<const PreparedEmission> preparedEmission;
  uint64_t emissionMaterialCount=0;
  SkySettings sky;
  std::shared_ptr<const PreparedSky> preparedSky;
  struct Timings {
    NativeCaptureProfile captureProfile;
    uint64_t captureUs=0, sourcePrepareUs=0, lightPrepareUs=0, mergeUs=0,
             coldJoinUs=0, recordUs=0, submitUs=0;
    bool sourceWorker=false, lightWorker=false, sourceReused=false;
  } timings;
  struct CopyCosts {
    uint64_t geometryBytes = 0, imageBytes = 0, materialBytes = 0;
    uint64_t validatedGeometryReuses = 0;
    // Successful nonempty vector payload allocations at this boundary, not
    // string/control-block/global allocator calls or scratch/native loading.
    uint64_t geometryPayloadAllocations = 0, imagePayloadAllocations = 0,
             materialPayloadAllocations = 0, sourceReuses = 0;
    uint64_t materialPayloadReuses = 0; // Exact native constants within this capture only.
    uint64_t materialDeclarationAllocations = 0; // Distinct declaration file values copied this capture.
    uint64_t surfaceBindingBytes = 0, surfaceBindingAllocations = 0;
    uint64_t ordinaryBindingBytes = 0, ordinaryBindingAllocations = 0;
    uint64_t lightBytes = 0, lightPayloadAllocations = 0;
  } copies;
  OwnedNativeRoot() = default;
  OwnedNativeRoot(const OwnedNativeRoot &) = default;
  OwnedNativeRoot(OwnedNativeRoot &&) noexcept = default;
  OwnedNativeRoot &operator=(const OwnedNativeRoot &b) {
    if(this != &b) { OwnedNativeRoot next(b); Swap(next); }
    return *this;
  }
  OwnedNativeRoot &operator=(OwnedNativeRoot &&b) noexcept {
    if(this != &b) { OwnedNativeRoot next(std::move(b)); Swap(next); }
    return *this;
  }
  void Swap(OwnedNativeRoot &b) noexcept {
    if(this == &b)return;
    using std::swap;
    casingDiagnostic.swap(b.casingDiagnostic);
    swap(filteredStaticDiagnostic,b.filteredStaticDiagnostic);
    swap(snapshot,b.snapshot);
    products.swap(b.products);
    lights.swap(b.lights);
    swap(ownedPayloadBytes,b.ownedPayloadBytes);
    swap(currentEligibleLightCount,b.currentEligibleLightCount);
    portalDomain.swap(b.portalDomain);
    preparedStatic.swap(b.preparedStatic);
    swap(camera,b.camera);
    preparedGpuInput.swap(b.preparedGpuInput);
    preparedLights.swap(b.preparedLights);
    swap(emission,b.emission);
    preparedEmission.swap(b.preparedEmission);
    swap(emissionMaterialCount,b.emissionMaterialCount);
    swap(sky,b.sky);
    preparedSky.swap(b.preparedSky);
    swap(timings,b.timings);
    swap(copies,b.copies);
    // Both payloads remain charged throughout the swap. The temporary destroys
    // its old vectors before its first-declared lease is destroyed last.
    retainedLease.Swap(b.retainedLease);
  }
};
// Advisory output accounting only; no change to legacy retainedLease/layout.
std::shared_ptr<OwnedNativeRoot> MakeOwnedNativeRoot(uint64_t instances,uint64_t products,uint64_t lights);
std::shared_ptr<OwnedNativeRoot> CloneOwnedNativeRoot(const OwnedNativeRoot &);
std::shared_ptr<OwnedNativeRoot> CloneOwnedNativeRoot(const std::shared_ptr<const OwnedNativeRoot> &);
// Serial current-value adapter. It shares ordinary admission's validation and
// copying; it never certifies complete membership or invokes whole-root capture.
struct NativeSurfaceValueOwners {
  native_frontend::MaterialRegisters registers;
  native_frontend::MaterialDeclaration declaration;
};
// Attempt-local operands. The factory already owns immutable bindings and
// images. Keep the native observations taken during evaluation at their
// original point, even when a later producer edits the live material.
struct NativeRetainedValueLeaf {
  NativeSurfaceView surface;
  const idMaterial *material = nullptr;
  const NativeMaterialImages *images = nullptr;
  const float *evaluatedRegisters = nullptr;
  uint64_t registerCount = 0;
  int64_t evaluationTimeMilliseconds = 0;
  uint32_t ordinary = UINT32_MAX;
  uint8_t checkedEvaluationStatus = 0;
};
struct NativeRetainedValueDraft {
  const native_frontend::Products *recipe = nullptr;
  NativeRetainedValueLeaf *leaves = nullptr;
  uint64_t valueOffset = 0;
};
class NativeMaterialValueCapture final {
  struct Impl;
  // Receipt precedes construction and outlives all direct scratch containers.
  image_lease_audit::NativeReservation scratchAudit_;
  std::unique_ptr<Impl> impl_;
public:
  static uint64_t RequiredScratchBytes(uint64_t ownerCapacity,uint64_t surfaceCapacity) noexcept;
  static uint64_t AuditScratchBytes(uint64_t ownerCapacity,uint64_t surfaceCapacity) noexcept;
  NativeMaterialValueCapture(uint64_t ownerCapacity,uint64_t surfaceCapacity);
  ~NativeMaterialValueCapture();
  static AdmissionError PreflightTables(RootStamp,InstanceHandle,const idMaterial *,const NativeAdmissionLimits &);
  static void Evaluate(RootStamp,const renderView_s &,uint32_t nativeSlot,uint32_t surfaceOrdinal,const NativeAdmissionLimits &,
                       ResolvedNativeEntity &,std::vector<float> &scratch);
  static void Evaluate(RootStamp,const renderView_s &,uint32_t nativeSlot,uint32_t surfaceOrdinal,const NativeAdmissionLimits &,
                       const renderEntity_s &,NativeRetainedValueLeaf &,std::vector<float> &scratch);
private:
  friend class NativeRetainedScene;
  friend AdmissionError CaptureCurrentNativeRoot(const ResolvedNativeRoot &,const NativeAdmissionLimits &,
                                                std::shared_ptr<const OwnedNativeRoot> &,bool);
  // The synchronous friends keep the native inputs and borrowed owner array
  // stable through validation and copying. That pinned array is the bounded
  // successful-validation ledger; it never escapes to workers or a later root.
  AdmissionError Validate(const ResolvedNativeRoot &,const ResolvedNativeEntity &,
                          const NativeAdmissionLimits &,uint64_t &logicalBytes,
                          const NativeRetainedValueDraft * = nullptr);
  AdmissionError Copy(const ResolvedNativeEntity &,const NativeAdmissionLimits &,
                      native_frontend::Products &,OwnedNativeRoot::CopyCosts &,
                      const native_frontend::Products *sealedSource=nullptr,
                      const NativeSurfaceValueOwners *currentValues=nullptr,uint64_t currentValueCount=0,
                      const NativeRetainedValueDraft * = nullptr);
};
std::shared_ptr<const native_frontend::GeometryRevision>
CopyNativeGeometryRevision(const native_frontend::GeometryRevision &);
bool FileBinaryGeometryEnabled() noexcept;
AdmissionError FreezeCompiledViewmodelGeometry(const idRenderModel *,RootStamp,native_frontend::Products &,
    uint64_t &bytes,uint64_t limit);
AdmissionError FreezeCompiledActorGeometry(const idRenderModel *,int ordinal,RootStamp,
    native_frontend::Products &,uint64_t &bytes,uint64_t limit);
AdmissionError FreezeCompiledAreaGeometry(const idRenderModel *, RootStamp,
    native_frontend::Products &, uint64_t &bytes, uint64_t limit);
AdmissionError FreezeCompiledMoverGeometry(const idRenderModel *, RootStamp,
    native_frontend::Products &, uint64_t &bytes, uint64_t limit,bool selectedOnly = false);
std::shared_ptr<const native_frontend::GeometryRevision>
ProduceFileBinaryGeometry(const idRenderModel *,SourceKey) noexcept;
// Same uncertified semantics as GeometryRevision::FromOwned. The caller's
// reservation must precede its deep Geometry copy; it includes the raw header.
std::shared_ptr<const native_frontend::GeometryRevision>
OwnUncertifiedGeometryRevision(SourceKey,native_frontend::Geometry &&,image_lease_audit::NativeReservation);
// Caller-invoked opt-in seam. Borrowed native inputs are read only during this
// call under a caller-held stable serial frontend read lease. Evaluation inputs
// must be those of this root/entity/view/time. No native init/shutdown, loads,
// callbacks, GPU work or presentation.
// An error always clears output; no successful prefix is returned. Native
// deletion remains real even when this render attempt is rejected.
AdmissionError
CaptureCurrentNativeRoot(const ResolvedNativeRoot &,
                         const NativeAdmissionLimits &,
                         std::shared_ptr<const OwnedNativeRoot> &output,
                         bool collectCasingDiagnostic = true);

struct ScopedGpuCapacity {
  uint64_t requiredBytes = 0, liveAndRetiredBytes = 0, limitBytes = 0;
  uint32_t availableVersionSlots = 0;
  bool allocatorAvailable = false;
  // Values cover only this caller-declared prepared allocation scope. They
  // are not an invented whole-game/total-live-plus-retired VRAM budget.
};
AdmissionError CheckCurrentRenderCapacity(RootStamp prepared, RootStamp current,
                                          const ScopedGpuCapacity &);
} // namespace renderer_clean
