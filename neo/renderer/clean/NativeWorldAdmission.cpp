// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "NativeWorldAdmission.h"
#include "ConnectedStaticRenderer.h"
#include "NativeWarmReferenceReservation.h"
#include "NativeGameFrontend.h"
#include "NativeOwnedAllocationPlans.h"
#include "../Model_local.h"
#include "../RenderCommon.h"
#include "NativeAssetServices.h"
#include "NativeSourceProvider.h"
#include "StaticDiagnosticSelection.h"
#include "NativeBoundaryObserver.h"
#include "NativeEntityLifecycleObserver.h"
#include "NativeCohortShadow.h"
#include <algorithm>
#include <new>
namespace renderer_clean {
// Full per-field native check for the narrow opt-in geometry cohort. Never
// trusts a prior NativeValidation receipt or stores native pointers. Checks
// are made under the same joined serial lease as the current binding.
enum class CohortCompare { Match, NativeBoundMismatch, PrivateMismatch };
static CohortCompare CohortGeometryMatches(const idRenderModel *model,
    const native_frontend::Geometry &bound,const native_frontend::Geometry *canonical,
    NativeCohortGeometryProfile &profile) {
  const auto start=std::chrono::steady_clock::now();++profile.comparisons;
  struct Timer {NativeCohortGeometryProfile &p;std::chrono::steady_clock::time_point start;
    ~Timer(){p.comparisonNs+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());}} timer{profile,start};
  bool privateMismatch=false;
  const int surfaces=NativeSurfaceCount(model);
  if(surfaces<=0 || bound.skinJointCount || !bound.skinInfluences.empty() ||
     !bound.completedDrawVertexBytes.empty() || bound.surfaces.size()!=size_t(surfaces))return CohortCompare::NativeBoundMismatch;
  if(canonical && (canonical->skinJointCount || !canonical->skinInfluences.empty() ||
      !canonical->completedDrawVertexBytes.empty() || canonical->surfaces.size()!=bound.surfaces.size() ||
      canonical->vertices.size()!=bound.vertices.size() || canonical->indices.size()!=bound.indices.size())) {
    privateMismatch=true;canonical=nullptr;
  }
  uint64_t vertex=0,index=0;
  auto same=[](float a,float b){return std::memcmp(&a,&b,sizeof(float))==0;};
  for(int ordinal=0;ordinal<surfaces;++ordinal) {
    const auto surface=NativeSurface(model,ordinal);
    if(!surface || !surface.Geometry())return CohortCompare::NativeBoundMismatch;
    const auto tri=surface.Geometry();
    const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
    const auto *triVertices=tri.Vertices();
    const auto *triIndices=tri.Indices();

    if(triVertexCount<=0 || triIndexCount<=0 || triIndexCount%3 || !triVertices || !triIndices ||
       vertex>UINT32_MAX-uint64_t(triVertexCount) || index>UINT32_MAX-uint64_t(triIndexCount) ||
       vertex+uint64_t(triVertexCount)>bound.vertices.size() || index+uint64_t(triIndexCount)>bound.indices.size())return CohortCompare::NativeBoundMismatch;
    const auto &range=bound.surfaces[size_t(ordinal)];++profile.comparisonRanges;
    if(range.ordinal!=uint32_t(ordinal) || range.firstVertex!=vertex || range.vertexCount!=uint32_t(triVertexCount) ||
       range.firstIndex!=index || range.indexCount!=uint32_t(triIndexCount))return CohortCompare::NativeBoundMismatch;
    if(canonical) {const auto &r=canonical->surfaces[size_t(ordinal)];
      if(r.ordinal!=range.ordinal || r.firstVertex!=range.firstVertex || r.vertexCount!=range.vertexCount ||
         r.firstIndex!=range.firstIndex || r.indexCount!=range.indexCount)privateMismatch=true;}
    for(int n=0;n<triVertexCount;++n) {
      const auto &v=triVertices[n];const auto &b=bound.vertices[size_t(vertex)+n];
      const auto *c=canonical?&canonical->vertices[size_t(vertex)+n]:nullptr;
      const idVec3 vectors[]={v.xyz,v.GetNormal(),v.GetTangent(),v.GetBiTangent()};
      const float *fields[]={b.position,b.normal,b.tangent,b.bitangent};
      const float *other[]={c?c->position:nullptr,c?c->normal:nullptr,c?c->tangent:nullptr,c?c->bitangent:nullptr};
      ++profile.comparisonVertices;
      for(unsigned field=0;field<4;++field)for(unsigned k=0;k<3;++k) {
        const float x=vectors[field][k];
        if(!std::isfinite(x) || std::abs(x)>65504 || !same(x,fields[field][k]))return CohortCompare::NativeBoundMismatch;
        if(c && !same(x,other[field][k]))privateMismatch=true;
      }
      const auto uv=v.GetTexCoord();const auto sign=v.GetBiTangentSign();
      if(!std::isfinite(uv.x) || !std::isfinite(uv.y) || std::abs(uv.x)>65504 || std::abs(uv.y)>65504 ||
         !same(uv.x,b.uv[0]) || !same(uv.y,b.uv[1]) || !same(sign,b.sign))return CohortCompare::NativeBoundMismatch;
      if(c && (!same(uv.x,c->uv[0]) || !same(uv.y,c->uv[1]) || !same(sign,c->sign)))privateMismatch=true;
      const auto normal=v.GetNormal(),tangent=v.GetTangent();const auto expected=normal.Cross(tangent)*sign;
      const auto actual=v.GetBiTangent();
      if(std::abs(normal.LengthSqr()-1)>=1e-3f || std::abs(tangent.LengthSqr()-1)>=1e-3f ||
         (sign!=1 && sign!=-1) || std::abs(expected.x-actual.x)>=1e-5f ||
         std::abs(expected.y-actual.y)>=1e-5f || std::abs(expected.z-actual.z)>=1e-5f)return CohortCompare::NativeBoundMismatch;
    }
    for(int n=0;n<triIndexCount;++n) {
      ++profile.comparisonIndices;const uint64_t local=triIndices[n];
      if(local>=uint64_t(triVertexCount) || bound.indices[size_t(index)+n]!=vertex+local)return CohortCompare::NativeBoundMismatch;
      if(canonical && canonical->indices[size_t(index)+n]!=vertex+local)privateMismatch=true;
    }
    vertex+=triVertexCount;index+=triIndexCount;
  }
  if(vertex!=bound.vertices.size() || index!=bound.indices.size())return CohortCompare::NativeBoundMismatch;
  return privateMismatch?CohortCompare::PrivateMismatch:CohortCompare::Match;
}
// Dedicated retained MD5 comparison, deliberately outside the strict static
// CohortGeometryMatches/private-shadow contract. CopyGeometry in NativeAdmission
// is authoritative: all native bind surfaces, the decoded idDrawVert fields,
// color joint bytes and exactly color2[k]/255.f. It does not produce diagnostic
// completedDrawVertexBytes. This only reads the already-proven live native
// source; current palettes/inverse-bind composition are not cached or evaluated.
static bool RetainedMd5GeometryMatches(const idRenderModel *model,
    const native_frontend::Geometry &bound,uint64_t &vertices,uint64_t &indices) {
  const auto *tracked=static_cast<const idRenderModelStatic *>(model);
  const int joints=model->NumJoints(),surfaces=NativeSurfaceCount(model);
  if(model->IsDefaultModel() || model->IsStaticWorldModel() ||
     model->IsDynamicModel()!=DM_CACHED || !tracked->CompletedCleanSourceKey().Valid() ||
     joints<=0 || surfaces<=0 || bound.skinJointCount!=uint32_t(joints) ||
     bound.skinInfluences.size()!=bound.vertices.size() ||
     !bound.completedDrawVertexBytes.empty() || bound.surfaces.size()!=size_t(surfaces))return false;
  uint64_t vertex=0,index=0;
  auto same=[](float a,float b){return !std::memcmp(&a,&b,sizeof(float));};
  for(int ordinal=0;ordinal<surfaces;++ordinal) {
    const auto surface=NativeSurface(model,ordinal);
    if(!surface || !surface.Geometry())return false;
    const auto tri=surface.Geometry();
    const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
    const auto *triVertices=tri.Vertices();
    const auto *triIndices=tri.Indices();

    if(triVertexCount<=0 || triIndexCount<=0 || triIndexCount%3 || !triVertices || !triIndices ||
       vertex>UINT32_MAX-uint64_t(triVertexCount) || index>UINT32_MAX-uint64_t(triIndexCount) ||
       vertex+uint64_t(triVertexCount)>bound.vertices.size() || index+uint64_t(triIndexCount)>bound.indices.size())return false;
    const auto &range=bound.surfaces[size_t(ordinal)];
    if(range.ordinal!=uint32_t(ordinal) || range.firstVertex!=vertex || range.vertexCount!=uint32_t(triVertexCount) ||
       range.firstIndex!=index || range.indexCount!=uint32_t(triIndexCount))return false;
    for(int n=0;n<triVertexCount;++n) {
      ++vertices;
      const auto &v=triVertices[n];const auto &b=bound.vertices[size_t(vertex)+n];
      const auto &influence=bound.skinInfluences[size_t(vertex)+n];
      const idVec3 vectors[]={v.xyz,v.GetNormal(),v.GetTangent(),v.GetBiTangent()};
      const float *fields[]={b.position,b.normal,b.tangent,b.bitangent};
      for(unsigned field=0;field<4;++field)for(unsigned k=0;k<3;++k) {
        const float x=vectors[field][k];
        if(!std::isfinite(x) || std::abs(x)>65504 || !same(x,fields[field][k]))return false;
      }
      const auto uv=v.GetTexCoord();const auto sign=v.GetBiTangentSign();
      if(!std::isfinite(uv.x) || !std::isfinite(uv.y) || std::abs(uv.x)>65504 || std::abs(uv.y)>65504 ||
         !same(uv.x,b.uv[0]) || !same(uv.y,b.uv[1]) || !same(sign,b.sign))return false;
      const auto normal=v.GetNormal(),tangent=v.GetTangent();const auto expected=normal.Cross(tangent)*sign;
      const auto actual=v.GetBiTangent();
      if(std::abs(normal.LengthSqr()-1)>=1e-3f || std::abs(tangent.LengthSqr()-1)>=1e-3f ||
         (sign!=1 && sign!=-1) || std::abs(expected.x-actual.x)>=1e-5f ||
         std::abs(expected.y-actual.y)>=1e-5f || std::abs(expected.z-actual.z)>=1e-5f)return false;
      unsigned total=0;
      for(unsigned k=0;k<4;++k) {
        total+=v.color2[k];
        if((v.color2[k] && v.color[k]>=joints) || influence.joints[k]!=uint32_t(v.color[k]) ||
           !same(influence.weights[k],v.color2[k]/255.f))return false;
      }
      if(total!=255)return false;
    }
    for(int n=0;n<triIndexCount;++n) {
      ++indices;const uint64_t local=triIndices[n];
      if(local>=uint64_t(triVertexCount) || bound.indices[size_t(index)+n]!=vertex+local)return false;
    }
    vertex+=triVertexCount;index+=triIndexCount;
  }
  return vertex==bound.vertices.size() && index==bound.indices.size();
}
bool NativeRetainedGeometryMatches(const idRenderModel *model,
    const native_frontend::Geometry &geometry,uint64_t &vertices,uint64_t &indices) {
  if(NativeMd5Model(model))return RetainedMd5GeometryMatches(model,geometry,vertices,indices);
  NativeCohortGeometryProfile profile;
  const bool matches=CohortGeometryMatches(model,geometry,nullptr,profile)==CohortCompare::Match;
  vertices+=profile.comparisonVertices;indices+=profile.comparisonIndices;
  return matches;
}
bool NativeLightSuppressedForView(const renderLight_s &light,int viewId) {
  return (light.suppressLightInViewID && light.suppressLightInViewID==viewId) ||
      (light.allowLightInViewID && light.allowLightInViewID!=viewId);
}
bool NativeChangeJournal::SparseDirectoryAvailable(const idRenderWorldLocal &world) const noexcept {
  if(Status()!=NativeJournalStatus::Ready || !sparseDirectoryTrusted_)return false;
  // The old complete census remains available. Later hooks cannot silently
  // repair a missed structural event; only a fresh complete seed can bind.
  return SparseDirectoryMatches(&world,world.cleanMembership,world.CleanEntityDirectoryRevision(),world.CleanAreaDirectoryOwned());
}
uint64_t NativeWriterFields120(const renderEntity_s &current,const renderEntity_s &old) noexcept {
  uint64_t fields=0;renderEntity_t remainder;
  std::memcpy(&remainder,&current,sizeof(remainder));
#define WRITER_FIELD120(member,domain) \
  if(std::memcmp(&current.member,&old.member,sizeof(current.member)))fields|=uint64_t(1)<<size_t(NativeEntityDomain::domain); \
  std::memcpy(&remainder.member,&old.member,sizeof(remainder.member))
  WRITER_FIELD120(hModel,SourceBinding);WRITER_FIELD120(entityNum,Membership);WRITER_FIELD120(bodyId,Membership);
  WRITER_FIELD120(bounds,TransformBounds);WRITER_FIELD120(origin,TransformBounds);WRITER_FIELD120(axis,TransformBounds);
  WRITER_FIELD120(customShader,MaterialBinding);WRITER_FIELD120(referenceShader,MaterialBinding);WRITER_FIELD120(customSkin,MaterialBinding);
  WRITER_FIELD120(referenceSound,MaterialInputs);WRITER_FIELD120(shaderParms,MaterialInputs);WRITER_FIELD120(timeGroup,MaterialInputs);
  WRITER_FIELD120(callback,PoseInputs);WRITER_FIELD120(callbackData,PoseInputs);WRITER_FIELD120(joints,PoseInputs);WRITER_FIELD120(numJoints,PoseInputs);
  WRITER_FIELD120(gui,AuxiliaryRequirements);WRITER_FIELD120(remoteRenderView,AuxiliaryRequirements);
  WRITER_FIELD120(suppressSurfaceInViewID,ViewPolicy);WRITER_FIELD120(suppressShadowInViewID,ViewPolicy);
  WRITER_FIELD120(suppressShadowInLightID,ViewPolicy);WRITER_FIELD120(allowSurfaceInViewID,ViewPolicy);
  WRITER_FIELD120(modelDepthHack,ViewPolicy);WRITER_FIELD120(weaponDepthHack,ViewPolicy);WRITER_FIELD120(xrayIndex,ViewPolicy);
  WRITER_FIELD120(noSelfShadow,ViewPolicy);WRITER_FIELD120(noShadow,ViewPolicy);WRITER_FIELD120(noDynamicInteractions,ViewPolicy);
  WRITER_FIELD120(noOverlays,AuxiliaryRequirements);WRITER_FIELD120(skipMotionBlur,ViewPolicy);WRITER_FIELD120(forceUpdate,PoseInputs);
#undef WRITER_FIELD120
  return std::memcmp(&remainder,&old,sizeof(old))?UINT64_MAX:fields;
}
AdmissionError NativeWorldMembership::EnableWriterInbox121(uint64_t budget) {
  if(auto e=EnableWriterPublications120())return e;
  if(writerInbox121_)return writerInbox121_->Valid()?AdmissionError{}:AdmissionError{AdmissionCode::InvalidIdentity,{}, {},0,0,"Writer inbox is revoked","Activate a new native owner"};
  const auto bytes=NativeWriterInbox121::RequiredBytes(uint32_t(live_.size()),uint32_t(sources_->models_.size()));
  if(journal_->MetadataBytes()>budget || bytes>budget-journal_->MetadataBytes())
    return {AdmissionCode::CapacityExceeded,{}, {},bytes,budget,"Writer inbox exceeds unchanged journal metadata budget","Supply an already sufficient metadata scope"};
  try {
    auto inbox=std::make_shared<NativeWriterInbox121>(uint32_t(live_.size()),uint32_t(sources_->models_.size()));
    for(uint32_t slot=0;slot<live_.size();++slot)if(registry_.Contains(live_[slot])) {
      // Private joined-owner metadata attachment only. No native parameter or
      // directory alias is returned or certified by this cast.
      auto *def=const_cast<idRenderEntityLocal*>(world_->ReadCleanEntityDef(int(slot)));if(!def)return {AdmissionCode::InvalidIdentity,{}, {},0,0,"Live writer incarnation lacks a native owner","Use a coherent directory"};
      def->cleanWriterSignal121.Attach(inbox,NativeWriterInboxDomain121::Entity,slot,live_[slot].generation);
    }
    sources_->AttachWriterInbox121(inbox);writerInbox121_=std::move(inbox);return {};
  }catch(const std::bad_alloc &){return {AdmissionCode::AllocationExhausted,{}, {},bytes,budget,"Writer inbox allocation failed","Retain the prior native owner"};}
}
AdmissionError NativeWorldMembership::MirrorWriterEntities121() {
  if(!NativeFrontendHasSerialOwner() || EntityMutationInProgress() || !writerInbox121_ || !writerInbox121_->Valid() || !journal_ || journal_->Status()!=NativeJournalStatus::Ready)
    return {AdmissionCode::InvalidIdentity,{}, {},0,0,"Writer handoff needs a healthy joined inbox/journal","Retain pending work and activate a coherent owner"};
  auto &inbox=*writerInbox121_;const auto domain=NativeWriterInboxDomain121::Entity;
  for(uint32_t slot=inbox.Next(domain,0);slot<inbox.Capacity(domain);slot=inbox.Next(domain,slot+1)) {
    NativeWriterInbox121::Event event;if(!inbox.Peek(domain,slot,event))return {AdmissionCode::StaleCurrentRoot,{}, {},0,0,"Writer event changed during handoff","Retry after joining producers"};
    if(!inbox.Mirrored(event)) {
      const auto &cell=journal_->cells_[slot];
      if(event.recordedVersion>event.acknowledged && cell.touchedIndex==UINT32_MAX)
        return {AdmissionCode::InvalidIdentity,{}, {},event.recordedVersion,event.acknowledged,"Native writer event has a gap in pending journal history","Retain the prior CPU root and activate a coherent writer"};
      const auto handle=Identity(slot);
      if(handle.generation && handle.generation==event.incarnation && event.aliasVersion>event.acknowledged)journal_->Record(handle,true,false);
      inbox.MarkMirrored(event); // This is NOT CPU ack: pending survives failure.
    }
  }
  return {};
}
AdmissionError NativeWorldMembership::EnableWriterPublications120() {
  if(!NativeFrontendHasSerialOwner() || !world_ || EntityMutationInProgress() ||
      !journal_ || journal_->Status()!=NativeJournalStatus::Ready)
    return {AdmissionCode::InvalidRoot,{}, {},0,0,"Writer publication needs an attached ready journal and joined native lease","Enable only at a cold stable native boundary"};
  if(!sources_)return {AdmissionCode::InvalidRoot,{}, {},0,0,"Writer publication needs the existing source provider","Attach native assets first"};
  writerPublications120_=true;sources_->EnableWriterPublications120();return {};
}
NativeEntityPublication120 NativeWorldMembership::CopyEntityPublication120(uint32_t slot,renderEntity_s &inputs) const {
  NativeEntityPublication120 out;inputs={};
  if(!writerPublications120_ || !NativeFrontendHasSerialOwner() || EntityMutationInProgress() || !world_ || !journal_)return out;
  const auto handle=Identity(slot);NativeChangeRecord record;
  if(!journal_->ReadPublication120(handle,record))return out;
  const auto *def=world_->ReadCleanEntityDef(int(slot));
  if(!def || def->world!=world_ || def->index!=int(slot))return out;
  out.handle=handle;out.journalIdentity=record.journalIdentity;out.eventSerial=record.eventSerial;
  out.inputRevision=def->CleanAreaInputRevision();
  inputs=def->ReadCleanParms();
  if(def->HasCleanWritableParmsAlias120()){out.route=NativeWriterRoute120::CheckedAlias;return out;}
  const auto *model=dynamic_cast<const idRenderModelStatic*>(inputs.hModel);
  const bool supported=out.inputRevision && model && typeid(*model)==typeid(idRenderModelStatic) &&
      !inputs.callback && !inputs.callbackData && !inputs.joints && !inputs.numJoints &&
      !inputs.gui[0] && !inputs.gui[1] && !inputs.gui[2] && !inputs.remoteRenderView &&
      !inputs.referenceSound && !inputs.referenceShader && !def->decals && !def->overlays &&
      (inputs.xrayIndex==0 || inputs.xrayIndex==1);
  out.route=supported?NativeWriterRoute120::Published:NativeWriterRoute120::Unsupported;
  return out;
}
void NativeWorldMembership::WriterAlias120(uint32_t slot) noexcept {
  if(!NativeFrontendHasSerialOwner())return;
  if(writerInbox121_)return; // Atomic signal on the entity owns this observation.
  if(!NativeFrontendHasSerialOwner() || !writerPublications120_ || slot>=live_.size() || !registry_.Contains(live_[slot]))return;
  NativeEntityMutationScope scope(this);
  NativeEntityChanged(slot,false,false,UINT64_MAX);
}
void NativeWorldMembership::AuxiliaryWriter120(uint32_t slot) noexcept {
  if(!NativeFrontendHasSerialOwner() || !writerPublications120_ || slot>=live_.size() || !registry_.Contains(live_[slot]))return;
  NativeEntityMutationScope scope(this);
  NativeEntityChanged(slot,false,false,uint64_t(1)<<size_t(NativeEntityDomain::AuxiliaryRequirements));
}
NativeWorldMembership::NativeWorldMembership(uint32_t capacity)
    : registry_(capacity), lightRegistry_(capacity), live_(capacity),
      liveLights_(capacity), lightRevisions_(capacity),
      gameLightLinks_(capacity) {}
NativeEntityMutationScope::NativeEntityMutationScope(NativeWorldMembership *membership) noexcept
    : membership_(membership) {
  if (!membership_) return;
  next_ = membership_->entityMutationHead_;
  if (next_) next_->previous_ = this;
  membership_->entityMutationHead_ = this;
  if (membership_->entityMutationDepth_ == UINT32_MAX) {
    membership_->exhausted_ = true;
    if (membership_->journal_)
      membership_->journal_->Poison(NativeJournalStatus::VersionExhausted);
  } else ++membership_->entityMutationDepth_;
  if (membership_->journal_) membership_->journal_->BeginMutation();
}
NativeEntityMutationScope::~NativeEntityMutationScope() noexcept {
  if (!membership_) return; // A callback may have destroyed/revoked this owner.
  if (membership_->journal_) membership_->journal_->EndMutation();
  if (!membership_->entityMutationDepth_) membership_->exhausted_ = true;
  else --membership_->entityMutationDepth_;
  if (previous_) previous_->next_ = next_;
  else membership_->entityMutationHead_ = next_;
  if (next_) next_->previous_ = previous_;
}
void NativeWorldMembership::RevokeEntityMutationScopes() noexcept {
  while (entityMutationHead_) {
    auto *scope = entityMutationHead_;
    entityMutationHead_ = scope->next_;
    scope->membership_ = nullptr;
    scope->previous_ = scope->next_ = nullptr;
  }
  entityMutationDepth_ = 0;
}
NativeWorldMembership::~NativeWorldMembership() {
  if (journal_) journal_->Revoke();
  RevokeEntityMutationScopes();
  if (world_ && world_->cleanMembership == this) {
    if(auto *observer=activeNativeEntityLifecycleObserver)observer->Detach(epoch_);
    world_->cleanMembership = nullptr;
  }
}
AdmissionError NativeWorldMembership::EnableJournal(uint64_t budget) {
  auto fail = [&](AdmissionCode code, const char *reason, uint64_t required = 0) {
    return AdmissionError{code, CurrentStamp(0), {}, required, budget, reason,
      "Enable passive journal under a joined stable foreground lease with complete metadata capacity"};
  };
  if (!idLib::IsMainThread() || !NativeFrontendSerialIdentity() || EntityMutationInProgress())
    return fail(AdmissionCode::InvalidRoot, "Native entity mutation is incomplete or no joined foreground lease is active");
  if (journal_ || !world_ || world_->cleanMembership != this || !epoch_ || exhausted_)
    return fail(AdmissionCode::InvalidRoot, "No healthy attached world or journal already enabled");
  if (journalReseedPoisoned_)
    return fail(AdmissionCode::InvalidRoot, "Poisoned journal observation requires a fresh world epoch before reseeding");
  if (!retiredJournal_.expired())
    return fail(AdmissionCode::CapacityExhausted, "A retained revoked journal still owns the bounded metadata allocation");
  retiredJournal_.reset();
  if (live_.size() > UINT32_MAX)
    return fail(AdmissionCode::ByteOverflow, "Journal slot extent is not representable");
  const auto capacity = uint32_t(live_.size());
  const auto required = NativeChangeJournal::RequiredMetadataBytes(capacity);
  // Capacity validation precedes every journal allocation, including owner.
  if (!required || budget < required)
    return fail(AdmissionCode::CapacityExceeded, "Complete journal metadata exceeds explicit budget", required);
  const auto directoryRevision=world_->CleanEntityDirectoryRevision();
  for (int slot = 0; slot < world_->CleanEntityDefCount(); ++slot) {
    const auto *entity = world_->ReadCleanEntityDef(slot);
    if (entity && (uint64_t(slot) >= live_.size() || entity->world != world_ || entity->index != slot))
      return fail(AdmissionCode::InvalidIdentity, "Native entity membership cannot seed a complete journal");
  }
  for (size_t slot = 0; slot < live_.size(); ++slot) {
    const bool nativeLive = slot < size_t(world_->CleanEntityDefCount()) && world_->ReadCleanEntityDef(int(slot));
    const bool registered = registry_.Contains(live_[slot]);
    if (nativeLive != registered || (registered && live_[slot].slot != slot))
      return fail(AdmissionCode::InvalidIdentity, "Native and registered membership disagree at journal enablement");
  }
  try {
    auto candidate = NativeChangeJournal::Create(capacity, epoch_, budget);
    if (!candidate)
      return fail(AdmissionCode::CapacityExhausted, "Journal metadata or observation identity namespace is unavailable", required);
    for (const auto handle : live_)
      if (registry_.Contains(handle)) candidate->Record(handle, true, true);
    if (candidate->Status() != NativeJournalStatus::Ready)
      return fail(AdmissionCode::InvalidIdentity, "Complete journal seed was rejected");
    if(directoryRevision && directoryRevision==world_->CleanEntityDirectoryRevision() &&
       world_->CleanAreaDirectoryOwned() && world_->cleanMembership==this)
      candidate->BindSparseDirectory(*world_,this,directoryRevision);
    journal_ = std::move(candidate);
    return {};
  } catch (const std::bad_alloc &) {
    return fail(AdmissionCode::AllocationExhausted, "Journal metadata allocation is unavailable", required);
  }
}
AdmissionError NativeWorldMembership::DisableJournal() {
  if (!idLib::IsMainThread() || !NativeFrontendSerialIdentity() || EntityMutationInProgress())
    return {AdmissionCode::InvalidRoot, CurrentStamp(0), {}, 0, 0,
      "Native entity mutation is incomplete or no joined foreground lease is active",
      "Disable passive journal under a joined stable foreground lease"};
  if (journal_) {
    if (journal_->Status() != NativeJournalStatus::Ready) journalReseedPoisoned_ = true;
    journal_->Revoke();
    retiredJournal_ = journal_;
  }
  journal_.reset();
  return {};
}
AdmissionError NativeWorldMembership::AttachAssetServices(
    idRenderModelManager &models, idImageManager &images,
    const SupportedNativeSource *sources, uint64_t count,
    const NativeAssetBudgets &budgets) {
  if (assets_ || sources_)
    return {AdmissionCode::CapacityExhausted,
            CurrentStamp(0),
            {},
            0,
            0,
            "Native source attachment already exists",
            "Detach before attaching another source set"};
  try {
    auto adapter = std::make_unique<NativeAssetServices>(*this, models, images);
    auto status = adapter->Attach(sources, count, budgets);
    if (status)
      return status;
    assets_ = std::move(adapter);
    return {};
  } catch (const std::bad_alloc &) {
    return {AdmissionCode::AllocationExhausted,
            {},
            {},
            0,
            0,
            "Asset adapter allocation unavailable",
            "Provide explicit capacity"};
  }
}
void NativeWorldMembership::DetachAssetServices() { assets_.reset(); }
AdmissionError NativeWorldMembership::CaptureAssets(
    uint64_t root, const renderView_s &view,
    NativeAssetCaptureCapacity capacity,
    std::shared_ptr<const OwnedNativeRoot> &out,
    const NativeGameLightSet *gameLights, const NativePortalRequest *portal) {
  out.reset();
  if (EntityMutationInProgress())
    return {AdmissionCode::InvalidRoot, CurrentStamp(root), {}, 0, 0,
      "Native entity mutation is incomplete", "Capture after the native mutation completes"};
  if (assets_)
    return assets_->Capture(root, view, capacity, out, gameLights, portal);
  return {AdmissionCode::SourceRevisionUnready,
          CurrentStamp(root),
          {},
          0,
          0,
          "No attached native source services",
          "Attach the explicit supported source set"};
}
AdmissionError NativeWorldMembership::EnableSourceProvider(uint32_t models,
                                                           uint32_t images) {
  if (sources_ || !models)
    return {AdmissionCode::CapacityUnconfigured,
            {},
            {},
            models,
            images,
            "Explicit unused native source capacities required",
            "Configure once before tracked loads"};
  try {
    sources_ = std::make_unique<NativeSourceProvider>(models, images);
    return {};
  } catch (const std::bad_alloc &) {
    return {AdmissionCode::AllocationExhausted,
            {},
            {},
            0,
            0,
            "Native source slots unavailable",
            "Provide capacity"};
  }
}
void NativeWorldMembership::Changed() {
  if (revision_ == UINT64_MAX) {
    exhausted_ = true;
    if (journal_) journal_->Poison(NativeJournalStatus::VersionExhausted);
  } else
    ++revision_;
}
RootStamp NativeWorldMembership::CurrentStamp(uint64_t root) const {
  return {epoch_, config_, history_, root, revision_};
}
InstanceHandle NativeWorldMembership::Identity(uint32_t slot) const {
  return slot < live_.size() && registry_.Contains(live_[slot])
             ? live_[slot]
             : InstanceHandle{};
}
InstanceHandle NativeWorldMembership::LightIdentity(uint32_t slot) const {
  return slot < liveLights_.size() && lightRegistry_.Contains(liveLights_[slot])
             ? liveLights_[slot]
             : InstanceHandle{};
}
void NativeWorldMembership::NativeLightChanged(uint32_t slot, bool created) {
  Changed();
  if (slot >= liveLights_.size()) {
    exhausted_ = true;
    return;
  }
  if (created)
    liveLights_[slot] = lightRegistry_.Add(slot);
  // An external update invalidates the certificate but cannot turn a known
  // game-owned slot into an authorized unlinked light. Real owner presentation
  // immediately recertifies it. A genuinely new incarnation starts unlinked.
  if (created)
    gameLightLinks_[slot] = {};
  else
    gameLightLinks_[slot].light = {};
  if (!lightRegistry_.Contains(liveLights_[slot]) ||
      lightRevisions_[slot] == UINT64_MAX) {
    exhausted_ = true;
    return;
  }
  ++lightRevisions_[slot];
}
void NativeWorldMembership::NativeLightFreed(uint32_t slot) {
  Changed();
  if (slot >= liveLights_.size() || !lightRegistry_.Remove(liveLights_[slot])) {
    exhausted_ = true;
    return;
  }
  liveLights_[slot] = {};
  gameLightLinks_[slot] = {};
}
AdmissionError
NativeWorldMembership::AttachEmptyWorld(idRenderWorldLocal &world,
                                        uint64_t epoch, uint64_t config,
                                        uint64_t history) {
  return AttachWorld(world, epoch, config, history, false);
}
AdmissionError
NativeWorldMembership::AttachLoadedWorld(idRenderWorldLocal &world,
                                         uint64_t epoch, uint64_t config,
                                         uint64_t history) {
  return AttachWorld(world, epoch, config, history, true);
}
AdmissionError NativeWorldMembership::AttachWorld(idRenderWorldLocal &world,
                                                  uint64_t epoch,
                                                  uint64_t config,
                                                  uint64_t history, bool loaded,
                                                  bool seedGameLights) {
  auto fail = [&](AdmissionCode c, const char *why) {
    return AdmissionError{
        c,
        {epoch, config, history, 0, 0},
        {},
        0,
        0,
        why,
        "Initialize the complete native world and supply a new explicit epoch"};
  };
  if (EntityMutationInProgress() || world_ || world.cleanMembership || !epoch || !config || !history ||
      live_.empty())
    return fail(AdmissionCode::InvalidRoot,
                "Invalid native world attachment or capacity");
  if ((!loaded && (!world.mapName.IsEmpty() || world.numPortalAreas != 1 ||
                   world.localModels.Num() != 0)) ||
      (loaded && (world.mapName.IsEmpty() || world.numPortalAreas < 1 ||
                  world.localModels.Num() < 1)))
    return fail(
        AdmissionCode::IncompleteScene,
        "Native world does not match its explicit loaded/empty attachment");
  for (int slot = 0; slot < world.CleanEntityDefCount(); ++slot)
    if (const auto *e = world.ReadCleanEntityDef(slot)) {
      if (!loaded)
        return fail(AdmissionCode::IncompleteScene,
                    "Attach before the first native entity addition");
      if (uint64_t(slot) >= live_.size())
        return fail(AdmissionCode::CapacityExhausted,
                    "Complete loaded-world slots exceed explicit capacity");
      if (e->world != &world || e->index != slot)
        return fail(AdmissionCode::InvalidIdentity,
                    "Loaded-world entity ownership is inconsistent");
    }
  for (int slot = 0; slot < world.lightDefs.Num(); ++slot)
    if (const auto *l = world.lightDefs[slot]) {
      if (seedGameLights && uint64_t(slot) < liveLights_.size() &&
          l->world == &world && l->index == slot)
        continue;
      return fail(AdmissionCode::UnsupportedEntity,
                  "Required native light is unsupported");
    }
  // Registration and capture must apply the same explicit diagnostic selection.
  // Normal full-scene admission still rejects these unrepresented requirements.
  for (auto *p : world.envprobeDefs)
    if (p && !filteredStaticDiagnostic_)
      return fail(AdmissionCode::UnsupportedEntity,
                  "Required native environment probe is unsupported");
  for (int area = 0; area < world.numPortalAreas; ++area)
    if (world.portalAreas[area].lightGrid.irradianceImage &&
        !filteredStaticDiagnostic_)
      return fail(AdmissionCode::UnsupportedEntity,
                  "Required baked native world lighting is unsupported");
  if (!registry_.BeginWorld(epoch) || !lightRegistry_.BeginWorld(epoch))
    return fail(AdmissionCode::InvalidRoot,
                "World epoch must increase; never alias old identities");
  std::fill(live_.begin(), live_.end(), InstanceHandle{});
  std::fill(liveLights_.begin(), liveLights_.end(), InstanceHandle{});
  std::fill(lightRevisions_.begin(), lightRevisions_.end(), 0);
  std::fill(gameLightLinks_.begin(), gameLightLinks_.end(),
            NativeGameLightOwner{});
  world_ = &world;
  world.cleanMembership = this;
  epoch_ = epoch;
  config_ = config;
  history_ = history;
  revision_ = 1;
  exhausted_ = false;
  journalReseedPoisoned_ = false;
  loadedWorld_ = loaded;
  requireGameOwners_ = false;
  if(auto *observer=activeNativeEntityLifecycleObserver)observer->Attach(epoch_);
  if (loaded)
    for (int slot = 0; slot < world.CleanEntityDefCount(); ++slot)
      if (world.ReadCleanEntityDef(slot))
        NativeEntityChanged(slot, true, true);
  world.BindCleanAreaMaterialInputs(*this);
  if (seedGameLights)
    for (int slot = 0; slot < world.lightDefs.Num(); ++slot)
      if (world.lightDefs[slot])
        NativeLightChanged(slot, true);
  return {};
}
void NativeWorldMembership::NativeEntityChanged(uint32_t slot, bool created, bool seed, uint64_t fields120) {
  Changed();
  if (slot >= live_.size()) {
    if (journal_) journal_->Poison(NativeJournalStatus::OutOfRange);
    if(auto *observer=activeNativeEntityLifecycleObserver)observer->Invalid();
    exhausted_ = true;
    return;
  }
  if (created) {
    live_[slot] = registry_.Add(slot);
    if (!live_[slot].generation)
      exhausted_ = true;
  } else if (!registry_.Contains(live_[slot]))
    exhausted_ = true;
  if(created && writerInbox121_ && world_)if(auto *def=const_cast<idRenderEntityLocal*>(world_->ReadCleanEntityDef(int(slot))))
    def->cleanWriterSignal121.Attach(writerInbox121_,NativeWriterInboxDomain121::Entity,slot,live_[slot].generation);
  if (journal_) {
    if (!registry_.Contains(live_[slot])) journal_->Poison(NativeJournalStatus::InvalidIdentity);
    else journal_->Record(live_[slot], true, created, fields120);
    const auto *definition=world_?world_->ReadCleanEntityDef(int(slot)):nullptr;
    journal_->SyncSparseDirectory(world_,world_?world_->CleanEntityDirectoryRevision():0,
        world_ && world_->CleanAreaDirectoryOwned(),created,
        definition && definition->world==world_ && definition->index==int(slot));
  }
  if(writerInbox121_)writerInbox121_->Notify(NativeWriterInboxDomain121::Entity,slot,live_[slot].generation,true,WriterCall121::EntityChanged);
  if(auto *observer=activeNativeEntityLifecycleObserver) {
    if(!registry_.Contains(live_[slot]))observer->Invalid();
    else observer->Entity(seed?NativeEntityObservation::Seed:
        created?NativeEntityObservation::Add:NativeEntityObservation::Update,
        epoch_,slot,live_[slot].generation);
  }
}
void NativeWorldMembership::NativeEntityFreed(uint32_t slot) {
  Changed();
  if (slot >= live_.size()) {
    if (journal_) journal_->Poison(NativeJournalStatus::OutOfRange);
    if(auto *observer=activeNativeEntityLifecycleObserver)observer->Invalid();
    exhausted_ = true;
    return;
  }
  const auto removed=live_[slot];
  if (!registry_.Remove(removed)) {
    if (journal_) journal_->Poison(NativeJournalStatus::InvalidIdentity);
    if(auto *observer=activeNativeEntityLifecycleObserver)observer->Invalid();
    exhausted_ = true;
    return;
  }
  if (journal_) {
    journal_->Record(removed, false, false);
    journal_->SyncSparseDirectory(world_,world_?world_->CleanEntityDirectoryRevision():0,
        world_ && world_->CleanAreaDirectoryOwned(),true,
        world_ && !world_->ReadCleanEntityDef(int(slot)));
  }
  if(auto *observer=activeNativeEntityLifecycleObserver)
    observer->Entity(NativeEntityObservation::Free,epoch_,slot,removed.generation);
  if(writerInbox121_)writerInbox121_->Notify(NativeWriterInboxDomain121::Entity,slot,removed.generation,true,WriterCall121::EntityRemoved);
  live_[slot] = {};
}
void NativeWorldMembership::NativeWorldFreed() {
  if(writerInbox121_)writerInbox121_->Revoke();
  if (journal_) {
    if (journal_->Status() != NativeJournalStatus::Ready) journalReseedPoisoned_ = true;
    journal_->Revoke();
    retiredJournal_ = journal_;
  }
  journal_.reset();
  RevokeEntityMutationScopes();
  if (world_ && world_->cleanMembership == this) {
    if(auto *observer=activeNativeEntityLifecycleObserver)observer->Detach(epoch_);
    world_->cleanMembership = nullptr;
  }
  world_ = nullptr;
  epoch_ = 0;
  revision_ = 0;
  loadedWorld_ = false;
  requireGameOwners_ = false;
  std::fill(live_.begin(), live_.end(), InstanceHandle{});
  std::fill(liveLights_.begin(), liveLights_.end(), InstanceHandle{});
  std::fill(gameLightLinks_.begin(), gameLightLinks_.end(),
            NativeGameLightOwner{});
}
AdmissionError NativeWorldMembership::IndexLightOwners(RootStamp stamp,
    const NativeGameLightSet *gameLights,uint64_t scratchLimit,LightCapture &capture) const {
  auto fail = [&](AdmissionCode c,const char *why,const char *action,
                  uint64_t observed=0,uint64_t limit=0) {
    return AdmissionError{c,stamp,{},observed,limit,why,action};
  };
  capture.gameLights=gameLights;
  if (gameLights && (!(gameLights->stamp == stamp) ||
                     gameLights->owners.size() > liveLights_.size()))
    return fail(AdmissionCode::StaleCurrentRoot,
                "Game-owner snapshot is not this complete current root",
                "Capture actual game owners under the same serial read lease");
  capture.owners.clear();
  try {
    if (gameLights) {
      if (liveLights_.size() > scratchLimit / sizeof(capture.owners[0]))
        return fail(AdmissionCode::CapacityExceeded,
                    "Game-light lookup exceeds explicit scratch capacity",
                    "Provide complete capture scratch", liveLights_.size(),
                    scratchLimit / sizeof(capture.owners[0]));
      capture.owners.resize(liveLights_.size(), nullptr);
      CountNativeLightCapture(&NativeLightCaptureProfile::ownerIndexSlots,liveLights_.size());
      for (const auto &owner : gameLights->owners) {
        const auto slot = owner.light.slot;
        if (slot >= capture.owners.size() || capture.owners[slot] ||
            !(owner.light == LightIdentity(slot)) ||
            !(owner.light == gameLightLinks_[slot].light) ||
            owner.entityNumber != gameLightLinks_[slot].entityNumber ||
            owner.spawnId != gameLightLinks_[slot].spawnId ||
            owner.evaluatedStageColor != gameLightLinks_[slot].evaluatedStageColor)
          return fail(AdmissionCode::InvalidIdentity,
                      "Stale or ambiguous game-to-renderer light linkage",
                      "Present each actual current owner before capture");
        capture.owners[slot] = &owner;
      }
    }
  } catch (const std::bad_alloc &) {
    return fail(AdmissionCode::AllocationExhausted,
                "Game light lookup capacity unavailable", "Provide capacity");
  }

  return {};
}
AdmissionError PreflightNativeSphere(RootStamp stamp, const idRenderLightLocal &light,
    const NativeAdmissionLimits &limits, bool weaponLight, bool rootView, uint64_t &lightRegisters) {
  const int i = light.index;
  auto fail = [&](AdmissionCode code, const char *reason, const char *action,
                  uint64_t observed = 0, uint64_t limit = 0) {
    return AdmissionError{code,stamp,{},observed,limit,reason,action};
  };
  const auto &p = light.parms;
  const auto *m = light.lightShader;
  if(weaponLight && !rootView)
    return fail(AdmissionCode::UnsupportedEntity,"Weapon light requires the current root-view certificate",
                "Capture under the joined root view; do not guess native view suppression",i);
  // Admit both point lights and projected/spot lights (e.g., swinging ceiling
  // fixtures and flashlights), plus sound-driven flickering lights and
  // view-scoped lights (suppressed via NativeLightSuppressedForView).
  if (p.parallel ||
      !m || m->IsImplicit() ||
      m->GetState()!=DS_PARSED || m->TestMaterialFlag(MF_DEFAULTED) || m->IsFogLight() ||
      m->IsBlendLight() || m->IsAmbientLight() || m->Spectrum() ||
      m->HasGui() || m->HasSubview() ||
      m->Deform() != DFRM_NONE)
    return fail(AdmissionCode::UnsupportedEntity,
                "Required native light shape/view/material behavior is "
                "outside the chosen sphere subset",
                "Supply an admitted point or projected light; no "
                "fog/blend/parallel fallback",
                i);
  if (m->GetNumRegisters() <= 0 ||
      uint64_t(m->GetNumRegisters()) > limits.maxRegisters ||
      m->GetNumStages() < 1)
    return fail(AdmissionCode::CapacityExceeded,
                "Native light register/stage capacity unavailable",
                "Provide explicit complete evaluation capacity",
                m->GetNumRegisters(), limits.maxRegisters);
  if(limits.maxNativeTableSamples && !m->CleanTablesReady(limits.maxNativeTableSamples))
    return fail(AdmissionCode::SourceRevisionUnready,
                "Required native light TABLE data is unavailable or exceeds its explicit sample bound",
                "Complete the current native table declaration; no lazy parse or stale values",i,limits.maxNativeTableSamples);
  if (uint64_t(m->GetNumRegisters()) > UINT64_MAX - lightRegisters)
    return fail(AdmissionCode::ByteOverflow,
                "Light evaluation extent overflows",
                "Correct explicit counts");
  lightRegisters += m->GetNumRegisters();
  for (int s = 0; s < m->GetNumStages(); ++s)
    if (!m->GetStage(s) || m->GetStage(s)->newStage ||
        m->GetStage(s)->texture.cinematic ||
        m->GetStage(s)->lighting != SL_AMBIENT)
      return fail(AdmissionCode::UnsupportedMaterial,
                  "Native light requires an unsupported stage/program",
                  "Supply the supported ordinary light declaration");
  return {};
}

AdmissionError EvaluateNativeSphere(RootStamp stamp, const idRenderWorldLocal &world,
    const idRenderLightLocal &light, InstanceHandle identity, uint64_t revision,
    const NativeGameLightOwner *currentOwner, const renderView_s &view,
    const NativeAdmissionLimits &limits, const NativePortalDomain *domain, NativeSphereLight &owned,
    std::vector<float> &evaluated, std::array<float, 3> *nativeRgb,
    std::array<float, 3> *fixedRadiance) {
  const auto &policy = limits.previousSphere;
  const int slot = light.index;
  auto fail = [&](AdmissionCode code, const char *reason, const char *action,
                  uint64_t observed = 0, uint64_t limit = 0) {
    return AdmissionError{code,stamp,{},observed,limit,reason,action};
  };
  const auto *m = light.lightShader;
  // Reuse capacity only. Each light still gets a fresh, exact-length register set.
  evaluated.assign(m->GetNumRegisters(),0.f);
  CountNativeLightCapture(&NativeLightCaptureProfile::evaluations);
  CountNativeLightCapture(&NativeLightCaptureProfile::evaluatedRegisters,evaluated.size());
  auto checked=CleanMaterialEvalStatus::Complete;
  if(limits.maxNativeTableSamples)
    checked=m->CleanEvaluateRegisters(evaluated.data(),light.parms.shaderParms,
        view.shaderParms,view.time[0]*.001f,light.parms.referenceSound,limits.maxNativeTableSamples);
  else m->EvaluateRegisters(evaluated.data(), light.parms.shaderParms,
                           view.shaderParms, view.time[0] * .001f, light.parms.referenceSound);
  if (auto *observer = activeNativeBoundaryObserver)
    observer->Record(BoundaryEventKind::LightRegisters, slot, -1,
        view.time[0], true, evaluated.data(), evaluated.size());
  if(checked!=CleanMaterialEvalStatus::Complete)
    return fail(checked==CleanMaterialEvalStatus::TableUnavailable ? AdmissionCode::SourceRevisionUnready :
                checked==CleanMaterialEvalStatus::InvalidProgram ? AdmissionCode::UnsupportedMaterial : AdmissionCode::InvalidEvaluation,
                "Checked current native light evaluation rejected an unsafe program or operand",
                "Use complete native table data and safe current operands; no fallback",uint64_t(checked));
  for (float f : evaluated)
    if (!std::isfinite(f))
      return fail(AdmissionCode::InvalidEvaluation,
                  "Non-finite native light registers",
                  "Provide finite current native evaluation");
  std::array<float, 3> best{};
  float bestPeak = 0;
  const float nativeScale = r_lightScale.GetFloat();
  if (!std::isfinite(nativeScale))
    return fail(AdmissionCode::InvalidEvaluation,
                "Non-finite native light scale",
                "Provide the current native light scale");
  for (int s = 0; s < m->GetNumStages(); ++s) {
    const auto *stage = m->GetStage(s);
    auto reg = [&](int index, float &value) {
      if (index < 0 || size_t(index) >= evaluated.size())
        return false;
      value = evaluated[index];
      return true;
    };
    float condition = 0;
    if (!reg(stage->conditionRegister, condition))
      return fail(AdmissionCode::InvalidEvaluation,
                  "Invalid light condition register",
                  "Provide actual current native registers");
    if (!condition)
      continue;
    std::array<float, 3> color{};
    for (unsigned c = 0; c < 3; ++c)
      if (!reg(stage->color.registers[c], color[c]))
        return fail(AdmissionCode::InvalidEvaluation,
                    "Invalid native light color register",
                    "Provide actual current native registers");
    for (auto &c : color)
      c *= nativeScale;
    const auto peak = *std::max_element(color.begin(), color.end());
    if (peak > bestPeak) {
      bestPeak = peak;
      best = color;
    }
  }
  if (currentOwner) {
    const auto &owner = *currentOwner;
    if (owner.hidden || owner.currentLevel == 0) best = {};
  }
  if (NativeLightSuppressedForView(light.parms, view.viewID)) best = {};
  if (nativeRgb) *nativeRgb = best;
  // A single "rgb" expression supplies intensity only, even when it
  // supersedes "colored". Keep the native projected/GUI path independent.
  if (!nativeRgb && light.parms.pointLight && m->GetNumStages()==1) {
    const auto &stage = *m->GetStage(0);
    const auto *rgb = stage.color.registers;
    if (rgb[0]==rgb[1] && rgb[0]==rgb[2] && stage.texture.image &&
        stage.texture.dynamic==DI_STATIC && !stage.texture.dynamicFrameCount) {
      const auto &chroma = stage.texture.image->GetCleanLightChroma();
      for (unsigned c=0;c<3;++c) best[c] *= chroma[c];
    }
  }
  float radius = 0;
  if (light.parms.pointLight) {
    for (unsigned c = 0; c < 3; ++c) {
      const auto r = light.parms.lightRadius[c];
      if (!std::isfinite(r) || r <= 0)
        return fail(AdmissionCode::InvalidEvaluation,
                    "Invalid authored point-light radii",
                    "Provide finite positive native radii");
      radius = std::max(radius, r);
    }
  } else {
    // Projected / spotlight (e.g., swinging ceiling light fixture, flashlight).
    const float targetLen = light.parms.target.Length();
    const float boundsRadius = 0.5f * (light.globalLightBounds[1] - light.globalLightBounds[0]).Length();
    radius = std::max(targetLen, boundsRadius);
    if (!std::isfinite(radius) || radius <= 0)
      return fail(AdmissionCode::UnsupportedEntity,
                  "Invalid projected light extent",
                  "Provide finite positive projected light bounds");
  }
  if (radius <= 1)
    return fail(AdmissionCode::UnsupportedEntity,
                "Previous proxy excludes native radius at or below one",
                "Provide an admitted native point source");
  auto clamp = [](float x, float lo, float hi) {
    return std::min(std::max(x, lo), hi);
  };
  const float emitter = clamp(policy.emitterRadius, .01f, 64.0f),
              legacy =
                  clamp(radius * clamp(policy.legacyRadiusScale, 0, 1),
                        std::max(policy.legacyRadiusMin, 0.0f),
                        std::max(std::max(policy.legacyRadiusMin, 0.0f),
                                 policy.legacyRadiusMax));
  const float baseScale = clamp(policy.intensity, 0, 16);
  float scale = baseScale;
  if (policy.preserveLegacyPower) {
    const auto ratio = legacy / emitter;
    scale *= ratio * ratio;
  }
  if (policy.doomRadiusIntensity)
    scale *= clamp(radius / 300.0f, 0, 16);
  owned.identity = identity;
  if (currentOwner && currentOwner->entityNumber != UINT32_MAX)
    owned.entityNumber = currentOwner->entityNumber;
  owned.revision = revision;
  owned.emitterRadius = emitter;
  owned.influenceRadius = radius;
  if (!domain && world.PointInArea(light.globalLightOrigin) != 0)
    return fail(
        AdmissionCode::UnsupportedEntity,
        "Light origin is outside the supported single-area domain",
        "Provide full native portal membership before admitting this "
        "source");
  if ((light.globalLightOrigin - view.vieworg) * view.viewaxis[0] < 0)
    owned.nativeFlags |= 4;
  const float analytic = connected::CurrentPtLightScales().analytic;
  for (unsigned c = 0; c < 3; ++c) {
    // Take the same evaluated RGB before the legacy size multiplier.
    // In particular never re-evaluate a SOUND stage for the editor.
    if (fixedRadiance)
      (*fixedRadiance)[c] = std::max(best[c], 0.0f) * baseScale * analytic;
    owned.origin[c] = light.globalLightOrigin[c];
    owned.radiance[c] = std::max(best[c], 0.0f) * scale * analytic;
  }
  if (domain) {
    auto status = ApplyNativeLightPortal(world, light, *domain, owned);
    if (status)
      return status;
  }
  return {};
}

AdmissionError NativeWorldMembership::PreflightLights(RootStamp stamp,const renderView_s &view,
    const NativeAdmissionLimits &limits,bool rootView,bool hasPortal,LightCapture &capture) const {
  auto fail = [&](AdmissionCode c,const char *why,const char *action,
                  uint64_t observed=0,uint64_t limit=0) {
    return AdmissionError{c,stamp,{},observed,limit,why,action};
  };
  uint64_t nativeLightCount = 0, lightRegisters = 0;
  for (int i = 0; i < world_->lightDefs.Num(); ++i) {
    CountNativeLightCapture(&NativeLightCaptureProfile::preflightSlots);
    if (const auto *light = world_->lightDefs[i]) {
      if (filteredStaticDiagnostic_ && StaticDiagnosticExclude(*light, corePreview_))
        continue;
      CountNativeLightCapture(&NativeLightCaptureProfile::preflightLights);
      if (!limits.maxNativeLights)
        return fail(AdmissionCode::UnsupportedEntity,
                    "Required native light is unsupported",
                    "Implement required light ownership; do not omit the light",
                    i);
      ++nativeLightCount;
      if (uint64_t(i) >= liveLights_.size())
        return fail(AdmissionCode::CapacityExceeded,
                    "Native light slot exceeds explicit lifecycle capacity",
                    "Provide complete native light capacity", i,
                    liveLights_.size());
      if ((!capture.gameLights || !capture.owners[i]) &&
          (requireGameOwners_ ||
           gameLightLinks_[i].entityNumber != UINT32_MAX ||
           !limits.unlinkedNativeLightEvaluation))
        return fail(AdmissionCode::IncompleteScene,
                    "Native light color ownership is not explicitly resolved",
                    "This seam requires caller-owned unlinked lights; provide "
                    "authoritative game-linked current-color/hidden/level "
                    "state separately");
      if (nativeLightCount > limits.maxNativeLights ||
          uint64_t(i) >= liveLights_.size())
        return fail(AdmissionCode::CapacityExceeded,
                    "Complete light set exceeds explicit capacity",
                    "Provide complete native light capacity", nativeLightCount,
                    limits.maxNativeLights);
      if (!limits.previousSphere.Valid())
        return fail(AdmissionCode::CapacityUnconfigured,
                    "Previous sphere mapping inputs are missing",
                    "Supply the exact explicit compatibility settings");
      if (!LightIdentity(i).generation || light->world != world_ ||
          light->index != i || !lightRevisions_[i])
        return fail(AdmissionCode::InvalidIdentity,
                    "Current light lifecycle receipt is unavailable",
                    "Use actual native Add/Update/Free events");
      const bool weaponLight=capture.gameLights && capture.owners[i] && capture.owners[i]->evaluatedStageColor;
      if (auto error = PreflightNativeSphere(stamp, *light, limits, weaponLight, rootView, lightRegisters))
        return error;
    }
  }
  if (nativeLightCount && !hasPortal &&
      (world_->numPortalAreas != 1 || world_->PointInArea(view.vieworg) != 0))
    return fail(AdmissionCode::UnsupportedEntity,
                "Current portal light domain is not represented by the "
                "single-area slice",
                "Implement complete native portal eligibility before admitting "
                "this world");

  capture.count=nativeLightCount;capture.registers=lightRegisters;
  return {};
}
AdmissionError NativeWorldMembership::EvaluateLights(RootStamp stamp,const renderView_s &view,
    const NativeAdmissionLimits &limits,const LightCapture &capture,
    const std::shared_ptr<const NativePortalDomain> &domain,std::vector<NativeSphereLight> &lights) const {
    lights.reserve(size_t(capture.count));
    std::vector<float> evaluated;
    for (int slot = 0; slot < world_->lightDefs.Num(); ++slot) {
      CountNativeLightCapture(&NativeLightCaptureProfile::evaluationSlots);
      if (const auto *light = world_->lightDefs[slot]) {
        if (filteredStaticDiagnostic_ && StaticDiagnosticExclude(*light, corePreview_))
          continue;
        NativeSphereLight owned;
        const auto *owner = capture.gameLights ? capture.owners[slot] : nullptr;
        if (auto error = EvaluateNativeSphere(stamp, *world_, *light, LightIdentity(slot),
                lightRevisions_[slot], owner, view, limits, domain.get(), owned, evaluated))
          return error;
        lights.push_back(owned);
        CountNativeLightCapture(&NativeLightCaptureProfile::outputRows);
        if(!SphereActive(owned))CountNativeLightCapture(&NativeLightCaptureProfile::inactiveRows);
      }
    }

  return {};
}
AdmissionError NativeWorldMembership::Capture(
    uint64_t root, const renderView_s &view, const NativeWorldSource *sources,
    uint64_t count, const NativeAdmissionLimits &limits, uint64_t scratchLimit,
    std::shared_ptr<const OwnedNativeRoot> &out,
    const NativeGameLightSet *gameLights, const NativePortalRequest *portal, bool rootView) {
  auto *shadow=NativeCohortShadow::active_;
  const bool shadowAuthorized=shadow && shadow->trusted_ &&
      shadow->captureTicket_.Claim(this,assets_.get(),root,&view,sources,count);
  NativeCapturePhase phase(&NativeCaptureProfile::nativePreflightUs);
  out.reset();
  const auto stamp = CurrentStamp(root);
  if (EntityMutationInProgress())
    return {AdmissionCode::InvalidRoot, stamp, {}, 0, 0,
      "Native entity mutation is incomplete", "Capture after the native mutation completes"};
  auto *geometryStore=shadowAuthorized ? shadow->geometryStore_.get() : nullptr;
  const bool geometryRequested=geometryStore!=nullptr;
  auto fail = [&](AdmissionCode c, const char *why, const char *action,
                  uint64_t observed = 0, uint64_t limit = 0,
                  InstanceHandle h = InstanceHandle{}) {
    return AdmissionError{c, stamp, h, observed, limit, why, action};
  };
  if(geometryStore && geometryStore->world_!=stamp.world) {
    geometryStore->DropStage();
    shadow->error_={AdmissionCode::InvalidIdentity,stamp,{},0,0,
      "Private geometry store belongs to another world","Use the unchanged authoritative path or a store for this world"};
    geometryStore=nullptr;
  }
  if (!world_ || world_->cleanMembership != this || !stamp.Valid() ||
      root <= lastAttempt_)
    return fail(
        AdmissionCode::InvalidRoot,
        "No current attached world or root did not increase",
        "Attach an explicitly initialized empty world and supply a new root");
  if(!limits.ValidNativeTableCapacity())
    return fail(AdmissionCode::CapacityUnconfigured,
                "Native table capacity must be zero or between two and INT_MAX stored samples",
                "Configure the native table capacity before capture",limits.maxNativeTableSamples,uint64_t(INT_MAX));
  lastAttempt_ = root;
  LightCapture lightCapture;
  auto lightStatus=IndexLightOwners(stamp,gameLights,scratchLimit,lightCapture);
  if(lightStatus)return lightStatus;
  if (exhausted_)
    return fail(
        AdmissionCode::CapacityExhausted,
        "Native lifecycle identity capacity is exhausted",
        "Provide sufficient explicit slot capacity in a new world epoch",
        world_->CleanEntityDefCount(), live_.size());
  if ((!loadedWorld_ &&
       (!world_->mapName.IsEmpty() || world_->localModels.Num() != 0 ||
        world_->numPortalAreas != 1)) ||
      (loadedWorld_ &&
       (world_->mapName.IsEmpty() || world_->numPortalAreas < 1 ||
        world_->localModels.Num() < 1)))
    return fail(
        AdmissionCode::IncompleteScene,
        "Native map/world content is outside the empty-world subset",
        "Implement complete map/world ownership before admitting this world");
  lightStatus=PreflightLights(stamp,view,limits,rootView,portal!=nullptr,lightCapture);
  if(lightStatus)return lightStatus;
  const auto nativeLightCount=lightCapture.count,lightRegisters=lightCapture.registers;
  for (int i = 0; i < world_->envprobeDefs.Num(); ++i)
    if (world_->envprobeDefs[i] && !filteredStaticDiagnostic_)
      return fail(AdmissionCode::UnsupportedEntity,
                  "Required native environment probe is unsupported",
                  "Implement required probe ownership; do not omit the probe",
                  i);
  for (int area = 0; area < world_->numPortalAreas; ++area)
    if (world_->portalAreas[area].lightGrid.irradianceImage &&
        !filteredStaticDiagnostic_)
      return fail(
          AdmissionCode::UnsupportedEntity,
          "Required baked native world lighting is unsupported",
          "Implement its complete image/lighting ownership; do not omit it",
          area);
  if (view.globalMaterial || view.rdflags || view.cramZNear ||
      view.flipProjection || view.viewEyeBuffer ||
      view.stereoScreenSeparation != 0 || r_materialOverride.GetString()[0] ||
      r_singleEntity.GetInteger() != -1 || r_skipUpdates.GetBool())
    return fail(AdmissionCode::UnsupportedEntity,
                "Native view/debug override is unsupported",
                "Supply a supported monoscopic view without material, lighting "
                "or membership overrides");
  if (!scratchLimit || !limits.maxEntities || !limits.maxRegisters)
    return fail(
        AdmissionCode::CapacityUnconfigured,
        "Explicit capture capacities are missing",
        "Supply scratch, entity, register and available-root capacities");
  if (!limits.availableRootSlots)
    return fail(AdmissionCode::CapacityExhausted,
                "No owned-root capacity is available",
                "Provide explicit capacity or release completed roots", 0, 1);
  if (count > SIZE_MAX / sizeof(NativeWorldSource))
    return fail(AdmissionCode::ByteOverflow, "Source binding extent overflows",
                "Correct explicit source count", count,
                SIZE_MAX / sizeof(NativeWorldSource));
  auto *const warm = NativeWarmReferenceReservation::Find(stamp);
  if (NativeWarmReferenceReservation::Active() && !warm)
    return fail(AdmissionCode::StaleCurrentRoot,"Warm reference changed before resolve",
                "Keep the previous root and pending writes");
  NativeWarmReferenceReservation::Loan selectionLoan;
  if (warm)
    selectionLoan.Reserve(*warm,NativeMaterialCaptureSelections::AuditScratchBytes(limits.maxSurfaceBindings),
                          NativeRetainedReservationSite::ReferenceResolveSelection);
  try {
  NativeMaterialCaptureSelections materialSelections(size_t(limits.maxSurfaceBindings?limits.maxSurfaceBindings:limits.maxEntities));
  const bool perSurface = limits.maxSurfaceBindings != 0;
  uint64_t entities = 0, registers = lightRegisters, bindings = 0, skinJoints = 0;
  for (int i = 0; i < world_->CleanEntityDefCount(); ++i) {
    const auto *def = world_->ReadCleanEntityDef(i);
    if (!def)
      continue;
    if (auto *observer = activeNativeBoundaryObserver)
      observer->Record(BoundaryEventKind::EntityVisited, i, -1, 0, false,
                       nullptr, 0, 0, Identity(i).generation);
    if(NativeViewWeaponOutside(def->ReadCleanParms(),view,rootView)) {
      if (auto *observer = activeNativeBoundaryObserver)
        observer->Record(BoundaryEventKind::EntityOutsideView, i, -1, 0);
      continue;
    }
    if (filteredStaticDiagnostic_ && StaticDiagnosticExclude(*def, corePreview_,&materialSelections)) {
      if (auto *observer = activeNativeBoundaryObserver)
        observer->Record(BoundaryEventKind::EntityExcluded, i, -1, 0);
      continue;
    }
    ++entities;
    if (uint64_t(i) >= live_.size())
      return fail(AdmissionCode::CapacityExhausted,
                  "Occupied native slot exceeds lifecycle capacity",
                  "Provide sufficient explicit slot capacity", i, live_.size());
    const auto identity = Identity(i);
    if (!identity.generation || def->world != world_ || def->index != i)
      return fail(
          AdmissionCode::InvalidIdentity,
          "Native lifecycle record is incomplete",
          "Use the native lifecycle events for every current incarnation", i, 0,
          identity);
    const auto &e = def->ReadCleanParms();
    const bool md5=limits.maxSkinJoints && NativeMd5Model(e.hModel);
    if(md5) {
      if(e.numJoints<=0 || uint64_t(e.numJoints)>limits.maxSkinJoints ||
         uint64_t(e.numJoints)>UINT32_MAX-1 ||
         uint64_t(SIMD_ROUND_JOINTS(e.numJoints))>UINT64_MAX-skinJoints)
        return fail(AdmissionCode::CapacityExceeded,"Current MD5 joint count exceeds explicit capacity","Supply the current bounded palette",e.numJoints,limits.maxSkinJoints,identity);
      skinJoints+=SIMD_ROUND_JOINTS(e.numJoints);
    }
    if ((!md5 && (e.callback || e.numJoints || e.joints)) || e.callbackData || !NativeSkinReady(e) || e.timeGroup<0 || e.timeGroup>1 ||
        ((def->decals || def->overlays) && !(filteredStaticDiagnostic_ && corePreview_)) ||
        def->needsPortalSky)
      return fail(
          AdmissionCode::UnsupportedEntity,
          "Required callback, skin, sound, joint, time-group, portal-sky or "
          "decal behavior "
          "is unsupported",
          "Resolve the complete supported static native entity before capture",
          i, 0, identity);
    if (!e.hModel || e.hModel->IsDefaultModel())
      return fail(AdmissionCode::MissingGeometry,
                  "Required native model is missing/defaulted",
                  "Supply the complete current native model", i, 0, identity);
    const auto *native = dynamic_cast<const idRenderModelStatic *>(e.hModel);
    const bool emptyArea = native && native->IsCompletedCleanEmptyStaticArea();
    if ((!md5 && e.hModel->IsDynamicModel() != DM_STATIC) ||
        (NativeSurfaceCount(e.hModel) < 1 && !emptyArea))
      return fail(AdmissionCode::UnsupportedGeometry,
                  "Required model has no complete supported static surfaces",
                  "Implement the required model/surface behavior", i, 0,
                  identity);
    const uint64_t surfaces = uint64_t(NativeSurfaceCount(e.hModel));
    if (perSurface && surfaces > limits.maxSurfaceBindings - bindings)
      return fail(AdmissionCode::CapacityExceeded,
                  "Complete surface binding count exceeds explicit capacity",
                  "Provide complete-root binding capacity", bindings + surfaces,
                  limits.maxSurfaceBindings, identity);
    if (perSurface)
      bindings += surfaces;
    const idMaterial *first = nullptr;
    for (int ordinal = 0; ordinal < NativeSurfaceCount(e.hModel); ++ordinal) {
      const auto surface = NativeSurface(e.hModel,ordinal);
      if (auto *observer = activeNativeBoundaryObserver)
        observer->Record(BoundaryEventKind::SurfaceVisited, i, ordinal, 0);
      if (!surface || !surface.Geometry())
        return fail(AdmissionCode::MissingGeometry,
                    "A required native surface is missing",
                    "Resolve every required surface", ordinal, 0, identity);
      if (filteredStaticDiagnostic_ &&
          StaticDiagnosticSurfaceExclude(*def, ordinal, corePreview_,&materialSelections)) {
        if (auto *observer = activeNativeBoundaryObserver)
          observer->Record(BoundaryEventKind::SurfaceExcluded, i, ordinal, 0);
        continue;
      }
      const auto *material = NativeEffectiveMaterial(e,surface.Shader());
      if (!material || material->GetState()!=DS_PARSED ||
          material->TestMaterialFlag(MF_DEFAULTED))
        return fail(AdmissionCode::MissingMaterial,
                    "Current effective material is unavailable",
                    "Resolve the actual declaration without fallback", ordinal,
                    0, identity);
      if ((surface.Shader() && surface.Shader()->Deform() != DFRM_NONE) ||
          (!perSurface && first && material != first))
        return fail(
            AdmissionCode::UnsupportedMaterial,
            "Required per-surface material/deformation is not represented",
            "Supply complete supported surface bindings", ordinal, 0, identity);
      if (NativeMaterialNeedsReferenceEvaluation(e, material))
        return fail(AdmissionCode::UnsupportedEntity,
                    "Required nonconstant material needs reference "
                    "shader/sound evaluation",
                    "Resolve actual native reference evaluation before capture",
                    ordinal, 0, identity);
      if (!first)
        first = material;
      if (perSurface || ordinal == 0) {
        const int n = material->GetNumRegisters();
        if (n <= 0 || uint64_t(n) > limits.maxRegisters)
          return fail(AdmissionCode::CapacityExceeded,
                      "Native material register capacity exceeded",
                      "Provide evaluation capacity", n, limits.maxRegisters,
                      identity);
        if(limits.maxNativeTableSamples)
          if(auto tableStatus=NativeMaterialValueCapture::PreflightTables(stamp,identity,material,limits))return tableStatus;
        if (uint64_t(n) > UINT64_MAX - registers)
          return fail(AdmissionCode::ByteOverflow, "Evaluation count overflows",
                      "Correct complete-root counts");
        registers += n;
      }
    }
  }
  if (entities > limits.maxEntities)
    return fail(AdmissionCode::CapacityExceeded,
                "Complete world entity count exceeds capacity",
                "Provide capacity; no off-camera entity is omitted", entities,
                limits.maxEntities);
  if (count != entities || (count && !sources))
    return fail(AdmissionCode::MissingGeometry,
                "Current source/image binding set is incomplete",
                "Provide one current generational source/image binding per "
                "occupied entity",
                count, entities);
  std::shared_ptr<const NativePortalDomain> domain;
  if (portal) {
    if (!(portal->stamp == stamp))
      return fail(AdmissionCode::StaleCurrentRoot,
                  "Portal request is not current",
                  "Capture current root/portal facts under one serial lease");
    phase.Next(&NativeCaptureProfile::portalUs);
    auto status = CaptureNativePortalDomain(*world_, view, *portal, domain);
    if (status)
      return status;
  }
  phase.Next(&NativeCaptureProfile::nativePreflightUs);
  uint64_t scratch = 0;
  auto add = [&](uint64_t n, uint64_t stride) {
    if (n > UINT64_MAX / stride || n * stride > UINT64_MAX - scratch)
      return false;
    scratch += n * stride;
    return true;
  };
  if (count > SIZE_MAX / sizeof(NativeWorldSource) ||
      !add(skinJoints,sizeof(gpu::Affine)) ||
      !add(gameLights ? liveLights_.size() : 0,
           sizeof(const NativeGameLightOwner *)) ||
      !add(live_.size(), sizeof(const NativeWorldSource *)) ||
      !add(entities,
           sizeof(ResolvedNativeEntity) + sizeof(std::vector<float>)) ||
      !add(perSurface ? bindings : 0,
           sizeof(ResolvedNativeEntity) + sizeof(std::vector<float>)) ||
      // At most five 64-byte image-fact keys per surface, allowing both old
      // and new vectors during bounded growth. Payload scratch only; not a
      // whole-process allocator budget.
      !add(perSurface ? bindings : 0, (limits.allowOrdinaryEmission?5:4) * 128) ||
      // Current-capture register/material and bounded preview-decision lookup
      // nodes (no more than the current surface/entity bound). This never
      // replaces per-surface identity/revision/evaluation validation.
      !add(entities,768) || !add(perSurface ? bindings : 0,768) ||
      !add(domain ? domain->depthByArea.size() + domain->seeds.size() : 0,
           sizeof(int32_t)) ||
      !add(nativeLightCount, sizeof(NativeSphereLight)) ||
      !add(registers, sizeof(float)))
    return fail(AdmissionCode::ByteOverflow, "Capture scratch extent overflows",
                "Correct explicit source/count inputs");
  if (scratch > scratchLimit)
    return fail(
        AdmissionCode::CapacityExceeded, "Capture scratch capacity exceeded",
        "Provide explicit scratch capacity or reject this complete root",
        scratch, scratchLimit);
  phase.Next(&NativeCaptureProfile::nativeResolveUs);
    std::vector<const NativeWorldSource *> bySlot(live_.size(), nullptr);
    for (uint64_t i = 0; i < count; ++i) {
      const auto &s = sources[i];
      if (!registry_.Contains(s.handle) || bySlot[s.handle.slot])
        return fail(AdmissionCode::InvalidIdentity,
                    "Stale or duplicate native source incarnation",
                    "Provide the current generation exactly once", i, 0,
                    s.handle);
      if (!(s.readyRoot == stamp))
        return fail(
            AdmissionCode::MissingImage,
            "Ready source/image binding belongs to another current root",
            "Supply its current immutable CPU image version", i, 0, s.handle);
      bySlot[s.handle.slot] = &s;
    }
    std::vector<ResolvedNativeEntity> records;
    records.reserve(size_t(entities));
    std::vector<std::vector<float>> values(
        static_cast<size_t>(perSurface ? bindings : entities));
    std::vector<ResolvedNativeEntity> leaves(
        static_cast<size_t>(perSurface ? bindings : 0));
    size_t leafOffset = 0;
    for (int i = 0; i < world_->CleanEntityDefCount(); ++i) {
      const auto *def = world_->ReadCleanEntityDef(i);
      if (!def)
        continue;
      if(NativeViewWeaponOutside(def->ReadCleanParms(),view,rootView))continue;
      if (filteredStaticDiagnostic_ && StaticDiagnosticExclude(*def, corePreview_,&materialSelections))
        continue;
      const auto h = Identity(i);
      const auto *binding = bySlot[i];
      if (!binding)
        return fail(
            AdmissionCode::MissingGeometry,
            "Required occupied entity binding is missing",
            "Supply every current entity, including off-camera entities", i, 0,
            h);
      const auto &e = def->ReadCleanParms();
      const auto *native = dynamic_cast<const idRenderModelStatic *>(e.hModel);
      if (binding->completedEmptyStaticArea) {
        if (!native || !native->IsCompletedCleanEmptyStaticArea() ||
            !(native->CleanEmptyAreaSource() == binding->source) ||
            binding->imageIdentity || binding->image ||
            binding->readySourceRevision || binding->readyGeometryRevision ||
            binding->requiredImageRevision.identity ||
            binding->requiredImageRevision.revision ||
            !binding->surfaceImages.empty())
          return fail(AdmissionCode::SourceRevisionUnready,
                      "Required completed-empty native area changed",
                      "Bind the exact current completed revision", i, 0, h);
        ResolvedNativeEntity r;
        r.entity = &e;
        r.completedEmptyStaticArea = true;
        r.evaluationRoot = stamp;
        r.evaluationTimeMilliseconds = view.time[e.timeGroup];
        r.instance.handle = h;
        r.instance.source = binding->source;
        float *rows[] = {r.instance.transform.row0, r.instance.transform.row1,
                         r.instance.transform.row2};
        for (int row = 0; row < 3; ++row) {
          for (int col = 0; col < 3; ++col)
            rows[row][col] = e.axis[col][row];
          rows[row][3] = e.origin[row];
        }
        records.push_back(std::move(r));
        continue;
      }
      if (native && native->IsCompletedCleanEmptyStaticArea())
        return fail(AdmissionCode::SourceRevisionUnready,
                    "Completed-empty membership kind is missing",
                    "Bind the explicit current empty area", i, 0, h);
      const auto surface = NativeSurface(e.hModel,0);
      const auto *m = NativeEffectiveMaterial(e,surface.Shader());
      if (perSurface) {
        const auto surfaces = size_t(NativeSurfaceCount(e.hModel));
        if (binding->surfaceImages.size() != surfaces ||
            binding->readySourceRevision)
          return fail(AdmissionCode::IncompleteScene,
                      "Current per-surface image binding set is incomplete",
                      "Bind every required current image",
                      binding->surfaceImages.size(), surfaces, h);
        ResolvedNativeEntity parent;
        parent.entity = &e;
        parent.surface = surface;
        parent.effectiveMaterial = m;
        parent.instance.handle = h;
        parent.instance.source = binding->source;
        float *rows[] = {parent.instance.transform.row0,
                         parent.instance.transform.row1,
                         parent.instance.transform.row2};
        for (int row = 0; row < 3; ++row) {
          for (int col = 0; col < 3; ++col)
            rows[row][col] = e.axis[col][row];
          rows[row][3] = e.origin[row];
        }
        parent.readyGeometryRevision = binding->readyGeometryRevision;
        if(NativeMd5Model(e.hModel)) {
          auto status=CaptureNativeSkinPose(*def,view,stamp,h,binding->source,limits.maxSkinJoints,requireGameOwners_,parent.skinPose,rootView);
          if(status)return status;
        }
        parent.surfaceBindings = leaves.data() + leafOffset;
        parent.surfaceBindingCount = surfaces;
        for (size_t ordinal = 0; ordinal < surfaces; ++ordinal) {
          auto leaf = parent;
          leaf.surfaceBindings = nullptr;
          leaf.surfaceBindingCount = 0;
          leaf.surface = NativeSurface(e.hModel,int(ordinal));
          leaf.effectiveMaterial = NativeEffectiveMaterial(e,leaf.surface.Shader());
          const bool omitted =
              filteredStaticDiagnostic_ &&
              StaticDiagnosticSurfaceExclude(*def, int(ordinal), corePreview_,&materialSelections);
          if (binding->surfaceImages[ordinal].diagnosticOmitted != omitted)
            return fail(AdmissionCode::SourceRevisionUnready,
                        "Current diagnostic surface selection changed",
                        "Bind the current native selection", ordinal, 0, h);
          leaf.evaluationRoot = stamp;
          leaf.evaluationTimeMilliseconds = view.time[e.timeGroup];
          if (omitted) {
            leaf.diagnosticSurfaceOmitted = true;
            leaves[leafOffset + ordinal] = std::move(leaf);
            continue;
          }
          NativeMaterialValueCapture::Evaluate(stamp,view,uint32_t(i),uint32_t(ordinal),limits,leaf,values[leafOffset+ordinal]);
          leaf.imageIdentity = binding->surfaceImages[ordinal].identity;
          leaf.readyImage = binding->surfaceImages[ordinal].image;
          leaf.requiredImageRevision = binding->surfaceImages[ordinal].revision;
          leaf.normalIdentity = binding->surfaceImages[ordinal].normalIdentity;
          leaf.specularIdentity =
              binding->surfaceImages[ordinal].specularIdentity;
          leaf.requiredNormalRevision =
              binding->surfaceImages[ordinal].normalRevision;
          leaf.requiredSpecularRevision =
              binding->surfaceImages[ordinal].specularRevision;
          leaf.readyNormal = binding->surfaceImages[ordinal].normal;
          leaf.readySpecular = binding->surfaceImages[ordinal].specular;
          leaf.coverageIdentity=binding->surfaceImages[ordinal].coverageIdentity;
          leaf.requiredCoverageRevision=binding->surfaceImages[ordinal].coverageRevision;
          leaf.readyCoverage=binding->surfaceImages[ordinal].coverage;
          leaf.emissionIdentity=binding->surfaceImages[ordinal].emissionIdentity;
          leaf.requiredEmissionRevision=binding->surfaceImages[ordinal].emissionRevision;
          leaf.readyEmission=binding->surfaceImages[ordinal].emission;
          leaf.skyIdentity=binding->surfaceImages[ordinal].skyIdentity;
          leaf.readySky=binding->surfaceImages[ordinal].sky;
          leaf.imageRoot = stamp;
          leaves[leafOffset + ordinal] = std::move(leaf);
        }
        leafOffset += surfaces;
        records.push_back(std::move(parent));
        continue;
      }
      ResolvedNativeEntity r;
      r.entity = &e;
      r.surface = surface;
      r.effectiveMaterial = m;
      NativeMaterialValueCapture::Evaluate(stamp,view,uint32_t(i),0,limits,r,values[records.size()]);
      r.imageIdentity = binding->imageIdentity;
      r.imageRoot = stamp;
      r.readyImage = binding->image;
      r.requiredImageRevision = binding->requiredImageRevision;
      r.readySourceRevision = binding->readySourceRevision;
      if (r.readySourceRevision)
        r.readyImage = std::shared_ptr<const native_frontend::Image>(
            r.readySourceRevision, &r.readySourceRevision->ImageData());
      r.instance.handle = h;
      r.instance.source = binding->source;
      float *rows[] = {r.instance.transform.row0, r.instance.transform.row1,
                       r.instance.transform.row2};
      for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col)
          rows[row][col] = e.axis[col][row];
        rows[row][3] = e.origin[row];
      }
      records.push_back(std::move(r));
    }
    if (!(stamp == CurrentStamp(root)))
      return fail(AdmissionCode::StaleCurrentRoot,
                  "Native world changed during serial capture",
                  "Capture under a stable serial frontend read lease");
    phase.Next(&NativeCaptureProfile::nativeLightsUs);
    std::vector<NativeSphereLight> lights;
    lightStatus=EvaluateLights(stamp,view,limits,lightCapture,domain,lights);
    if(lightStatus)return lightStatus;
    ResolvedNativeRoot resolved{
        stamp,          view.time[0],   !filteredStaticDiagnostic_,
        records.data(), records.size(), lights.data(),
        lights.size(),  domain};
    resolved.completeDiagnosticSelection = filteredStaticDiagnostic_;
    resolved.omitEntityGuiLayers=filteredStaticDiagnostic_ && corePreview_;
    resolved.rootView=rootView;resolved.viewId=view.viewID;
    resolved.alternateViewTimeMilliseconds=view.time[1];resolved.alternateViewTimeValid=true;
    phase.Stop();
    auto geometryMismatch=[&](const idRenderModel *model,const ResolvedNativeEntity &parent) {
      AdmissionError quarantine;
      const bool haveProvider=bool(sources_);
      if(haveProvider)quarantine=sources_->QuarantineModel(model,parent.instance.source);
      const bool installed=haveProvider && !quarantine;
      geometryStore->DropStage();out.reset();
      return fail(AdmissionCode::SourceRevisionUnready,
          installed?"Current native and bound geometry differ; exact source quarantined":"Current native and bound geometry differ; quarantine unavailable",
          "Reload the exact native source before retrying",uint64_t(quarantine.code),0,parent.instance.handle);
    };
    auto rejectPrivate=[&](SourceKey key) {
      const auto it=std::find_if(geometryStore->committed_.begin(),geometryStore->committed_.end(),
          [&](const auto &entry){++shadow->geometryProfile_.sourceScanChecks;return entry.key==key;});
      if(it!=geometryStore->committed_.end()) {
        geometryStore->committedBytes_-=it->bytes;geometryStore->committed_.erase(it);
      }
      geometryStore->DropStage();
      shadow->error_={AdmissionCode::SourceRevisionUnready,stamp,{},0,geometryStore->limit_,
          "Private geometry differs from independently checked current data",
          "Use this independently validated current root; retry private reuse later"};
    };
    bool reuseEligible=geometryStore!=nullptr;
    if(reuseEligible)for(size_t p=0;p<size_t(resolved.entityCount);++p) {
      const auto &parent=resolved.entities[p];
      const auto *model=parent.entity?dynamic_cast<const idRenderModelStatic*>(parent.entity->hModel):nullptr;
      if(!model || model->IsDynamicModel()!=DM_STATIC || parent.skinPose || parent.completedEmptyStaticArea ||
         !parent.instance.source.Valid() || !parent.surfaceBindingCount || parent.readySourceRevision) {
        // Outside this narrow experiment the ordinary authoritative path is
        // unchanged. No native/bound freshness claim is made for this case.
        reuseEligible=false;geometryStore->DropStage();
        shadow->error_={AdmissionCode::UnsupportedEntity,stamp,{},0,0,
          "Current source family is outside the private geometry cohort","Use the unchanged authoritative path"};break;
      }
    }
    if(reuseEligible)for(size_t p=0;p<size_t(resolved.entityCount);++p) {
      const auto &parent=resolved.entities[p];
      const auto *model=static_cast<const idRenderModelStatic*>(parent.entity->hModel);
      if(!(model->CompletedCleanSourceKey()==parent.instance.source)) {
        reuseEligible=false;geometryStore->DropStage();
        shadow->error_={AdmissionCode::SourceRevisionUnready,stamp,parent.instance.handle,0,0,
          "Current private source identity is unready","Use the unchanged authoritative path"};break;
      }
      const auto &bound=parent.readyGeometryRevision;
      bool alreadyChecked=false;
      for(size_t q=0;q<p;++q) {
        ++shadow->geometryProfile_.sourceScanChecks;
        const auto &previous=resolved.entities[q];
        if(previous.instance.source==parent.instance.source && previous.entity->hModel!=model) {
          reuseEligible=false;geometryStore->DropStage();
          shadow->error_={AdmissionCode::InvalidIdentity,stamp,parent.instance.handle,0,0,
            "Private source identity maps to multiple models","Use the unchanged authoritative path"};break;
        }
        if(bound && previous.instance.source==parent.instance.source && previous.readyGeometryRevision==bound)
          alreadyChecked=true;
      }
      if(!reuseEligible)break;
      if(!bound || alreadyChecked)continue; // Cold products are checked before publication below.
      if(!(bound->Source()==parent.instance.source))return geometryMismatch(model,parent);
      const auto canonical=std::find_if(geometryStore->committed_.begin(),geometryStore->committed_.end(),
          [&](const auto &v){++shadow->geometryProfile_.sourceScanChecks;return v.key==parent.instance.source;});
      const auto match=CohortGeometryMatches(model,bound->Data(),canonical==geometryStore->committed_.end()?nullptr:&canonical->geometry->Data(),shadow->geometryProfile_);
      if(match==CohortCompare::NativeBoundMismatch)return geometryMismatch(model,parent);
      if(match==CohortCompare::PrivateMismatch)rejectPrivate(parent.instance.source);
    }
    // The store has its own explicit bound; the ordinary root keeps its
    // existing limit and is returned unchanged if the private experiment fails.
    auto authorityLimits=limits;
    const auto authorityStart=geometryStore?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    auto result=CaptureCurrentNativeRoot(resolved, authorityLimits, out);
    if(geometryStore) {
      shadow->geometryProfile_.authoritativeNs=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now()-authorityStart).count());
      if(out) {shadow->geometryProfile_.authoritativeGeometryBytes=out->copies.geometryBytes;
        shadow->geometryProfile_.authoritativeGeometryAllocations=out->copies.geometryPayloadAllocations;}
    }
    if(!result && reuseEligible) try {
      bool stageFailed=bool(shadow->error_);
      const auto ceiling=std::min(std::min(shadow->logicalLimit_,shadow->totalLimit_),limits.ownedPayloadLimitBytes);
      auto stageFailure=[&](AdmissionCode code,const char *why) {
        stageFailed=true;shadow->error_={code,stamp,{},0,geometryStore->limit_,why,"Use current validated legacy data or supply bounded geometry capacity"};
      };
      for(size_t p=0;p<size_t(resolved.entityCount);++p) {
        const auto &parent=resolved.entities[p];
        const auto *model=parent.entity?dynamic_cast<const idRenderModelStatic*>(parent.entity->hModel):nullptr;
        if(!model || model->IsDynamicModel()!=DM_STATIC || parent.skinPose || parent.completedEmptyStaticArea ||
           !parent.instance.source.Valid() || !parent.surfaceBindingCount || !out || p>=out->products.size() ||
           !out->products[p] || !out->products[p]->geometryRevision) {
          geometryStore->DropStage();
          shadow->error_={AdmissionCode::UnsupportedEntity,stamp,{},0,0,
              "Current bound product is outside the private geometry cohort","Use the unchanged authoritative path"};
          return result;
        }
        const auto &bound=out->products[p]->geometryRevision;
        if(!(bound->Source()==parent.instance.source))return geometryMismatch(model,parent);
        if(!(model->CompletedCleanSourceKey()==parent.instance.source)) {
          geometryStore->DropStage();
          shadow->error_={AdmissionCode::SourceRevisionUnready,stamp,parent.instance.handle,0,0,
              "Private current source identity changed","Use the unchanged authoritative path"};
          return result;
        }
        const auto canonical=std::find_if(geometryStore->committed_.begin(),geometryStore->committed_.end(),
            [&](const auto &v){++shadow->geometryProfile_.sourceScanChecks;return v.key==parent.instance.source;});
        const auto staged=std::find_if(geometryStore->staged_.begin(),geometryStore->staged_.end(),
            [&](const auto &v){++shadow->geometryProfile_.sourceScanChecks;return v.key==parent.instance.source;});
        const auto *privateGeometry=canonical!=geometryStore->committed_.end()?&canonical->geometry->Data():
            staged!=geometryStore->staged_.end()?&staged->geometry->Data():nullptr;
        bool alreadyChecked=parent.readyGeometryRevision && parent.readyGeometryRevision.get()==bound.get();
        for(size_t q=0;!alreadyChecked && q<p;++q) {
          ++shadow->geometryProfile_.sourceScanChecks;
          const auto &earlier=out->products[q];
          if(earlier && earlier->instance.source==parent.instance.source && earlier->geometryRevision.get()==bound.get())
            alreadyChecked=true;
        }
        if(!alreadyChecked) {
          const auto match=CohortGeometryMatches(model,bound->Data(),privateGeometry,shadow->geometryProfile_);
          if(match==CohortCompare::NativeBoundMismatch)return geometryMismatch(model,parent);
          if(match==CohortCompare::PrivateMismatch) {rejectPrivate(parent.instance.source);stageFailed=true;}
        }
        if(stageFailed || staged!=geometryStore->staged_.end())continue;
        if(geometryStore->staged_.size()>=geometryStore->maxSources_) {
          stageFailure(AdmissionCode::CapacityExceeded,"Private geometry source capacity is full");continue;
        }
        uint64_t bytes=sizeof(native_frontend::GeometryRevision);
        bool overflow=false;const auto &geometry=bound->Data();
        auto charge=[&](uint64_t n,uint64_t width) {if(width && n>(UINT64_MAX-bytes)/width)overflow=true;else bytes+=n*width;};
        charge(geometry.vertices.size(),sizeof(native_frontend::Vertex));charge(geometry.indices.size(),sizeof(uint32_t));
        charge(geometry.surfaces.size(),sizeof(native_frontend::Geometry::SurfaceRange));
        const uint64_t existing=geometryStore->LogicalBytes();
        uint64_t live=existing;
        auto retain=[&](uint64_t n){if(n>UINT64_MAX-live)overflow=true;else live+=n;};
        retain(bytes);retain(shadow->preloadRetained_);retain(limits.retainedOwnedPayloadBytes);
        retain(out->ownedPayloadBytes);retain(shadow->privateImageBytes_);retain(shadow->producerPublicBytes_);
        if(overflow || bytes>geometryStore->limit_ || existing>geometryStore->limit_-bytes || live>ceiling) {
          stageFailure(overflow?AdmissionCode::ByteOverflow:AdmissionCode::CapacityExceeded,"Private geometry staging exceeds its scoped logical capacity");continue;
        }
        try {
          std::shared_ptr<const native_frontend::GeometryRevision> privateOwner;
          if(canonical!=geometryStore->committed_.end()) {privateOwner=canonical->geometry;++shadow->geometryProfile_.warmSources;}
          else {
            shadow->geometryProfile_.coldPartialUnknown=true;
            if(geometryStore->testFailColdCopy_){geometryStore->testFailColdCopy_=false;throw std::bad_alloc();}
            auto copy=geometry;
            privateOwner=native_frontend::GeometryRevision::FromOwned(parent.instance.source,std::move(copy));
            if(!privateOwner){stageFailure(AdmissionCode::AllocationExhausted,"Private source geometry owner allocation failed");continue;}
            shadow->geometryProfile_.coldPartialUnknown=false;
            ++shadow->geometryProfile_.coldSources;shadow->geometryProfile_.coldBytes+=bytes;
            shadow->geometryProfile_.coldAllocations+=1+!geometry.vertices.empty()+!geometry.indices.empty()+!geometry.surfaces.empty();
          }
          geometryStore->staged_.push_back({parent.instance.source,std::move(privateOwner),bytes});
          geometryStore->stagedBytes_+=bytes;
        } catch(...) {stageFailure(AdmissionCode::AllocationExhausted,"Private geometry copy allocation failed");}
      }
      if(stageFailed)geometryStore->DropStage();
    } catch(...) {
      geometryStore->DropStage();
      shadow->error_={AdmissionCode::AllocationExhausted,stamp,{},0,0,
        "Private geometry staging failed","Use the independently checked current authoritative root"};
      // This allocation-free recovery validates every current bound product;
      // a real mismatch still rejects/quarantines rather than falling back.
      for(size_t p=0;p<size_t(resolved.entityCount);++p) {
        const auto &parent=resolved.entities[p];
        const auto *model=static_cast<const idRenderModelStatic*>(parent.entity->hModel);
        if(!out || p>=out->products.size() || !out->products[p] || !out->products[p]->geometryRevision) {
          out.reset();return fail(AdmissionCode::SourceRevisionUnready,"Current bound geometry could not be independently checked",
                                  "Supply the complete current source");
        }
        const auto &bound=out->products[p]->geometryRevision;
        if(!(bound->Source()==parent.instance.source) ||
           CohortGeometryMatches(model,bound->Data(),nullptr,shadow->geometryProfile_)!=CohortCompare::Match)
          return geometryMismatch(model,parent);
      }
    }
    if(!result && shadowAuthorized && (!geometryRequested || !shadow->error_)) {
      const auto started=std::chrono::steady_clock::now();
      auto failShadow=[&](AdmissionCode code,const char *why) {
        shadow->candidate_.reset();shadow->error_={code,stamp,{},0,shadow->logicalLimit_,why,"Use a complete supported native cohort and explicit scoped capacity"};
      };
      try {
        if(shadow->producerError_) {
          shadow->error_=shadow->producerError_;
        } else if(!resolved.completeSupportedScene || resolved.completeDiagnosticSelection ||
           !resolved.entities || !resolved.entityCount || resolved.lightCount || limits.allowNativeSky || limits.allowOrdinaryEmission) {
          failShadow(AdmissionCode::UnsupportedEntity,"Shadow requires a complete supported native cohort without lights, emission or sky");
        } else {
          bool valid=true,unsupported=false;
          bool overflow=false;
          uint64_t logical=out->ownedPayloadBytes;
          auto charge=[&](uint64_t n,uint64_t size) {
            if(size && n>(UINT64_MAX-logical)/size) {overflow=true;return;}
            logical+=n*size;
          };
          // Conservative scoped logical extents: retained and authoritative
          // roots, scratch, cold owner and one detached materialization.
          // Allocator metadata/physical heap peaks are not represented.
          charge(1,limits.retainedOwnedPayloadBytes);
          charge(1,shadow->preloadRetained_);
          if(geometryStore)charge(1,geometryStore->LogicalBytes());
          charge(1,shadow->privateImageBytes_);
          charge(1,shadow->producerPublicBytes_);
          charge(3,sizeof(OwnedNativeRoot));
          charge(1,sizeof(std::shared_ptr<const OwnedNativeRoot>)); // W1-only strong hold across End callback.
          // Asset-service source-manager ownership was checked before the
          // private capture ticket was armed; the same serial lease prevents
          // native mutation before this completed-key comparison and copy.
          // Preserve every parent and leaf in native order. The explicit
          // admission capacities bound both vectors before allocation.
          bool capacity=false;
          if(resolved.entityCount>limits.maxEntities)capacity=true;
          if(resolved.entityCount>SIZE_MAX/sizeof(ResolvedNativeEntity))overflow=true;
          if(!limits.maxSurfaceBindings)unsupported=true;
          uint64_t areaCount=0,totalSurfaces=0;
          if(!overflow && !capacity && !unsupported)for(uint64_t p=0;p<resolved.entityCount;++p) {
            const auto &parent=resolved.entities[p];
            const auto *entity=parent.entity;
            const auto *model=entity && entity->hModel
                ?dynamic_cast<const idRenderModelStatic*>(entity->hModel):nullptr;
            if(!model || model->IsDynamicModel()!=DM_STATIC || model->IsDefaultModel() ||
               parent.skinPose || parent.completedEmptyStaticArea || parent.readySourceRevision || !parent.surfaceBindings ||
               !parent.surfaceBindingCount) {unsupported=true;continue;}
            const auto nativeSurfaces=NativeSurfaceCount(model);
            if(nativeSurfaces<=0 || parent.surfaceBindingCount!=uint64_t(nativeSurfaces)) {
              unsupported=true;continue;
            }
            if(model->IsStaticWorldModel())++areaCount;
            else if(entity->callback || entity->callbackData || entity->numJoints || entity->joints ||
                    entity->customSkin || entity->customShader || entity->referenceShader ||
                    entity->referenceSound || entity->shaderParms[7]!=0)unsupported=true;
            if(!parent.instance.source.Valid() || !(model->CompletedCleanSourceKey()==parent.instance.source))valid=false;
            if(parent.surfaceBindingCount>UINT64_MAX-totalSurfaces) {overflow=true;break;}
            totalSurfaces+=parent.surfaceBindingCount;
            if(totalSurfaces>limits.maxSurfaceBindings) {capacity=true;break;}
            for(uint64_t i=0;i<parent.surfaceBindingCount;++i) {
              const auto &leaf=parent.surfaceBindings[i];
              if(!model->IsStaticWorldModel() &&
                 (!leaf.effectiveMaterial || !leaf.effectiveMaterial->ConstantRegisters()))unsupported=true;
            }
          }
          if(areaCount!=1)unsupported=true;
          if(totalSurfaces>limits.maxSurfaceBindings)capacity=true;
          if(totalSurfaces>SIZE_MAX/sizeof(ResolvedNativeEntity))overflow=true;
          charge(totalSurfaces,sizeof(ResolvedNativeEntity)+5*128+256+
                 2*sizeof(native_frontend::SurfaceMaterial)+2*sizeof(native_frontend::OpaqueSurface)+
                 3*sizeof(native_frontend::Geometry::SurfaceRange));
          charge(resolved.entityCount,sizeof(ResolvedNativeEntity)+3*sizeof(InstanceSnapshot)+3*sizeof(std::shared_ptr<const native_frontend::Products>));
          charge(resolved.entityCount,3*(sizeof(native_frontend::Products)+sizeof(native_frontend::GeometryRevision)));
          charge(2,sizeof(std::vector<ResolvedNativeEntity>));
          if(resolved.portalDomain) {
            charge(3,sizeof(NativePortalDomain));
            charge(uint64_t(resolved.portalDomain->seeds.size()),3*sizeof(int32_t));
            charge(uint64_t(resolved.portalDomain->depthByArea.size()),3*sizeof(int32_t));
          }
          if(!unsupported && !overflow && !capacity)for(uint64_t p=0;p<resolved.entityCount;++p) {
            const auto &parent=resolved.entities[p];
            if(!parent.surfaceBindings)continue;
            for(uint64_t i=0;i<parent.surfaceBindingCount;++i) {
              const auto &leaf=parent.surfaceBindings[i];
              valid &= !leaf.diagnosticSurfaceOmitted && !leaf.readySourceRevision && !leaf.readySky && !leaf.readyEmission && !leaf.skinPose && leaf.surface && leaf.surface.Geometry();
              charge(leaf.registerCount,sizeof(float)); // Detached materialization, even for shared native constants.
              if(leaf.effectiveMaterial)charge(std::strlen(leaf.effectiveMaterial->GetFileName()),1);
              else valid=false;
              if(leaf.surface && leaf.surface.Geometry()) {
                const auto g=leaf.surface.Geometry();
                if(g.NumVerts()<0 || g.NumIndexes()<0)valid=false;
                else {charge(uint64_t(g.NumVerts()),3*sizeof(native_frontend::Vertex));charge(uint64_t(g.NumIndexes()),3*sizeof(uint32_t));}
              }
              const std::shared_ptr<const native_frontend::Image> images[]={leaf.readyImage,leaf.readyNormal,leaf.readySpecular,leaf.readyCoverage,leaf.readyEmission};
              const native_frontend::ImageRevision revisions[]={leaf.requiredImageRevision,leaf.requiredNormalRevision,leaf.requiredSpecularRevision,leaf.requiredCoverageRevision,leaf.requiredEmissionRevision};
              const idImage *identities[]={leaf.imageIdentity,leaf.normalIdentity,leaf.specularIdentity,leaf.coverageIdentity,leaf.emissionIdentity};
              for(size_t role=0;role<5;++role) {
                if(!images[role]) {
                  if(role==0 || identities[role] || revisions[role].identity || revisions[role].revision)valid=false;
                  continue;
                }
                if(!identities[role]) {valid=false;continue;}
                if(!revisions[role].Valid() || !(images[role]->revision==revisions[role])) {valid=false;continue;}
                const auto *image=shadow->PrivateDecodedImage(revisions[role]);
                if(!image){valid=false;continue;}
                charge(3,sizeof(native_frontend::Image));charge(image->rgba.size(),3);charge(image->packed.size(),3);
                charge(image->mips.size(),3*sizeof(native_frontend::Image::Mip));
                charge(image->program.size(),3);charge(image->binaryName.size(),3);charge(image->resolvedBinaryPath.size(),3);
              }
            }
          }
          shadow->logicalBytes_=logical;
          const auto ceiling=std::min(std::min(shadow->logicalLimit_,shadow->totalLimit_),limits.ownedPayloadLimitBytes);
          shadow->shadowCeiling_=ceiling;
          if(overflow) failShadow(AdmissionCode::ByteOverflow,"Shadow scoped logical capacity arithmetic overflows");
          else if(capacity) failShadow(AdmissionCode::CapacityExceeded,"Shadow parent or surface count exceeds explicit admission capacity");
          else if(unsupported) failShadow(AdmissionCode::UnsupportedEntity,"Shadow requires one nonempty static area and supported constant-material rigid members");
          else if(!valid) failShadow(AdmissionCode::SourceRevisionUnready,"Shadow native source or selected surface is unsupported or invalid");
          else if(!ceiling || logical>=ceiling)
            failShadow(AdmissionCode::CapacityExceeded,"Shadow scoped logical capacity is insufficient");
          else {
            const auto w1Start=geometryStore?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
            std::vector<ResolvedNativeEntity> parents(resolved.entities,resolved.entities+size_t(resolved.entityCount));
            std::vector<ResolvedNativeEntity> leaves;leaves.reserve(size_t(totalSurfaces));
            for(uint64_t p=0;p<resolved.entityCount;++p) {
              const auto &source=resolved.entities[p];const size_t first=leaves.size();
              leaves.insert(leaves.end(),source.surfaceBindings,source.surfaceBindings+size_t(source.surfaceBindingCount));
              parents[size_t(p)].readyGeometryRevision.reset();
              parents[size_t(p)].readySourceRevision.reset();
              if(geometryStore) {
                const auto item=std::find_if(geometryStore->staged_.begin(),geometryStore->staged_.end(),
                    [&](const auto &v){return v.key==source.instance.source;});
                if(item==geometryStore->staged_.end() || !item->geometry || item->geometry->HasNativeValidation())
                  throw std::runtime_error("Missing unvalidated private geometry staging");
                parents[size_t(p)].readyGeometryRevision=item->geometry;
                for(size_t leaf=first;leaf<leaves.size();++leaf)leaves[leaf].readyGeometryRevision=item->geometry;
              }
              parents[size_t(p)].surfaceBindings=leaves.data()+first;
            }
            auto cloneImage=[&](std::shared_ptr<const native_frontend::Image> &image,native_frontend::ImageRevision revision) {
              if(image) image=std::make_shared<const native_frontend::Image>(*shadow->PrivateDecodedImage(revision));
            };
            for(auto &leaf:leaves) {
              if(!geometryStore)leaf.readyGeometryRevision.reset();
              leaf.readySourceRevision.reset();
              cloneImage(leaf.readyImage,leaf.requiredImageRevision);cloneImage(leaf.readyNormal,leaf.requiredNormalRevision);
              cloneImage(leaf.readySpecular,leaf.requiredSpecularRevision);cloneImage(leaf.readyCoverage,leaf.requiredCoverageRevision);
              cloneImage(leaf.readyEmission,leaf.requiredEmissionRevision);
            }
            auto independent=resolved;independent.entities=parents.data();
            if(resolved.portalDomain)independent.portalDomain=std::make_shared<const NativePortalDomain>(*resolved.portalDomain);
            auto shadowLimits=limits;shadowLimits.retainedOwnedPayloadBytes=0;
            shadowLimits.ownedPayloadLimitBytes=(ceiling-logical)/2;
            { NativeCaptureProfileScope profile(&shadow->work_);
              shadow->error_=CaptureCurrentNativeRoot(independent,shadowLimits,shadow->candidate_,false); }
            if(geometryStore)shadow->geometryProfile_.w1ConstructionNs=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now()-w1Start).count());
            if(!shadow->error_ && shadow->candidate_) {
              shadow->geometryProfile_.w1GeometryBytes=shadow->candidate_->copies.geometryBytes;
              shadow->geometryProfile_.w1GeometryAllocations=shadow->candidate_->copies.geometryPayloadAllocations;
              const auto bytes=shadow->candidate_->ownedPayloadBytes;
              if(bytes>(ceiling-logical)/2)failShadow(AdmissionCode::CapacityExceeded,"Shadow output exceeds its scoped logical capacity");
              else {shadow->logicalBytes_+=2*bytes;shadow->stamp_=stamp;shadow->candidateWitness_=shadow->candidate_;}
            }
          }
        }
      } catch(...) {failShadow(AdmissionCode::AllocationExhausted,"Shadow allocation or copy failed");}
      shadow->elapsedNs_=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-started).count());
    }
    return result;
  } catch (const std::bad_alloc &) {
    return fail(AdmissionCode::AllocationExhausted,
                "Capture scratch allocation is unavailable",
                "Provide capacity; no partial root is returned");
  }
}
AdmissionError NativeCohortShadow::Request(uint64_t selectedFrame,const std::shared_ptr<const OwnedNativeRoot> &selectedRoot) noexcept {
  if(!endLeaseActive_)return {AdmissionCode::StaleCurrentRoot,stamp_,{},0,0,
    "Shadow request is outside the final controller handoff","Use the final successful End callback"};
  auto accepted=selectedRoot_.lock();
  if(!selectedFrame_ || selectedFrame!=selectedFrame_ || !selectedSerialScope_ ||
      NativeFrontendSerialIdentity()!=selectedSerialScope_ || !accepted || !selectedRoot ||
      accepted.get()!=selectedRoot.get() || accepted.owner_before(selectedRoot) || selectedRoot.owner_before(accepted) ||
      !(accepted->snapshot.stamp==stamp_) || requested_) {
    selectedFrame_=selectedSerialScope_=0;selectedRoot_.reset();sealed_.reset();requested_=false;
    error_={AdmissionCode::StaleCurrentRoot,stamp_,{},0,logicalLimit_,"Selected frame packet does not own this exact captured root","Use one exact selected packet"};return error_;
  }
  requested_=true;return {};
}
// Returns a conservative logical charge for the detached graph before any
// allocation. It is not allocator metadata or an ongoing process-memory cap.
static AdmissionError ExactDetachedCharge(const OwnedNativeRoot &root,uint64_t &bytes) noexcept {
  bytes=0;bool overflow=false,unsupported=false;
  auto add=[&](uint64_t n,uint64_t width) {
    if(width && n>(UINT64_MAX-bytes)/width)overflow=true;else bytes+=n*width;
  };
  auto image=[&](const native_frontend::Image &i) {
    add(1,sizeof(i));add(i.rgba.size(),1);add(i.packed.size(),1);
    add(i.mips.size(),sizeof(native_frontend::Image::Mip));add(i.program.size(),1);
    add(i.binaryName.size(),1);add(i.resolvedBinaryPath.size(),1);
  };
  auto geometry=[&](const native_frontend::Geometry &g) {
    add(g.vertices.size(),sizeof(native_frontend::Vertex));add(g.indices.size(),sizeof(uint32_t));
    add(g.surfaces.size(),sizeof(native_frontend::Geometry::SurfaceRange));
    add(g.skinInfluences.size(),sizeof(native_frontend::Geometry::SkinInfluence));
    add(g.completedDrawVertexBytes.size(),1);
    if(g.skinJointCount || !g.skinInfluences.empty())unsupported=true;
  };
  auto material=[&](const native_frontend::Material &m) {
    add(m.registers.size(),sizeof(float));add(1,sizeof(std::string));add(m.declaration.size(),1);
    if(m.sky)unsupported=true;
  };
  add(1,sizeof(OwnedNativeRoot));add(root.snapshot.instances.size(),sizeof(InstanceSnapshot));
  add(root.products.size(),sizeof(std::shared_ptr<const native_frontend::Products>));
  if(root.casingDiagnostic || root.filteredStaticDiagnostic || !root.snapshot.stamp.Valid() ||
     root.preparedStatic || root.preparedGpuInput || root.preparedLights || root.preparedEmission || root.preparedSky ||
     !root.lights.empty() || root.snapshot.requiredLightCount || root.emission.Enabled() || root.sky.Enabled() ||
     root.products.empty() || root.products.size()!=root.snapshot.instances.size())unsupported=true;
  if(root.portalDomain) {
    add(1,sizeof(NativePortalDomain));add(root.portalDomain->seeds.size(),sizeof(int32_t));
    add(root.portalDomain->depthByArea.size(),sizeof(int32_t));
  }
  uint64_t areas=0;
  for(size_t i=0;i<root.products.size();++i) {
    const auto &p=root.products[i];
    if(!p){unsupported=true;continue;}
    if(p->nativeStaticArea)++areas;
    if(p->sourceRevision || p->skinPose || p->completedEmptyStaticArea || p->instance.completedEmptyStaticArea ||
       !p->instance.source.Valid() || !(p->instance.handle==root.snapshot.instances[i].handle) ||
       !(p->instance.source==root.snapshot.instances[i].source))unsupported=true;
    if(p->geometryRevision && !(p->geometryRevision->Source()==p->instance.source))unsupported=true;
    const auto &g=p->GeometryData();
    if(g.vertices.empty() || g.indices.empty() || p->surfaceMaterials.empty())unsupported=true;
    add(1,sizeof(native_frontend::Products));add(1,sizeof(native_frontend::GeometryRevision));
    geometry(p->geometry);geometry(g);image(p->image);material(p->material);
    add(p->surfaceMaterials.size(),sizeof(native_frontend::SurfaceMaterial));
    add(p->opaqueSurfaces.size(),sizeof(native_frontend::OpaqueSurface));
    for(const auto &surface:p->surfaceMaterials) {
      if(surface.sky || surface.diagnosticOmitted || !surface.image || !surface.imageRevision.Valid() ||
         !(surface.image->revision==surface.imageRevision))unsupported=true;
      material(surface.material);if(surface.image)image(*surface.image);
    }
    for(const auto &surface:p->opaqueSurfaces) {
      if(surface.emission || surface.emissionEnabled)unsupported=true;
      auto roleValid=[](const std::shared_ptr<const native_frontend::Image> &image,
                        native_frontend::ImageRevision revision) {
        return image ? revision.Valid() && image->revision==revision : !revision.identity && !revision.revision;
      };
      if(!roleValid(surface.normal,surface.normalRevision) || !roleValid(surface.specular,surface.specularRevision) ||
         !roleValid(surface.coverage,surface.coverageRevision))unsupported=true;
      if(surface.normal)image(*surface.normal);if(surface.specular)image(*surface.specular);
      if(surface.coverage)image(*surface.coverage);
    }
  }
  if(areas!=1)unsupported=true;
  if(overflow)return {AdmissionCode::ByteOverflow,root.snapshot.stamp,{},0,0,
    "Exact cohort copy charge overflows","Use a representable logical capacity"};
  if(unsupported)return {AdmissionCode::UnsupportedEntity,root.snapshot.stamp,{},0,0,
    "Exact cohort contains an unsupported or unready descendant","Use the supported complete native cohort"};
  return {};
}
AdmissionError NativeCohortShadow::RequestExact(uint64_t frame,const std::shared_ptr<const OwnedNativeRoot> &root) noexcept {
  auto result=Request(frame,root);
  if(!result)exactRequested_=true;
  return result;
}
void NativeCohortShadow::EndControllerFrame(uint64_t frame,bool successful,const std::shared_ptr<const OwnedNativeRoot> &heldRoot) noexcept {
  auto *s=active_;if(!s)return;
  auto accepted=s->selectedRoot_.lock();
  const bool matches=successful && s->endLeaseActive_ && s->requested_ && frame==s->selectedFrame_ &&
      s->selectedSerialScope_ && NativeFrontendSerialIdentity()==s->selectedSerialScope_ && accepted && heldRoot &&
      accepted.get()==heldRoot.get() && !accepted.owner_before(heldRoot) && !heldRoot.owner_before(accepted) &&
      accepted->snapshot.stamp==s->stamp_;
  if(matches) {
    if(s->exactRequested_) {
      uint64_t charge=0;
      s->error_=ExactDetachedCharge(*s->sealed_,charge);
      if(!s->error_ && (!s->camera_.valid || !s->logicalBytes_ || charge>s->logicalBytes_))
        s->error_={AdmissionCode::CapacityExceeded,s->stamp_,{},charge,s->logicalBytes_,
          "Exact cohort exceeds its reserved private logical charge","Use a bounded supported capture"};
      if(!s->error_) {
        if(s->logicalBytes_>UINT64_MAX-sizeof(ExactFrame))
          s->error_={AdmissionCode::ByteOverflow,s->stamp_,{},0,s->shadowCeiling_,
            "Exact owner reservation overflows","Use representable logical bounds"};
        else {
          s->exactReservation_=s->logicalBytes_+sizeof(ExactFrame);
          if(!s->shadowCeiling_ || s->exactReservation_>s->shadowCeiling_)
            s->error_={AdmissionCode::CapacityExceeded,s->stamp_,{},s->exactReservation_,s->shadowCeiling_,
              "Exact owner reservation exceeds the capture bound","Provide sufficient scoped logical capacity"};
        }
      }
      if(!s->error_){s->ready_=std::move(s->sealed_);s->readyExact_=true;}
    } else s->error_=s->BuildDetached(s->ready_);
    if(!s->error_)s->readyWitness_=s->ready_;
  } else if(s->requested_ && !s->error_) {
    s->error_={AdmissionCode::StaleCurrentRoot,s->stamp_,{},0,0,"Final controller status or selected owner changed","Use a successful exact selected frame"};
  }
  s->candidate_.reset();s->sealed_.reset();s->endLeaseActive_=false;s->requested_=false;s->exactRequested_=false;
  if(!matches || s->error_) {if(s->geometryStore_)s->geometryStore_->DropStage();s->ready_.reset();s->readyExact_=false;s->selectedRoot_.reset();s->selectedFrame_=s->selectedSerialScope_=0;}
}
AdmissionError NativeCohortShadow::TakeAfterEnd(uint64_t selectedFrame,const std::shared_ptr<const OwnedNativeRoot> &selectedRoot,
                                                std::shared_ptr<const OwnedNativeRoot> &out) noexcept {
  out.reset();
  if(endLeaseActive_ || (sealed_ && selectedFrame_ && !ready_))return {AdmissionCode::StaleCurrentRoot,stamp_,{},0,0,
    "Shadow delivery is not available until the final handoff returns","Take the selected frame after End"};
  auto accepted=selectedRoot_.lock();
  if(readyExact_)return {AdmissionCode::StaleCurrentRoot,stamp_,{},0,0,"Exact handoff requires its opaque Take","Use TakeExactAfterEnd"};
  if(!ready_ || !selectedFrame_ || selectedFrame!=selectedFrame_ || !selectedSerialScope_ ||
      NativeFrontendSerialIdentity()!=selectedSerialScope_ || !accepted || !selectedRoot ||
      accepted.get()!=selectedRoot.get() || accepted.owner_before(selectedRoot) || selectedRoot.owner_before(accepted) ||
      !(accepted->snapshot.stamp==stamp_)) {
    ready_.reset();selectedRoot_.reset();selectedFrame_=selectedSerialScope_=0;
    const AdmissionError operation{AdmissionCode::StaleCurrentRoot,stamp_,{},0,0,"No exact post-handoff shadow is available in this serial scope","Use the successfully selected frame once"};if(!error_)error_=operation;return operation;
  }
  out=std::move(ready_);selectedRoot_.reset();selectedFrame_=selectedSerialScope_=0;return {};
}
void NativeCohortShadow::ExactCheckpoint(ExactFaultPlan *plan,ExactFaultPoint point) {
  if(plan && plan->point==point) {plan->hit=true;throw std::bad_alloc();}
}
AdmissionError NativeCohortShadow::TakeExactAfterEnd(uint64_t frame,const std::shared_ptr<const OwnedNativeRoot> &root,
                                                     std::unique_ptr<ExactFrame> &out) noexcept {
  return TakeExactAfterEndImpl(frame,root,out,nullptr);
}
AdmissionError NativeCohortShadow::TakeExactAfterEndImpl(uint64_t frame,const std::shared_ptr<const OwnedNativeRoot> &root,
                                                         std::unique_ptr<ExactFrame> &out,ExactFaultPlan *plan) noexcept {
  if(plan){plan->hit=false;plan->partialRoot.reset();plan->partialProduct.reset();}
  out.reset();
  if(endLeaseActive_ || (sealed_ && selectedFrame_ && !ready_))return {AdmissionCode::StaleCurrentRoot,stamp_,{},0,0,
    "Exact delivery is unavailable until the final handoff returns","Take the selected frame after End"};
  if(ready_ && !readyExact_)return {AdmissionCode::StaleCurrentRoot,stamp_,{},0,0,"Public handoff requires its public Take","Use TakeAfterEnd"};
  auto accepted=selectedRoot_.lock();
  if(!readyExact_ || !ready_ || !selectedFrame_ || frame!=selectedFrame_ || !selectedSerialScope_ ||
     NativeFrontendSerialIdentity()!=selectedSerialScope_ || !accepted || !root || accepted.get()!=root.get() ||
     accepted.owner_before(root) || root.owner_before(accepted) || !(accepted->snapshot.stamp==stamp_) ||
     !(ready_->snapshot.stamp==stamp_)) {
    if(geometryStore_)geometryStore_->DropStage();
    ready_.reset();readyExact_=false;selectedRoot_.reset();selectedFrame_=selectedSerialScope_=0;
    const AdmissionError operation{AdmissionCode::StaleCurrentRoot,stamp_,{},0,0,"No exact post-handoff owner is available","Use the selected frame once in its serial scope"};if(!error_)error_=operation;return operation;
  }
  try {if(plan)plan->partialRoot=ready_;ExactCheckpoint(plan,ExactFaultPoint::TokenBeforeNew);out.reset(new ExactFrame(std::move(ready_),camera_,stamp_,frame,exactReservation_));}
  catch(...) {if(geometryStore_)geometryStore_->DropStage();ready_.reset();readyExact_=false;selectedRoot_.reset();selectedFrame_=selectedSerialScope_=0;
    const AdmissionError operation{AdmissionCode::AllocationExhausted,stamp_,{},0,logicalLimit_,"Exact owner allocation failed","Provide available scoped capacity"};if(!error_)error_=operation;return operation;}
  if(geometryStore_)geometryStore_->Commit();
  readyExact_=false;selectedRoot_.reset();selectedFrame_=selectedSerialScope_=0;return {};
}
AdmissionError NativeCohortShadow::AdaptExact(const ExactFrame &token,uint64_t frame,uint64_t capacity,
                                              uint64_t retained,std::shared_ptr<const OwnedNativeRoot> &out) noexcept {
  return AdaptExactImpl(token,frame,capacity,retained,out,nullptr);
}
AdmissionError NativeCohortShadow::AdaptExactMeasured(const ExactFrame &token,uint64_t frame,uint64_t capacity,
    uint64_t retained,std::shared_ptr<const OwnedNativeRoot> &out,NativeCohortAdapterProfile &profile) noexcept {
  return AdaptExactImpl(token,frame,capacity,retained,out,nullptr,&profile);
}
AdmissionError NativeCohortShadow::AdaptExactImpl(const ExactFrame &token,uint64_t frame,uint64_t capacity,
                                                  uint64_t retained,std::shared_ptr<const OwnedNativeRoot> &out,
                                                  ExactFaultPlan *plan,NativeCohortAdapterProfile *profile) noexcept {
  if(profile)*profile={};
  struct AdapterTiming {NativeCohortAdapterProfile *profile;std::chrono::steady_clock::time_point start;
    explicit AdapterTiming(NativeCohortAdapterProfile *p):profile(p),start(p?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{}){}
    ~AdapterTiming(){if(profile)profile->elapsedNs=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());}} timing(profile);
  if(plan){plan->hit=false;plan->partialRoot.reset();plan->partialProduct.reset();}
  out.reset();
  auto fail=[&](AdmissionCode code,const char *why,uint64_t used=0) {
    return AdmissionError{code,token.stamp_,{},used,capacity,why,"Use a valid exact frame and sufficient logical capacity"};
  };
  if(!token.root_ || !token.frame_ || frame!=token.frame_ || !token.stamp_.Valid() ||
     !(token.root_->snapshot.stamp==token.stamp_) || !token.camera_.valid)
    return fail(AdmissionCode::StaleCurrentRoot,"Exact frame or historical owner does not match");
  uint64_t copyBytes=0;
  auto validation=ExactDetachedCharge(*token.root_,copyBytes);
  if(validation)return validation;
  if(!capacity || !token.reservation_)return fail(AdmissionCode::CapacityUnconfigured,"Exact logical capacity is not configured");
  if(retained>UINT64_MAX-token.reservation_ || retained+token.reservation_>UINT64_MAX-copyBytes)
    return fail(AdmissionCode::ByteOverflow,"Exact logical capacity arithmetic overflows");
  const uint64_t total=retained+token.reservation_+copyBytes;
  if(total>capacity)return fail(AdmissionCode::CapacityExceeded,"Exact detached copy exceeds logical capacity",total);
  try {
    image_lease_audit::OwnedContextScope ownedContext(image_lease_audit::GetOwnedContext(token.root_));
    auto detached=CloneOwnedNativeRoot(token.root_);
    if(plan)plan->partialRoot=detached;
    ExactCheckpoint(plan,ExactFaultPoint::AfterRoot);
    detached->camera=token.camera_;detached->ownedPayloadBytes=copyBytes;
    if(token.root_->portalDomain)detached->portalDomain=owned_output::ClonePortal(*token.root_->portalDomain);
    detached->products.clear();detached->products.reserve(token.root_->products.size());
    auto material=[](native_frontend::Material &m) {
      const auto &r=static_cast<const native_frontend::MaterialRegisters&>(m.registers);
      m.registers=std::vector<float>(r.begin(),r.end());
      if(image_lease_audit::OwnedTrackingActive())m.declaration=owned_output::CopyDeclaration(m.declaration);
      else m.declaration=std::string(m.declaration.Value());
    };
    auto image=[](std::shared_ptr<const native_frontend::Image> &i) {
      if(i)i=image_lease_audit::MakeSharedOwned<const native_frontend::Image>(image_lease_audit::OwnedTrackingActive()?owned_output::Image(*i):0,*i);
    };
    bool firstProduct=true;
    for(const auto &source:token.root_->products) {
      auto product=owned_output::CloneDetachedProduct(*source,true);
      if(plan && firstProduct)plan->partialProduct=product;
      if(profile)profile->partialGeometryUnknown=true;
      auto geometryReservation=image_lease_audit::ReserveOwnedBody(image_lease_audit::OwnedTrackingActive()?
          owned_output::Sum({owned_output::Geometry(source->GeometryData()),sizeof(native_frontend::GeometryRevision)}):0);
      auto geometry=source->GeometryData();
      if(profile) {
        profile->geometryBytes+=geometry.vertices.size()*sizeof(native_frontend::Vertex)+geometry.indices.size()*sizeof(uint32_t)+
            geometry.surfaces.size()*sizeof(native_frontend::Geometry::SurfaceRange)+
            geometry.skinInfluences.size()*sizeof(native_frontend::Geometry::SkinInfluence)+geometry.completedDrawVertexBytes.size();
        profile->geometryPayloadAllocations+=!geometry.vertices.empty()+!geometry.indices.empty()+!geometry.surfaces.empty()+
            !geometry.skinInfluences.empty()+!geometry.completedDrawVertexBytes.empty();
        profile->partialGeometryUnknown=false;
      }
      product->geometryRevision=OwnUncertifiedGeometryRevision(source->instance.source,std::move(geometry),std::move(geometryReservation));
      if(!product->geometryRevision)return fail(AdmissionCode::AllocationExhausted,"Exact geometry copy failed");
      if(profile)++profile->geometryOwners;
      if(firstProduct)ExactCheckpoint(plan,ExactFaultPoint::AfterGeometry);
      material(product->material);
      bool firstSurface=true;
      for(auto &surface:product->surfaceMaterials){
        material(surface.material);image(surface.image);
        if(firstProduct && firstSurface)ExactCheckpoint(plan,ExactFaultPoint::AfterMaterialImage);
        firstSurface=false;
      }
      for(auto &surface:product->opaqueSurfaces){image(surface.normal);image(surface.specular);image(surface.coverage);}
      detached->products.push_back(std::move(product));
      if(firstProduct)ExactCheckpoint(plan,ExactFaultPoint::AfterFirstProduct);
      firstProduct=false;
    }
    out=std::move(detached);return {};
  } catch(...) {return fail(AdmissionCode::AllocationExhausted,"Exact detached copy allocation failed");}
}
AdmissionError NativeCohortShadow::BuildDetached(std::shared_ptr<const OwnedNativeRoot> &out) {
  out.reset();
  auto fail=[&](AdmissionCode code,const char *reason) {
    error_={code,stamp_,{},0,logicalLimit_,reason,"Use one available fully sealed native cohort"};return error_;
  };
  if(!sealed_ || materialized_)return fail(AdmissionCode::SourceRevisionUnready,"Shadow cohort is unsealed or already materialized");
  try {
    image_lease_audit::OwnedContextScope ownedContext(image_lease_audit::GetOwnedContext(sealed_));
    auto root=CloneOwnedNativeRoot(sealed_);
    root->camera=camera_;
    auto add=[&](uint64_t n,uint64_t size) {
      if(size && n>(UINT64_MAX-root->ownedPayloadBytes)/size)throw std::bad_alloc();
      root->ownedPayloadBytes+=n*size;
    };
    if(sealed_->portalDomain) {
      add(1,sizeof(NativePortalDomain));add(sealed_->portalDomain->seeds.size(),sizeof(int32_t));
      add(sealed_->portalDomain->depthByArea.size(),sizeof(int32_t));
      root->portalDomain=owned_output::ClonePortal(*sealed_->portalDomain);
    }
    root->products.clear();root->products.reserve(sealed_->products.size());
    auto copyImage=[&](std::shared_ptr<const native_frontend::Image> &image) {
      if(image) {
        add(1,sizeof(native_frontend::Image));add(image->rgba.size(),1);add(image->packed.size(),1);
        add(image->mips.size(),sizeof(native_frontend::Image::Mip));add(image->program.size(),1);
        add(image->binaryName.size(),1);add(image->resolvedBinaryPath.size(),1);
        image=image_lease_audit::MakeSharedOwned<const native_frontend::Image>(image_lease_audit::OwnedTrackingActive()?owned_output::Image(*image):0,*image);
      }
    };
    for(const auto &source:sealed_->products) {
      auto product=owned_output::CloneDetachedProduct(*source,false);
      auto geometryReservation=image_lease_audit::ReserveOwnedBody(image_lease_audit::OwnedTrackingActive()?
          owned_output::Sum({owned_output::Geometry(source->GeometryData()),sizeof(native_frontend::GeometryRevision)}):0);
      auto geometry=source->GeometryData();
      product->geometryRevision=OwnUncertifiedGeometryRevision(source->instance.source,std::move(geometry),std::move(geometryReservation));
      if(!product->geometryRevision)return fail(AdmissionCode::AllocationExhausted,"Shadow materialized geometry allocation failed");
      for(auto &surface:product->surfaceMaterials) {
        copyImage(surface.image);
        const auto &values=static_cast<const native_frontend::MaterialRegisters&>(surface.material.registers);
        add(values.size(),sizeof(float));add(surface.material.declaration.size(),1);
        surface.material.registers=std::vector<float>(values.begin(),values.end());
        if(image_lease_audit::OwnedTrackingActive())surface.material.declaration=owned_output::CopyDeclaration(surface.material.declaration);
        else surface.material.declaration=std::string(surface.material.declaration.Value());
      }
      for(auto &surface:product->opaqueSurfaces) {
        copyImage(surface.normal);copyImage(surface.specular);copyImage(surface.coverage);copyImage(surface.emission);
      }
      root->products.push_back(std::move(product));
    }
    if(root->ownedPayloadBytes>std::min(logicalLimit_,totalLimit_))return fail(AdmissionCode::CapacityExceeded,"Shadow materialization exceeds its explicit logical capacity");
    materialized_=true;out=std::move(root);return {};
  } catch(...) {return fail(AdmissionCode::AllocationExhausted,"Shadow materialization allocation failed");}
}
} // namespace renderer_clean
