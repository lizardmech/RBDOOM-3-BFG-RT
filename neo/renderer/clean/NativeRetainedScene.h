// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeProducerProfile121.h"
#include "NativeWriterFenceDiagnostic125.h"
#include "NativeWorldAdmission.h"
#include "NativeRetainedDependencies.h"
namespace renderer_clean {
struct NativeFrontendConfig;
struct NativeRetainedLimits {
  uint64_t journalMetadataBytes = 0, metadataBytes = 0, logicalBytes = 0;
  uint32_t maxVersions = 0;
};
struct NativeRetainedFault {
  uint64_t registeredCensusScratchLimit=UINT64_MAX;
  bool beforeCpuCommit = false, hit = false;
  bool projectionAllocationFailure = false; // Synthetic optional refusal only; no authority/capacity grant.
  bool rejectLocalContribution123 = false; // CPU fault: withhold mandatory local proof, never relax it.
  bool disableMembershipReuse101 = false; // Headless matched original-retained control only.
};
// Diagnostic scalars only: no native pointers, retained owners or admission authority.
// Category bytes reproduce existing logical charges, not heap traffic or GPU bytes.
struct NativeRetainedImageAccounting {
  // Non-null cold recipe references, not per-instance/root reference counts.
  uint64_t occurrences=0,roleOwners=0,sealedOwners=0,
      packedBytes=0,rgbaBytes=0,mipBytes=0,stringBytes=0;
};
struct NativeRetainedAccounting {
  NativeRetainedDependencyChange dependencyChange; // First existing Poll changed branch only.
  RootStamp attemptedRoot;
  // Cold detail is complete only after sealing. Warm factory reuse exposes its
  // aggregate charge/output, with every cold detail counter left zero.
  bool factoryComplete=false,factoryDetailComplete=false,graphComplete=false,cpuApplied=false;
  uint64_t factoryChargeBytes=0,factoryOutputBytes=0,factoryMetadataBytes=0,
      factoryHeaderTableBytes=0,factoryRecipeBytes=0,factoryGeometryReceiptBytes=0,
      factoryCanonicalGeometryBytes=0,factoryMaterialBytes=0,
      factoryImageHeaderBytes=0,factoryImagePayloadBytes=0;
  // Input owners use the exact shared owner/revision proof already used by the
  // interner. Role owners are charged entries; sealed owners completed Freeze.
  uint64_t imageInputOwners=0,imageInputPayloadBytes=0,imageRoleOwners=0;
  NativeRetainedImageAccounting roles[5]{}; // primary, normal, specular, coverage, emission
  uint64_t denseBytes=0,productBytes=0,poseBytes=0,valueBytes=0,
      skyCubeBytes=0,skyStageBytes=0,candidateOwnedBytes=0,
      callerRetainedBytes=0,ownedLimitBytes=0;
  // Sampled while staging is still live, unlike Profile::logicalBytes, which
  // Finish samples after temporary candidate/scratch owners have unwound.
  uint64_t stagedLogicalBytes=0,stagedLiveVersions=0;
};
// Diagnostic labels only; these grant no reservation/admission authority.
enum class NativeRetainedReservationSite : uint8_t {
  None, Metadata, SelectionScratch, CurrentScratch, Factory, SkyCube,
  DenseRoot, CurrentPose, InstanceProduct, CurrentValue, ColdPose, ColdSkyStage, RootClone,
  ReferenceBindingSelection, ReferenceBindingRows, ReferenceResolveSelection, ReferenceValueScratch, ReferenceOutput, FrozenImage
};
enum class NativeRetainedReservationRefusal : uint8_t { None, Bytes, Versions, MissingBudget };
struct NativeRetainedReservationFailure {
  NativeRetainedReservationSite site=NativeRetainedReservationSite::None;
  NativeRetainedReservationRefusal kind=NativeRetainedReservationRefusal::None;
  uint64_t beforeBytes=0,requestedBytes=0,limitBytes=0;
  uint32_t beforeVersions=0,limitVersions=0;
  bool frame=false;
  // On byte refusal beforeBytes is the exact failed atomic comparison. On
  // version refusal beforeVersions is exact. The other counter is a separate
  // atomic observation, not a coherent simultaneous two-counter snapshot.
};
const char *NativeRetainedReservationSiteName(NativeRetainedReservationSite) noexcept;
const char *NativeRetainedReservationRefusalName(NativeRetainedReservationRefusal) noexcept;
enum class NativeRetainedReseedReason : uint64_t {
  None=0, Initial=1ull<<0, EntityRemoved=1ull<<1, OmittedInput=1ull<<2,
  EntityIncarnation=1ull<<3, ExcludedSourceTransition=1ull<<4,
  SourceChanged=1ull<<5, CurrentEntityInput=1ull<<6, RecipeMissing=1ull<<7,
  DependencyChanged=1ull<<8, NonfiniteOpacity=1ull<<9
};
const char *NativeRetainedReseedReasonName(NativeRetainedReseedReason) noexcept;
// Field categories compare bytes only. Pointers are never dereferenced.
// Unclassified also detects padding/future fields not listed by the classifier.
enum class NativeRetainedEntityFields : uint64_t {
  Model=1ull<<0, Identity=1ull<<1, Bounds=1ull<<2, Callback=1ull<<3,
  ViewPolicy=1ull<<4, Transform=1ull<<5, Material=1ull<<6,
  ReferenceSound=1ull<<7, ShaderParms=1ull<<8, Gui=1ull<<9,
  Joints=1ull<<10, RenderFlags=1ull<<11, ForceUpdate=1ull<<12,
  TimeGroup=1ull<<13, Xray=1ull<<14, Unclassified=1ull<<15
};
enum class NativeRetainedEntityEvent : uint8_t { None, Input, Added, Removed, Replaced };
enum class NativeRetainedDiagnosticModelKind : uint8_t {
  None, Temporary, RegisteredMd5, RegisteredReusable, RegisteredOther, Removed
};
const char *NativeRetainedEntityEventName(NativeRetainedEntityEvent) noexcept;
const char *NativeRetainedDiagnosticModelKindName(NativeRetainedDiagnosticModelKind) noexcept;
// Bounded copied diagnostics only. Removed rows never dereference their old
// model/skin/definition pointers: modelAvailable is false and name is empty.
struct NativeRetainedEntityDiagnostic {
  InstanceHandle entity;
  uint64_t rawFields=0,factoryFields=0;
  NativeRetainedEntityEvent event=NativeRetainedEntityEvent::None;
  NativeRetainedDiagnosticModelKind modelKind=NativeRetainedDiagnosticModelKind::None;
  bool present=false,modelAvailable=false,oldIncluded=false,currentIncluded=false,
      oldTracked=false,currentTracked=false,oldCustomSkin=false,currentCustomSkin=false,
      bypassed=false,skinFactMatched=false,nameTruncated=false,reasonTruncated=false;
  char modelName[128]{},omissionReason[128]{};
};
struct NativeRetainedProfile {
  NativeProducerProfile121 producer121;
  NativeRetainedEntityDiagnostic firstOmittedChange,firstCurrentEntityInput,firstMembershipChange;
  uint64_t membershipReuseCandidates=0,membershipReuses=0,membershipProjections=0,membershipProjectionScratchBytes=0;
  uint64_t ignoredReferenceSoundInputs=0; // Same-recipe included owner-local reuse; other causes may still reseed.
  uint64_t omittedInputReuses=0,omittedSkinInputReuses=0,omittedTrackedBoundsReuses=0,omittedAdds=0,omittedRemovals=0,omittedReplacements=0;
  // Private no-Product removal projection. Dead snapshot/storage capacities
  // remain fully charged; only future native dependency populations shrink.
  uint64_t omittedDependencyProjections=0,omittedProjectionScratchBytes=0,sourceOrdinalReuses=0,
      prunedDependencySources=0,prunedDependencySkins=0,prunedDependencyMaterials=0,prunedDependencyImages=0;
  NativeRetainedReservationFailure reservationFailure;
  bool allocationFailure=false; // Other std::bad_alloc, not ReservationRefused.
  // Explicit extent/helper throws and allocator/audit failures can reach this
  // catch; it does not establish physical OOM or an OS allocation failure.
  uint64_t reseedReasons=0,reseedFirstRawFields=0,reseedFirstFactoryFields=0;
  NativeRetainedReseedReason reseedFirstReason=NativeRetainedReseedReason::None;
  InstanceHandle reseedFirstEntity;
  NativeRetainedAccounting accounting;
  uint64_t cpuVersion = 0, journalIdentity = 0, fullReseeds = 0,
      referenceCaptures = 0, censusSlots = 0, censusEntities = 0,
      sourcePolls = 0, geometryVertices = 0, geometryIndices = 0,
      materialPolls = 0, imagePolls = 0, changedInstances = 0,
      instanceProducts = 0, denseRecords = 0, logicalBytes = 0,
      liveVersions = 0;
  // Visited logical row extent, not bytes physically cleared or copied.
  uint64_t directoryRows = 0, directoryBytes = 0;
  uint64_t sourceCensusChecks = 0;
  uint64_t dependencyEntityVisits = 0;
  uint64_t dependencyBindVertexSpanBytes=0,dependencyBindIndexSpanBytes=0,dependencyBindSnapshotBytes=0;
  // Current candidate decisions include excluded rows. selectedRecipes is the
  // sealed factory population (warm view exclusion may retain a dormant recipe).
  // Frozen payload counts/bytes are actual unique cold sealing work, not the
  // reference capture's borrowed image records or per-frame image reuse.
  uint64_t selectionOwners=0,selectionSurfaces=0,selectionScratchBytes=0,
      selectedRecipes=0,frozenImagePayloads=0,frozenImageBytes=0,geometryPayloads=0;
  // Successfully sealed field extents, not allocator traffic. The baseline
  // copies image vectors/strings; a later shared route must report separately.
  uint64_t imageCopiedPayloadBytes=0,imageSharedPayloadBytes=0,imageSealNs=0;
  uint64_t effectiveBindings=0,skinPolls=0,skyOwners=0,skySurfaces=0,
      skyStagePayloadBytes=0,skyCubePayloadBytes=0,skyScratchBytes=0;
  uint64_t gameOwnerSlots = 0, gameOwnerEntities = 0, auxiliarySlots = 0;
  uint64_t lifetimePasses = 0; // Complete validation passes; poll fields are populations.
  uint64_t nativeAreaVisits = 0, inlineAreaModelVisits = 0, areaMembershipChecks = 0;
  // Current direct portal traversal. Cold reference capture also performs its
  // own traversal, already included in the ordinary native capture profile.
  uint64_t portalCaptureCalls = 0, portalAreaRows = 0, portalSeedRows = 0,
      portalDepthRows = 0, portalAdjacencyRows = 0;
  NativeLightCaptureProfile lights;
  // Owner comparisons/replacements are distinct counts. valueBytes is newly
  // copied immutable float payload; valueScratchBytes is logical reservation,
  // including bounded cache/header allowance rather than allocator traffic.
  uint64_t dynamicOwners=0,dynamicSurfaces=0,evaluatedRegisterWords=0,
      valueComparisons=0,valueChangedOwners=0,valueReusedOwners=0,
      valueBytes=0,valueAllocations=0,valueScratchBytes=0,materialValidationCalls=0,compactValueLeaves=0;
  // Included current poses are always freshly captured. Warm calls count
  // attempts at the helper; the native profile also covers cold/failure prefixes.
  // Joint/matrix/poseBytes fields are preflight demand; payload counts attached
  // immutable charges. Materializations count previously absent MD5 templates.
  uint64_t includedPoseOwners=0,warmPoseCaptureCalls=0,poseJointCount=0,
      poseMatrixCount=0,poseBytes=0,posePayloadBytes=0,poseScratchBytes=0,
      excludedViewOwners=0,dormantSources=0,sourceMaterializations=0;
  uint64_t certifiedAbsentFacts124=0,closedUseVisits124=0,useProofWorkVisits124=0,useCommitWorkVisits124=0;
  bool closedUseReady124=false;
  uint64_t generationWitnessChecks123=0,generationCandidateChecks123=0,generationObligations123=0,generationPermutationCycle123=0;
  bool generationProjection123=false;
  bool reseeded = false;
  NativeWriterFenceDiagnostic125 writerFence125;
};
// Native pointers and journal writes are confined to this serial owner. The
// complete bounded inline-area membership, current poses/material values/lights
// and portal traversal are validated independently of the entity dirty set.
// The public adapter has no
// current-world authority; it retains ordinary immutable owned products for
// the unchanged public preparation/GPU validation path.
class NativeRetainedScene {
  struct Impl;
  std::unique_ptr<Impl> impl_;
  NativeRetainedProfile profile_;
public:
  NativeRetainedScene();
  ~NativeRetainedScene();
  NativeRetainedScene(const NativeRetainedScene &) = delete;
  NativeRetainedScene &operator=(const NativeRetainedScene &) = delete;
  // Invariant requested policy only; current-world and resource checks remain
  // in Capture, after the existing lifetime guard.
  static bool ConfigurationSupported(const NativeFrontendConfig &) noexcept;
  // Selector-free old-owner proof before native source discovery/preparation.
  // Does not consume a root, acknowledge the journal, or mutate CPU state.
  AdmissionError ValidateBeforePreparation(idRenderWorldLocal &,
      NativeWorldMembership &, const NativeFrontendConfig &) const;
  AdmissionError PrepareNewRigidOwners(idRenderWorldLocal &, NativeWorldMembership &,
      const NativeFrontendConfig &) const;
  AdmissionError Capture(idRenderWorldLocal &, NativeWorldMembership &,
      const NativeFrontendConfig &, uint64_t root, const renderView_s &,
      NativeAssetCaptureCapacity, uint64_t ownerCapacity,
      std::shared_ptr<const OwnedNativeRoot> &,
      const NativePortalRequest * = nullptr, NativeRetainedFault * = nullptr);
  const NativeRetainedProfile &Profile() const noexcept { return profile_; }
  uint64_t LogicalBytes() const noexcept;
  uint64_t CpuVersion() const noexcept;
  uint64_t UseRevision124() const noexcept; // Numeric diagnostic only, no authority.
  RootStamp CurrentStamp() const noexcept;
  std::shared_ptr<const NativeRetainedBudgetObservation> ObserveBudget() const noexcept;
};
}
