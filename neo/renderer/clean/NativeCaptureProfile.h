// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <array>
#include <cstddef>
#include <cstdint>
namespace renderer_clean {
enum class NativeBindingSample : size_t {
  Owner, Reserve, Filter, Remap, Selection, UvOpacity, Dependencies, Membership, Count
};
constexpr size_t NativeBindingSampleCount=static_cast<size_t>(NativeBindingSample::Count);
enum class NativeRootCopyPhase : size_t { Frontend, Queue, Count };
constexpr size_t NativeRootCopyPhaseCount=static_cast<size_t>(NativeRootCopyPhase::Count);
// Logical copied element extents, not allocator traffic or shared payload copies.
struct NativeRootCopyStats {
  uint64_t copies=0, ns=0, objectBytes=0, instanceRecords=0, instanceBytes=0,
           productRefs=0, productRefBytes=0, lightRecords=0, lightBytes=0;
  void Add(const NativeRootCopyStats &b) {
    copies+=b.copies;ns+=b.ns;objectBytes+=b.objectBytes;
    instanceRecords+=b.instanceRecords;instanceBytes+=b.instanceBytes;
    productRefs+=b.productRefs;productRefBytes+=b.productRefBytes;
    lightRecords+=b.lightRecords;lightBytes+=b.lightBytes;
  }
};
// Per-admission events and legacy CopyCosts, observed without owning a root.
// Requested bytes are the admission's conservative logical preflight amount;
// legacy fields include reserve extents and are not physical copy/heap bytes.
struct NativeAdmissionCopyStats {
  uint64_t attempts=0,copyPhaseEntered=0,copyPhaseCompleted=0,copyPhaseIncomplete=0,
           requestedLogicalBytes=0,requestedEntities=0,requestedSurfaceBindings=0,
           rootConstructionStarted=0,rootConstructionCompleted=0,
           rootsObserved=0,observedSnapshotRows=0,observedProductRefs=0,
           unknownPartialAttempts=0;
  uint64_t legacyGeometryBytes=0,legacyImageBytes=0,legacyMaterialBytes=0,
           legacySurfaceReserveBytes=0,legacyOrdinaryReserveBytes=0,legacyLightBytes=0,
           legacyGeometryAllocations=0,legacyImageAllocations=0,legacyMaterialAllocations=0,
           legacySurfaceReserveCalls=0,legacyOrdinaryReserveCalls=0,legacyLightAllocations=0,
           legacySourceReuses=0,legacyValidatedGeometryReuses=0,legacyMaterialReuses=0,
           legacyMaterialDeclarationAllocations=0;
  void Add(const NativeAdmissionCopyStats &b) {
    attempts+=b.attempts;copyPhaseEntered+=b.copyPhaseEntered;copyPhaseCompleted+=b.copyPhaseCompleted;
    copyPhaseIncomplete+=b.copyPhaseIncomplete;requestedLogicalBytes+=b.requestedLogicalBytes;
    requestedEntities+=b.requestedEntities;requestedSurfaceBindings+=b.requestedSurfaceBindings;
    rootConstructionStarted+=b.rootConstructionStarted;rootConstructionCompleted+=b.rootConstructionCompleted;
    rootsObserved+=b.rootsObserved;observedSnapshotRows+=b.observedSnapshotRows;observedProductRefs+=b.observedProductRefs;
    unknownPartialAttempts+=b.unknownPartialAttempts;legacyGeometryBytes+=b.legacyGeometryBytes;
    legacyImageBytes+=b.legacyImageBytes;legacyMaterialBytes+=b.legacyMaterialBytes;
    legacySurfaceReserveBytes+=b.legacySurfaceReserveBytes;legacyOrdinaryReserveBytes+=b.legacyOrdinaryReserveBytes;
    legacyLightBytes+=b.legacyLightBytes;legacyGeometryAllocations+=b.legacyGeometryAllocations;
    legacyImageAllocations+=b.legacyImageAllocations;legacyMaterialAllocations+=b.legacyMaterialAllocations;
    legacySurfaceReserveCalls+=b.legacySurfaceReserveCalls;legacyOrdinaryReserveCalls+=b.legacyOrdinaryReserveCalls;
    legacyLightAllocations+=b.legacyLightAllocations;legacySourceReuses+=b.legacySourceReuses;
    legacyValidatedGeometryReuses+=b.legacyValidatedGeometryReuses;legacyMaterialReuses+=b.legacyMaterialReuses;
    legacyMaterialDeclarationAllocations+=b.legacyMaterialDeclarationAllocations;
  }
};
// Actual current-light work, including both complete game-registry walks in
// CaptureGameLightOwners. Rows include inactive/off-camera native members.
struct NativeLightCaptureProfile {
  uint64_t gameOwnerPasses=0,gameOwnerSlots=0,gameOwnerEntities=0,gameOwnerCandidates=0,
           ownerLinkSlots=0,ownerNativeSlots=0,ownerIndexSlots=0,
           preflightSlots=0,preflightLights=0,evaluationSlots=0,evaluations=0,evaluatedRegisters=0,
           inactiveRows=0,outputRows=0;
};
// Dedicated joined-native-capture counters. Not a scheduler or shared profiler.
// Disabled by default. No native pointers escape; output is copied at handoff.
struct NativeCaptureProfile {
  bool enabled = false;
  // Enabled in normal profiling; tests can isolate sampling overhead.
  bool bindingSamplingEnabled = true;
  uint64_t gameOwnersUs = 0, assetPreflightUs = 0, assetBindingsUs = 0,
           nativePreflightUs = 0, portalUs = 0, nativeResolveUs = 0,
           nativeLightsUs = 0, admissionValidateUs = 0, admissionCopyUs = 0,
           sourcePublishUs = 0;
  // Disjoint retained serial-owner intervals, enabled only by capture profiling.
  // Guard intervals precede Capture; existing native phases nest inside these.
  uint64_t retainedGuardCensusUs=0,
           retainedGuardLifetimesUs=0,
           retainedGuardGeometryUs=0,
           retainedGuardSelectionInputsUs=0,
           retainedLifetimeUs=0,
           retainedGeometryUs=0,
           retainedSetupUs=0,
           retainedSelectionInputsUs=0,
           retainedSelectionScratchUs=0,
           retainedCensusUs=0,
           retainedDependencyPollUs=0,
           retainedDemandUs=0,
           retainedCurrentUs=0,
           retainedValidateUs=0,
           retainedCopyUs=0,
           retainedFinalizeUs=0;
  uint64_t registerScratchAllocations = 0, registerScratchBytes = 0,
           materialEvaluations = 0, constantMaterialCopies = 0,
           constantMaterialBorrows = 0;
  uint64_t materialEvaluatedRegisterWords=0,materialValidationCalls=0;
  uint64_t dependencyEntityVisits=0; // Actual additional native dependency scan visits.
  // Pointer-only current-directory/manager lookup work. A witness hit still
  // requires all original identity, lifetime, readiness and byte validations.
  uint64_t sourceOwnerHintChecks=0,sourceOwnerHintHits=0,sourceOwnerSearchVisits=0,
      imageOwnerHintChecks=0,imageOwnerHintHits=0,imageOwnerScanVisits=0;
  uint64_t dependencyBindVertexSpanBytes=0,dependencyBindIndexSpanBytes=0,
      dependencyBindSnapshotBytes=0; // Logical memcmp spans / actual seed memcpy bytes.
  // Actual copied-byte certificate projections and guard/current MD5/static probes.
  // Hits count only complete model proofs; both scans compare all current raw
  // vertices and original indices. Bytes counts requested spans, including misses; Fallback
  // no physical traffic is implied. Fallback counts original projections after a miss;
  // unknown/uncertified calls go directly to the unchanged matcher and count zero.
  uint64_t geometryWitnessCertifyVertices=0,geometryWitnessHits=0,
      geometryWitnessBytes=0,geometryWitnessFallbackVertices=0;
  // Actual helper/callback attempts include rejected prefixes. Matrix/byte work
  // is counted after native composition, before its finite-value validation.
  uint64_t poseCaptureCalls=0,poseCallbackCalls=0,poseCallbackTrue=0,poseCallbackFalse=0,
      poseLogicalMatrices=0,poseJointMatrices=0,poseCopiedBytes=0,poseCaptureSuccesses=0;
  uint64_t packedImageChecks = 0, packedMipRecords = 0, rgbaImageChecks = 0,
           rgbaAlphaPixels = 0, imageFactReuses = 0, geometryPublications = 0,
           geometryPublicationReuses = 0;
  uint64_t modelLookupCalls = 0, modelLookupSlots = 0,
           diffuseLookupCalls = 0, diffuseLookupSlots = 0,
           extraImageLookupCalls = 0, extraImageLookupSlots = 0,
           bindingScratchAllocations = 0, bindingScratchBytes = 0;
  // Nested in the broad phases; do not add these to their parent durations.
  uint64_t assetProviderBindCalls=0,assetProviderBindNs=0,
           admissionEntityChecksUs=0,admissionSamplerChecksUs=0,
           admissionUniqueImageCalls=0,admissionUniqueImageNs=0;
  uint64_t sourceRegistrationUs = 0, registeredSources = 0, loadedSourceImages = 0;
  // Actual entries, including failed attempts. These distinguish retained
  // lifetime rejection from native discovery/preload work that must not run.
  uint64_t retainedPreparationGuardCalls=0,retainedPreparationGuardFailures=0,
           sourcePreparationCalls=0;
  uint64_t selectionBuilds=0,selectionCacheHits=0,selectionNs=0,
           primaryUvCalls=0,primaryUvNs=0,normalUvCalls=0,normalUvNs=0,knownReadySources=0;
  uint64_t declarationSelectionChecks=0,declarationSelectionReuses=0,declarationSelectionNs=0;
  // Attempted per-parent validation, proved same-parent reuse, and joint
  // matrices actually scanned. Counts only; no additional clock reads.
  uint64_t admissionParentChecks=0,admissionParentReuses=0,admissionPoseMatrices=0;
  uint64_t diagnosticSelectionChecks=0,diagnosticSelectionReuses=0;
  // Deterministic rotating 1/32 samples; timings are not per-root totals.
  std::array<uint64_t,NativeBindingSampleCount> bindingEligible{},bindingSampleCalls{},bindingSampleNs{};
  std::array<NativeRootCopyStats,NativeRootCopyPhaseCount> rootCopies{};
  NativeAdmissionCopyStats admissionCopies;
  NativeLightCaptureProfile lights;
};
// This scope contains only counters, never ownership of the native root.
// An incomplete entered copy phase can have unobservable partial work.
class NativeAdmissionCopyAttempt {
  NativeAdmissionCopyStats *stats_;
  bool entered_=false,completed_=false;
public:
  explicit NativeAdmissionCopyAttempt(NativeCaptureProfile *p) noexcept
      :stats_(p && p->enabled?&p->admissionCopies:nullptr) {if(stats_)++stats_->attempts;}
  void Enter(uint64_t logicalBytes,uint64_t entities,uint64_t bindings) noexcept {
    if(!stats_)return;entered_=true;++stats_->copyPhaseEntered;
    stats_->requestedLogicalBytes+=logicalBytes;stats_->requestedEntities+=entities;
    stats_->requestedSurfaceBindings+=bindings;
  }
  void RootStarted() noexcept {if(stats_)++stats_->rootConstructionStarted;}
  void RootCompleted() noexcept {if(stats_)++stats_->rootConstructionCompleted;}
  void Complete() noexcept {completed_=true;}
  template<class Root> void Observe(const Root &root) noexcept {
    if(!stats_)return;const auto &c=root.copies;++stats_->rootsObserved;
    stats_->observedSnapshotRows+=root.snapshot.instances.size();stats_->observedProductRefs+=root.products.size();
    stats_->legacyGeometryBytes+=c.geometryBytes;stats_->legacyImageBytes+=c.imageBytes;stats_->legacyMaterialBytes+=c.materialBytes;
    stats_->legacySurfaceReserveBytes+=c.surfaceBindingBytes;stats_->legacyOrdinaryReserveBytes+=c.ordinaryBindingBytes;
    stats_->legacyLightBytes+=c.lightBytes;stats_->legacyGeometryAllocations+=c.geometryPayloadAllocations;
    stats_->legacyImageAllocations+=c.imagePayloadAllocations;stats_->legacyMaterialAllocations+=c.materialPayloadAllocations;
    stats_->legacySurfaceReserveCalls+=c.surfaceBindingAllocations;stats_->legacyOrdinaryReserveCalls+=c.ordinaryBindingAllocations;
    stats_->legacyLightAllocations+=c.lightPayloadAllocations;stats_->legacySourceReuses+=c.sourceReuses;
    stats_->legacyValidatedGeometryReuses+=c.validatedGeometryReuses;stats_->legacyMaterialReuses+=c.materialPayloadReuses;
    stats_->legacyMaterialDeclarationAllocations+=c.materialDeclarationAllocations;
  }
  ~NativeAdmissionCopyAttempt() noexcept {
    if(!stats_ || !entered_)return;
    if(completed_)++stats_->copyPhaseCompleted;
    else {++stats_->copyPhaseIncomplete;++stats_->unknownPartialAttempts;}
  }
};
// Construct after the owning shared_ptr. On all exits this observes the root
// before that local owner is destroyed; on success the caller's out owns it.
template<class Root> class NativeAdmissionOwnedObserver {
  NativeAdmissionCopyAttempt &attempt_;const Root &root_;
public:
  NativeAdmissionOwnedObserver(NativeAdmissionCopyAttempt &attempt,const Root &root) noexcept:attempt_(attempt),root_(root){}
  ~NativeAdmissionOwnedObserver() noexcept {attempt_.Observe(root_);}
};
// Call only after a successful root copy. Products and their images/geometry
// remain shared; these counts cover vector elements, not pointed-to payloads.
template<class Root> inline void RecordNativeRootCopy(NativeCaptureProfile &profile,
    NativeRootCopyPhase phase,const Root &source,uint64_t elapsedNs) {
  if(!profile.enabled)return;
  auto &out=profile.rootCopies[static_cast<size_t>(phase)];
  ++out.copies;out.ns+=elapsedNs;out.objectBytes+=sizeof(Root);
  out.instanceRecords+=source.snapshot.instances.size();
  out.instanceBytes+=source.snapshot.instances.size()*sizeof(source.snapshot.instances[0]);
  out.productRefs+=source.products.size();
  out.productRefBytes+=source.products.size()*sizeof(source.products[0]);
  out.lightRecords+=source.lights.size();
  out.lightBytes+=source.lights.size()*sizeof(source.lights[0]);
}
inline thread_local NativeCaptureProfile *activeNativeCaptureProfile = nullptr;
inline thread_local uint64_t *activeNativeDependencyEntityVisits=nullptr;
inline thread_local uint64_t *activeNativeDependencyVertexSpans=nullptr,*activeNativeDependencyIndexSpans=nullptr,
    *activeNativeDependencySnapshotBytes=nullptr;
inline void CountNativeDependencyEntityVisit() noexcept {
  if(activeNativeCaptureProfile)++activeNativeCaptureProfile->dependencyEntityVisits;
  if(activeNativeDependencyEntityVisits)++*activeNativeDependencyEntityVisits;
}
class NativeDependencyVisitProfileScope {
  uint64_t *previous_,*vertices_,*indices_,*snapshot_;
public:
  NativeDependencyVisitProfileScope(uint64_t &visits,uint64_t &vertices,uint64_t &indices,uint64_t &snapshot)
      :previous_(activeNativeDependencyEntityVisits),vertices_(activeNativeDependencyVertexSpans),
       indices_(activeNativeDependencyIndexSpans),snapshot_(activeNativeDependencySnapshotBytes) {
    activeNativeDependencyEntityVisits=&visits;
    activeNativeDependencyVertexSpans=&vertices;activeNativeDependencyIndexSpans=&indices;
    activeNativeDependencySnapshotBytes=&snapshot;
  }
  ~NativeDependencyVisitProfileScope(){activeNativeDependencyEntityVisits=previous_;
    activeNativeDependencyVertexSpans=vertices_;activeNativeDependencyIndexSpans=indices_;
    activeNativeDependencySnapshotBytes=snapshot_;}
};
inline void CountNativeDependencyBindBytes(uint64_t vertices,uint64_t indices,uint64_t snapshot) noexcept {
  if(activeNativeCaptureProfile) {
    activeNativeCaptureProfile->dependencyBindVertexSpanBytes+=vertices;
    activeNativeCaptureProfile->dependencyBindIndexSpanBytes+=indices;
    activeNativeCaptureProfile->dependencyBindSnapshotBytes+=snapshot;
  }
  if(activeNativeDependencyVertexSpans)*activeNativeDependencyVertexSpans+=vertices;
  if(activeNativeDependencyIndexSpans)*activeNativeDependencyIndexSpans+=indices;
  if(activeNativeDependencySnapshotBytes)*activeNativeDependencySnapshotBytes+=snapshot;
}
inline thread_local uint64_t *activeNativeMaterialRegisterWords=nullptr;
inline thread_local uint64_t *activeNativeMaterialValidationCalls=nullptr;
class NativeMaterialRegisterProfileScope {
  uint64_t *previous_,*previousValidations_;
public:
  NativeMaterialRegisterProfileScope(uint64_t &words,uint64_t &validations)
      :previous_(activeNativeMaterialRegisterWords),previousValidations_(activeNativeMaterialValidationCalls) {
    activeNativeMaterialRegisterWords=&words;activeNativeMaterialValidationCalls=&validations;
  }
  ~NativeMaterialRegisterProfileScope(){activeNativeMaterialRegisterWords=previous_;activeNativeMaterialValidationCalls=previousValidations_;}
};
// Optional serial retained-attempt sink. It contains counters only and never
// makes native pointers or a mutable capture draft available to another reader.
inline thread_local NativeLightCaptureProfile *activeNativeLightCaptureProfile=nullptr;
inline void CountNativeLightCapture(uint64_t NativeLightCaptureProfile::*field,uint64_t count=1) {
  auto *normal=activeNativeCaptureProfile?&activeNativeCaptureProfile->lights:nullptr;
  if(normal)(normal->*field)+=count;
  if(activeNativeLightCaptureProfile && activeNativeLightCaptureProfile!=normal)
    (activeNativeLightCaptureProfile->*field)+=count;
}
class NativeLightCaptureProfileScope {
  NativeLightCaptureProfile *previous_;
public:
  explicit NativeLightCaptureProfileScope(NativeLightCaptureProfile &p)
      :previous_(activeNativeLightCaptureProfile) {activeNativeLightCaptureProfile=&p;}
  ~NativeLightCaptureProfileScope() {activeNativeLightCaptureProfile=previous_;}
};
class NativeBindingSampleCall {
  NativeCaptureProfile *p_;
  size_t index_;
  std::chrono::steady_clock::time_point start_{};
public:
  NativeBindingSampleCall(NativeBindingSample index,bool sample)
      :p_(sample && activeNativeCaptureProfile && activeNativeCaptureProfile->bindingSamplingEnabled
              ? activeNativeCaptureProfile : nullptr),index_(static_cast<size_t>(index)) {
    if(activeNativeCaptureProfile && activeNativeCaptureProfile->bindingSamplingEnabled)
      ++activeNativeCaptureProfile->bindingEligible[index_];
    if(p_){++p_->bindingSampleCalls[index_];start_=std::chrono::steady_clock::now();}
  }
  ~NativeBindingSampleCall(){if(p_)p_->bindingSampleNs[index_]+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start_).count());}
};
// Opt-in aggregate only. Nanoseconds avoid rounding short repeated calls to
// zero; these nested counters must not be added to capture/phase durations.
class NativeCaptureCall {
  NativeCaptureProfile *p_=activeNativeCaptureProfile;
  uint64_t NativeCaptureProfile::*time_;
  std::chrono::steady_clock::time_point start_{};
public:
  NativeCaptureCall(uint64_t NativeCaptureProfile::*calls,uint64_t NativeCaptureProfile::*time):time_(time) {
    if(p_){++(p_->*calls);start_=std::chrono::steady_clock::now();}
  }
  ~NativeCaptureCall(){if(p_)p_->*time_+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start_).count());}
};
class NativeCaptureProfileScope {
  NativeCaptureProfile *previous_;

public:
  explicit NativeCaptureProfileScope(NativeCaptureProfile *p)
      : previous_(activeNativeCaptureProfile) {
    activeNativeCaptureProfile = p;
    if (p)
      p->enabled = true;
  }
  ~NativeCaptureProfileScope() { activeNativeCaptureProfile = previous_; }
};
class NativeCapturePhase {
  using Clock = std::chrono::steady_clock;
  NativeCaptureProfile *profile_ = activeNativeCaptureProfile;
  uint64_t NativeCaptureProfile::*counter_ = nullptr;
  Clock::time_point start_{};

public:
  explicit NativeCapturePhase(uint64_t NativeCaptureProfile::*counter) {
    Next(counter);
  }
  void Stop() {
    if (profile_ && counter_) {
      profile_->*counter_ +=
          uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                       Clock::now() - start_)
                       .count());
    }
    counter_ = nullptr;
  }
  void Next(uint64_t NativeCaptureProfile::*counter) {
    Stop();
    counter_ = counter;
    if (profile_)
      start_ = Clock::now();
  }
  ~NativeCapturePhase() { Stop(); }
};
} // namespace renderer_clean
