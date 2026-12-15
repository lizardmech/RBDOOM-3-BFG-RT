// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <memory>
#include "SceneState.h"
struct renderEntity_s;
class idRenderWorldLocal;
struct renderView_s;
class idRenderEntityLocal;
class idMaterial;
class idDeclSkin;
class idRenderModel;
class idDrawVert;
namespace native_frontend {struct Geometry;struct Products;}
namespace renderer_clean {
struct AdmissionError;
struct SourceKey;
struct NativeFrontendConfig;
struct OwnedNativeRoot;
class NativeWorldMembership;
class NativeRetainedDependencies;
class NativeRetainedDependencySet;
class NativeRetainedScene;
// Borrowed serial draft, valid only under the joined capture lease. Each mask
// came from the unchanged native diagnostic selection helpers, not a caller's
// completeness claim. Ordinals include omitted surfaces.
struct NativeRetainedSelectionOwner {
  const idRenderEntityLocal *entity = nullptr;
  const uint8_t *omitted = nullptr;
  const idMaterial *const *effective = nullptr;
  uint32_t surfaces = 0;
  bool included = false, trackSource = false;
  const idMaterial *Effective(uint32_t ordinal) const noexcept {return cachedEffective121_?cachedEffective121_(cached121_,ordinal):effective[ordinal];}
  bool Omitted(uint32_t ordinal) const noexcept {return cachedOmitted121_?cachedOmitted121_(cached121_,ordinal):bool(omitted[ordinal]);}
private:
  friend class NativeRetainedScene;
  friend class NativeRetainedDependencies;
  // Renderer-owned current row snapshot. Only the joined producer can attach
  // this proof; ordinary public drafts cannot claim a captured generation.
  const renderEntity_s *inputs123_=nullptr;
  InstanceHandle identity123_;
  SourceKey source123_;
  bool pending123_=false;
  const NativeRetainedDependencySet *supplement123_=nullptr;
  void Captured123(const renderEntity_s *p,InstanceHandle h,SourceKey key,
      bool pending,const NativeRetainedDependencySet *facts) noexcept {
    inputs123_=p;identity123_=h;source123_=key;pending123_=pending;supplement123_=facts;
  }
  const void *cached121_=nullptr;
  const idMaterial *(*cachedEffective121_)(const void*,uint32_t)=nullptr;
  bool (*cachedOmitted121_)(const void*,uint32_t)=nullptr;
  void Cached121(const void *p,const idMaterial *(*e)(const void*,uint32_t),bool (*o)(const void*,uint32_t)) noexcept {
    cached121_=p;cachedEffective121_=e;cachedOmitted121_=o;
  }
public:
};
struct NativeRetainedSelection {
  const NativeRetainedSelectionOwner *owners = nullptr;
  uint32_t slots = 0;
  NativeRetainedSelection(const NativeRetainedSelectionOwner *values = nullptr,
      uint32_t count = 0) noexcept : owners(values), slots(count) {}
  // Public copies retain the original full domain, never a private completeness
  // assertion that could be transplanted by replacing the public owners array.
  NativeRetainedSelection(const NativeRetainedSelection &other) noexcept
      : owners(other.owners), slots(other.slots) {}
  NativeRetainedSelection &operator=(const NativeRetainedSelection &other) noexcept {
    if(this != &other) { owners=other.owners;slots=other.slots; }
    activeSlots_=nullptr;activeCount_=0;boundOwners_=nullptr;boundSlots_=0;localScope123_=false;
    return *this;
  }
  uint32_t VisitCount() const noexcept { return UsesSparseVisits() ? activeCount_ : slots; }
  uint32_t VisitSlot(uint32_t visit) const noexcept { return UsesSparseVisits() ? activeSlots_[visit] : visit; }
  bool LocalScope123() const noexcept {return localScope123_ && UsesSparseVisits();}
  bool UsesSparseVisits() const noexcept {
    return activeSlots_ && owners==boundOwners_ && slots==boundSlots_ && activeCount_<=slots;
  }
private:
  friend class NativeRetainedScene;
  // Borrowed ascending complete active rows, installed only by the serial
  // factory under its precharged census reservation. Public drafts scan all.
  void SetSparseVisits(const uint32_t *values,uint32_t count) noexcept {
    activeSlots_=values;activeCount_=count;boundOwners_=owners;boundSlots_=slots;localScope123_=false;
  }
  void SetLocalScope123(const uint32_t *values,uint32_t count) noexcept {
    SetSparseVisits(values,count);localScope123_=true;
  }
  bool localScope123_=false;
  const uint32_t *activeSlots_ = nullptr;
  uint32_t activeCount_ = 0;
  const NativeRetainedSelectionOwner *boundOwners_ = nullptr;
  uint32_t boundSlots_ = 0;
};
struct NativeRetainedBindingPass {
  const void *context=nullptr;
  bool (*lookup)(const void *,uint32_t,uint64_t &,uint64_t &)=nullptr;
};
class NativeRetainedWork121 {
  friend class NativeRetainedScene;
  friend class NativeRetainedDependencies;
  const uint32_t *slots_=nullptr;uint32_t count_=0;
  uint64_t cachedSurfaces_=0,cachedScratch_=0;
  const idRenderWorldLocal *world_=nullptr;
  const NativeWorldMembership *membership_=nullptr;
  uint64_t journalIdentity_=0;
  const NativeRetainedDependencySet *known_=nullptr;
public:
  NativeRetainedWork121()=default;
  NativeRetainedWork121(const NativeRetainedWork121&)=delete;
  NativeRetainedWork121 &operator=(const NativeRetainedWork121&)=delete;
};
class NativeRetainedWorkScope121 {
  friend class NativeRetainedScene;
  friend class NativeRetainedDependencies;
  inline static thread_local const NativeRetainedWork121 *current_=nullptr;
  const NativeRetainedWork121 *old_=nullptr;
  explicit NativeRetainedWorkScope121(const NativeRetainedWork121 *p) noexcept : old_(current_){current_=p;}
public:
  ~NativeRetainedWorkScope121(){current_=old_;}
  NativeRetainedWorkScope121(const NativeRetainedWorkScope121&)=delete;
};
// First existing Poll change only. Bounded copied text and scalars never retain
// a native address or grant current-world/material authority.
enum class NativeRetainedDependencyChangeKind : uint32_t {
  None, SkinVersion, Policy, SourceRevision, SourceStructure, SurfaceBinding,
  MaterialClassification, MaterialVersion, MaterialEligibility, MaterialStages,
  MaterialConstants, ImageRevision, ImageSettings
};
struct NativeRetainedDependencyChange {
  NativeRetainedDependencyChangeKind kind = NativeRetainedDependencyChangeKind::None;
  uint64_t index = UINT64_MAX;
  uint32_t ordinal = UINT32_MAX;
  char name[128]{};
  bool nameTruncated = false;
};
const char *NativeRetainedDependencyChangeName(NativeRetainedDependencyChangeKind) noexcept;
// Native-only serial dependency owner. Never put this object into a worker or
// GPU graph. Its implementation retains native addresses only for checked
// manager-membership/lifetime comparisons, never native ownership.
class NativeRetainedDependencySet final {
  friend class NativeRetainedDependencies;
  struct Impl;
  std::unique_ptr<Impl> impl_;
  NativeRetainedDependencySet();
public:
  ~NativeRetainedDependencySet();
  NativeRetainedDependencySet(NativeRetainedDependencySet &&) noexcept;
  NativeRetainedDependencySet &operator=(NativeRetainedDependencySet &&) noexcept;
  NativeRetainedDependencySet(const NativeRetainedDependencySet &) = delete;
  NativeRetainedDependencySet &operator=(const NativeRetainedDependencySet &) = delete;
  uint64_t LogicalBytes() const noexcept;
  // Includes both conservative ordinal-array capacities, excluding the two
  // unique_ptr fields already included by sizeof(Impl) in LogicalBytes().
  uint64_t LookupIndexBytes() const noexcept;
  uint64_t SourceCount() const noexcept;
  uint64_t MaterialCount() const noexcept;
  uint64_t ImageCount() const noexcept;
  uint64_t SkinCount() const noexcept;
};
class NativeRetainedDependencies final {
private:
  friend class NativeRetainedDependencySet;
  struct OmittedRemovalProjection;
  struct OwnerWitness123 {
    InstanceHandle handle;
    const idRenderModel *anchor=nullptr; // Comparison only; never dereferenced.
    uint64_t order=UINT64_MAX;
  };
  enum class WitnessKind123 : uint8_t { Source, Skin, Material };
  // Private attempt proof over CURRENT use, not native lifetime or reuse
  // authority. All original checks still run even for a certified zero.
  struct CurrentUse124 {
    const NativeRetainedDependencySet *owner=nullptr;
    std::unique_ptr<uint64_t[]> values;
    uint64_t sources=0,skins=0,materials=0,generation=0;
    RootStamp stamp;
    bool complete=false;
  };
  static bool PrepareCertifiedOccurrences127(NativeRetainedDependencySet &,uint32_t,uint64_t,uint64_t);
  static bool CertifiedOccurrenceCapacity127(const NativeRetainedDependencySet &,uint64_t,uint64_t,bool,RootStamp) noexcept;
  struct CertifiedOccurrencePlan127 {
    struct Draft;
    std::unique_ptr<Draft> draft;
    CertifiedOccurrencePlan127();
    ~CertifiedOccurrencePlan127();
  };
  static uint32_t CertifiedOwnerOccurrenceCount127(const NativeRetainedDependencySet &,uint32_t) noexcept;
  static uint64_t CertifiedOccurrenceScratch127(uint64_t edits,bool rebuild) noexcept;
  static void BeginCertifiedOccurrencePlan127(const NativeRetainedDependencySet &,
      const OmittedRemovalProjection *,bool,uint64_t,CertifiedOccurrencePlan127 &);
  static bool StageCertifiedRemoval127(CertifiedOccurrencePlan127 &,InstanceHandle);
  static bool StageCertifiedInsertion127(CertifiedOccurrencePlan127 &,const NativeRetainedSelectionOwner &);
  static void CommitCertifiedOccurrences127(NativeRetainedDependencySet &,
      const CertifiedOccurrencePlan127 &,RootStamp) noexcept;
  static uint64_t CertifiedOccurrenceRevision127(const NativeRetainedDependencySet &) noexcept;
  static bool PrepareClosedUseStorage124(NativeRetainedDependencySet &,uint64_t);
  static uint64_t CurrentUseBytes124(const NativeRetainedDependencySet &) noexcept;
  static bool PrepareCurrentUse124(const NativeRetainedDependencySet &,CurrentUse124 &) noexcept;
  static bool AdjustUse124(const NativeRetainedDependencySet &,uint64_t *,
      const NativeRetainedSelectionOwner &,bool,bool) noexcept;
  static bool AdjustCurrentUse124(const NativeRetainedDependencySet &,CurrentUse124 &,
      const NativeRetainedSelectionOwner &,bool) noexcept;
  static bool FinishCurrentUse124(const NativeRetainedDependencySet &,CurrentUse124 &,RootStamp) noexcept;
  static bool ZeroCurrentUse124(const NativeRetainedDependencySet &,const CurrentUse124 *,
      WitnessKind123,uint64_t,RootStamp) noexcept;
  static uint64_t ClosedUseRevision124(const NativeRetainedDependencySet &) noexcept;
  static bool ResetClosedUse124(NativeRetainedDependencySet &) noexcept;
  static bool AdjustClosedUse124(NativeRetainedDependencySet &,const NativeRetainedSelectionOwner &,bool) noexcept;
  static void FinishClosedUse124(NativeRetainedDependencySet &,bool) noexcept;
  struct GenerationLocalProof123 {
    const NativeRetainedDependencySet *base=nullptr;
    const NativeRetainedSelection *selection=nullptr;
    const void *context=nullptr;
    bool (*currentOwner)(const void *,uint32_t) noexcept=nullptr;
    uint32_t (*find)(const void *,const idRenderModel *,uint32_t,WitnessKind123,uint64_t,uint64_t) noexcept=nullptr;
    const uint32_t *work=nullptr;uint32_t workCount=0;
    RootStamp stamp;
    bool audit=false,auditOracle123=false,certifiedOccurrences127=false;
    RootStamp appliedStamp127;
    const CurrentUse124 *currentUse124=nullptr;
    uint64_t *absent124=nullptr;
    uint64_t *witnessChecks=nullptr,*candidateChecks=nullptr,*obligations=nullptr,*permutationCycle=nullptr;
  };
  static uint32_t FindCertifiedOccurrence127(const NativeRetainedDependencySet &,
      const GenerationLocalProof123 &,const OwnerWitness123 &,WitnessKind123,uint64_t,
      uint64_t,const char *&) noexcept;
  static bool OwnerReferences123(const NativeRetainedDependencySet &,
      const NativeRetainedSelectionOwner &,WitnessKind123,uint64_t) noexcept;
  static uint64_t OwnerReferenceOrder123(const NativeRetainedDependencySet &,
      const NativeRetainedSelectionOwner &,WitnessKind123,uint64_t) noexcept;
  static bool PrepareGenerationProjection123(const NativeRetainedDependencySet &,
      const NativeRetainedSelection &,OmittedRemovalProjection &,const GenerationLocalProof123 &) noexcept;
  static bool SupplementCovers123(const NativeRetainedDependencySet &,
      const NativeRetainedSelectionOwner &) noexcept;
  struct WitnessRefresh123 {
    const NativeRetainedDependencySet *owner=nullptr;
    std::unique_ptr<OwnerWitness123[]> values;
    uint64_t sources=0,skins=0,materials=0;
  };
  static uint64_t WitnessRefreshBytes123(const NativeRetainedDependencySet &) noexcept;
  static bool PrepareWitnessRefresh123(const NativeRetainedDependencySet &,const NativeRetainedSelection &,
      const uint32_t *,uint32_t,WitnessRefresh123 &) noexcept;
  static bool CommitWitnessRefresh123(NativeRetainedDependencySet &,WitnessRefresh123 &) noexcept;
  static uint64_t WitnessBound123(const NativeRetainedDependencySet &,WitnessKind123,uint64_t) noexcept;
  static bool GenerationWitnessesReady123(const NativeRetainedDependencySet &) noexcept;
  static uint64_t ProjectionExtraBytes123(const NativeRetainedDependencySet &,uint32_t) noexcept;

  static AdmissionError SeedProducts122(idRenderWorldLocal &,NativeWorldMembership &,
      const NativeFrontendConfig &,RootStamp,const std::shared_ptr<const native_frontend::Products> *,
      uint64_t,uint64_t,std::unique_ptr<NativeRetainedDependencySet> &,const NativeRetainedSelection &);
  static AdmissionError SeedRecipe122(idRenderWorldLocal &,NativeWorldMembership &,
      const NativeFrontendConfig &,RootStamp,const std::shared_ptr<const native_frontend::Products> &,
      uint64_t,std::unique_ptr<NativeRetainedDependencySet> &,const NativeRetainedSelection &);
  static bool PolicyMatches121(const NativeRetainedDependencySet &,idRenderWorldLocal &,NativeWorldMembership &,const NativeFrontendConfig &);
  static void SourceClosed121(NativeRetainedDependencySet &,const idRenderModel *,bool) noexcept;
private:
  friend class NativeRetainedScene;
  friend struct NativeRetainedStaticWitnessTestAccess;
  // One serial attempt's charged keep masks, not a second dependency store.
  // Only the retained scene can prepare/consume this projection. The complete
  // old lifetime pass still precedes its content filtering, and no applied
  // fact population changes before the final no-throw CPU commit. Included
  // membership reuse consumes only keep-all permutations of these same facts;
  // no new source/material/skin/image authority can be added by this projection.
  struct OmittedRemovalProjection {
    const NativeRetainedDependencySet *owner = nullptr;
    std::unique_ptr<OwnerWitness123[]> witnesses123;
    std::unique_ptr<uint32_t[]> obligations123;
    const NativeRetainedSelection *selection123=nullptr;
    uint32_t obligationCount123=0;
    bool generational123=false,auditMismatch123=false;
    const char *occurrenceRefusal127=nullptr;
    uint64_t occurrenceRevision127=0;
    uint64_t activeSources124=0,activeSkins124=0,activeMaterials124=0,activeImages124=0;
    uint64_t useGeneration124=0;
    uint64_t sources=0,skins=0,materials=0,images=0;
    uint64_t keptSources=0,keptSkins=0,keptMaterials=0,keptImages=0;
    std::unique_ptr<uint8_t[]> keep;
    std::unique_ptr<uint64_t[]> order;
    uint64_t *SourceOrder() const noexcept { return order.get(); }
    uint64_t *SkinOrder() const noexcept { return order.get()+sources; }
    uint64_t *MaterialOrder() const noexcept { return order.get()+sources+skins; }
    uint64_t *ImageOrder() const noexcept { return order.get()+sources+skins+materials; }
    const uint8_t *Sources() const noexcept { return keep.get(); }
    const uint8_t *Skins() const noexcept { return keep.get()+sources; }
    const uint8_t *Materials() const noexcept { return keep.get()+sources+skins; }
    const uint8_t *Images() const noexcept { return keep.get()+sources+skins+materials; }
  };
  static uint64_t OmittedRemovalProjectionBytes(const NativeRetainedDependencySet &) noexcept;
  static bool PrepareOmittedRemovalProjection(const NativeRetainedDependencySet &,
      const NativeRetainedSelection &,OmittedRemovalProjection &,const GenerationLocalProof123 * = nullptr) noexcept;
  static bool ProjectionMatches(const NativeRetainedDependencySet &,const OmittedRemovalProjection &) noexcept;
  static bool ValidateLocalObligation123(const NativeRetainedDependencySet &,
      const NativeRetainedSelectionOwner &,const native_frontend::Products &) noexcept;
  static bool CommitOmittedRemovalProjection(NativeRetainedDependencySet &,OmittedRemovalProjection &) noexcept;
  static bool HasSourceFact(const NativeRetainedDependencySet &,const idRenderModel *,const SourceKey &) noexcept;
  static AdmissionError PollProjected(const NativeRetainedDependencySet &,idRenderWorldLocal &,
      NativeWorldMembership &,const NativeFrontendConfig &,const NativeRetainedSelection &,
      const OmittedRemovalProjection &,bool &changed,NativeRetainedDependencyChange *);
  static AdmissionError PollInternal(const NativeRetainedDependencySet &,idRenderWorldLocal &,
      NativeWorldMembership &,const NativeFrontendConfig &,const NativeRetainedSelection &,
      bool &changed,NativeRetainedDependencyChange *,const OmittedRemovalProjection *);
  static void PrepareStaticGeometryWitnessStorage(NativeRetainedDependencySet &,uint64_t limit,bool refuse=false);
  static void CertifyStaticGeometryWitness(NativeRetainedDependencySet &,const idRenderModel *,const SourceKey &,const native_frontend::Geometry &);
  static const idDrawVert *CertifiedStaticVertices(const NativeRetainedDependencySet &,const idRenderModel *,const SourceKey &,uint64_t &vertices,uint64_t hint=UINT64_MAX) noexcept;
  // Final binary-ownership staging fence. Uses current native singleton cells
  // before candidate dereference and nonvirtual revision/setting reads only;
  // no native producer, expression evaluation, resource handle or new owner.
  static AdmissionError ValidateOwnedStagingTokens112(const NativeRetainedDependencySet &,
      idRenderWorldLocal &,NativeWorldMembership &,const NativeFrontendConfig &);
  // Only the serial factory may certify its EXISTING copied MD5 bind snapshot
  // against its freshly sealed canonical geometry. The bool changes no charge.
  // A miss/unsupported FP context leaves ordinary admission and fallback intact.
  static void CertifyMd5GeometryWitness(NativeRetainedDependencySet &,
      const idRenderModel *, const SourceKey &, const native_frontend::Geometry &);
  // The friend must pair this set/model/key with THAT same factory source's
  // sealed GeometryData. Private bind data can reuse that exact certificate.
  static const idDrawVert *CertifiedMd5Vertices(const NativeRetainedDependencySet &,
      const idRenderModel *, const SourceKey &, uint64_t &vertices, bool &privateBind) noexcept;
public:
  // Pointer-only current declaration membership, with a saved-ordinal witness.
  // A miss always performs the original full scan, before dereferencing input.
  static int CurrentMaterialIndex(const idMaterial *,int hint=-1) noexcept;
  // A pointer-only existence query in the current native directory. The slot
  // is merely a search witness: a miss performs the original complete scan.
  // Neither a hit nor the saved ordinal certifies model lifetime or contents.
  static bool HasCurrentModelOwner(const idRenderWorldLocal &,const idRenderModel *,uint32_t slotHint);
  // Pointer-only membership in an already sealed dependency set, not a new
  // lifetime/readiness/version or admission proof. Joined callers must keep
  // full ValidateLifetimes/SelectionInputs/Poll checks unchanged.
  static bool HasSkinFact(const NativeRetainedDependencySet &,const idDeclSkin *) noexcept;
  // No reusable source authority: a current unregistered AllocModel lifetime
  // may only reach the unchanged whole-owner callback/effect omission gate.
  // Unknown/stale addresses never reach RTTI, virtual calls or the selector.
  static bool OmittedTemporaryOwner(const idRenderEntityLocal &,
      NativeWorldMembership &, const NativeFrontendConfig &);
  // Bounded proof before source preparation or surface classification. Only a
  // live temporary callback/effect may reach the non-surface native omission.
  // An optional same-attachment set supplies pointer-only manager ordinals,
  // each rechecked in the current manager with full-scan fallback. It never
  // replaces current input validation or any retained lifetime/content proof.
  // Counts every candidate, including ultimately omitted owners/surfaces, and
  // admits the cache nodes, rehash/header allowance and native memo strings.
  static uint64_t RigidSelectionBytes(NativeSourceProvider &,const idRenderModel &,
      const renderEntity_s &,const NativeRetainedSelectionOwner &);
  // Cold image observation only. This supplies authored dependencies, not
  // selector, material, omission or pixel-readiness authority.
  static bool AppendPlainSelectorImages(const NativeRetainedDependencySet &,const idMaterial *,const idImage **,
      uint32_t capacity,uint32_t &count);
  static AdmissionError SelectionInputs(idRenderWorldLocal &, NativeWorldMembership &,
      const NativeFrontendConfig &, uint64_t &surfaces, uint64_t &scratchBytes,
      const NativeRetainedDependencySet *known = nullptr,const NativeRetainedWork121 *work=nullptr, uint64_t *visits121 = nullptr);
  static AdmissionError SelectionInputs(idRenderWorldLocal &, NativeWorldMembership &,
      const NativeFrontendConfig &,uint64_t &,uint64_t &,const NativeRetainedDependencySet *,
      const NativeRetainedWork121 *,uint64_t *,const NativeRetainedBindingPass &);
  // Before the one cold/reseed reference capture, under the caller's complete
  // SelectionInputs scratch reservation and uninterrupted native selection
  // scope: prove bounded constant/arithmetic or enabled bounded-table structure,
  // current image membership and exact selected ordinary/emission stage roles.
  // The earlier unreserved SelectionInputs census never invokes the selector.
  // Cold admission and charged Seed must independently prove the current root;
  // these structural facts never authorize evaluation or a drawable Product.
  // Excluded tracked sources retain bounded structure/lifetime facts only.
  // Core-preview zero-stage declarations may supply original remap/classifier
  // facts or exact-selector omitted effective facts. A required occurrence of
  // the same pointer globally keeps the unchanged positive-stage drawable rule.
  // These facts grant no evaluation, material copy or Product authority.
  // All tracked facts keep the configured register capacity, including omitted
  // surfaces. Readiness is conservatively required before classification.
  static AdmissionError Preflight(idRenderWorldLocal &, NativeWorldMembership &,
      const NativeFrontendConfig &, const NativeRetainedSelection &);
  // The admitted root is a complete authoritative capture of the current view,
  // under the same uninterrupted native read lease. Native dependency census
  // additionally covers excluded tracked sources without minting Products.
  // The borrowed selection was computed by the exact diagnostic helpers under
  // the caller's complete-candidate scratch reservation. Exact stage proof
  // follows mandatory cold admission inside the prospective factory charge.
  // Current material values are root-owned; this set snapshots only their native
  // structure/classification, never evaluated values from an earlier root.
  // Current TABLE declarations are probed/read each root, never retained as
  // source facts or used to invalidate native cached ConstantRegisters.
  // Budget covers this new dependency set; caller charges retained old sets.
  static AdmissionError Seed(idRenderWorldLocal &, NativeWorldMembership &,
      const NativeFrontendConfig &, const OwnedNativeRoot &,
      uint64_t metadataLimit, std::unique_ptr<NativeRetainedDependencySet> &,
      const NativeRetainedSelection &);
  // Prove every retained lifetime before any policy/content change or reseed
  // may discard old facts. Revision changes are allowed; lost owner identities
  // reject until an explicitly fresh retained scene/epoch. Allocation-free.
  static AdmissionError ValidateLifetimes(const NativeRetainedDependencySet &,
      idRenderWorldLocal &, NativeWorldMembership &, const NativeFrontendConfig &);
  // Complete current old MD5 bind/readiness proof before any reseed shortcut.
  // Retired sources need no content proof; a genuinely completed new key may
  // replace only that source's old bytes. Never evaluates or allocates.
  static AdmissionError ValidateCurrentBindFacts(const NativeRetainedDependencySet &,
      idRenderWorldLocal &, NativeWorldMembership &, const NativeFrontendConfig &);
  // No allocations, mutation, callback, load or preparation. Changed asks the
  // retained factory to reseed; unavailable/currently unsafe input rejects.
  static AdmissionError Poll(const NativeRetainedDependencySet &,
      idRenderWorldLocal &, NativeWorldMembership &, const NativeFrontendConfig &,
      const NativeRetainedSelection &, bool &changed,
      NativeRetainedDependencyChange *change = nullptr);
};
} // namespace renderer_clean
