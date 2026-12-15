// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "NativeRetainedDependencies.h"
#include "NativeDeclEpoch121.h"
#include "NativeAreaMaterialInputs.h"
#include "NativeOwnedInstanceDiagnostic.h"
#include "NativeSceneTraversalDiagnostic.h"
#include "RetainedNativeVertexProjection.h"
#include "RetainedStaticGeometryWitness.h"
#include "NativeGameFrontend.h"
#include "NativeSourceProvider.h"
#include "NativeModelManagerRevision.h"
#include "StaticDiagnosticSelection.h"
#include "CaptureOwnerMemo.h"
#include "RequiredMaterialMask85.h"
#include "../Model_local.h"
#if !defined(DMAP)
#include "../Model_gltf.h"
#endif
#include "../../framework/DeclSkin.h"
#include "../RenderCommon.h"
#include "../RenderWorld_local.h"
#include <algorithm>
#include <array>
#include <functional>
#include <cmath>
#include <cstring>
#include <cstddef>
#include <new>
#include <map>
#include <memory_resource>

namespace renderer_clean {
namespace {
AdmissionError Error(AdmissionCode code, RootStamp stamp, const char *why,
    uint64_t observed = 0, uint64_t limit = 0, InstanceHandle entity = {}) {
  return {code, stamp, entity, observed, limit, why,
    "Use the complete supported current native domain under the joined lease; reseed only with explicit capacity"};
}
bool Add(uint64_t &value, uint64_t amount) {
  if (amount > UINT64_MAX - value) return false;
  value += amount; return true;
}
bool Charge(uint64_t &bytes, uint64_t count, uint64_t stride) {
  return count <= SIZE_MAX / stride && count <= UINT64_MAX / stride && Add(bytes, count * stride);
}
uint64_t NameBytes(const char *name) {
  if (!name) return 0;
  for (uint64_t i = 0; i < 4096; ++i) if (!name[i]) return i + 1;
  return 0;
}
int ImageOwnerIndex(const idImage *image,int hint=-1) {
  if (!image || !globalImages) return -1;
  auto *profile=activeNativeCaptureProfile && activeNativeCaptureProfile->enabled?activeNativeCaptureProfile:nullptr;
  // The current manager cell, rather than yesterday's successful lookup, is
  // the proof. A changed list falls back to the complete pointer-only search.
  if(hint>=0) {
    if(profile)++profile->imageOwnerHintChecks;
    if(hint<globalImages->ReadCleanImages().Num() && globalImages->ReadCleanImages()[hint]==image) {
      if(profile)++profile->imageOwnerHintHits;
      return hint;
    }
  }
  // Exact prefix accounting is committed once, rather than writing the
  // profiled root for every visited manager cell. The diagnostic variant
  // retains the original per-visit instrumentation for the matched baseline.
  constexpr bool batchImageOwnerScanCounts=true;
  for(int i=0;i<globalImages->ReadCleanImages().Num();++i) {
    if(!batchImageOwnerScanCounts && profile)++profile->imageOwnerScanVisits;
    if(globalImages->ReadCleanImages()[i]==image) {
      if(batchImageOwnerScanCounts && profile)profile->imageOwnerScanVisits+=uint64_t(i)+1;
      return i;
    }
  }
  if(batchImageOwnerScanCounts && profile)profile->imageOwnerScanVisits+=uint64_t(globalImages->ReadCleanImages().Num());
  return -1;
}
bool OwnsImage(const idImage *image,int hint=-1) {return ImageOwnerIndex(image,hint)>=0;}
bool SameOpts(const idImageOpts &a, const idImageOpts &b) {
  return a.textureType == b.textureType && a.format == b.format &&
    a.colorFormat == b.colorFormat && a.samples == b.samples &&
    a.width == b.width && a.height == b.height && a.numLevels == b.numLevels &&
    a.gammaMips == b.gammaMips && a.readback == b.readback &&
    a.isRenderTarget == b.isRenderTarget && a.isUAV == b.isUAV;
}
bool SameFloat(float a, float b) { return !std::memcmp(&a, &b, sizeof(float)); }
bool SameSampler(const nvrhi::SamplerDesc &a, const nvrhi::SamplerDesc &b) {
  return SameFloat(a.borderColor.r, b.borderColor.r) && SameFloat(a.borderColor.g, b.borderColor.g) &&
    SameFloat(a.borderColor.b, b.borderColor.b) && SameFloat(a.borderColor.a, b.borderColor.a) &&
    SameFloat(a.maxAnisotropy, b.maxAnisotropy) && SameFloat(a.mipBias, b.mipBias) &&
    a.minFilter == b.minFilter && a.magFilter == b.magFilter && a.mipFilter == b.mipFilter &&
    a.addressU == b.addressU && a.addressV == b.addressV && a.addressW == b.addressW &&
    a.reductionType == b.reductionType;
}
int MaterialIndex(const idMaterial *material) {
  return DeclManagerMaterialIndex(material);
}
const idImage *MaterialImage(const idMaterial &m, int index) {
  const int n = m.GetNumStages();
  return index < n ? m.GetStage(index)->texture.image : index == n ? m.GetFastPathDiffuseImage() :
      index == n + 1 ? m.GetFastPathBumpImage() : m.GetFastPathSpecularImage();
}
struct Policy {
  std::array<uint64_t, 32> values{};
  bool operator==(const Policy &b) const { return values == b.values; }
};
Policy CurrentPolicy(const NativeFrontendConfig &config) {
  Policy p;
  const char *const integers[] = {"r_useConstantMaterials", "r_pathTracingForceTextureCodeUse",
    "r_pathTracingAllowGuiTextures", "r_maxAnisotropicFiltering", "r_singleEntity",
    "r_skipUpdates", "r_cleanMd5", "r_cleanEmission", "r_cleanSky"};
  size_t i = 0;
  for (const auto *name : integers) p.values[i++] = uint64_t(int64_t(cvarSystem->GetCVarInteger(name)));
  p.values[i++] = cvarSystem->GetCVarString("r_materialOverride")[0] != '\0';
  p.values[i++] = config.filteredStaticDiagnostic;
  p.values[i++] = config.corePreview;
  const auto &a = config.assets.admission;
  p.values[i++] = a.allowOrdinaryOpaque;
  p.values[i++] = a.maxSurfaceBindings;
  p.values[i++] = a.maxSkinJoints;
  p.values[i++] = a.maxNativeLights;
  p.values[i++] = a.allowOrdinaryEmission;
  p.values[i++] = a.allowNativeSky;
  p.values[i++] = a.unlinkedNativeLightEvaluation;
  p.values[i++] = a.maxVertices;
  p.values[i++] = a.maxIndices;
  p.values[i++] = a.maxRegisters;
  p.values[i++] = a.maxNativeTableSamples;
  p.values[i++] = a.maxImagePixels;
  p.values[i++] = a.emission.triangles;
  p.values[i++] = a.emission.combinedLights;
  for(const float value:{a.emission.scale,a.emission.blackFloor,a.emission.uniformMixture}) {
    uint32_t bits=0;std::memcpy(&bits,&value,sizeof(bits));p.values[i++]=bits;
  }
  return p;
}
bool RetainedExpressionFamily(const idMaterial &material,uint64_t tableSamples) {
  return tableSamples?material.CleanHasArithmeticOrTableExpressions():material.CleanHasOnlyArithmeticExpressions();
}
bool StrictMaterial(const idMaterial &m,uint64_t maxRegisters,uint64_t tableSamples,bool allowEmission,bool skin,bool allowSky,
                    const renderEntity_t &entity,const PrototypeMaterialSelection &selected) {
  if (!m.CleanMutationComplete() || m.GetState() != DS_PARSED ||
      m.TestMaterialFlag(MF_DEFAULTED | MF_UNLIT) ||
      m.GetNumRegisters() <= 0 || uint64_t(m.GetNumRegisters()) > maxRegisters ||
      m.GetNumRegisters() > MAX_EXPRESSION_REGISTERS || m.GetNumStages() <= 0 ||
      m.GetNumStages() > MAX_SHADER_STAGES || m.Deform() != DFRM_NONE ||
      m.HasGui() || m.HasSubview() || m.IsPortalSky() || m.Spectrum() ||
      m.GetCullType() != CT_FRONT_SIDED ||
      (m.Coverage() != MC_OPAQUE && m.Coverage() != MC_PERFORATED)) return false;
  // Value validation follows all required surface/light evaluations. This
  // structural gate must not reject cached NaN/Inf before those native calls.
  if (!m.ConstantRegisters() && ((m.Coverage() != MC_OPAQUE && !NativeDormantAlphaMaterial(entity,&m)) ||
      !RetainedExpressionFamily(m,tableSamples))) return false;
  if(allowSky && NativeSkyStageIndex(&m)>=0)return entity.hModel && entity.hModel->IsStaticWorldModel();
  if(selected.emissionStage>=0 && (!allowEmission || skin))return false;
  for (int i = 0; i < m.GetNumStages(); ++i) {
    const auto *stage = m.GetStage(i);
    if(NativeDormantAlphaStage(entity,&m,i))continue;
    // Match authoritative admission's exact ordinary/emission stage roles.
    // Unselected stages still contribute complete declaration/image facts to
    // SelectionInputs, Seed and Poll; no stage kind grants an exemption.
    const bool emission=i==selected.emissionStage;
    if(!emission && !selected.SurfaceStage(i))continue;
    if (!stage || stage->newStage || stage->stencilStage || stage->texture.cinematic ||
        stage->texture.dynamic || stage->texture.texgen != TG_EXPLICIT ||
        stage->vertexColor != SVC_IGNORE ||
        (!emission && stage->lighting != SL_BUMP && stage->lighting != SL_DIFFUSE &&
         stage->lighting != SL_SPECULAR && stage->lighting != SL_COVERAGE)) return false;
  }
  return true;
}
// Complete current eligibility inputs used by native admission/selection.
// Object representations below are compared conservatively; padding changes
// can request reseeding but cannot certify unequal semantic inputs as equal.
struct MaterialEligibility {
  std::array<int, 24> values{};
  float sort = 0, polygonOffset = 0;
  std::array<const idImage *, 3> fast{};
};
MaterialEligibility Eligibility(const idMaterial &m) {
  MaterialEligibility out;
  out.values[0] = m.GetState(); out.values[1] = m.GetNumStages();
  out.values[2] = m.GetNumRegisters(); out.values[3] = m.Deform();
  out.values[4] = m.HasGui(); out.values[5] = m.HasSubview();
  out.values[6] = m.IsPortalSky(); out.values[7] = m.Spectrum();
  out.values[8] = m.GetCullType(); out.values[9] = m.Coverage();
  out.values[10] = m.GetContentFlags(); out.values[11] = m.GetSurfaceFlags();
  out.values[12] = m.SuppressInSubview(); out.values[13] = m.GetStereoEye();
  out.values[14] = m.GetEntityGui(); out.values[15] = m.UsesSoundExpressions();
  out.values[16] = m.IsFogLight(); out.values[17] = m.IsBlendLight();
  out.values[18] = m.IsAmbientLight(); out.values[19] = m.ShouldCreateBackSides();
  out.values[20] = m.UseUnsmoothedTangents(); out.values[21] = m.UseMikkTSpace();
  // All current material flag bits, rather than an OR predicate losing which.
  for (unsigned bit = 0; bit <= 13; ++bit)
    if (m.TestMaterialFlag(1 << bit)) out.values[22] |= 1 << bit;
  out.values[23] = m.AllowOverlays();
  out.sort = m.GetSort(); out.polygonOffset = m.GetPolygonOffset();
  out.fast = {m.GetFastPathDiffuseImage(), m.GetFastPathBumpImage(), m.GetFastPathSpecularImage()};
  return out;
}
bool SameEligibility(const MaterialEligibility &a, const MaterialEligibility &b) {
  return a.values == b.values && a.fast == b.fast &&
    !std::memcmp(&a.sort, &b.sort, sizeof(float)) &&
    !std::memcmp(&a.polygonOffset, &b.polygonOffset, sizeof(float));
}
struct SourceFact {
  const idRenderModel *native = nullptr;
  SourceKey key;
  uint64_t name = 0, binding = 0;
  int surfaces = 0;
  bool staticArea = false, emptyArea = false;
  bool skin = false;
  bool geometryWitness = false; // Certified copied bytes, never revision trust.
  int joints = 0;
  uint32_t ownerSlot = UINT32_MAX;
};
struct SkinSurfaceFact { uint64_t vertex=0,index=0;int vertices=0,indices=0; };
struct MaterialFact {
  const idMaterial *native = nullptr;
  uint64_t identity = 0, version = 0, name = 0, stage = 0, registers = 0;
  int index = -1;
  bool constant = false; // Only this class owns cells in the register snapshot.
  bool zeroStageClassifier = false; // Metadata only; never a drawable material certificate.
  MaterialEligibility eligibility;
};
struct SkinFact {const idDeclSkin *native=nullptr;uint64_t identity=0,version=0;};
struct ImageFact {
  const idImage *native = nullptr;
  native_frontend::ImageRevision revision;
  uint64_t name = 0;
  int usage = 0, filter = 0, repeat = 0;
  bool defaulted = false, ready = false, skyGpu = false;
  uint64_t skyIdentity = 0;
  idImageOpts opts;
  nvrhi::SamplerDesc sampler;
  int managerIndex = -1; // Pointer lookup witness only, charged with every fact.
};
#if defined(_WIN64)
// The source witness occupies former tail padding. The image witness changes
// the prior 120-byte stride to 128; Seed charges the actual sizeof below.
static_assert(sizeof(SourceFact)==64 && sizeof(ImageFact)==128,"Retained native Windows fact extents");
static_assert(offsetof(SourceFact,geometryWitness)==55 && offsetof(SourceFact,joints)==56 &&
    offsetof(SourceFact,ownerSlot)==60,"Copied-byte certificate uses the existing one-byte source padding");
#endif
struct Counts {
  uint64_t sources = 0, bindings = 0, materials = 0, images = 0, skins = 0,
    stages = 0, registers = 0, names = 0, vertices = 0, indices = 0;
};
uint32_t SelectionVisitCount(const NativeRetainedSelection &selection) noexcept {
  return (selection.LocalScope123() || NativeSparseTraversalEnabled())?selection.VisitCount():selection.slots;
}
uint32_t SelectionVisitSlot(const NativeRetainedSelection &selection,uint32_t visit) noexcept {
  return (selection.LocalScope123() || NativeSparseTraversalEnabled())?selection.VisitSlot(visit):visit;
}
void ObserveSelectionVisit(bool sparse,uint64_t count=1) noexcept {
  if(auto *diagnostic=activeNativeSceneTraversalDiagnostic) {
    if(sparse)diagnostic->selectionSparseRows+=count;
    else diagnostic->selectionLegacyRows+=count;
  }
}
void ObserveSelectionVisit(const NativeRetainedSelection &selection) noexcept {
  ObserveSelectionVisit(NativeSparseTraversalEnabled() && selection.UsesSparseVisits());
}
bool FirstSource(const NativeRetainedSelection &selection,uint32_t row) {
  for(uint32_t visit=0;visit<SelectionVisitCount(selection);++visit) {
    const auto prior=SelectionVisitSlot(selection,visit);if(prior>=row)break;
    ObserveSelectionVisit(selection);
    CountNativeDependencyEntityVisit();const auto &owner=selection.owners[prior];
    if(owner.trackSource && owner.entity->ReadCleanParms().hModel==selection.owners[row].entity->ReadCleanParms().hModel)return false;
  }
  return true;
}
bool RequiredMaterial(const NativeRetainedSelection &selection,const idMaterial *material) {
  for(uint32_t visit=0;visit<SelectionVisitCount(selection);++visit) {
    const auto slot=SelectionVisitSlot(selection,visit);ObserveSelectionVisit(selection);
    CountNativeDependencyEntityVisit();const auto &owner=selection.owners[slot];
    if(!owner.included)continue;
    for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)
      if(!owner.Omitted(ordinal) && owner.Effective(ordinal)==material)return true;
  }
  return false;
}
bool BoundedMaterial(const idMaterial &m,uint64_t maxRegisters) {
  return m.CleanMutationComplete() && m.GetState()==DS_PARSED &&
      m.GetNumRegisters()>0 && uint64_t(m.GetNumRegisters())<=maxRegisters &&
      m.GetNumRegisters()<=MAX_EXPRESSION_REGISTERS && m.GetNumStages()>0 && m.GetNumStages()<=MAX_SHADER_STAGES;
}
// A parsed original can be needed only for the native remap decision (including
// entity-GUI materials, whose IsDrawn() is true without stages). An effective
// material can be metadata-only only after the exact current selector omitted
// its occurrence. RequiredMaterial checks every current occurrence, so a shared
// pointer's required drawable use always wins over either classifier role.
// Keep the drawable predicate above and every resource bound unchanged.
bool BoundedZeroStageClassifier(const idMaterial &m,uint64_t maxRegisters,
    bool preview,bool required) {
  return preview && !required && m.CleanMutationComplete() && m.GetState()==DS_PARSED &&
      !m.TestMaterialFlag(MF_DEFAULTED) && m.GetNumStages()==0 &&
      m.GetNumRegisters()>0 && uint64_t(m.GetNumRegisters())<=maxRegisters &&
      m.GetNumRegisters()<=MAX_EXPRESSION_REGISTERS;
}
bool BoundedMaterialFact(const idMaterial &m,const NativeFrontendConfig &config,
    const NativeRetainedSelection &selection) {
  return BoundedMaterial(m,config.assets.admission.maxRegisters) ||
      BoundedZeroStageClassifier(m,config.assets.admission.maxRegisters,config.corePreview,
          RequiredMaterial(selection,&m));
}
AdmissionError Lease(idRenderWorldLocal &world, NativeWorldMembership &membership,
    const NativeFrontendConfig &config, RootStamp stamp) {
  if ((!idLib::IsMainThread() && !NativeFrontendHasBorrowedViewOwner96()) ||
      !NativeFrontendHasSerialOwner() ||
      membership.EntityMutationInProgress() || world.cleanMembership != &membership ||
      !membership.Sources() || !renderModelManager || !globalImages || !declManager || !cvarSystem)
    return Error(AdmissionCode::InvalidRoot, stamp, "Retained dependencies require the current joined native owner");
  if (stamp.world != config.epoch || stamp.config != config.config || stamp.history != config.history)
    return Error(AdmissionCode::InvalidIdentity, stamp, "Retained dependency world/config/history identity changed");
  if (world.numPortalAreas < 1 || !world.portalAreas || (config.filteredStaticDiagnostic && !config.corePreview))
    return Error(AdmissionCode::UnsupportedEntity, stamp, "Retained dependencies require the complete current native area domain and supported preview policy");
  if (!config.portal.areaCapacity || !config.assets.maxSources)
    return Error(AdmissionCode::CapacityUnconfigured, stamp, "Explicit complete area/source capacities are required");
  if (uint64_t(world.numPortalAreas) > config.portal.areaCapacity)
    return Error(AdmissionCode::CapacityExceeded, stamp, "Complete native area set exceeds explicit portal capacity",
        uint64_t(world.numPortalAreas), config.portal.areaCapacity);
  if (uint64_t(world.numPortalAreas) > config.assets.maxSources)
    return Error(AdmissionCode::CapacityExceeded, stamp, "Every native inline area requires its own retained source slot",
        uint64_t(world.numPortalAreas), config.assets.maxSources);
  return {};
}
}

// Private ordered references into committed certified rows. Bucket IDs survive
// fact reordering. Node links are pool indices and never own native objects.
struct CertifiedOccurrences127 {
  static constexpr uint32_t End=UINT32_MAX;
  struct Node {
    uint64_t rank=0,generation=0;
    uint32_t bucket=End,prev=End,next=End,nextOwner=End;
  };
  struct Bucket {uint32_t first=End,last=End;};
  struct Owner {uint32_t first=End,count=0;};

  std::unique_ptr<Node[]> nodes;
  std::unique_ptr<Bucket[]> buckets;
  std::unique_ptr<Owner[]> owners;
  std::unique_ptr<uint32_t[]> factBuckets;
  uint32_t capacity=0,slots=0,bucketCount=0,used=0,nextUnused=0,recycled=End;
  RootStamp applied;
  uint64_t revision=0, useRevision=0, chargedBytes=0;
  bool complete=false;


};

struct NativeRetainedDependencySet::Impl {
  std::unique_ptr<SourceFact[]> sources;
  std::unique_ptr<SkinFact[]> skins;
  std::unique_ptr<MaterialFact[]> materials;
  std::unique_ptr<ImageFact[]> images;
  // Sorted ordinals accelerate pointer lookup only. The authoritative fact
  // arrays keep their original producer/validation order. Capacity, not the
  // deduplicated used length, is allocated and charged transactionally.
  std::unique_ptr<uint64_t[]> materialIndex, imageIndex;
  std::unique_ptr<uint64_t[]> sourceWork121,sourcePosition121;
  uint64_t sourceWorkCount121=0;
  std::unique_ptr<const idMaterial *[]> bindings;
  std::unique_ptr<SkinSurfaceFact[]> skinSurfaces;
  std::unique_ptr<idDrawVert[]> vertices;
  std::unique_ptr<triIndex_t[]> indices;
  std::unique_ptr<shaderStage_t[]> stages;
  std::unique_ptr<float[]> registers;
  std::unique_ptr<char[]> names;
  std::unique_ptr<NativeRetainedDependencies::OwnerWitness123[]> witnesses123;
  bool witnessesValid123=false;
  CertifiedOccurrences127 occurrences127;
  std::unique_ptr<uint64_t[]> closedUse124;
  uint64_t closedUseGeneration124=0;
  bool closedUseValid124=false;
  Counts used, capacity;
  RootStamp stamp;
  Policy policy;
  const idRenderWorldLocal *world = nullptr;
  const NativeWorldMembership *membership = nullptr;
  const idRenderModelManager *models = nullptr;
  const idImageManager *imageManager = nullptr;
  const idDeclManager *declarations = nullptr;
  uint64_t bytes = 0;
  uint64_t SaveName(const char *name) {
    const auto offset = used.names, length = NameBytes(name);
    std::memcpy(names.get() + offset, name, size_t(length)); used.names += length;
    return offset;
  }
};
NativeRetainedDependencySet::NativeRetainedDependencySet() = default;
NativeRetainedDependencySet::~NativeRetainedDependencySet() = default;
NativeRetainedDependencySet::NativeRetainedDependencySet(NativeRetainedDependencySet &&) noexcept = default;
NativeRetainedDependencySet &NativeRetainedDependencySet::operator=(NativeRetainedDependencySet &&) noexcept = default;
uint64_t NativeRetainedDependencySet::LogicalBytes() const noexcept { return impl_ ? impl_->bytes : 0; }
uint64_t NativeRetainedDependencySet::LookupIndexBytes() const noexcept {
  return impl_ ? (impl_->capacity.materials+impl_->capacity.images)*sizeof(uint64_t) : 0;
}
uint64_t NativeRetainedDependencySet::SourceCount() const noexcept { return impl_ ? impl_->used.sources : 0; }
uint64_t NativeRetainedDependencySet::MaterialCount() const noexcept { return impl_ ? impl_->used.materials : 0; }
uint64_t NativeRetainedDependencySet::ImageCount() const noexcept { return impl_ ? impl_->used.images : 0; }
uint64_t NativeRetainedDependencySet::SkinCount() const noexcept { return impl_ ? impl_->used.skins : 0; }

int NativeRetainedDependencies::CurrentMaterialIndex(const idMaterial *material,int hint) noexcept {
  // Comparing a current manager cell does not dereference the candidate. A
  // stale/moved/unknown ordinal never grants material lifetime or readiness.
  if(DeclManagerOwnsMaterialAtIndex(material,hint))return hint;
  return MaterialIndex(material);
}

bool NativeRetainedDependencies::HasCurrentModelOwner(const idRenderWorldLocal &world,
    const idRenderModel *model,uint32_t slotHint) {
  auto *profile=activeNativeCaptureProfile && activeNativeCaptureProfile->enabled?activeNativeCaptureProfile:nullptr;
  if(slotHint!=UINT32_MAX && profile)++profile->sourceOwnerHintChecks;
  if(slotHint<uint32_t(world.CleanEntityDefCount())) {
    CountNativeDependencyEntityVisit();
    const auto *entity=world.ReadCleanEntityDef(int(slotHint));
    if(entity && entity->ReadCleanParms().hModel==model) {
      if(profile)++profile->sourceOwnerHintHits;
      return true;
    }
  }
  const auto journal=world.cleanMembership?world.cleanMembership->Journal():nullptr;
  auto nextSlot=[&](uint32_t first) {
    if(!NativeSparseTraversalEnabled() || !journal || !journal->SparseDirectoryAvailable(world))return first;
    const auto next=journal->NextCandidateSlot(first,false);
    // A private native directory may retain an empty tail beyond journal capacity.
    // Translate the journal's bounded end sentinel for this world-count loop.
    return next<journal->SlotCapacity()?next:UINT32_MAX;
  };
  for(uint32_t entitySlot=nextSlot(0);entitySlot<uint32_t(world.CleanEntityDefCount());entitySlot=nextSlot(entitySlot+1)) {
    const auto *entity=world.ReadCleanEntityDef(int(entitySlot));
    CountNativeDependencyEntityVisit();
    if(profile)++profile->sourceOwnerSearchVisits;
    if(entity && entity->ReadCleanParms().hModel==model)return true;
  }
  return false;
}

uint64_t NativeRetainedDependencies::OmittedRemovalProjectionBytes(const NativeRetainedDependencySet &set) noexcept {
  if(!set.impl_)return 0;
  const auto &used=set.impl_->used;uint64_t bytes=0;
  if(!Add(bytes,used.sources) || !Add(bytes,used.skins) || !Add(bytes,used.materials) ||
     !Add(bytes,used.images) || bytes>SIZE_MAX/(sizeof(uint64_t)+1))return 0;
  return bytes*(sizeof(uint64_t)+1);
}

bool NativeRetainedDependencies::ProjectionMatches(const NativeRetainedDependencySet &set,
    const OmittedRemovalProjection &p) noexcept {
  if(p.owner!=&set || !p.keep || !p.order || !set.impl_)return false;
  if(p.occurrenceRevision127 && (!set.impl_->occurrences127.complete ||
      set.impl_->occurrences127.revision!=p.occurrenceRevision127))return false;
  if(p.useGeneration124 && (!p.generational123 || !set.impl_->closedUseValid124 ||
      set.impl_->closedUseGeneration124!=p.useGeneration124))return false;
  const auto &used=set.impl_->used;
  return used.sources==p.sources && used.skins==p.skins && used.materials==p.materials && used.images==p.images;
}

#include "NativeCurrentUse124.inl"
uint64_t NativeRetainedDependencies::WitnessBound123(const NativeRetainedDependencySet &set,WitnessKind123 kind,uint64_t index) noexcept {
  if(!set.impl_ || !set.impl_->witnessesValid123 || !set.impl_->witnesses123)return 0;
  const auto &s=*set.impl_;
  const auto offset=kind==WitnessKind123::Source?index:kind==WitnessKind123::Skin?s.capacity.sources+index:s.capacity.sources+s.capacity.skins+index;
  return s.witnesses123[offset].order;
}
uint64_t NativeRetainedDependencies::WitnessRefreshBytes123(const NativeRetainedDependencySet &set) noexcept {
  if(!set.impl_ || !set.impl_->witnessesValid123)return 0;const auto &s=*set.impl_;uint64_t n=0,bytes=0;
  if(!Add(n,s.used.sources)||!Add(n,s.used.skins)||!Add(n,s.used.materials)||!Charge(bytes,n,sizeof(OwnerWitness123)))return 0;
  return bytes;
}
bool NativeRetainedDependencies::PrepareWitnessRefresh123(const NativeRetainedDependencySet &set,const NativeRetainedSelection &selection,
    const uint32_t *work,uint32_t count,WitnessRefresh123 &out) noexcept {
  out={};if(!set.impl_ || !set.impl_->witnessesValid123 || (count && !work))return false;
  const auto &s=*set.impl_;WitnessRefresh123 draft;draft.sources=s.used.sources;draft.skins=s.used.skins;draft.materials=s.used.materials;
  const auto n=draft.sources+draft.skins+draft.materials;
  try {draft.values=std::make_unique<OwnerWitness123[]>(size_t(n));}catch(const std::bad_alloc&){return false;}
  uint64_t written=0;
  auto refresh=[&](WitnessKind123 kind,uint64_t index,uint64_t offset) {
    const auto &old=s.witnesses123[offset];auto value=old;
    uint32_t best=UINT32_MAX;uint64_t order=UINT64_MAX;
    auto inspect=[&](uint32_t slot) {
      if(slot>=selection.slots)return;const auto &owner=selection.owners[slot];
      const auto rank=OwnerReferenceOrder123(set,owner,kind,index);
      if(rank<order){best=slot;order=rank;}
    };
    inspect(old.handle.slot);
    if(work)for(uint32_t i=0;i<count;++i)inspect(work[i]);
    else for(uint32_t i=0;i<selection.VisitCount();++i)inspect(selection.VisitSlot(i));
    // Unchanged owners cannot be earlier than the last certified lower bound.
    // If the known first occurrence disappears, retain that bound and mark
    // the witness unresolved; a later projection recovers only its source.
    if(best!=UINT32_MAX && order<=old.order)
      value={selection.owners[best].identity123_,selection.owners[best].inputs123_->hModel,order};
    else value.handle.generation=0;
    draft.values[written++]=value;
  };
  for(uint64_t i=0;i<s.used.sources;++i)refresh(WitnessKind123::Source,i,i);
  for(uint64_t i=0;i<s.used.skins;++i)refresh(WitnessKind123::Skin,i,s.capacity.sources+i);
  for(uint64_t i=0;i<s.used.materials;++i)refresh(WitnessKind123::Material,i,s.capacity.sources+s.capacity.skins+i);
  draft.owner=&set;out=std::move(draft);return true;
}
bool NativeRetainedDependencies::CommitWitnessRefresh123(NativeRetainedDependencySet &set,WitnessRefresh123 &draft) noexcept {
  if(!set.impl_ || draft.owner!=&set || !draft.values)return false;auto &s=*set.impl_;
  if(!s.witnessesValid123 || s.used.sources!=draft.sources || s.used.skins!=draft.skins || s.used.materials!=draft.materials)return false;
  uint64_t offset=0;
  for(uint64_t i=0;i<s.used.sources;++i)s.witnesses123[i]=draft.values[offset++];
  for(uint64_t i=0;i<s.used.skins;++i)s.witnesses123[s.capacity.sources+i]=draft.values[offset++];
  for(uint64_t i=0;i<s.used.materials;++i)s.witnesses123[s.capacity.sources+s.capacity.skins+i]=draft.values[offset++];
  return true;
}
// Private extension of the existing projection guard. No membership flag or
// keep-all check is suppressed. Native row snapshots are producer-issued.
uint64_t NativeRetainedDependencies::ProjectionExtraBytes123(const NativeRetainedDependencySet &set,uint32_t work) noexcept {
  if(!set.impl_)return 0;const auto &s=*set.impl_;uint64_t count=0,bytes=0;
  if(!Add(count,s.used.sources)||!Add(count,s.used.skins)||!Add(count,s.used.materials)||
      !Charge(bytes,count,sizeof(OwnerWitness123))||!Charge(bytes,work,sizeof(uint32_t)))return 0;
  return bytes;
}
namespace {
uint64_t ReferenceOrder123(uint32_t slot,uint32_t ordinal=0,bool effective=false) noexcept {
  return (uint64_t(slot)<<32) | (effective?uint64_t(0x80000000u):0) | ordinal;
}
bool MatchesSource123(const SourceFact &fact,const idRenderModel *model,const SourceKey &key,uint32_t surfaces) noexcept {
  return model==fact.native && key==fact.key && surfaces==uint32_t(fact.surfaces);
}
bool ValidBaseBindings123(const SourceFact &fact,uint64_t bindings) noexcept {
  return fact.surfaces>=0 && fact.binding<=bindings && uint64_t(fact.surfaces)<=bindings-fact.binding;
}
}
uint64_t NativeRetainedDependencies::OwnerReferenceOrder123(const NativeRetainedDependencySet &set,
    const NativeRetainedSelectionOwner &owner,WitnessKind123 kind,uint64_t index) noexcept {
  if(!set.impl_ || !owner.entity || !owner.inputs123_ || !owner.identity123_.generation ||
      owner.identity123_.world!=set.impl_->stamp.world)return UINT64_MAX;
  const auto &s=*set.impl_;const auto &e=*owner.inputs123_;const auto slot=owner.identity123_.slot;
  if(kind==WitnessKind123::Skin)
    return index<s.used.skins && e.customSkin==s.skins[index].native?ReferenceOrder123(slot):UINT64_MAX;
  if(!owner.trackSource)return UINT64_MAX;
  if(kind==WitnessKind123::Source) {
    if(index>=s.used.sources)return UINT64_MAX;const auto &fact=s.sources[index];
    return MatchesSource123(fact,e.hModel,owner.source123_,owner.surfaces)?ReferenceOrder123(slot):UINT64_MAX;
  }
  if(index>=s.used.materials)return UINT64_MAX;const auto *material=s.materials[index].native;
  uint64_t order=UINT64_MAX;
  for(uint64_t source=0;source<s.used.sources;++source) {
    const auto &fact=s.sources[source];
    if(!MatchesSource123(fact,e.hModel,owner.source123_,owner.surfaces) ||
        !ValidBaseBindings123(fact,s.used.bindings))continue;
    for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)
      if(s.bindings[fact.binding+ordinal]==material)order=std::min(order,ReferenceOrder123(slot,ordinal));
    break;
  }
  for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)
    if(owner.Effective(ordinal)==material)order=std::min(order,ReferenceOrder123(slot,ordinal,true));
  return order;
}
#include "NativeCertifiedOccurrences127.inl"
bool NativeRetainedDependencies::OwnerReferences123(const NativeRetainedDependencySet &set,
    const NativeRetainedSelectionOwner &owner,WitnessKind123 kind,uint64_t index) noexcept {
  return OwnerReferenceOrder123(set,owner,kind,index)!=UINT64_MAX;
}
bool NativeRetainedDependencies::SupplementCovers123(const NativeRetainedDependencySet &set,
    const NativeRetainedSelectionOwner &owner) noexcept {
  if(!set.impl_ || !owner.inputs123_ || !owner.entity || !owner.identity123_.generation)return false;
  const auto &s=*set.impl_;const auto &e=*owner.inputs123_;
  if(owner.identity123_.world!=s.stamp.world)return false;
  bool source=false;for(uint64_t i=0;i<s.used.sources;++i)
    source|=s.sources[i].native==e.hModel && s.sources[i].key==owner.source123_ && s.sources[i].surfaces==int(owner.surfaces);
  if(!source)return false;
  if(e.customSkin) {
    bool skin=false;for(uint64_t i=0;i<s.used.skins;++i)skin|=s.skins[i].native==e.customSkin;
    if(!skin)return false;
  }
  for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)if(const auto *m=owner.Effective(ordinal)) {
    if(retained_detail::RequiredMaterialMask85::FactOrdinal(s.materials,s.materialIndex,s.used.materials,m)==UINT64_MAX)return false;
  }
  return true;
}
bool NativeRetainedDependencies::ValidateLocalObligation123(const NativeRetainedDependencySet &set,
    const NativeRetainedSelectionOwner &owner,const native_frontend::Products &product) noexcept {
  if(!SupplementCovers123(set,owner) || !(product.instance.handle==owner.identity123_) ||
      !(product.instance.source==owner.source123_) || product.surfaceMaterials.size()!=owner.surfaces ||
      !product.geometryRevision || !(product.geometryRevision->Source()==owner.source123_))return false;
  for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)
    if(product.surfaceMaterials[ordinal].ordinal!=ordinal ||
        product.surfaceMaterials[ordinal].diagnosticOmitted!=owner.Omitted(ordinal))return false;
  return true;
}
bool NativeRetainedDependencies::GenerationWitnessesReady123(const NativeRetainedDependencySet &set) noexcept {
  return set.impl_ && set.impl_->witnessesValid123 && set.impl_->witnesses123;
}
bool NativeRetainedDependencies::PrepareGenerationProjection123(const NativeRetainedDependencySet &set,
    const NativeRetainedSelection &selection,OmittedRemovalProjection &out,const GenerationLocalProof123 &proof) noexcept {
  out={};
  if(!GenerationWitnessesReady123(set) || proof.base!=&set ||
      proof.selection!=&selection || !proof.currentOwner || !proof.find || !proof.context ||
      proof.stamp.world!=set.impl_->stamp.world || proof.stamp.config!=set.impl_->stamp.config ||
      proof.stamp.history!=set.impl_->stamp.history || (proof.workCount && !proof.work)){
    return false;
  }
  const auto &s=*set.impl_;const auto bytes=OmittedRemovalProjectionBytes(set);if(!bytes)return false;
  OmittedRemovalProjection p;const uint64_t all=s.used.sources+s.used.skins+s.used.materials+s.used.images;
  const uint64_t witnesses=s.used.sources+s.used.skins+s.used.materials;
  try {
    p.keep=std::make_unique<uint8_t[]>(size_t(all));p.order=std::make_unique<uint64_t[]>(size_t(all));
    p.witnesses123=std::make_unique<OwnerWitness123[]>(size_t(witnesses));
    if(proof.workCount)p.obligations123=std::make_unique<uint32_t[]>(proof.workCount);
  }catch(const std::bad_alloc&){return false;}
  p.sources=s.used.sources;p.skins=s.used.skins;p.materials=s.used.materials;p.images=s.used.images;
  p.generational123=true;p.selection123=&selection;
  // Reduce the already captured checked rows in the existing obligation pass.
  // The draft holds the minima until each fact's witness is finalized below.
  // Reuse the precharged order arrays before writing the final permutation.
  auto sortOrdinals=[](uint64_t *indices,uint64_t count,const auto &facts) {
    for(uint64_t i=0;i<count;++i)indices[i]=i;
    if(count>1)std::sort(indices,indices+count,[&](uint64_t a,uint64_t b) {
      return facts[a].native==facts[b].native?a<b:std::less<const void*>{}(facts[a].native,facts[b].native);
    });
  };
  sortOrdinals(p.SourceOrder(),p.sources,s.sources);
  sortOrdinals(p.SkinOrder(),p.skins,s.skins);
  auto findOrdinal=[](const auto &facts,const uint64_t *ordinals,uint64_t count,const auto *key) {
    const auto *end=ordinals+count;
    const auto *it=std::lower_bound(ordinals,end,key,[&](uint64_t ordinal,const auto *value) {
      return std::less<const void*>{}(facts[ordinal].native,value);
    });
    return it!=end && facts[*it].native==key?*it:UINT64_MAX;
  };
  // Every newly introduced dependency needs an exact local admission obligation.
  for(uint32_t visit=0;visit<proof.workCount;++visit) {
    const auto slot=proof.work[visit];if(slot>=selection.slots)return false;
    const auto &owner=selection.owners[slot];if(!owner.entity)continue;
    if(!owner.inputs123_ || !owner.identity123_.generation)return false;
    bool unknown=false;
    const bool current=proof.currentOwner(proof.context,slot) && owner.identity123_.world==s.stamp.world;
    auto record=[&](uint64_t offset,uint64_t rank) {
      auto &checked=p.witnesses123[offset].order;
      checked=std::min(checked,rank);
    };
    if(const auto *skin=owner.inputs123_->customSkin) {
      const auto index=findOrdinal(s.skins,p.SkinOrder(),p.skins,skin);
      unknown=index==UINT64_MAX;
      if(current && !unknown)record(p.sources+index,ReferenceOrder123(slot));
    }
    if(current && owner.trackSource) {
      const auto *model=owner.inputs123_->hModel;
      const auto index=findOrdinal(s.sources,p.SourceOrder(),p.sources,model);
      if(index!=UINT64_MAX && MatchesSource123(s.sources[index],model,owner.source123_,owner.surfaces)) {
        record(index,ReferenceOrder123(slot));
        const auto &source=s.sources[index];
        if(ValidBaseBindings123(source,s.used.bindings))for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal) {
          const auto *material=s.bindings[source.binding+ordinal];
          const auto index=retained_detail::RequiredMaterialMask85::FactOrdinal(s.materials,s.materialIndex,s.used.materials,material);
          if(index!=UINT64_MAX)record(p.sources+p.skins+index,ReferenceOrder123(slot,ordinal));
        }
      }
    }
    if(owner.trackSource)for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)if(const auto *material=owner.Effective(ordinal)) {
      const auto index=retained_detail::RequiredMaterialMask85::FactOrdinal(s.materials,s.materialIndex,s.used.materials,material);
      unknown|=index==UINT64_MAX;
      if(current && index!=UINT64_MAX)record(p.sources+p.skins+index,ReferenceOrder123(slot,ordinal,true));
    }
    if(!unknown)continue;
    if(!owner.included || !owner.trackSource || !owner.source123_.Valid() ||
        (!owner.pending123_ && (!owner.supplement123_ || !SupplementCovers123(*owner.supplement123_,owner)))) {
      return false;
    }
    p.obligations123[p.obligationCount123++]=slot;
    if(proof.obligations)++*proof.obligations;
  }
  uint64_t saved=0;
  auto witness=[&](WitnessKind123 kind,uint64_t index,uint64_t oldOffset) {
    if(proof.witnessChecks)++*proof.witnessChecks;
    const auto &old=s.witnesses123[oldOffset];
    // The complete use proof already discharges absence. Do not search a
    // source cohort to rediscover that zero; positive/uncertified use still
    // requires the original current occurrence witness below.
    if(ZeroCurrentUse124(set,proof.currentUse124,kind,index,proof.stamp)) {
      auto absent=old;absent.handle.generation=0;absent.order=UINT64_MAX;
      p.witnesses123[saved++]=absent;if(proof.absent124)++*proof.absent124;return true;
    }
    const bool crossModel=proof.certifiedOccurrences127 && kind!=WitnessKind123::Source
        ;
    const auto checkedRank=p.witnesses123[saved].order;
    const auto slot=crossModel?
        FindCertifiedOccurrence127(set,proof,old,kind,index,checkedRank,out.occurrenceRefusal127):
        proof.find(proof.context,old.anchor,old.handle.slot,kind,index,checkedRank);
    if(crossModel && s.occurrences127.complete && s.occurrences127.applied==proof.appliedStamp127)
      p.occurrenceRevision127=s.occurrences127.revision;
    if(slot>=selection.slots) {
      return false;
    }
    const auto &owner=selection.owners[slot];
    const auto order=OwnerReferenceOrder123(set,owner,kind,index);
    if(order==UINT64_MAX) {
      if(crossModel)out.occurrenceRefusal127="Current occurrence no longer matches the captured owner";
      return false;
    }
    p.witnesses123[saved++]={owner.identity123_,owner.inputs123_->hModel,order};return true;
  };
  for(uint64_t i=0;i<s.used.sources;++i)if(!witness(WitnessKind123::Source,i,i))return false;
  for(uint64_t i=0;i<s.used.skins;++i)if(!witness(WitnessKind123::Skin,i,s.capacity.sources+i))return false;
  for(uint64_t i=0;i<s.used.materials;++i)
    if(!witness(WitnessKind123::Material,i,s.capacity.sources+s.capacity.skins+i))return false;
  p.useGeneration124=proof.currentUse124 && proof.currentUse124->complete?proof.currentUse124->generation:0;
  // Every old fact has a current witness OR a complete exact-zero use proof.
  // No header, payload, charge or original native check is removed.
  auto *sources=p.keep.get(),*skins=sources+p.sources,*materials=skins+p.skins,*images=materials+p.materials;
  auto markImage=[&](const idImage *image) {
    if(!image)return true;
    const auto i=retained_detail::RequiredMaterialMask85::FactOrdinal(s.images,s.imageIndex,s.used.images,image);
    if(i==UINT64_MAX)return false;if(!images[i]){images[i]=1;p.ImageOrder()[p.keptImages++]=i;}return true;
  };
  for(uint64_t i=0;i<s.used.sources;++i){sources[i]=1;p.SourceOrder()[p.keptSources++]=i;}
  for(uint64_t i=0;i<s.used.skins;++i){skins[i]=1;p.SkinOrder()[p.keptSkins++]=i;}
  for(uint64_t i=0;i<s.used.materials;++i) {
    const auto &m=s.materials[i];const int stages=m.eligibility.values[1];
    if(stages<0 || m.stage>s.used.stages || uint64_t(stages)>s.used.stages-m.stage)return false;
    materials[i]=1;p.MaterialOrder()[p.keptMaterials++]=i;
    for(int ordinal=0;ordinal<stages;++ordinal)
      if(!markImage(s.stages[m.stage+uint64_t(ordinal)].texture.image))return false;
    for(const auto *image:m.eligibility.fast)if(!markImage(image))return false;
  }
  // This is the same explicit keep-all completeness gate required by callers.
  if(p.keptSources!=p.sources || p.keptSkins!=p.skins || p.keptMaterials!=p.materials || p.keptImages!=p.images)return false;
  auto sort=[&](uint64_t *order,uint64_t n,uint64_t offset) {
    if(n>1)std::sort(order,order+size_t(n),[&](uint64_t a,uint64_t b){
      const auto x=p.witnesses123[offset+a].order,y=p.witnesses123[offset+b].order;return x==y?a<b:x<y;});
  };
  sort(p.SourceOrder(),p.sources,0);sort(p.SkinOrder(),p.skins,p.sources);sort(p.MaterialOrder(),p.materials,p.sources+p.skins);
  for(uint64_t i=0;i<p.sources;++i)p.activeSources124+=p.witnesses123[i].handle.generation!=0;
  for(uint64_t i=0;i<p.skins;++i)p.activeSkins124+=p.witnesses123[p.sources+i].handle.generation!=0;
  for(uint64_t i=0;i<p.materials;++i)p.activeMaterials124+=p.witnesses123[p.sources+p.skins+i].handle.generation!=0;
  // Image order is derived in original material occurrence order.
  std::fill_n(images,size_t(p.images),uint8_t(0));p.keptImages=0;
  for(uint64_t i=0;i<p.materials;++i) {
    if(i==p.activeMaterials124)p.activeImages124=p.keptImages;
    const auto &m=s.materials[p.MaterialOrder()[i]];const int stages=m.eligibility.values[1];
    for(int ordinal=0;ordinal<stages;++ordinal)if(!markImage(s.stages[m.stage+uint64_t(ordinal)].texture.image))return false;
    for(const auto *image:m.eligibility.fast)if(!markImage(image))return false;
  }
  if(p.activeMaterials124==p.materials)p.activeImages124=p.keptImages;
  if(p.keptImages!=p.images)return false;
  auto cycles=[&](const uint64_t *order,uint64_t n,uint8_t *seen) {
    std::fill_n(seen,size_t(n),uint8_t(0));uint64_t maximum=0;
    for(uint64_t first=0;first<n;++first)if(!seen[first]) {
      uint64_t at=first,length=0;
      do {if(at>=n || ++length>n)return uint64_t(0);seen[at]=1;at=order[at];}while(at!=first);
      maximum=std::max(maximum,length);
    }
    std::fill_n(seen,size_t(n),uint8_t(1));return maximum;
  };
  uint64_t maxCycle=0;
  maxCycle=std::max(maxCycle,cycles(p.SourceOrder(),p.sources,sources));
  maxCycle=std::max(maxCycle,cycles(p.SkinOrder(),p.skins,skins));
  maxCycle=std::max(maxCycle,cycles(p.MaterialOrder(),p.materials,materials));
  maxCycle=std::max(maxCycle,cycles(p.ImageOrder(),p.images,images));
  if(proof.permutationCycle)*proof.permutationCycle=std::max(*proof.permutationCycle,maxCycle);
  p.owner=&set;
  if(proof.audit) {
    auto oracleProof=proof;oracleProof.auditOracle123=true;OmittedRemovalProjection oracle;
    const bool ready=PrepareOmittedRemovalProjection(set,selection,oracle,&oracleProof);
    auto same=[](const uint64_t *a,const uint64_t *b,uint64_t n){for(uint64_t i=0;i<n;++i)if(a[i]!=b[i])return false;return true;};
    if(!ready || oracle.keptSources!=p.activeSources124 || oracle.keptSkins!=p.activeSkins124 ||
        oracle.keptMaterials!=p.activeMaterials124 || oracle.keptImages!=p.activeImages124 ||
        !same(oracle.SourceOrder(),p.SourceOrder(),p.activeSources124) || !same(oracle.SkinOrder(),p.SkinOrder(),p.activeSkins124) ||
        !same(oracle.MaterialOrder(),p.MaterialOrder(),p.activeMaterials124) || !same(oracle.ImageOrder(),p.ImageOrder(),p.activeImages124)) {
      out.auditMismatch123=true;return false;
    }
  }
  out=std::move(p);return true;
}

bool NativeRetainedDependencies::PrepareOmittedRemovalProjection(const NativeRetainedDependencySet &set,
    const NativeRetainedSelection &selection,OmittedRemovalProjection &out,const GenerationLocalProof123 *proof) noexcept {
  if(proof && !proof->auditOracle123)return PrepareGenerationProjection123(set,selection,out,*proof);
  out={};const auto bytes=OmittedRemovalProjectionBytes(set);if(!bytes)return false;
  const auto &s=*set.impl_;OmittedRemovalProjection p;
  // The caller has reserved the complete mask/owner extent before this first
  // allocation. Refusal only declines the shortcut, before any native producer.
  const auto count=bytes/(sizeof(uint64_t)+1);
  try {
    p.keep=std::make_unique<uint8_t[]>(size_t(count));
    p.order=std::make_unique<uint64_t[]>(size_t(count));
  } catch(const std::bad_alloc &) {return false;}
  p.sources=s.used.sources;p.skins=s.used.skins;p.materials=s.used.materials;p.images=s.used.images;
  auto *sources=p.keep.get(),*skins=sources+p.sources,*materials=skins+p.skins,*images=materials+p.materials;
  const NativeRetainedSelectionOwner *auditOwner123=nullptr;
  auto addition123=[&]() {
    if(!proof || !proof->auditOracle123 || !auditOwner123 || !auditOwner123->inputs123_ ||
        !auditOwner123->included || !auditOwner123->trackSource)return false;
    bool inWork=false;
    for(uint32_t i=0;i<proof->workCount;++i)inWork|=proof->work[i]==auditOwner123->identity123_.slot;
    return inWork && (auditOwner123->pending123_ || (auditOwner123->supplement123_ &&
        SupplementCovers123(*auditOwner123->supplement123_,*auditOwner123)));
  };
  auto markImage=[&](const idImage *image) {
    if(!image)return true;
    const auto i=retained_detail::RequiredMaterialMask85::FactOrdinal(s.images,s.imageIndex,s.used.images,image);
    if(i==UINT64_MAX)return false;
    if(!images[i]) {images[i]=1;p.ImageOrder()[p.keptImages++]=i;}
    return true;
  };
  auto markMaterial=[&](const idMaterial *material) {
    if(!material)return false;
    const auto i=retained_detail::RequiredMaterialMask85::FactOrdinal(s.materials,s.materialIndex,s.used.materials,material);
    if(i==UINT64_MAX)return addition123();
    if(materials[i])return true;
    const auto &m=s.materials[i];const int stages=m.eligibility.values[1];
    if(stages<0 || m.stage>s.used.stages || uint64_t(stages)>s.used.stages-m.stage)return false;
    materials[i]=1;p.MaterialOrder()[p.keptMaterials++]=i;
    for(int ordinal=0;ordinal<stages;++ordinal)
      if(!markImage(s.stages[m.stage+uint64_t(ordinal)].texture.image))return false;
    for(const auto *image:m.eligibility.fast)if(!markImage(image))return false;
    return true;
  };
  for(uint32_t visit=0;visit<SelectionVisitCount(selection);++visit) {
    const auto slot=SelectionVisitSlot(selection,visit);const auto &owner=selection.owners[slot];auditOwner123=&owner;
    if(!owner.entity)continue;
    const auto &e=owner.entity->ReadCleanParms();
    if(e.customSkin) {
      uint64_t i=0;while(i<s.used.skins && s.skins[i].native!=e.customSkin)++i;
      if(i==s.used.skins) {
        if(!addition123()) {
          return false;
        }
      }
      else if(!skins[i]) {skins[i]=1;p.SkinOrder()[p.keptSkins++]=i;}
    }
    if(!owner.trackSource)continue;
    uint64_t i=0;while(i<s.used.sources && s.sources[i].native!=e.hModel)++i;
    if(i==s.used.sources)return false;
    const auto &source=s.sources[i];
    if(source.surfaces<0 || uint64_t(source.surfaces)!=owner.surfaces || source.binding>s.used.bindings ||
       uint64_t(source.surfaces)>s.used.bindings-source.binding)return false;
    if(!sources[i]) {
      sources[i]=1;p.SourceOrder()[p.keptSources++]=i;
      for(int ordinal=0;ordinal<source.surfaces;++ordinal)
        if(!markMaterial(s.bindings[source.binding+uint64_t(ordinal)]))return false;
    }
    // Seed retains every effective occurrence, including omitted surfaces,
    // rather than merely the winning image/material of a rendered Product.
    for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)
      if(owner.Effective(ordinal) && !markMaterial(owner.Effective(ordinal)))return false;
  }
  // Match Seed's exact first-occurrence order, including shared facts whose
  // first OLD occurrence belonged to the removed owner. A permutation tail
  // contains discarded headers, so commit needs no extra storage/allocation.
  auto finish=[](uint64_t *order,const uint8_t *keep,uint64_t count,uint64_t kept) noexcept {
    for(uint64_t i=0;i<count;++i)if(!keep[i])order[kept++]=i;
  };
  finish(p.SourceOrder(),sources,p.sources,p.keptSources);finish(p.SkinOrder(),skins,p.skins,p.keptSkins);
  finish(p.MaterialOrder(),materials,p.materials,p.keptMaterials);finish(p.ImageOrder(),images,p.images,p.keptImages);
  p.owner=&set;out=std::move(p);return true;
}

bool NativeRetainedDependencies::CommitOmittedRemovalProjection(NativeRetainedDependencySet &set,
    OmittedRemovalProjection &p) noexcept {
  if(!ProjectionMatches(set,p))return false;
  auto &s=*set.impl_;
  if(p.generational123 && s.closedUseValid124 && s.closedUse124) {
    auto counts=[&](uint64_t offset,uint64_t n,const uint64_t *order,uint8_t *seen) {
      std::fill_n(seen,size_t(n),uint8_t(0));
      for(uint64_t first=0;first<n;++first)if(!seen[first]) {
        const auto saved=s.closedUse124[offset+first];uint64_t at=first;
        while(order[at]!=first){const auto next=order[at];s.closedUse124[offset+at]=s.closedUse124[offset+next];seen[at]=1;at=next;}
        s.closedUse124[offset+at]=saved;seen[at]=1;
      }
    };
    counts(0,p.sources,p.SourceOrder(),p.keep.get());
    counts(p.sources,p.skins,p.SkinOrder(),p.keep.get()+p.sources);
    counts(p.sources+p.skins,p.materials,p.MaterialOrder(),p.keep.get()+p.sources+p.skins);
  } else s.closedUseValid124=false;
  if(p.generational123 && p.witnesses123) {
    auto permute=[&](uint64_t offset,uint64_t count,const uint64_t *order,uint8_t *seen) {
      std::fill_n(seen,size_t(count),uint8_t(0));
      for(uint64_t first=0;first<count;++first)if(!seen[first]) {
        const auto saved=p.witnesses123[offset+first];uint64_t current=first;
        while(order[current]!=first) {
          const auto next=order[current];p.witnesses123[offset+current]=p.witnesses123[offset+next];
          seen[current]=1;current=next;
        }
        p.witnesses123[offset+current]=saved;seen[current]=1;
      }
    };
    permute(0,p.sources,p.SourceOrder(),p.keep.get());
    permute(p.sources,p.skins,p.SkinOrder(),p.keep.get()+p.sources);
    permute(p.sources+p.skins,p.materials,p.MaterialOrder(),p.keep.get()+p.sources+p.skins);
  }
  auto &occurrences=s.occurrences127;
  if(occurrences.complete) {
      // Only the ordinal directory moves. Nodes retain their bucket IDs.
      auto permute=[&](uint32_t *buckets,uint64_t count,const uint64_t *order,uint8_t *seen) {
        std::fill_n(seen,size_t(count),uint8_t(0));
        for(uint64_t first=0;first<count;++first)if(!seen[first]) {
          const auto saved=buckets[first];
          auto at=first;
          while(order[at]!=first) {
            const auto next=order[at];
            buckets[at]=buckets[next];seen[at]=1;at=next;
          }
          buckets[at]=saved;seen[at]=1;
        }
      };
      permute(occurrences.factBuckets.get(),p.skins,p.SkinOrder(),p.keep.get()+p.sources);
      permute(occurrences.factBuckets.get()+s.capacity.skins,p.materials,p.MaterialOrder(),p.keep.get()+p.sources+p.skins);
  }
  auto compact=[](auto &facts,uint64_t count,uint64_t kept,uint64_t *order) noexcept {
    for(uint64_t first=0;first<count;++first)if(order[first]!=first) {
      const auto saved=facts[first];uint64_t current=first;
      while(order[current]!=first) {
        const auto next=order[current];facts[current]=facts[next];order[current]=current;current=next;
      }
      facts[current]=saved;order[current]=current;
    }
    for(uint64_t i=kept;i<count;++i)facts[i]={};
    return kept;
  };
  s.used.sources=compact(s.sources,p.sources,p.keptSources,p.SourceOrder());
  s.used.skins=compact(s.skins,p.skins,p.keptSkins,p.SkinOrder());
  s.used.materials=compact(s.materials,p.materials,p.keptMaterials,p.MaterialOrder());
  s.used.images=compact(s.images,p.images,p.keptImages,p.ImageOrder());
  auto index=[](const auto &facts,auto &ordinals,uint64_t count) noexcept {
    for(uint64_t i=0;i<count;++i)ordinals[i]=i;
    if(count>1)std::sort(ordinals.get(),ordinals.get()+size_t(count),[&](uint64_t a,uint64_t b) noexcept {
      const std::less<const void*> less;
      return facts[a].native==facts[b].native?a<b:less(facts[a].native,facts[b].native);
    });
  };
  index(s.materials,s.materialIndex,s.used.materials);index(s.images,s.imageIndex,s.used.images);
  // Header permutation changes fact ordinals. Rebuild derived source work
  // indices before the caller re-applies its private closed-source metadata.
  for(uint64_t i=0;i<s.used.sources;++i){s.sourceWork121[i]=i;s.sourcePosition121[i]=i;}
  s.sourceWorkCount121=s.used.sources;
  if(p.generational123 && p.witnesses123) {
    uint64_t offset=0;
    for(uint64_t i=0;i<s.used.sources;++i) {
      s.witnesses123[i]=p.witnesses123[offset++];s.sources[i].ownerSlot=s.witnesses123[i].handle.slot;
    }
    for(uint64_t i=0;i<s.used.skins;++i)s.witnesses123[s.capacity.sources+i]=p.witnesses123[offset++];
    for(uint64_t i=0;i<s.used.materials;++i)s.witnesses123[s.capacity.sources+s.capacity.skins+i]=p.witnesses123[offset++];
    s.witnessesValid123=true;
  } else s.witnessesValid123=false;
  // Snapshot ranges and all allocated capacities keep their old offsets and
  // FULL original charge. Dead bytes earn no logical/physical budget credit.
  // No native pointer from a pruned header remains in an active lookup index.
  p.owner=nullptr;return true;
}

bool NativeRetainedDependencies::HasSourceFact(const NativeRetainedDependencySet &set,
    const idRenderModel *model,const SourceKey &key) noexcept {
  if(!set.impl_)return false;const auto &s=*set.impl_;
  for(uint64_t i=0;i<s.used.sources;++i)
    if(s.sources[i].native==model && s.sources[i].key==key)return true;
  return false;
}

bool NativeRetainedDependencies::HasSkinFact(const NativeRetainedDependencySet &set,const idDeclSkin *skin) noexcept {
  if(!skin || !set.impl_)return false;
  const auto &s=*set.impl_;
  for(uint64_t i=0;i<s.used.skins;++i)if(s.skins[i].native==skin)return true;
  return false;
}

// Optional value certificate over ALREADY OWNED dependency bytes. The friend
// calls this only while building the same private factory's unique source/key,
// after its canonical Geometry has been deeply sealed. Never project current
// native memory here: a write between cold validation and Seed cannot be blessed.
void NativeRetainedDependencies::CertifyMd5GeometryWitness(NativeRetainedDependencySet &set,
    const idRenderModel *model,const SourceKey &key,const native_frontend::Geometry &geometry) {
  auto *profile=activeNativeCaptureProfile && activeNativeCaptureProfile->enabled?activeNativeCaptureProfile:nullptr;
  struct Work {
    NativeCaptureProfile *profile;uint64_t vertices=0,certified=0;
    NativeGeometryWitnessCertificateStats *diagnostic=nullptr;
    ~Work(){if(profile)profile->geometryWitnessCertifyVertices+=vertices;
      if(diagnostic){++diagnostic->models;diagnostic->projectedVertices+=vertices;
        if(certified){++diagnostic->certifiedModels;diagnostic->certifiedVertices+=certified;}}}
  } work{profile};
  if(!set.impl_ || !model || !key.Valid())return;
  if(activeNativeGeometryWitnessDiagnostic)work.diagnostic=&activeNativeGeometryWitnessDiagnostic->certificates[1];
  auto &s=*set.impl_;
  for(uint64_t i=0;i<s.used.sources;++i) {
    auto &source=s.sources[i];if(source.native!=model || !(source.key==key))continue;
    source.geometryWitness=false;
    if(!source.skin || source.joints<=0 || source.surfaces<=0 ||
       geometry.skinJointCount!=uint32_t(source.joints) || geometry.vertices.empty() ||
       geometry.skinInfluences.size()!=geometry.vertices.size() || !geometry.completedDrawVertexBytes.empty() ||
       geometry.surfaces.size()!=size_t(source.surfaces) || source.binding>s.used.bindings ||
       uint64_t(source.surfaces)>s.used.bindings-source.binding || !s.vertices || !s.indices)return;
    const auto vertexBase=s.skinSurfaces[source.binding].vertex,indexBase=s.skinSurfaces[source.binding].index;
    uint64_t vertex=0,index=0;
    for(int ordinal=0;ordinal<source.surfaces;++ordinal) {
      const auto &copied=s.skinSurfaces[source.binding+uint64_t(ordinal)];const auto &range=geometry.surfaces[size_t(ordinal)];
      if(copied.vertices<=0 || copied.indices<=0 || vertexBase>s.used.vertices || vertex>s.used.vertices-vertexBase ||
         indexBase>s.used.indices || index>s.used.indices-indexBase || copied.vertex!=vertexBase+vertex || copied.index!=indexBase+index ||
         copied.vertex>s.used.vertices || uint64_t(copied.vertices)>s.used.vertices-copied.vertex ||
         copied.index>s.used.indices || uint64_t(copied.indices)>s.used.indices-copied.index ||
         vertex>geometry.vertices.size() || uint64_t(copied.vertices)>geometry.vertices.size()-vertex ||
         index>geometry.indices.size() || uint64_t(copied.indices)>geometry.indices.size()-index ||
         range.ordinal!=uint32_t(ordinal) || range.firstVertex!=vertex || range.firstIndex!=index ||
         range.vertexCount!=uint32_t(copied.vertices) || range.indexCount!=uint32_t(copied.indices))return;
      // The existing pinned policy proves these exact native projections and
      // their FP/errno effects. Unknown states merely leave the cache disabled.
      if(!retained_detail::NativeHalfConversion::SupportedContext())return;
      for(int n=0;n<copied.vertices;++n) {
        const auto &v=s.vertices[copied.vertex+uint64_t(n)];++work.vertices;
        const auto projected=retained_detail::ProjectRetainedNativeVertex(v,true);
        if(std::memcmp(&projected,&geometry.vertices[size_t(vertex)+n],sizeof(projected)))return;
        const auto influence=retained_detail::ProjectRetainedNativeInfluence(v);
        if(std::memcmp(&influence,&geometry.skinInfluences[size_t(vertex)+n],sizeof(influence)))return;
      }
      for(int n=0;n<copied.indices;++n) {
        const auto native=s.indices[copied.index+uint64_t(n)];
        if(native>=uint32_t(copied.vertices) || geometry.indices[size_t(index)+n]!=vertex+native)return;
      }
      vertex+=uint64_t(copied.vertices);index+=uint64_t(copied.indices);
    }
    source.geometryWitness=vertex==geometry.vertices.size() && index==geometry.indices.size();
    if(source.geometryWitness)work.certified=vertex;return;
  }
}
const idDrawVert *NativeRetainedDependencies::CertifiedMd5Vertices(const NativeRetainedDependencySet &set,
    const idRenderModel *model,const SourceKey &key,uint64_t &vertices,bool &privateBind) noexcept {
  privateBind=false;
  vertices=0;if(!set.impl_ || !model || !key.Valid())return nullptr;const auto &s=*set.impl_;
  for(uint64_t i=0;i<s.used.sources;++i) {
    const auto &source=s.sources[i];if(source.native!=model || !(source.key==key))continue;
    if(!source.skin || !source.geometryWitness || source.surfaces<=0 || source.binding>s.used.bindings ||
       uint64_t(source.surfaces)>s.used.bindings-source.binding || !s.vertices)return nullptr;
    const auto &first=s.skinSurfaces[source.binding],&last=s.skinSurfaces[source.binding+uint64_t(source.surfaces)-1];
    if(last.vertices<=0 || first.vertex>last.vertex || last.vertex>s.used.vertices ||
       uint64_t(last.vertices)>s.used.vertices-last.vertex)return nullptr;
    vertices=last.vertex+uint64_t(last.vertices)-first.vertex;
    privateBind=NativeMd5Model(model) && static_cast<const idRenderModelMD5*>(model)->HasPrivateCleanBind(key);
    return s.vertices.get()+first.vertex;
  }
  return nullptr;
}

// The factory already charged its FULL metadata allowance. This optional grow
// occurs only after mandatory Seed and required root allocations have succeeded.
// It never changes an admission result or the existing MD5 snapshot prefix.
void NativeRetainedDependencies::PrepareStaticGeometryWitnessStorage(NativeRetainedDependencySet &set,uint64_t limit,bool refuse) {
  auto *diagnostic=activeNativeGeometryWitnessDiagnostic?&activeNativeGeometryWitnessDiagnostic->cold:nullptr;
  if(diagnostic){++diagnostic->calls;diagnostic->limitBytes=limit;diagnostic->outcome=NativeStaticWitnessColdOutcome::Unavailable;}
  if(!set.impl_)return;auto &s=*set.impl_;
  struct Finish {
    NativeStaticWitnessColdStats *diagnostic;const uint64_t &bytes;bool allocated=false,published=false;
    ~Finish(){if(diagnostic){diagnostic->residentBytes=bytes;
      if(allocated && !published)++diagnostic->abandonedAllocations;}}
  } finish{diagnostic,s.bytes};
  if(!retained_detail::NativeHalfConversion::SupportedContext()) {
    if(diagnostic)diagnostic->outcome=NativeStaticWitnessColdOutcome::UnsupportedContext;return;
  }
  if(s.bytes>limit || s.used.vertices!=s.capacity.vertices) {
    if(diagnostic)diagnostic->outcome=NativeStaticWitnessColdOutcome::InvalidMandatory;return;
  }
  const uint64_t mandatory=s.bytes,oldVertices=s.capacity.vertices;
  auto current=[&](const SourceFact &source) {
    auto *membership=s.world?s.world->cleanMembership:nullptr;
    return source.native && renderModelManager && renderModelManager->OwnsModel(source.native) &&
        membership && membership==s.membership && membership->Sources() && membership->Sources()->ModelReady(source.native) &&
        membership->Sources()->ModelKey(source.native)==source.key && typeid(*source.native)==typeid(idRenderModelStatic);
  };
  uint64_t extra=0;
  auto clear=[&]() {for(uint64_t i=0;i<s.used.sources;++i)if(!s.sources[i].skin)
    for(int n=0;n<s.sources[i].surfaces;++n)s.skinSurfaces[s.sources[i].binding+uint64_t(n)]={};};
  // An existing static plan means this private one-shot construction was done.
  for(uint64_t i=0;i<s.used.sources;++i)if(!s.sources[i].skin && s.sources[i].surfaces>0 &&
      s.skinSurfaces[s.sources[i].binding].vertices) {
    if(diagnostic)diagnostic->outcome=NativeStaticWitnessColdOutcome::AlreadyPrepared;return;
  }
  if(diagnostic){diagnostic->mandatoryBytes=mandatory;diagnostic->oldVertexBytes=oldVertices*sizeof(idDrawVert);
    diagnostic->outcome=NativeStaticWitnessColdOutcome::NoSelection;}
  for(uint64_t i=0;i<s.used.sources;++i) {
    const auto &source=s.sources[i];
    if(source.skin || source.emptyArea || !current(source) || source.surfaces<=0 ||
       source.binding>s.used.bindings || uint64_t(source.surfaces)>s.used.bindings-source.binding)continue;
    if(NativeSurfaceCount(source.native)!=source.surfaces)continue;
    uint64_t total=0;bool ready=true;
    for(int n=0;n<source.surfaces;++n) {
      const auto surface=NativeSurface(source.native,n);const auto tri=surface?surface.Geometry():nullptr;
      const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
      const auto *triVertices=tri.Vertices();
      const auto *triIndices=tri.Indices();

      if(!tri || triVertexCount<=0 || triIndexCount<0 || !triVertices || (triIndexCount && !triIndices) ||
         !Add(total,uint64_t(triVertexCount))) {ready=false;break;}
    }
    uint64_t proposed=oldVertices;
    if(!ready || !Add(proposed,extra) || !Add(proposed,total) || proposed>UINT64_MAX/sizeof(idDrawVert) ||
       proposed*sizeof(idDrawVert)>limit-mandatory)continue;
    uint64_t offset=oldVertices+extra;
    for(int n=0;n<source.surfaces;++n) {
      const auto tri=NativeSurface(source.native,n).Geometry();
      const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();

      s.skinSurfaces[source.binding+uint64_t(n)]={offset,0,triVertexCount,triIndexCount};offset+=uint64_t(triVertexCount);
    }
    extra+=total;
    if(diagnostic){++diagnostic->selectedModels;diagnostic->selectedVertices+=total;}
  }
  if(!extra)return;
  // idVec3 has a user-defined assignment, so idDrawVert is not trivially
  // copyable. Copy each primitive field's object bytes instead; the pinned
  // offsets/size prove this covers ALL32 bytes without padding or FP work.
  auto copyPacked=[](idDrawVert *to,const idDrawVert *from,uint64_t count) {
    for(uint64_t n=0;n<count;++n) {
      std::memcpy(&to[n].xyz.x,&from[n].xyz.x,sizeof(float));std::memcpy(&to[n].xyz.y,&from[n].xyz.y,sizeof(float));std::memcpy(&to[n].xyz.z,&from[n].xyz.z,sizeof(float));
      std::memcpy(to[n].st,from[n].st,sizeof(to[n].st));std::memcpy(to[n].normal,from[n].normal,sizeof(to[n].normal));
      std::memcpy(to[n].tangent,from[n].tangent,sizeof(to[n].tangent));std::memcpy(to[n].color,from[n].color,sizeof(to[n].color));std::memcpy(to[n].color2,from[n].color2,sizeof(to[n].color2));
    }
  };
  retained_detail::StaticVertexAllocation allocation;allocation.allowance=limit-mandatory;allocation.refuse=refuse;
  auto replacement=retained_detail::AllocateOptionalStaticVertices(oldVertices+extra,allocation);
  if(diagnostic){++diagnostic->allocationRequests;diagnostic->requestedBytes=allocation.requested;
    diagnostic->roundedBytes=allocation.rounded;diagnostic->nativeAllocationAttempts+=allocation.attempted?1u:0u;
    diagnostic->allocations+=replacement?1u:0u;diagnostic->outcome=NativeStaticWitnessColdOutcome::Abandoned;}
  finish.allocated=bool(replacement);
  if(!replacement) {if(diagnostic){++diagnostic->refusedRequests;diagnostic->outcome=NativeStaticWitnessColdOutcome::Refused;}clear();return;}
  // Actual request includes any compiler array cookie and Native16 padding.
  // Both this overlap peak and the eventual resident extent must fit full L.
  if(allocation.rounded>limit-mandatory || oldVertices>UINT64_MAX/sizeof(idDrawVert) ||
     oldVertices*sizeof(idDrawVert)>mandatory) {clear();return;}
  if(oldVertices)copyPacked(replacement.get(),s.vertices.get(),oldVertices);
  CountNativeDependencyBindBytes(0,0,oldVertices*sizeof(idDrawVert));
  if(diagnostic)diagnostic->copiedMd5VertexBytes+=oldVertices*sizeof(idDrawVert);
  for(uint64_t i=0;i<s.used.sources;++i) {
    const auto &source=s.sources[i];if(source.skin || source.surfaces<=0 || !s.skinSurfaces[source.binding].vertices)continue;
    if(!current(source) || NativeSurfaceCount(source.native)!=source.surfaces) {clear();return;}
    for(int n=0;n<source.surfaces;++n) {
      const auto surface=NativeSurface(source.native,n);const auto tri=surface?surface.Geometry():nullptr;
      const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
      const auto *triVertices=tri.Vertices();
      const auto *triIndices=tri.Indices();

      const auto &range=s.skinSurfaces[source.binding+uint64_t(n)];
      if(!tri || triVertexCount!=range.vertices || triIndexCount!=range.indices || !triVertices || (triIndexCount && !triIndices)) {clear();return;}
      copyPacked(replacement.get()+range.vertex,triVertices,uint64_t(range.vertices));
      CountNativeDependencyBindBytes(0,0,uint64_t(range.vertices)*sizeof(idDrawVert));
      if(diagnostic)diagnostic->copiedStaticVertexBytes+=uint64_t(range.vertices)*sizeof(idDrawVert);
    }
  }
  s.vertices.swap(replacement);replacement.reset(); // Free old backing BEFORE publishing reusable capacity.
  s.capacity.vertices=s.used.vertices=oldVertices+extra;
  s.bytes=mandatory-oldVertices*sizeof(idDrawVert)+allocation.rounded;
  finish.published=true;
  if(diagnostic){++diagnostic->published;diagnostic->outcome=NativeStaticWitnessColdOutcome::Published;}
}
void NativeRetainedDependencies::CertifyStaticGeometryWitness(NativeRetainedDependencySet &set,
    const idRenderModel *model,const SourceKey &key,const native_frontend::Geometry &geometry) {
  struct Work {
    uint64_t vertices=0,certified=0;NativeGeometryWitnessCertificateStats *diagnostic=nullptr;
    ~Work(){if(activeNativeCaptureProfile && activeNativeCaptureProfile->enabled)
      activeNativeCaptureProfile->geometryWitnessCertifyVertices+=vertices;
      if(diagnostic){++diagnostic->models;diagnostic->projectedVertices+=vertices;
        if(certified){++diagnostic->certifiedModels;diagnostic->certifiedVertices+=certified;}}}
  } work;
  if(!set.impl_ || !model || !renderModelManager || !renderModelManager->OwnsModel(model) ||
     typeid(*model)!=typeid(idRenderModelStatic) || !key.Valid())return;auto &s=*set.impl_;
  if(activeNativeGeometryWitnessDiagnostic)work.diagnostic=&activeNativeGeometryWitnessDiagnostic->certificates[0];
  for(uint64_t i=0;i<s.used.sources;++i) {
    auto &source=s.sources[i];if(source.native!=model || !(source.key==key))continue;
    source.geometryWitness=false;
    if(source.skin || source.emptyArea || source.surfaces<=0 || geometry.skinJointCount || !geometry.skinInfluences.empty() ||
       !geometry.completedDrawVertexBytes.empty() || geometry.surfaces.size()!=size_t(source.surfaces) ||
       source.binding>s.used.bindings || uint64_t(source.surfaces)>s.used.bindings-source.binding || !s.vertices)return;
    const uint64_t base=s.skinSurfaces[source.binding].vertex;uint64_t vertex=0,index=0;
    for(int n=0;n<source.surfaces;++n) {
      const auto &copy=s.skinSurfaces[source.binding+uint64_t(n)];const auto &range=geometry.surfaces[size_t(n)];
      if(copy.vertices<=0 || copy.indices<0 || copy.vertex!=base+vertex || copy.vertex>s.used.vertices ||
         uint64_t(copy.vertices)>s.used.vertices-copy.vertex || vertex>geometry.vertices.size() ||
         uint64_t(copy.vertices)>geometry.vertices.size()-vertex || index>geometry.indices.size() ||
         uint64_t(copy.indices)>geometry.indices.size()-index || range.ordinal!=uint32_t(n) ||
         range.firstVertex!=vertex || range.firstIndex!=index || range.vertexCount!=uint32_t(copy.vertices) || range.indexCount!=uint32_t(copy.indices) ||
         !retained_detail::NativeHalfConversion::SupportedContext())return;
      for(int v=0;v<copy.vertices;++v) {
        ++work.vertices;
        const auto projected=retained_detail::ProjectRetainedNativeVertex(s.vertices[copy.vertex+uint64_t(v)],true);
        if(std::memcmp(&projected,&geometry.vertices[size_t(vertex)+v],sizeof(projected)))return;
      }
      vertex+=uint64_t(copy.vertices);index+=uint64_t(copy.indices);
    }
    // Static index VALUES are not cached or skipped. BOTH current whole-model
    // probes retain the complete original bounds/canonical index comparison.
    source.geometryWitness=vertex==geometry.vertices.size() && index==geometry.indices.size();
    if(source.geometryWitness)work.certified=vertex;return;
  }
}
const idDrawVert *NativeRetainedDependencies::CertifiedStaticVertices(const NativeRetainedDependencySet &set,
    const idRenderModel *model,const SourceKey &key,uint64_t &vertices,uint64_t hint) noexcept {
  vertices=0;if(!set.impl_ || !model || !key.Valid())return nullptr;const auto &s=*set.impl_;
  const SourceFact *found=nullptr;
  if(hint<s.used.sources && s.sources[hint].native==model && s.sources[hint].key==key)found=&s.sources[hint];
  else for(uint64_t i=0;i<s.used.sources;++i)if(s.sources[i].native==model && s.sources[i].key==key){found=&s.sources[i];break;}
  if(!found || found->skin || !found->geometryWitness || found->surfaces<=0 || found->binding>s.used.bindings ||
     uint64_t(found->surfaces)>s.used.bindings-found->binding || !s.vertices)return nullptr;
  const auto &first=s.skinSurfaces[found->binding],&last=s.skinSurfaces[found->binding+uint64_t(found->surfaces)-1];
  if(first.vertices<=0 || last.vertices<=0 || first.vertex>last.vertex || last.vertex>s.used.vertices ||
     uint64_t(last.vertices)>s.used.vertices-last.vertex)return nullptr;
  vertices=last.vertex+uint64_t(last.vertices)-first.vertex;return s.vertices.get()+first.vertex;
}

bool NativeRetainedDependencies::OmittedTemporaryOwner(const idRenderEntityLocal &entity,
    NativeWorldMembership &membership,const NativeFrontendConfig &config) {
  const auto &e=entity.ReadCleanParms();
  if(!membership.FilteredStaticDiagnostic() || !e.hModel ||
     !(e.callback || e.callbackData || e.numJoints || e.joints) ||
     !ModelManagerOwnsTemporaryModel(renderModelManager,e.hModel))return false;
  // NativeSkinReady is consulted before the native callback omission. Prove
  // its inputs without dereferencing an unchecked skin/model address. A known
  // AllocModel result has the exact static native type, never MD5 bind data.
  if(e.customSkin && (!DeclManagerOwnsRetainedSkin(e.customSkin,true) ||
      !e.customSkin->CleanRemapReady()))return false;
  // This unchanged gate returns before any material or surface access for
  // the known non-MD5 callback/effect kind. A required/defaulted input still
  // returns nullptr; neither the pointer nor callback alone implies omission.
  return StaticDiagnosticExclude(entity,config.corePreview)!=nullptr;
}

bool NativeRetainedDependencies::AppendPlainSelectorImages(const NativeRetainedDependencySet &set,
    const idMaterial *native,const idImage **images,uint32_t capacity,uint32_t &count) {
  const auto &s=*set.impl_;
  const auto ordinal=retained_detail::RequiredMaterialMask85::FactOrdinal(s.materials,s.materialIndex,s.used.materials,native);
  if(ordinal==UINT64_MAX)return false;
  const auto &fact=s.materials[ordinal];
  if(!DeclManagerOwnsMaterialAtIndex(native,fact.index) ||
     native->CleanLifetimeIdentity()!=fact.identity || native->CleanMutationVersion()!=fact.version)return false;
  const auto authored=native->ReadCleanOpaqueMaterial();
  if(!authored || authored->identity!=fact.identity || authored->version!=fact.version ||
     count>capacity || authored->stageCount+3>capacity-count)return false;
  for(uint32_t index=0;index<authored->stageCount;++index)
    if(const auto *image=authored->stages[index].texture.image)images[count++]=image;
  for(const auto *image:authored->fastImages)
    if(image)images[count++]=image;
  return true;
}

uint64_t NativeRetainedDependencies::RigidSelectionBytes(NativeSourceProvider &provider,
    const idRenderModel &model,const renderEntity_s &entity,const NativeRetainedSelectionOwner &selection) {
  if(!selection.surfaces || (entity.customSkin &&
      (!DeclManagerOwnsRetainedSkin(entity.customSkin,true) || !entity.customSkin->CleanRemapReady())))return 0;
  uint64_t scratch=sizeof(NativeRetainedSelectionOwner)+768;
  auto materialInputs=[&](const idMaterial *material) {
    if(!material || CurrentMaterialIndex(material,-1)<0 || !material->CleanMutationComplete() ||
        material->GetState()!=DS_PARSED || material->GetNumStages()<0 || material->GetNumStages()>MAX_SHADER_STAGES ||
        (!material->ConstantRegisters() && material->GetNumStages()) || material->Deform()!=DFRM_NONE)
      return false;
    const int stages=material->GetNumStages();
    const auto name=NameBytes(material->GetName());
    if(!name || !Charge(scratch,uint64_t(stages+3),256) || !Add(scratch,name+768))return false;
    for(int stage=0;stage<stages;++stage) {
      const auto *s=material->GetStage(stage);
      if(s->conditionRegister==EXP_REG_PARM7 || s->texture.hasMatrix || s->texture.dynamicFrameCount ||
          s->vertexColor!=SVC_IGNORE)return false;
    }
    for(int image=0;image<stages+3;++image)if(const auto *native=MaterialImage(*material,image)) {
      if(!OwnsImage(native) || provider.ObserveImageConsumer121(&model,native))return false;
      const auto imageName=NameBytes(native->GetName());
      if(!imageName || !Add(scratch,imageName+256))return false;
    }
    return true;
  };
  if((entity.customShader && !materialInputs(entity.customShader)) ||
      !Charge(scratch,selection.surfaces,1+768))return 0;
  // Base and effective inputs are both charged, including omitted ordinals.
  // Repeated materials contribute the same terms as checked SelectionInputs.
  for(uint32_t ordinal=0;ordinal<selection.surfaces;++ordinal) {
    const auto *base=NativeSurface(&model,int(ordinal)).Shader();
    if(!materialInputs(base))return 0;
    const auto *effective=selection.Effective(ordinal);
    if(effective && effective!=base && !materialInputs(effective))return 0;
  }
  return scratch;
}

static idCVar r_cleanAreaMaterialInputs127("r_cleanAreaMaterialInputs127", "0",
    CVAR_RENDERER | CVAR_BOOL, "Use native map-owned material assignments for retained selection inputs");

bool NativeAreaMaterialInputsEnabled() noexcept {
  return r_cleanAreaMaterialInputs127.GetBool();
}

#include "NativeSelectionInputs.inl"

AdmissionError NativeRetainedDependencies::Preflight(idRenderWorldLocal &world,
    NativeWorldMembership &membership, const NativeFrontendConfig &config,const NativeRetainedSelection &selection) {
  const auto stamp = membership.CurrentStamp(0);
  if (auto status = Lease(world, membership, config, stamp)) return status;
  for (uint32_t visit=0;visit<SelectionVisitCount(selection);++visit) {
    const auto slot=SelectionVisitSlot(selection,visit);ObserveSelectionVisit(selection);
    const auto &owner=selection.owners[slot];const auto *entity=owner.entity;
    CountNativeDependencyEntityVisit();
    if (!owner.trackSource) continue;
    const auto *model = entity->ReadCleanParms().hModel;
    if (!model || !renderModelManager->OwnsModel(model))
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained preflight source is outside native manager membership");
    if (model->IsDefaultModel() || (!NativeMd5Model(model) && model->IsDynamicModel() != DM_STATIC))
      return Error(AdmissionCode::UnsupportedGeometry, stamp, "Retained preflight requires complete static or MD5 bind geometry");
    for (int ordinal = 0; ordinal < NativeSurfaceCount(model); ++ordinal) {
      const auto surface = NativeSurface(model, ordinal);
      const idMaterial *material = surface ? surface.Shader() : nullptr;
      if (!surface || !surface.Geometry() || MaterialIndex(material) < 0)
        return Error(AdmissionCode::InvalidIdentity, stamp, "Retained preflight surface/declaration membership is unavailable");
      if(!BoundedMaterialFact(*material,config,selection))
        return Error(AdmissionCode::SourceRevisionUnready,stamp,"Retained declaration structure is incomplete or exceeds bounded metadata");
      for (int index = 0; index < material->GetNumStages() + 3; ++index)
        if (const auto *image = MaterialImage(*material, index))
          if (!OwnsImage(image))
            return Error(AdmissionCode::InvalidIdentity, stamp, "Retained preflight image is outside native manager membership");
      // Raw classifier facts were proved above. Required admission follows
      // the actual per-owner remap, never another owner's source material.
      if(!owner.included || owner.Omitted(ordinal))continue;
      material=owner.Effective(ordinal);
      if(!material || MaterialIndex(material)<0 || !BoundedMaterial(*material,config.assets.admission.maxRegisters))
        return Error(AdmissionCode::SourceRevisionUnready,stamp,"Current effective material structure is unavailable");
      if(owner.included && !owner.Omitted(ordinal) && !material->ConstantRegisters() &&
         !RetainedExpressionFamily(*material,config.assets.admission.maxNativeTableSamples))
        return Error(AdmissionCode::UnsupportedMaterial,stamp,"Selected retained nonconstant material requires valid arithmetic or enabled bounded-table expressions without sound operations");
      if(config.assets.admission.maxNativeTableSamples && owner.included && !owner.Omitted(ordinal))
        if(auto status=NativeMaterialValueCapture::PreflightTables(stamp,membership.Identity(slot),material,config.assets.admission))return status;
      bool invalidDormantControl=false;
      if(material->Coverage()==MC_PERFORATED && !std::isfinite(entity->ReadCleanParms().shaderParms[7]))
        for(int stage=0;stage<material->GetNumStages();++stage)
          invalidDormantControl|=material->GetStage(stage)->conditionRegister==EXP_REG_PARM7;
      // This required numeric error belongs to authoritative post-producer
      // admission. No successful Seed can seal the invalid control.
      if (!invalidDormantControl) {
        // The caller holds the complete-candidate selection scratch reservation
        // and its native selection scope through this preflight and cold Seed.
        // SelectionInputs remains the earlier allocation-free census.
        const auto selected=CapturePrototypeMaterialSelection(material);
        if(!StrictMaterial(*material, config.assets.admission.maxRegisters,config.assets.admission.maxNativeTableSamples,
            config.assets.admission.allowOrdinaryEmission,NativeMd5Model(model),config.assets.admission.allowNativeSky,entity->ReadCleanParms(),selected))
          return Error(AdmissionCode::UnsupportedMaterial, stamp, "Retained preflight requires supported current ordinary/area-sky materials without GUI or MD5 emission");
      }
    }
  }
  return {};
}

AdmissionError NativeRetainedDependencies::Seed(idRenderWorldLocal &world,
    NativeWorldMembership &membership,const NativeFrontendConfig &config,const OwnedNativeRoot &admitted,
    uint64_t limit,std::unique_ptr<NativeRetainedDependencySet> &out,const NativeRetainedSelection &selection) {
  out.reset();const auto stamp=admitted.snapshot.stamp;
  if(auto status=Lease(world,membership,config,stamp))return status;
  if(admitted.filteredStaticDiagnostic!=(config.filteredStaticDiagnostic || config.corePreview))
    return Error(AdmissionCode::InvalidRoot,stamp,"Dependency seed selection policy differs from complete admitted root");
  return SeedProducts122(world,membership,config,stamp,admitted.products.data(),admitted.products.size(),limit,out,selection);
}
AdmissionError NativeRetainedDependencies::SeedRecipe122(idRenderWorldLocal &world,
    NativeWorldMembership &membership,const NativeFrontendConfig &config,RootStamp stamp,
    const std::shared_ptr<const native_frontend::Products> &product,uint64_t limit,
    std::unique_ptr<NativeRetainedDependencySet> &out,const NativeRetainedSelection &selection) {
  if(!product || selection.VisitCount()!=1)
    return Error(AdmissionCode::InvalidRoot,stamp,"Local dependency seed requires one actual admitted owner");
  const auto slot=selection.VisitSlot(0);
  if(slot>=selection.slots || !selection.owners[slot].entity || !selection.owners[slot].included ||
      !(product->instance.handle==membership.Identity(slot)))
    return Error(AdmissionCode::InvalidIdentity,stamp,"Local admitted Product differs from exact selected owner");
  return SeedProducts122(world,membership,config,stamp,&product,1,limit,out,selection);
}
AdmissionError NativeRetainedDependencies::SeedProducts122(idRenderWorldLocal &world,
    NativeWorldMembership &membership,const NativeFrontendConfig &config,RootStamp stamp,
    const std::shared_ptr<const native_frontend::Products> *products,uint64_t productCount,uint64_t limit,
    std::unique_ptr<NativeRetainedDependencySet> &out,const NativeRetainedSelection &selection) {
  out.reset();
  if(auto status=Lease(world,membership,config,stamp))return status;
  if(!stamp.Valid() || !(membership.CurrentStamp(stamp.root)==stamp))
    return Error(AdmissionCode::InvalidRoot,stamp,"Dependency seed is not the current joined native publication");
  Counts count;auto &provider=*membership.Sources();
  auto countMaterial=[&](const idMaterial *material)->AdmissionError {
    if(MaterialIndex(material)<0 || !BoundedMaterialFact(*material,config,selection))
      return Error(AdmissionCode::SourceRevisionUnready,stamp,"Retained classifier/effective material structure is unavailable");
    const auto name=NameBytes(material->GetName());
    if(!name || !Add(count.names,name) || !Add(count.materials,1) || !Add(count.stages,uint64_t(material->GetNumStages())) ||
       (material->ConstantRegisters() && !Add(count.registers,uint64_t(material->GetNumRegisters()))))
      return Error(AdmissionCode::ByteOverflow,stamp,"Native material facts exceed bounded metadata");
    for(int image=0;image<material->GetNumStages()+3;++image)if(const auto *native=MaterialImage(*material,image)) {
      if(!OwnsImage(native))return Error(AdmissionCode::InvalidIdentity,stamp,"Material image is outside native manager membership");
      const auto imageName=NameBytes(native->GetName());
      if(!imageName || !Add(count.names,imageName) || !Add(count.images,1))
        return Error(AdmissionCode::ByteOverflow,stamp,"Native image facts exceed bounded metadata");
    }
    return {};
  };
  for(uint32_t visit=0;visit<SelectionVisitCount(selection);++visit) {
    const auto slot=SelectionVisitSlot(selection,visit);ObserveSelectionVisit(selection);
    CountNativeDependencyEntityVisit();const auto &owner=selection.owners[slot];const auto *entity=owner.entity;
    if(!entity)continue;
    if(const auto *skin=entity->ReadCleanParms().customSkin) {
      if(!DeclManagerOwnsRetainedSkin(skin,true) || !skin->CleanRemapReady())
        return Error(AdmissionCode::SourceRevisionUnready,stamp,"Current native skin remap is incomplete");
      if(!Add(count.skins,1))return Error(AdmissionCode::ByteOverflow,stamp,"Native skin fact count overflows");
    }
    if(!owner.trackSource)continue;
    const auto identity=membership.Identity(slot);const auto *model=entity->ReadCleanParms().hModel;
    if(!identity.generation || entity->world!=&world || entity->index!=int(slot) || !model || !renderModelManager->OwnsModel(model))
      return Error(AdmissionCode::InvalidIdentity,stamp,"Dependency source lacks exact native incarnation/ownership");
    if(!provider.ModelKey(model).Valid() || !provider.ModelReady(model))
      return Error(AdmissionCode::SourceRevisionUnready,stamp,"Native source lifecycle is not the admitted revision");
    if(FirstSource(selection,slot)) {
      if(count.sources>=config.assets.maxSources)
        return Error(AdmissionCode::CapacityExceeded,stamp,"Complete unique retained source set exceeds capacity",count.sources+1,config.assets.maxSources);
      const auto name=NameBytes(model->Name());const int surfaces=NativeSurfaceCount(model);
      if(!name || !Add(count.names,name) || !Add(count.sources,1) || surfaces<0 || !Add(count.bindings,uint64_t(surfaces)))
        return Error(AdmissionCode::ByteOverflow,stamp,"Native source/surface fact extent overflows");
      if(count.bindings>config.assets.admission.maxSurfaceBindings)
        return Error(AdmissionCode::CapacityExceeded,stamp,"Complete retained dependency binding facts exceed capacity",count.bindings,config.assets.admission.maxSurfaceBindings);
      uint64_t sourceVertices=0,sourceIndices=0;
      for(int ordinal=0;ordinal<surfaces;++ordinal) {
        const auto surface=NativeSurface(model,ordinal);
        if(!surface || !surface.Geometry())return Error(AdmissionCode::MissingGeometry,stamp,"Native source surface is absent");
        if(auto status=countMaterial(surface.Shader()))return status;
        if(NativeMd5Model(model)) {
          const auto tri=surface.Geometry();
          const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
          const auto *triVertices=tri.Vertices();
          const auto *triIndices=tri.Indices();

          if(triVertexCount<=0 || triIndexCount<=0 || !triVertices || !triIndices ||
             !Add(sourceVertices,uint64_t(triVertexCount)) || !Add(sourceIndices,uint64_t(triIndexCount)) ||
             !Add(count.vertices,uint64_t(triVertexCount)) || !Add(count.indices,uint64_t(triIndexCount)))
            return Error(AdmissionCode::SourceRevisionUnready,stamp,"Retained MD5 bind geometry is incomplete");
          if(sourceVertices>config.assets.admission.maxVertices || sourceIndices>config.assets.admission.maxIndices)
            return Error(AdmissionCode::CapacityExceeded,stamp,"Complete retained MD5 bind facts exceed geometry capacity");
        }
      }
    }
    for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal) {
      const auto original=NativeSurface(model,int(ordinal)).Shader();const auto *material=owner.Effective(ordinal);
      if(material && material!=original)if(auto status=countMaterial(material))return status;
      if(!owner.included || owner.Omitted(ordinal))continue;
      if(auto status=NativeMaterialValueCapture::PreflightTables(stamp,identity,material,config.assets.admission))return status;
      const auto selected=CapturePrototypeMaterialSelection(material);
      if(!StrictMaterial(*material,config.assets.admission.maxRegisters,config.assets.admission.maxNativeTableSamples,
          config.assets.admission.allowOrdinaryEmission,NativeMd5Model(model),config.assets.admission.allowNativeSky,entity->ReadCleanParms(),selected))
        return Error(AdmissionCode::UnsupportedMaterial,stamp,"Selected retained occurrence requires unsupported native material stages or expressions");
    }
  }
  uint64_t bytes=sizeof(NativeRetainedDependencySet)+sizeof(NativeRetainedDependencySet::Impl);
  if(!Charge(bytes,count.sources,sizeof(SourceFact)) || !Charge(bytes,count.skins,sizeof(SkinFact)) ||
     !Charge(bytes,count.bindings,sizeof(const idMaterial*)) || !Charge(bytes,count.bindings,sizeof(SkinSurfaceFact)) ||
     !Charge(bytes,count.vertices,sizeof(idDrawVert)) || !Charge(bytes,count.indices,sizeof(triIndex_t)) ||
     !Charge(bytes,count.materials,sizeof(MaterialFact)) || !Charge(bytes,count.images,sizeof(ImageFact)) ||
     !Charge(bytes,count.materials,sizeof(uint64_t)) || !Charge(bytes,count.images,sizeof(uint64_t)) ||
     !Charge(bytes,count.sources,2*sizeof(uint64_t)) ||
     !Charge(bytes,count.stages,sizeof(shaderStage_t)) || !Charge(bytes,count.registers,sizeof(float)) || !Charge(bytes,count.names,1))
    return Error(AdmissionCode::ByteOverflow,stamp,"Dependency allocation extents overflow");
  uint64_t witnessCapacity123=0;
  if(config.eventFedStatic121) {
    if(!Add(witnessCapacity123,count.sources) || !Add(witnessCapacity123,count.skins) || !Add(witnessCapacity123,count.materials) ||
        !Charge(bytes,witnessCapacity123,sizeof(OwnerWitness123)))
      return Error(AdmissionCode::ByteOverflow,stamp,"Generation witness metadata extent overflows");
  }
  if(!limit || bytes>limit)return Error(AdmissionCode::CapacityExceeded,stamp,"Complete dependency metadata exceeds explicit limit",bytes,limit);
  try {
    std::unique_ptr<NativeRetainedDependencySet> candidate(new NativeRetainedDependencySet);
    candidate->impl_.reset(new NativeRetainedDependencySet::Impl);auto &s=*candidate->impl_;
    s.capacity=count;s.bytes=bytes;s.stamp=stamp;s.policy=CurrentPolicy(config);s.world=&world;s.membership=&membership;
    s.models=renderModelManager;s.imageManager=globalImages;s.declarations=declManager;
    if(count.sources){s.sources.reset(new SourceFact[size_t(count.sources)]);s.sourceWork121.reset(new uint64_t[size_t(count.sources)]);s.sourcePosition121.reset(new uint64_t[size_t(count.sources)]);}
    if(count.skins)s.skins.reset(new SkinFact[size_t(count.skins)]);
    if(count.bindings){s.bindings.reset(new const idMaterial*[size_t(count.bindings)]);s.skinSurfaces.reset(new SkinSurfaceFact[size_t(count.bindings)]);}
    if(count.vertices)s.vertices.reset(new idDrawVert[size_t(count.vertices)]);
    if(count.indices)s.indices.reset(new triIndex_t[size_t(count.indices)]);
    if(count.materials) {s.materials.reset(new MaterialFact[size_t(count.materials)]);s.materialIndex.reset(new uint64_t[size_t(count.materials)]);}
    if(count.images) {s.images.reset(new ImageFact[size_t(count.images)]);s.imageIndex.reset(new uint64_t[size_t(count.images)]);}
    if(count.stages)s.stages.reset(new shaderStage_t[size_t(count.stages)]);
    if(count.registers)s.registers.reset(new float[size_t(count.registers)]);
    if(count.names)s.names.reset(new char[size_t(count.names)]);
    if(witnessCapacity123)s.witnesses123=std::make_unique<OwnerWitness123[]>(size_t(witnessCapacity123));
    s.witnessesValid123=bool(s.witnesses123);
    auto saveWitness123=[&](uint64_t offset,uint32_t slot,uint64_t order) {
      if(!s.witnesses123)return;
      const auto &owner=selection.owners[slot];
      if(!owner.inputs123_ || !(owner.identity123_==membership.Identity(slot))) {s.witnessesValid123=false;return;}
      s.witnesses123[offset]={owner.identity123_,owner.inputs123_->hModel,order};
    };
    auto saveMaterial=[&](const idMaterial *m,uint32_t slot,uint64_t order)->AdmissionError {
      // Unselected image facts retain the checked path; observation does not
      // create a CPU residency requirement for an otherwise unused image.
      for(uint64_t i=0;i<s.used.materials;++i)if(s.materials[i].native==m)return {};
      saveWitness123(s.capacity.sources+s.capacity.skins+s.used.materials,slot,order);
      auto &material=s.materials[s.used.materials++];material.native=m;material.index=MaterialIndex(m);
      material.identity=m->CleanLifetimeIdentity();material.version=m->CleanMutationVersion();material.constant=m->ConstantRegisters()!=nullptr;
      material.zeroStageClassifier=m->GetNumStages()==0;
      material.name=s.SaveName(m->GetName());material.eligibility=Eligibility(*m);material.stage=s.used.stages;material.registers=s.used.registers;
      // A zero-stage classifier has no stage array. Do not form either a
      // GetStage(0) access or arithmetic on the possibly absent snapshot array.
      if(m->GetNumStages()>0) {
        std::memcpy(s.stages.get()+s.used.stages,m->GetStage(0),size_t(m->GetNumStages())*sizeof(shaderStage_t));
        s.used.stages+=m->GetNumStages();
      }
      if(material.constant && m->GetNumRegisters()>0) {
        std::memcpy(s.registers.get()+s.used.registers,m->ConstantRegisters(),size_t(m->GetNumRegisters())*sizeof(float));
        s.used.registers+=m->GetNumRegisters();
      }
      for(int ordinal=0;ordinal<m->GetNumStages()+3;++ordinal)if(const auto *image=MaterialImage(*m,ordinal)) {
        bool found=false;for(uint64_t i=0;i<s.used.images;++i)if(s.images[i].native==image){found=true;break;}if(found)continue;
        auto &fact=s.images[s.used.images++];fact.native=image;fact.managerIndex=ImageOwnerIndex(image);
        fact.revision=provider.ImageKey(image);fact.ready=provider.ImageReady(image);
        fact.skyGpu=config.assets.admission.allowNativeSky && image->GetOpts().textureType==DTT_CUBIC;
        if(fact.skyGpu)fact.skyIdentity=image->GetCleanSkyGpuBinding().identity;
        if(!fact.skyGpu && fact.revision.Valid() && !fact.ready)
          return Error(AdmissionCode::SourceRevisionUnready,stamp,"A tracked material image has no complete current CPU revision");
        fact.name=s.SaveName(image->GetName());fact.usage=image->GetUsage();fact.filter=image->GetDeclaredFilter();fact.repeat=image->GetDeclaredRepeat();
        fact.defaulted=image->IsDefaulted();fact.opts=image->GetOpts();fact.sampler=image->EffectiveSamplerDesc(float(cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering")));
      }
      return {};
    };
    for(uint32_t visit=0;visit<SelectionVisitCount(selection);++visit) {
      const auto slot=SelectionVisitSlot(selection,visit);ObserveSelectionVisit(selection);
      const auto &owner=selection.owners[slot];if(!owner.entity)continue;
      if(const auto *skin=owner.entity->ReadCleanParms().customSkin) {
        bool found=false;for(uint64_t i=0;i<s.used.skins;++i)if(s.skins[i].native==skin){found=true;break;}
        if(!found) {
          saveWitness123(s.capacity.sources+s.used.skins,slot,uint64_t(slot)<<32);
          s.skins[s.used.skins++]={skin,skin->CleanLifetimeIdentity(),skin->CleanMutationVersion()};
        }
      }
      if(!owner.trackSource)continue;
      const auto *model=owner.entity->ReadCleanParms().hModel;
      if(FirstSource(selection,slot)) {
        saveWitness123(s.used.sources,slot,uint64_t(slot)<<32);
        auto &source=s.sources[s.used.sources++];source.native=model;source.key=provider.ModelKey(model);source.name=s.SaveName(model->Name());source.ownerSlot=slot;
        source.skin=NativeMd5Model(model);source.joints=source.skin?model->NumJoints():0;source.surfaces=NativeSurfaceCount(model);source.binding=s.used.bindings;
        source.staticArea=model->IsStaticWorldModel();const auto *native=dynamic_cast<const idRenderModelStatic*>(model);source.emptyArea=native && native->IsCompletedCleanEmptyStaticArea();
        for(int ordinal=0;ordinal<source.surfaces;++ordinal) {
          const auto surface=NativeSurface(model,ordinal);s.bindings[s.used.bindings++]=surface.Shader();
          if(source.skin) {
            const auto tri=surface.Geometry();
            const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
            const auto *triVertices=tri.Vertices();
            const auto *triIndices=tri.Indices();
            auto &range=s.skinSurfaces[source.binding+uint64_t(ordinal)];range={s.used.vertices,s.used.indices,triVertexCount,triIndexCount};
            std::memcpy(s.vertices.get()+s.used.vertices,triVertices,size_t(triVertexCount)*sizeof(idDrawVert));std::memcpy(s.indices.get()+s.used.indices,triIndices,size_t(triIndexCount)*sizeof(triIndex_t));
            CountNativeDependencyBindBytes(0,0,uint64_t(triVertexCount)*sizeof(idDrawVert)+uint64_t(triIndexCount)*sizeof(triIndex_t));s.used.vertices+=triVertexCount;s.used.indices+=triIndexCount;
          }
          if(auto status=saveMaterial(surface.Shader(),slot,(uint64_t(slot)<<32)|uint32_t(ordinal)))return status;
        }
      }
      for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)
        if(owner.Effective(ordinal) && owner.Effective(ordinal)!=NativeSurface(model,int(ordinal)).Shader())
          if(auto status=saveMaterial(owner.Effective(ordinal),slot,(uint64_t(slot)<<32)|uint64_t(0x80000000u)|ordinal))return status;
    }
    auto imagePresent=[&](native_frontend::ImageRevision key) {if(!key.Valid())return true;for(uint64_t i=0;i<s.used.images;++i)if(s.images[i].revision==key)return s.images[i].ready;return false;};
    for(uint64_t productIndex=0;productIndex<productCount;++productIndex) {
      const auto &product=products[productIndex];
      if(!product || !imagePresent(product->ImageData().revision))return Error(AdmissionCode::MissingImage,stamp,"Admitted primary image lacks a current dependency");
      for(const auto &surface:product->surfaceMaterials) {
        if(!imagePresent(surface.imageRevision))return Error(AdmissionCode::MissingImage,stamp,"Admitted surface image lacks a current dependency");
        if(surface.sky) {
          if(!surface.sky->image)return Error(AdmissionCode::MissingImage,stamp,"Admitted sky stage has no cube");
          bool found=false;for(uint64_t i=0;i<s.used.images;++i)if(s.images[i].skyGpu && s.images[i].skyIdentity==surface.sky->image->identity){found=true;break;}
          if(!found)return Error(AdmissionCode::MissingImage,stamp,"Admitted sky cube lacks its exact native GPU identity fact");
        }
      }
      for(const auto &surface:product->opaqueSurfaces)if(!imagePresent(surface.normalRevision)||!imagePresent(surface.specularRevision)||!imagePresent(surface.coverageRevision)||!imagePresent(surface.emissionRevision))
        return Error(AdmissionCode::MissingImage,stamp,"Admitted ordinary image role lacks a current dependency");
    }
    // Publish only after complete validation and index construction. Sorting
    // pointer values never accesses the native object or reorders its facts.
    auto buildIndex=[](const auto &facts,auto &index,uint64_t used) {
      for(uint64_t i=0;i<used;++i)index[i]=i;
      if(used>1)std::sort(index.get(),index.get()+size_t(used),[&](uint64_t a,uint64_t b) {
        const std::less<const void*> less;
        if(facts[a].native==facts[b].native)return a<b;
        return less(facts[a].native,facts[b].native);
      });
    };
    buildIndex(s.materials,s.materialIndex,s.used.materials);
    buildIndex(s.images,s.imageIndex,s.used.images);
    for(uint64_t i=0;i<s.used.sources;++i){s.sourceWork121[i]=i;s.sourcePosition121[i]=i;}s.sourceWorkCount121=s.used.sources;
    out=std::move(candidate);return {};
  }catch(const std::bad_alloc &) {return Error(AdmissionCode::AllocationExhausted,stamp,"Dependency metadata allocation is unavailable",bytes,limit);}
}

bool NativeRetainedDependencies::PolicyMatches121(const NativeRetainedDependencySet &set,idRenderWorldLocal &world,
    NativeWorldMembership &membership,const NativeFrontendConfig &config) {
  if(!set.impl_)return false;const auto &s=*set.impl_;const auto stamp=membership.CurrentStamp(0);
  return s.world==&world && s.membership==&membership && s.models==renderModelManager && s.imageManager==globalImages &&
      s.declarations==declManager && s.stamp.world==stamp.world && s.stamp.config==stamp.config && s.stamp.history==stamp.history && s.policy==CurrentPolicy(config);
}
void NativeRetainedDependencies::SourceClosed121(NativeRetainedDependencySet &set,const idRenderModel *model,bool closed) noexcept {
  if(!set.impl_)return;auto &s=*set.impl_;
  for(uint64_t i=0;i<s.used.sources;++i)if(s.sources[i].native==model) {
    auto &position=s.sourcePosition121[i];
    if(closed && position!=UINT64_MAX) {
      const auto moved=s.sourceWork121[--s.sourceWorkCount121];s.sourceWork121[position]=moved;s.sourcePosition121[moved]=position;position=UINT64_MAX;
    } else if(!closed && position==UINT64_MAX){position=s.sourceWorkCount121;s.sourceWork121[s.sourceWorkCount121++]=i;}
    return;
  }
}
AdmissionError NativeRetainedDependencies::ValidateLifetimes(const NativeRetainedDependencySet &set,
    idRenderWorldLocal &world, NativeWorldMembership &membership,
    const NativeFrontendConfig &config) {
  const auto stamp = membership.CurrentStamp(0);
  if (auto status = Lease(world, membership, config, stamp)) return status;
  if (!set.impl_) return Error(AdmissionCode::InvalidIdentity, stamp, "Retained dependency set is absent");
  const auto &s = *set.impl_;
  const auto *w121=NativeRetainedWorkScope121::current_;
  const bool filtered121=w121 && w121->known_==&set && w121->world_==&world && w121->membership_==&membership;
  if (s.world != &world || s.membership != &membership || s.models != renderModelManager ||
      s.imageManager != globalImages || s.declarations != declManager ||
      s.stamp.world != stamp.world || s.stamp.config != stamp.config || s.stamp.history != stamp.history)
    return Error(AdmissionCode::InvalidIdentity, stamp, "Retained native dependency ownership changed");
  auto &provider = *membership.Sources();
  // No content/version comparison can return changed before this complete pass.
  for(uint64_t visit121=0;visit121<(filtered121?s.sourceWorkCount121:s.used.sources);++visit121) {
    const auto i=filtered121?s.sourceWork121[visit121]:visit121;
    const auto &source = s.sources[i];
    if (!renderModelManager->OwnsModel(source.native))
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained native model is no longer manager-owned");
    const auto key = provider.ModelKey(source.native);
    if (!key.asset || key.asset != source.key.asset)
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained native model lifetime was lost or replaced");
  }
  for (uint64_t i = 0; i < s.used.materials; ++i) {
    const auto &fact = s.materials[i];
    if (fact.index < 0 || fact.index >= declManager->GetNumDecls(DECL_MATERIAL) ||
        !DeclManagerOwnsMaterialAtIndex(fact.native, fact.index) ||
        declManager->DeclByIndex(DECL_MATERIAL, fact.index, false) != fact.native)
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained declaration is no longer manager-owned at its index");
    if (!fact.native->CleanLifetimeIdentity() || fact.native->CleanLifetimeIdentity() != fact.identity)
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained declaration lifetime was replaced");
  }
  for(uint64_t i=0;i<s.used.skins;++i) {
    const auto &fact=s.skins[i];
    if(!DeclManagerOwnsRetainedSkin(fact.native,false) || fact.native->CleanLifetimeIdentity()!=fact.identity || !fact.identity)
      return Error(AdmissionCode::InvalidIdentity,stamp,"Retained native skin lifetime was lost or replaced");
  }
  for (uint64_t i = 0; i < s.used.images; ++i) {
    const auto &fact = s.images[i];
    if (!OwnsImage(fact.native,fact.managerIndex))
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained native image is no longer manager-owned");
    // Image ownership was proved above. Read only its scalar lifetime identity;
    // do not copy a TextureHandle merely to compare this integer. Owning binding
    // consumers and cold Seed keep their original getter/callback semantics.
    if(fact.skyIdentity && fact.native->GetCleanSkyGpuIdentity()!=fact.skyIdentity)
      return Error(AdmissionCode::InvalidIdentity,stamp,"Retained native sky image lifetime was lost or replaced");
    if (!fact.revision.identity) continue; // No previously tracked CPU allocation identity.
    const auto key = provider.ImageKey(fact.native);
    if (!key.identity || key.identity != fact.revision.identity)
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained image lifetime was lost or replaced");
  }
  return {};
}

AdmissionError NativeRetainedDependencies::ValidateOwnedStagingTokens112(const NativeRetainedDependencySet &set,
    idRenderWorldLocal &world,NativeWorldMembership &membership,const NativeFrontendConfig &config) {
  const auto stamp=membership.CurrentStamp(0);
  if(auto status=Lease(world,membership,config,stamp))return status;
  if(!set.impl_)return Error(AdmissionCode::StaleCurrentRoot,stamp,"Owned staging dependency set is absent");
  const auto &s=*set.impl_;
  const auto *w121=NativeRetainedWorkScope121::current_;
  const bool filtered121=w121 && w121->known_==&set && w121->world_==&world && w121->membership_==&membership;
  // Finish the potentially virtual policy reads first. Every later candidate
  // read is preceded by a native singleton cell/lifecycle proof, without a
  // foreign manager/declaration call between that proof and dereference.
  const bool samePolicy=s.policy==CurrentPolicy(config);
  if(!samePolicy || s.world!=&world || s.membership!=&membership || s.models!=renderModelManager ||
      !ModelManagerMembershipSnapshot(renderModelManager).manager || s.imageManager!=globalImages ||
      s.declarations!=declManager || s.stamp.world!=stamp.world || s.stamp.config!=stamp.config || s.stamp.history!=stamp.history)
    return Error(AdmissionCode::StaleCurrentRoot,stamp,"Owned staging policy or dependency namespace changed");
  auto &provider=*membership.Sources();
  for(uint64_t i=0;i<s.used.materials;++i) {
    const auto &fact=s.materials[i];
    if(!DeclManagerOwnsMaterialAtIndex(fact.native,fact.index) || !fact.native->CleanMutationComplete() ||
        fact.native->CleanLifetimeIdentity()!=fact.identity || fact.native->CleanMutationVersion()!=fact.version)
      return Error(AdmissionCode::StaleCurrentRoot,stamp,"Owned staging declaration changed during capture");
  }
  for(uint64_t i=0;i<s.used.skins;++i) {
    const auto &fact=s.skins[i];
    if(!DeclManagerOwnsRetainedSkin(fact.native,true) || !fact.native->CleanRemapReady() ||
        fact.native->CleanLifetimeIdentity()!=fact.identity || fact.native->CleanMutationVersion()!=fact.version)
      return Error(AdmissionCode::StaleCurrentRoot,stamp,"Owned staging skin changed during capture");
  }
  for(uint64_t i=0;i<s.used.images;++i) {
    const auto &fact=s.images[i];
    if(!OwnsImage(fact.native,fact.managerIndex))
      return Error(AdmissionCode::StaleCurrentRoot,stamp,"Owned staging image owner changed during capture");
    if((fact.skyIdentity && fact.native->GetCleanSkyGpuIdentity()!=fact.skyIdentity) ||
        (fact.revision.Valid() && !(provider.ImageKey(fact.native)==fact.revision)) ||
        (!fact.skyGpu && provider.ImageReady(fact.native)!=fact.ready) ||
        fact.native->GetUsage()!=fact.usage || fact.native->GetDeclaredFilter()!=fact.filter ||
        fact.native->GetDeclaredRepeat()!=fact.repeat || fact.native->IsDefaulted()!=fact.defaulted ||
        !SameOpts(fact.native->GetOpts(),fact.opts))
      return Error(AdmissionCode::StaleCurrentRoot,stamp,"Owned staging image revision or settings changed during capture");
  }
  for(uint64_t visit121=0;visit121<(filtered121?s.sourceWorkCount121:s.used.sources);++visit121) {
    const auto i=filtered121?s.sourceWork121[visit121]:visit121;
    const auto &fact=s.sources[i];
    // Pointer-indexed lifecycle reads do not dereference a removed model.
    if(!provider.ModelReady(fact.native) || !(provider.ModelKey(fact.native)==fact.key))
      return Error(AdmissionCode::StaleCurrentRoot,stamp,"Owned staging source revision changed during capture");
  }
  return {};
}

AdmissionError NativeRetainedDependencies::ValidateCurrentBindFacts(const NativeRetainedDependencySet &set,
    idRenderWorldLocal &world,NativeWorldMembership &membership,const NativeFrontendConfig &config) {
  const auto stamp=membership.CurrentStamp(0);
  if(auto status=Lease(world,membership,config,stamp))return status;
  if(!set.impl_)return Error(AdmissionCode::InvalidIdentity,stamp,"Retained dependency set is absent");
  const auto &s=*set.impl_;
  const auto *w121=NativeRetainedWorkScope121::current_;
  const bool filtered121=w121 && w121->known_==&set && w121->world_==&world && w121->membership_==&membership;auto &provider=*membership.Sources();
  if(s.world!=&world || s.membership!=&membership || s.models!=renderModelManager ||
     s.imageManager!=globalImages || s.declarations!=declManager || s.stamp.world!=stamp.world ||
     s.stamp.config!=stamp.config || s.stamp.history!=stamp.history)
    return Error(AdmissionCode::InvalidIdentity,stamp,"Retained native bind ownership changed");
  for(uint64_t visit121=0;visit121<(filtered121?s.sourceWorkCount121:s.used.sources);++visit121) {
    const auto i=filtered121?s.sourceWork121[visit121]:visit121;
    const auto &source=s.sources[i];if(!source.skin)continue;
    if(!renderModelManager->OwnsModel(source.native))
      return Error(AdmissionCode::InvalidIdentity,stamp,"Retained MD5 model is no longer manager-owned");
    const auto key=provider.ModelKey(source.native);
    if(!key.asset || key.asset!=source.key.asset)
      return Error(AdmissionCode::InvalidIdentity,stamp,"Retained MD5 model lifetime was replaced");
    if(!HasCurrentModelOwner(world,source.native,source.ownerSlot))continue;
    if(!provider.ModelReady(source.native) || !NativeMd5Model(source.native))
      return Error(AdmissionCode::SourceRevisionUnready,stamp,"Current retained MD5 source is incomplete");
    const auto *model=static_cast<const idRenderModelStatic*>(source.native);
    if(!key.Valid() || !(model->CompletedCleanSourceKey()==key))
      return Error(AdmissionCode::SourceRevisionUnready,stamp,"Current MD5 source lacks its exact completed key");
    // A replacement revision authorizes only its own new bind data. Finish the
    // other old sources before a policy/content caller may request reseeding.
    if(!(key==source.key))continue;
    if(model->NumJoints()!=source.joints || NativeSurfaceCount(model)!=source.surfaces)
      return Error(AdmissionCode::SourceRevisionUnready,stamp,"Unchanged MD5 source key has changed bind extents");
    // Seed took these bytes from this exact revision. A writable export clears
    // authority before handing out any pointer, including the CPU skin indices.
    if(static_cast<const idRenderModelMD5*>(model)->HasPrivateCleanBind(key))continue;
    for(int ordinal=0;ordinal<source.surfaces;++ordinal) {
      const auto surface=NativeSurface(model,ordinal);
      if(!surface || !surface.Geometry())
        return Error(AdmissionCode::SourceRevisionUnready,stamp,"Unchanged MD5 source key has missing bind geometry");
      const auto tri=surface.Geometry();
      const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
      const auto *triVertices=tri.Vertices();
      const auto *triIndices=tri.Indices();
      const auto &range=s.skinSurfaces[source.binding+uint64_t(ordinal)];
      if(triVertexCount!=range.vertices || triIndexCount!=range.indices || !triVertices || !triIndices)
        return Error(AdmissionCode::SourceRevisionUnready,stamp,"Unchanged MD5 source key has changed complete bind extents");
      CountNativeDependencyBindBytes(uint64_t(range.vertices)*sizeof(idDrawVert),0,0);
      if(std::memcmp(s.vertices.get()+range.vertex,triVertices,size_t(range.vertices)*sizeof(idDrawVert)))
        return Error(AdmissionCode::SourceRevisionUnready,stamp,"Unchanged MD5 source key has changed complete bind bytes");
      CountNativeDependencyBindBytes(0,uint64_t(range.indices)*sizeof(triIndex_t),0);
      if(std::memcmp(s.indices.get()+range.index,triIndices,size_t(range.indices)*sizeof(triIndex_t)))
        return Error(AdmissionCode::SourceRevisionUnready,stamp,"Unchanged MD5 source key has changed complete bind bytes");
    }
  }
  return {};
}

const char *NativeRetainedDependencyChangeName(NativeRetainedDependencyChangeKind kind) noexcept {
  switch(kind) {
#define RC_CHANGE(name) case NativeRetainedDependencyChangeKind::name:return #name
    RC_CHANGE(None);RC_CHANGE(SkinVersion);RC_CHANGE(Policy);RC_CHANGE(SourceRevision);
    RC_CHANGE(SourceStructure);RC_CHANGE(SurfaceBinding);RC_CHANGE(MaterialClassification);
    RC_CHANGE(MaterialVersion);RC_CHANGE(MaterialEligibility);RC_CHANGE(MaterialStages);
    RC_CHANGE(MaterialConstants);RC_CHANGE(ImageRevision);RC_CHANGE(ImageSettings);
#undef RC_CHANGE
  }
  return "Unknown";
}

AdmissionError NativeRetainedDependencies::Poll(const NativeRetainedDependencySet &set,
    idRenderWorldLocal &world, NativeWorldMembership &membership,
    const NativeFrontendConfig &config,const NativeRetainedSelection &selection,bool &changed,
    NativeRetainedDependencyChange *change) {
  return PollInternal(set,world,membership,config,selection,changed,change,nullptr);
}
AdmissionError NativeRetainedDependencies::PollProjected(const NativeRetainedDependencySet &set,
    idRenderWorldLocal &world,NativeWorldMembership &membership,const NativeFrontendConfig &config,
    const NativeRetainedSelection &selection,const OmittedRemovalProjection &projection,
    bool &changed,NativeRetainedDependencyChange *change) {
  // An unsupported optional draft takes the ordinary cold path; it cannot
  // authorize a partial Poll or introduce a new admission failure.
  if(!ProjectionMatches(set,projection)){changed=true;if(change)*change={};return {};}
  return PollInternal(set,world,membership,config,selection,changed,change,&projection);
}
AdmissionError NativeRetainedDependencies::PollInternal(const NativeRetainedDependencySet &set,
    idRenderWorldLocal &world,NativeWorldMembership &membership,const NativeFrontendConfig &config,
    const NativeRetainedSelection &selection,bool &changed,NativeRetainedDependencyChange *change,
    const OmittedRemovalProjection *projection) {
  changed = false;
  if(change)*change={};
  auto note=[&](NativeRetainedDependencyChangeKind kind,uint64_t index,const char *name,uint32_t ordinal=UINT32_MAX) {
    changed=true;
    if(change) {
      change->kind=kind;change->index=index;change->ordinal=ordinal;
      size_t i=0;
      if(name)for(;i+1<sizeof(change->name) && name[i];++i)change->name[i]=name[i];
      change->name[i]=0;change->nameTruncated=name && name[i];
    }
    return AdmissionError{};
  };
  if (auto status = ValidateLifetimes(set, world, membership, config)) return status;
  if (auto status = ValidateCurrentBindFacts(set, world, membership, config)) return status;
  const auto stamp = membership.CurrentStamp(0);
  if (auto status = Lease(world, membership, config, stamp)) return status;
  if (!set.impl_) return Error(AdmissionCode::InvalidIdentity, stamp, "Retained dependency set is absent");
  const auto &s = *set.impl_;
  const auto *w121=NativeRetainedWorkScope121::current_;
  const bool filtered121=w121 && w121->known_==&set && w121->world_==&world && w121->membership_==&membership;
  if (s.world != &world || s.membership != &membership || s.models != renderModelManager ||
      s.imageManager != globalImages || s.declarations != declManager ||
      s.stamp.world != stamp.world || s.stamp.config != stamp.config || s.stamp.history != stamp.history)
    return Error(AdmissionCode::InvalidIdentity, stamp, "Retained native dependency ownership changed");
  for(uint64_t visit=0;visit<(projection?projection->keptSkins:s.used.skins);++visit) {
    const auto i=projection?projection->SkinOrder()[visit]:visit;
    const auto &fact=s.skins[i];
    if(!DeclManagerOwnsRetainedSkin(fact.native,true) || !fact.native->CleanRemapReady())
      return Error(AdmissionCode::SourceRevisionUnready,stamp,"Retained native skin remap is incomplete");
    if(fact.native->CleanMutationVersion()!=fact.version)return note(NativeRetainedDependencyChangeKind::SkinVersion,i,fact.native->GetName());
  }
  if (!(s.policy == CurrentPolicy(config)))return note(NativeRetainedDependencyChangeKind::Policy,0,"renderer_policy");
  auto &provider = *membership.Sources();
  for(uint64_t visit=0;visit<(projection?projection->keptSources:(filtered121?s.sourceWorkCount121:s.used.sources));++visit) {
    const auto i=projection?projection->SourceOrder()[visit]:(filtered121?s.sourceWork121[visit]:visit);
    const auto &source = s.sources[i];
    if (!renderModelManager->OwnsModel(source.native))
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained native model is no longer manager-owned");
    const auto key = provider.ModelKey(source.native);
    if (!key.Valid() || key.asset != source.key.asset)
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained native model lifetime was lost or replaced");
    if (!provider.ModelReady(source.native))
      return Error(AdmissionCode::SourceRevisionUnready, stamp, "Retained native model is not complete");
    if (!(key == source.key))return note(NativeRetainedDependencyChangeKind::SourceRevision,i,source.native->Name());
    const auto *model = source.native;
    const auto *nativeStatic = dynamic_cast<const idRenderModelStatic *>(model);
    if (model->IsDefaultModel() || (!source.skin && model->IsDynamicModel() != DM_STATIC) ||
        source.skin!=NativeMd5Model(model))
      return Error(AdmissionCode::UnsupportedGeometry, stamp, "Retained native model no longer has complete static or MD5 bind geometry");
    if (NativeSurfaceCount(model) != source.surfaces || model->IsStaticWorldModel() != source.staticArea ||
        (nativeStatic && nativeStatic->IsCompletedCleanEmptyStaticArea()) != source.emptyArea ||
        idStr::Cmp(model->Name(), s.names.get() + source.name))return note(NativeRetainedDependencyChangeKind::SourceStructure,i,model->Name());
    // Only the privately completed proc model closes base surface storage.
    // This certifies assignment/shape, never declaration/image contents below.
    const bool ownedBaseBindings=NativeOwnedInstanceReuseEnabled() && source.staticArea && !source.emptyArea &&
        typeid(*model)==typeid(idRenderModelStatic) && nativeStatic->IsCleanOwnedProcArea() &&
        nativeStatic->CompletedCleanSourceKey()==key;
    if(ownedBaseBindings) {
      if(activeNativeOwnedInstanceDiagnostic)activeNativeOwnedInstanceDiagnostic->dependencyBindingHits+=uint64_t(source.surfaces);
    } else {
    for (int ordinal = 0; ordinal < source.surfaces; ++ordinal) {
      const auto surface = NativeSurface(model, ordinal);
      if (!surface || !surface.Geometry())
        return Error(AdmissionCode::MissingGeometry, stamp, "Retained source surface is absent");
      if (surface.Shader() != s.bindings[source.binding + uint64_t(ordinal)])return note(NativeRetainedDependencyChangeKind::SurfaceBinding,i,model->Name(),uint32_t(ordinal));
    }
    }
  }
  constexpr bool useRequiredMaterialMask85=true;
  retained_detail::RequiredMaterialMask85 requiredMaterials;
  // The complete source loop (including virtual accessors) has finished.
  // Read only this attempt's owned selection arrays and private pointer index;
  // no future material is dereferenced or validated ahead of its original row.
  auto fillRequiredMaterials=[&](auto mark) {
    for(uint32_t visit=0;visit<SelectionVisitCount(selection);++visit) {
      const auto slot=SelectionVisitSlot(selection,visit);ObserveSelectionVisit(selection);
      CountNativeDependencyEntityVisit();const auto &owner=selection.owners[slot];
      if(!owner.included)continue;
      for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal) {
        if(owner.Omitted(ordinal))continue;
        const auto *pointer=owner.Effective(ordinal);
        const auto fact=retained_detail::RequiredMaterialMask85::FactOrdinal(s.materials,s.materialIndex,s.used.materials,pointer);
        if(fact!=UINT64_MAX)mark(fact);
      }
    }
  };
  for(uint64_t visit=0;visit<(projection?projection->keptMaterials:s.used.materials);++visit) {
    const auto i=projection?projection->MaterialOrder()[visit]:visit;
    const auto &fact = s.materials[i];
    // Ordinal bounds and non-parsing manager membership precede dereference.
    if (fact.index < 0 || fact.index >= declManager->GetNumDecls(DECL_MATERIAL) ||
        !DeclManagerOwnsMaterialAtIndex(fact.native, fact.index) ||
        declManager->DeclByIndex(DECL_MATERIAL, fact.index, false) != fact.native)
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained declaration is no longer manager-owned at its index");
    const auto &m = *fact.native;
    if (!m.CleanLifetimeIdentity() || m.CleanLifetimeIdentity() != fact.identity)
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained declaration lifetime was replaced");
    if (!m.CleanMutationComplete() || m.GetState() != DS_PARSED)
      return Error(AdmissionCode::SourceRevisionUnready, stamp, "Retained declaration mutation is incomplete or unparsed");
    // In this CURRENT bounded positive-stage constant case, inclusion has no
    // effect on the guarded checks: the zero-stage/variable-expression cases
    // cannot run, and valid-capacity PreflightTables returns after its already
    // proved current manager membership. This does not classify the material
    // as omitted; every current classification and raw fact check stays below.
    const bool inclusionIrrelevant=BoundedMaterial(m,config.assets.admission.maxRegisters) &&
        m.ConstantRegisters()!=nullptr && config.assets.admission.ValidNativeTableCapacity();
    if(!inclusionIrrelevant) {
      const bool includedMaterial=useRequiredMaterialMask85?
          requiredMaterials.Required(s.used.materials,i,[&] {return RequiredMaterial(selection,&m);},fillRequiredMaterials):
          RequiredMaterial(selection,&m);
      if(!BoundedMaterial(m,config.assets.admission.maxRegisters) &&
         !BoundedZeroStageClassifier(m,config.assets.admission.maxRegisters,config.corePreview,includedMaterial))
        return Error(AdmissionCode::SourceRevisionUnready,stamp,"Retained declaration structure exceeds bounded metadata");
      const bool constant=m.ConstantRegisters()!=nullptr;
      if (!constant && includedMaterial && !RetainedExpressionFamily(m,config.assets.admission.maxNativeTableSamples))
        return Error(AdmissionCode::UnsupportedMaterial, stamp, "Retained nonconstant material requires valid arithmetic or enabled bounded-table expressions without sound operations");
      if(config.assets.admission.maxNativeTableSamples && includedMaterial)
        if(auto status=NativeMaterialValueCapture::PreflightTables(stamp,{},&m,config.assets.admission))return status;
    }
    const bool zeroStageClassifier=m.GetNumStages()==0;
    const bool constant = m.ConstantRegisters() != nullptr;
    if (constant != fact.constant || zeroStageClassifier != fact.zeroStageClassifier)return note(NativeRetainedDependencyChangeKind::MaterialClassification,i,m.GetName());
    if (m.CleanMutationVersion() != fact.version)return note(NativeRetainedDependencyChangeKind::MaterialVersion,i,m.GetName());
    if (!SameEligibility(Eligibility(m), fact.eligibility) ||
        idStr::Cmp(m.GetName(), s.names.get() + fact.name))return note(NativeRetainedDependencyChangeKind::MaterialEligibility,i,m.GetName());
    if (m.GetNumStages()>0 && std::memcmp(s.stages.get() + fact.stage, m.GetStage(0), size_t(m.GetNumStages()) * sizeof(shaderStage_t)))
      return note(NativeRetainedDependencyChangeKind::MaterialStages,i,m.GetName());
    if (constant && m.GetNumRegisters()>0 && std::memcmp(s.registers.get() + fact.registers, m.ConstantRegisters(), size_t(m.GetNumRegisters()) * sizeof(float)))
      return note(NativeRetainedDependencyChangeKind::MaterialConstants,i,m.GetName());
  }
  for(uint64_t visit=0;visit<(projection?projection->keptImages:s.used.images);++visit) {
    const auto i=projection?projection->ImageOrder()[visit]:visit;
    const auto &fact = s.images[i];
    if (!OwnsImage(fact.native,fact.managerIndex))
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained native image is no longer manager-owned");
    const auto key = provider.ImageKey(fact.native);
    if (fact.revision.Valid() && (!key.Valid() || key.identity != fact.revision.identity))
      return Error(AdmissionCode::InvalidIdentity, stamp, "Retained image lifetime was lost or replaced");
    const bool ready = provider.ImageReady(fact.native);
    if (!fact.skyGpu && fact.ready && !ready)
      return Error(AdmissionCode::SourceRevisionUnready, stamp, "Retained image CPU content is unavailable");
    if (!fact.skyGpu && (!(key == fact.revision) || ready != fact.ready))return note(NativeRetainedDependencyChangeKind::ImageRevision,i,fact.native->GetName());
    const auto &image = *fact.native;
    const auto sampler = image.EffectiveSamplerDesc(float(cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering")));
    const auto &opts = image.GetOpts();
    if (image.GetUsage() != fact.usage || image.GetDeclaredFilter() != fact.filter ||
        image.GetDeclaredRepeat() != fact.repeat || image.IsDefaulted() != fact.defaulted ||
        idStr::Cmp(image.GetName(), s.names.get() + fact.name) ||
        !SameOpts(opts, fact.opts) || !SameSampler(sampler, fact.sampler))
      return note(NativeRetainedDependencyChangeKind::ImageSettings,i,image.GetName());
  }
  return {};
}
} // namespace renderer_clean
