// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "SpectrumWriting.h"
#include "NativeWriterPublication120.h"
#include "NativeAdmission.h"
#include "PtPanel.h"
#include "NativeChangeJournal.h"
class idRenderWorldLocal;
class idRenderEntityLocal;
class idRenderModelManager;
class idImageManager;
class idLight;
class idEntity;
class idWeapon;
class idDebris;
class idDeclEntityDef;
struct renderView_s;
struct renderLight_s;
namespace renderer_clean {
class NativeEntityMutationScope;
class NativeFrontendViewBorrow96;
class NativeRetainedScene;
class NativeSourceProvider;
class NativeAssetServices;
// Caller first proves the actual model-manager/lifecycle lease and source key.
// Compares retained static or exact native MD5 bind values without allocation,
// native evaluation, loads or pose reuse. MD5 production geometry has explicit
// surface ranges, canonical color/color2 influences and no diagnostic draw bytes.
// Inverse-bind matrices remain fresh inputs to CaptureNativeSkinPose, separately.
bool NativeRetainedGeometryMatches(const idRenderModel *, const native_frontend::Geometry &,
                                  uint64_t &vertices, uint64_t &indices);
struct SupportedNativeSource;
struct NativeAssetBudgets;
struct NativeAssetCaptureCapacity;
struct NativeGameLightOwner {
  InstanceHandle light;
  uint32_t entityNumber = UINT32_MAX;
  int spawnId = -1, currentLevel = 0;
  bool hidden = false;
  bool evaluatedStageColor = false; // idWeapon uses the prototype's unlinked evaluated-stage route.
  std::array<float, 3> color{}; // Actual GetColor, already level-scaled.
};
struct NativeGameLightSet {
  RootStamp stamp;
  std::vector<NativeGameLightOwner> owners;
};
// Called only after the real idLight native Add/Update completed. No ownership
// inferred from a pointer, name or matching slot alone; disabled without an
// attached clean world.
void NativeGameLightPresented(const idLight &);
void NativeEffectLightCreated(int slot, const char *role, const char *definition);
void NativeWeaponGlowCreated(int slot, const idDeclEntityDef *definition, const char *part);
void NativeWeaponLightsPresented(const idWeapon &);
void NativeWeaponGuiLightPresented(const idWeapon &);
void NativeWeaponCasingLaunched(idWeapon &, idDebris &, const idDeclEntityDef *);
void NativeWeaponCasingLifetime(const idDebris &,bool removed);
bool NativeLightSuppressedForView(const renderLight_s &,int viewId);
class UnifiedShadingCache;
struct UnifiedShadingAppend;
// Mirrors the weapon GUI-light tail of RcpNativeControls.
struct WeaponGuiLight {
  std::array<float, 4> s{}, t{}, falloff{};
  std::array<float, 3> origin{};
  uint32_t projectionTexture = UINT32_MAX;
  std::array<float, 3> rgb{};
  uint32_t falloffTexture = UINT32_MAX;
};
static_assert(sizeof(WeaponGuiLight) == 80 && offsetof(WeaponGuiLight, projectionTexture) == 60 &&
              offsetof(WeaponGuiLight, rgb) == 64 && offsetof(WeaponGuiLight, falloffTexture) == 76);
struct TransientCardFrame;
namespace connected { struct CompiledWorldPublication; }
struct UnifiedSkinnedFrameUpdate;
class SparseRigidEntityTable;
class RigidModelCache;
struct CompiledLightFrame {
  uint64_t fixtureRevision = 0, dynamicLightRevision = 0;
  std::vector<fixture::PanelRequest> fixturePanels;
  uint32_t previewPanel = UINT32_MAX, previewRow = UINT32_MAX;
  size_t previewArtwork = 0;
  bool previewMuted = false;
  WeaponGuiLight weaponGuiLight;
  std::vector<SpectrumLight> spectrum;
  std::vector<gpu::Uint4> effectCardRows;
  uint32_t effectCardsDropped = 0;
  RootStamp stamp;
  std::vector<NativeSphereLight> rows;
  uint32_t missing = 0, unsupported = 0, eligible = 0;
  int viewTime = 0;
  uint32_t muzzleDense = UINT32_MAX; // Active analytic index before any emitter prefix.
};
AdmissionError PreflightNativeSphere(RootStamp, const idRenderLightLocal &,
    const NativeAdmissionLimits &, bool weaponLight, bool rootView, uint64_t &registers);
AdmissionError EvaluateNativeSphere(RootStamp, const idRenderWorldLocal &, const idRenderLightLocal &,
    InstanceHandle, uint64_t revision, const NativeGameLightOwner *, const renderView_s &,
    const NativeAdmissionLimits &, const NativePortalDomain *, NativeSphereLight &,
    std::vector<float> &evaluated, std::array<float, 3> *nativeRgb = nullptr,
    std::array<float, 3> *fixedRadiance = nullptr);
AdmissionError CaptureCompiledLights(idRenderWorldLocal &, const renderView_s &,
    const NativeAdmissionLimits &, const NativePortalRequest &, uint64_t adjacency,
    std::shared_ptr<const CompiledLightFrame> &, const idWeapon *viewWeapon = nullptr,
    UnifiedShadingCache *shading = nullptr, UnifiedShadingAppend *append = nullptr,
    TransientCardFrame *cards = nullptr, const connected::CompiledWorldPublication *compiled = nullptr,
    const SparseRigidEntityTable *rigid = nullptr, const RigidModelCache *rigidCache = nullptr,
    const UnifiedSkinnedFrameUpdate *skin = nullptr, uint64_t *effectUs = nullptr);
struct NativeWorldSource {
  struct SurfaceImage {
    const idImage *identity = nullptr;
    native_frontend::ImageRevision revision;
    std::shared_ptr<const native_frontend::Image> image;
    const idImage *normalIdentity = nullptr, *specularIdentity = nullptr;
    native_frontend::ImageRevision normalRevision, specularRevision;
    std::shared_ptr<const native_frontend::Image> normal, specular;
    const idImage *coverageIdentity = nullptr;
    native_frontend::ImageRevision coverageRevision;
    std::shared_ptr<const native_frontend::Image> coverage;
    const idImage *emissionIdentity = nullptr;
    native_frontend::ImageRevision emissionRevision;
    std::shared_ptr<const native_frontend::Image> emission;
    const idImage *skyIdentity=nullptr;
    std::shared_ptr<const NativeSkyImage> sky;
    bool diagnosticOmitted = false;
  };
  InstanceHandle handle;
  SourceKey source;
  RootStamp readyRoot;
  const idImage *imageIdentity = nullptr;
  std::shared_ptr<const native_frontend::Image> image;
  native_frontend::ImageRevision requiredImageRevision;
  std::shared_ptr<const native_frontend::SourceRevision> readySourceRevision;
  std::shared_ptr<const native_frontend::GeometryRevision>
      readyGeometryRevision;
  std::vector<SurfaceImage> surfaceImages;
  bool completedEmptyStaticArea = false;
};
// Opt-in serial caller for an explicitly initialized complete native world.
// Native lifecycle notifications assign incarnations; neither pointers nor slot
// reuse scans infer identity. Does not initialize services, load, render or
// present.
class NativeWorldMembership {
  std::unique_ptr<NativeSourceProvider> sources_;
  std::unique_ptr<NativeAssetServices> assets_;
  idRenderWorldLocal *world_ = nullptr;
  InstanceRegistry registry_;
  InstanceRegistry lightRegistry_;
  std::vector<InstanceHandle> live_;
  std::vector<InstanceHandle> liveLights_;
  std::vector<uint64_t> lightRevisions_;
  std::vector<NativeGameLightOwner> gameLightLinks_;
  std::shared_ptr<NativeChangeJournal> journal_;
  // Backpressure: a revoked reader must release its arrays before replacement.
  std::weak_ptr<const NativeChangeJournal> retiredJournal_;
  uint32_t entityMutationDepth_ = 0;
  NativeEntityMutationScope *entityMutationHead_ = nullptr;
  uint64_t epoch_ = 0, config_ = 0, history_ = 0, revision_ = 0,
           lastAttempt_ = 0;
  bool exhausted_ = false;
  bool journalReseedPoisoned_ = false; // Observer failure never rejects authoritative capture.
  bool loadedWorld_ = false;
  bool requireGameOwners_ = false;
  bool filteredStaticDiagnostic_ = false;
  bool corePreview_ = false;
  bool writerPublications120_ = false;
  std::shared_ptr<NativeWriterInbox121> writerInbox121_;
  void Changed();
  void RevokeEntityMutationScopes() noexcept;
  AdmissionError AttachWorld(idRenderWorldLocal &, uint64_t, uint64_t, uint64_t,
                             bool loaded, bool seedGameLights = false);

public:
  explicit NativeWorldMembership(uint32_t slotCapacity);
  // Explicit passive observation only, under a joined stable foreground lease.
  // Existing complete membership seeds the journal without creating generations.
  AdmissionError EnableJournal(uint64_t metadataBudgetBytes);
  AdmissionError DisableJournal();
  std::shared_ptr<const NativeChangeJournal> Journal() const noexcept { return journal_; }
  bool EntityMutationInProgress() const noexcept { return entityMutationDepth_ != 0; }
  void SetFilteredStaticDiagnostic(bool enabled, bool corePreview = false) {
    filteredStaticDiagnostic_ = enabled;
    corePreview_ = enabled && corePreview;
  }
  bool FilteredStaticDiagnostic() const { return filteredStaticDiagnostic_; }
  bool CorePreview() const { return corePreview_; }
  AdmissionError EnableSourceProvider(uint32_t models, uint32_t images);
  NativeSourceProvider *Sources() { return sources_.get(); }
  AdmissionError AttachAssetServices(idRenderModelManager &, idImageManager &,
                                     const SupportedNativeSource *,
                                     uint64_t count,
                                     const NativeAssetBudgets &);
  NativeAssetServices *Assets() { return assets_.get(); }
  void DetachAssetServices();
  AdmissionError CaptureAssets(uint64_t root, const renderView_s &,
                               NativeAssetCaptureCapacity,
                               std::shared_ptr<const OwnedNativeRoot> &,
                               const NativeGameLightSet * = nullptr,
                               const NativePortalRequest * = nullptr);
  // Serial game-owner read lease must span this call through root admission.
  // Enumerates the real game entity registry; output has no native pointers.
  AdmissionError
  CaptureGameLightOwners(uint64_t root, uint64_t ownerCapacity,
                         std::shared_ptr<const NativeGameLightSet> &);
  // One serial call from owner read through complete root admission. Caller
  // holds an uninterrupted game/frontend lease; stamp equality alone cannot
  // detect a hidden-only concurrent game change.
  AdmissionError CaptureGameAssets(uint64_t root, const renderView_s &,
                                   NativeAssetCaptureCapacity,
                                   uint64_t ownerCapacity,
                                   std::shared_ptr<const OwnedNativeRoot> &,
                                   const NativePortalRequest * = nullptr);
  ~NativeWorldMembership();
  NativeWorldMembership(const NativeWorldMembership &) = delete;
  NativeWorldMembership &operator=(const NativeWorldMembership &) = delete;
  AdmissionError AttachEmptyWorld(idRenderWorldLocal &, uint64_t epoch,
                                  uint64_t config, uint64_t history);
  // Initial complete registration under a serial lease, after actual native
  // InitFromMap. Reload/unload detaches; the next attachment needs a new epoch.
  AdmissionError AttachLoadedWorld(idRenderWorldLocal &, uint64_t epoch,
                                   uint64_t config, uint64_t history);
  // Complete initial owner registration of an already-loaded world. Default
  // area capacity keeps the single-area gate. Multi-area capture additionally
  // requires an explicit current portal metadata request. No presentation
  // replay/mutation, loading or unlinked fallback.
  AdmissionError AttachLoadedGameWorld(idRenderWorldLocal &, uint64_t epoch,
                                       uint64_t config, uint64_t history,
                                       uint64_t ownerCapacity,
                                       uint64_t areaCapacity = 1);
  RootStamp CurrentStamp(uint64_t root) const;
  InstanceHandle Identity(uint32_t nativeSlot) const;
  // Joined owner only. Pointer fields of the parameter VALUE are borrowed;
  // resolve and pin immutable source/binding revisions before root publication.
  AdmissionError EnableWriterPublications120();
  AdmissionError EnableWriterInbox121(uint64_t journalBudget);
private:
  friend struct NativeWriterInbox121TestAccess;
  std::shared_ptr<NativeWriterInbox121> WriterInbox121() const {return writerInbox121_;}
public:
  AdmissionError MirrorWriterEntities121();
  NativeEntityPublication120 CopyEntityPublication120(uint32_t,renderEntity_s &) const;
  bool WriterPublicationsEnabled120() const noexcept { return writerPublications120_; }
  InstanceHandle LightIdentity(uint32_t nativeSlot) const;
  AdmissionError Capture(uint64_t root, const renderView_s &,
                         const NativeWorldSource *, uint64_t sourceCount,
                         const NativeAdmissionLimits &,
                         uint64_t scratchLimitBytes,
                         std::shared_ptr<const OwnedNativeRoot> &output,
                         const NativeGameLightSet * = nullptr,
                         const NativePortalRequest * = nullptr,
                         bool rootView = false);
  // With explicit maxSkinJoints, the joined serial caller may resolve only the
  // verified native MD5 game-owner callback before deep-owning its current pose.
  // CaptureCurrentNativeRoot and every worker remain callback/native-pointer free.

private:
  friend class NativeFrontendViewBorrow96;
  friend class NativeRetainedScene;
  friend AdmissionError CaptureNativeSkinPose(const idRenderEntityLocal &,const renderView_s &,
      RootStamp,InstanceHandle,SourceKey,uint64_t,bool,
      std::shared_ptr<const native_frontend::SkinPose> &,bool,const SealedNativeSkinSource *,uint32_t);
  // Synchronous, nonescaping borrow for the exact audited built-in only.
  // An already escaped parameter block retains the public guarded route.
  static bool TryBuiltinPoseCallback126(idRenderEntityLocal &,const renderView_s &,bool &);
  // Borrowed serial-only lookup. The game snapshot remains alive through the
  // evaluation; this draft never becomes part of an owned root or a factory.
  struct LightCapture {
    const NativeGameLightSet *gameLights=nullptr;
    std::vector<const NativeGameLightOwner *> owners;
    uint64_t count=0,registers=0;
  };
  AdmissionError IndexLightOwners(RootStamp,const NativeGameLightSet *,uint64_t scratchLimit,
                                 LightCapture &) const;
  AdmissionError PreflightLights(RootStamp,const renderView_s &,const NativeAdmissionLimits &,
                                 bool rootView,bool hasPortal,LightCapture &) const;
  AdmissionError EvaluateLights(RootStamp,const renderView_s &,const NativeAdmissionLimits &,
                                const LightCapture &,const std::shared_ptr<const NativePortalDomain> &,
                                std::vector<NativeSphereLight> &) const;
  friend class NativeEntityMutationScope;
  friend struct NativeChangeJournalTestAccess;
  friend class ::idRenderWorldLocal;
  friend class NativeAssetServices;
  friend void NativeGameLightPresented(const idLight &);
  friend void NativeOwnerLightPresented(const idEntity &,int,bool,bool);
  friend class ::idRenderEntityLocal;
  void WriterAlias120(uint32_t) noexcept;
  void AuxiliaryWriter120(uint32_t) noexcept;
  // Only actual native lifecycle methods can issue incarnation events.
  void NativeEntityChanged(uint32_t nativeSlot, bool created, bool seed = false,
                           uint64_t writerFields120 = UINT64_MAX);
  void NativeEntityFreed(uint32_t nativeSlot);
  void NativeLightChanged(uint32_t nativeSlot, bool created);
  void NativeLightFreed(uint32_t nativeSlot);
  void NativeUnsupportedMemberChanged() { Changed(); }
  void NativePortalChanged() { Changed(); }
  void NativeWorldFreed();
};
// The native method owns the full scope, including callbacks/derived references
// after its existing incarnation notification. No native objects escape.
class NativeEntityMutationScope {
  friend class NativeWorldMembership;
  friend struct NativeMutationScopeTestAccess;
  NativeWorldMembership *membership_;
  NativeEntityMutationScope *previous_ = nullptr, *next_ = nullptr;
public:
  explicit NativeEntityMutationScope(NativeWorldMembership *membership) noexcept;
  ~NativeEntityMutationScope() noexcept;
  NativeEntityMutationScope(const NativeEntityMutationScope &) = delete;
  NativeEntityMutationScope &operator=(const NativeEntityMutationScope &) = delete;
};
} // namespace renderer_clean
