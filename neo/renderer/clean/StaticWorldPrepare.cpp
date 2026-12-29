// SPDX-License-Identifier: GPL-3.0-or-later
#include "StaticWorldPrepare.h"
#include "UnifiedShadingCache.h"
#include "ConnectedMd5Preparation.h"
#include "NativeOwnedAllocationPlans.h"
#include "NativeAllocationAudit.h"
#include <algorithm>
#include <cmath>
#include <cfloat>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <map>
#include <new>
#include <numeric>
#include <stdexcept>
#include <set>
#include <tuple>
namespace renderer_clean {
bool RgbaMaterialReceiptEligible(const OwnedNativeRoot &root) noexcept {
  if(root.emission.Enabled() || root.sky.Enabled())return false;
  for(const auto &owner:root.products) {
    if(!owner || !owner->opaqueSurfaces.empty() || owner->skinPose)return false;
    const auto &g=owner->GeometryData();
    if(g.skinJointCount)return false;
    if(owner->completedEmptyStaticArea) {
      if(!g.vertices.empty() || !g.indices.empty() || !g.surfaces.empty() || !g.skinInfluences.empty() || !g.completedDrawVertexBytes.empty())return false;
    } else if(!owner->geometryRevision || !owner->geometryRevision->HasNativeValidation() ||
        !(owner->geometryRevision->Source()==owner->instance.source))return false;
    for(const auto &surface:owner->surfaceMaterials)if(!surface.diagnosticOmitted &&
        (surface.material.sky || surface.sky || !surface.image || !surface.imageRevision.Valid() ||
         !(surface.imageRevision==surface.image->revision)))return false;
  }
  return true;
}
namespace {
// Diagnostic original-behavior comparison changes only this constant. The
// public layout, exact checks and regression fixture remain identical.
constexpr bool UseSourceUvWitness=true;
inline bool SourceUvWitnessEnabled() noexcept {return UseSourceUvWitness;}
// Stage69 comparison keeps Stage68 ownership enabled in both variants.
constexpr bool UseScopedUvCacheValidation=true;
inline bool ScopedUvCacheValidationEnabled() noexcept {return UseScopedUvCacheValidation;}
constexpr bool UseDetachedRemapCertificates=true;
inline bool DetachedRemapCertificatesEnabled() noexcept {return UseDetachedRemapCertificates;}
}
uint64_t PreparedStaticWorld::CurrentUvWitnessBound(uint64_t owners,uint64_t surfaces,uint64_t remapSurfaces) noexcept {
  if(owners>UINT64_MAX/sizeof(CurrentUvOwner) || surfaces>UINT64_MAX/sizeof(CurrentUvSurface) ||
     remapSurfaces>UINT64_MAX/sizeof(CurrentRemapSurface))return UINT64_MAX;
  const auto a=owners*sizeof(CurrentUvOwner),b=surfaces*sizeof(CurrentUvSurface),c=remapSurfaces*sizeof(CurrentRemapSurface);
  if(b>UINT64_MAX-a || c>UINT64_MAX-a-b)return UINT64_MAX;
  return a+b+c;
}
uint64_t PreparedStaticWorld::CurrentUvWitnessBytes() const noexcept {
  return CurrentUvWitnessBound(currentUvOwners_.capacity(),currentUvSurfaces_.capacity(),currentRemapSurfaces_.capacity());
}
struct PreparedCurrentUvFactory {
  using Owner=PreparedStaticWorld::CurrentUvOwner;
  using Surface=PreparedStaticWorld::CurrentUvSurface;
  using RemapSurface=PreparedStaticWorld::CurrentRemapSurface;
  template<class T> static bool SameOwner(const std::shared_ptr<T> &a,const std::shared_ptr<T> &b) {
    return a==b && !a.owner_before(b) && !b.owner_before(a);
  }
  static uint64_t Plan(const OwnedNativeRoot &root) noexcept {
    if(!SourceUvWitnessEnabled())return 0;
    uint64_t surfaces=0,materials=0;
    for(const auto &p:root.products) {
      if(!p || p->opaqueSurfaces.size()>UINT64_MAX-surfaces)return image_lease_audit::UnknownBytes;
      surfaces+=p->opaqueSurfaces.size();
      if(p->surfaceMaterials.size()>UINT64_MAX-materials)return image_lease_audit::UnknownBytes;
      materials+=p->surfaceMaterials.size();
    }
    return owned_output::Sum({owned_output::VectorRequest<Owner>(root.products.size()),
        owned_output::VectorRequest<Surface>(surfaces),DetachedRemapCertificatesEnabled()?owned_output::VectorRequest<RemapSurface>(materials):0});
  }
  static bool DetachedBinding(const PreparedStaticWorld &,size_t);
  static bool TryDetach(const OwnedNativeRoot &,const StaticPrepareLimits &,PreparedStaticWorld &);
  static bool Binding(const PreparedStaticWorld &p,size_t i) {
    if(!p.currentUvWitness_ || p.currentUvOwners_.size()!=p.members.size() || i>=p.members.size())return false;
    if(!p.catalogue || p.catalogue!=p.currentUvCatalogue_ || p.catalogue.owner_before(p.currentUvCatalogue_) ||
       p.currentUvCatalogue_.owner_before(p.catalogue))return false;
    const auto &w=p.currentUvOwners_[i];const auto &m=p.members[i];
    if(!w.source || w.source!=m.certificate || w.source.owner_before(m.certificate) || m.certificate.owner_before(w.source) ||
       !(w.handle==m.instance.handle) || !(w.key==m.instance.source) ||
       w.first>p.currentUvSurfaces_.size() || w.count>p.currentUvSurfaces_.size()-w.first ||
       w.count!=w.source->opaqueSurfaces.size())return false;
    if(w.sourceMember>=p.currentUvCatalogue_->members.size())return false;
    const auto &fixed=p.currentUvCatalogue_->members[w.sourceMember].certificate;
    if(w.detached) {if(!DetachedBinding(p,i))return false;}
    else if(w.source!=fixed || w.source.owner_before(fixed) || fixed.owner_before(w.source))return false;
    for(size_t s=0;s<w.count;++s)if(p.currentUvSurfaces_[w.first+s].ordinal!=w.source->opaqueSurfaces[s].ordinal)return false;
    return true;
  }
  static bool NonRgbaSourceLeaf(const PreparedStaticWorld &p) {
    return !p.RgbaMaterialReceipt() && !p.rgbaMaterials && !p.HasCurrentUvWitness() &&
        !p.catalogue && !p.baseStorage && p.rigidBatches.empty();
  }
  static bool NoRgbaFixedSources(const PreparedStaticWorld &p) {
    if(p.RgbaMaterialReceipt() || p.rgbaMaterials)return false;
    // Source catalogues are flat: one immutable base and immutable packed
    // batches. A current view adds exactly one catalogue edge. Unknown nested
    // shapes stay conservative without recursive traversal or allocation.
    if(p.catalogue && (p.baseStorage || !p.rigidBatches.empty()))return false;
    const auto &fixed=p.catalogue?*p.catalogue:p;
    if(fixed.RgbaMaterialReceipt() || fixed.rgbaMaterials || fixed.HasCurrentUvWitness() || fixed.catalogue)return false;
    if(fixed.baseStorage && !NonRgbaSourceLeaf(*fixed.baseStorage))return false;
    for(const auto &batch:fixed.rigidBatches)
      if(!batch || !batch->packed || !NonRgbaSourceLeaf(*batch->packed))return false;
    return true;
  }
  static bool SourceBound(const PreparedStaticWorld &p) {
    if(!SourceUvWitnessEnabled() || !NoRgbaFixedSources(p))return false;
    // An actual source catalogue keeps its own immutable certificates. A
    // membership must instead supply the private factory proof for every row.
    if(!p.catalogue)return !p.currentUvWitness_;
    if(!p.currentUvWitness_)return false;
    for(size_t i=0;i<p.members.size();++i)if(!Binding(p,i))return false;
    return true;
  }
  // Predict the freshly reserved witness capacities used by a UV-only
  // metadata draft. Finish checks the actual extent before accepting numeric
  // output, so a different allocator capacity is an optional serial fallback.
  static uint64_t VariantWitnessBytes(const OwnedNativeRoot &root,const PreparedStaticWorld &previous) noexcept {
    using owned_output::Sum;
    uint64_t surfaces=0,materials=0,detached=0;
    for(const auto &p:root.products) {
      if(!p)return image_lease_audit::UnknownBytes;
      surfaces=Sum({surfaces,p->opaqueSurfaces.size()});
    }
    if(previous.currentUvWitness_)for(size_t i=0;i<root.products.size();++i) {
      if(!Binding(previous,i))return image_lease_audit::UnknownBytes;
      const auto &owner=previous.currentUvOwners_[i];
      if(owner.detached)materials=Sum({materials,owner.materialCount});
      detached=Sum({detached,owner.detachedBytes});
    }
    if(surfaces==image_lease_audit::UnknownBytes || materials==image_lease_audit::UnknownBytes)return image_lease_audit::UnknownBytes;
    return Sum({PreparedStaticWorld::CurrentUvWitnessBound(root.products.size(),surfaces,materials),detached});
  }
  static uint64_t VariantActualWitnessBytes(const PreparedStaticWorld &metadata) noexcept {
    if(!metadata.currentUvWitness_ || !metadata.CurrentUvWitnessBindingValid())return image_lease_audit::UnknownBytes;
    uint64_t detached=0;
    for(const auto &owner:metadata.currentUvOwners_)detached=owned_output::Sum({detached,owner.detachedBytes});
    return owned_output::Sum({metadata.CurrentUvWitnessBytes(),detached});
  }
  struct RowRange {
    const Surface *rows=nullptr;size_t count=0;bool valid=false;
    size_t size() const {return count;}
    const Surface *begin() const {return rows;}
    const Surface *end() const {return count?rows+count:rows;}
    const Surface &operator[](size_t i) const {return rows[i];}
  };
  static RowRange Rows(const PreparedStaticWorld &p,size_t i) {
    if(!Binding(p,i))return {};
    const auto &w=p.currentUvOwners_[i];
    return {w.count?p.currentUvSurfaces_.data()+w.first:nullptr,w.count,true};
  }
  class CacheReader {
    const PreparedStaticWorld *cache_=nullptr;
  public:
    explicit CacheReader(const PreparedStaticWorld *cache) {
      if(!cache || !cache->materialUvs || cache->materialUvs->members.empty())return;
      if(cache->HasCurrentUvWitness() && !cache->CurrentUvWitnessBindingValid())return;
      cache_=cache;
    }
    const PreparedStaticWorld *Get() const {return cache_;}
    RowRange Rows(size_t i) const {
      if(!cache_ || !cache_->HasCurrentUvWitness() || i>=cache_->currentUvOwners_.size())return {};
      const auto &w=cache_->currentUvOwners_[i];
      return {w.count?cache_->currentUvSurfaces_.data()+w.first:nullptr,w.count,true};
    }
  };
  static AdmissionError Seal(const OwnedNativeRoot &root,const StaticPrepareLimits &limits,PreparedStaticWorld &p,
      const PreparedStaticWorld *previous=nullptr) {
    auto fail=[&](AdmissionCode code,const char *why,uint64_t bytes=0) {
      return AdmissionError{code,root.snapshot.stamp,{},bytes,limits.payloadBytes,why,
          "Provide complete source-bound current UV values and explicit witness capacity"};
    };
    uint64_t count=0;
    if(!p.catalogue || root.products.size()!=p.members.size())return fail(AdmissionCode::InvalidIdentity,"Current UV witness membership differs");
    for(const auto &v:root.products) {
      if(!v || v->opaqueSurfaces.size()>UINT64_MAX-count)return fail(AdmissionCode::ByteOverflow,"Current UV witness surface extent overflow");
      count+=v->opaqueSurfaces.size();
    }
    const bool draft=!p.currentUvOwners_.empty();
    uint64_t materials=p.currentRemapSurfaces_.size(),detachedBytes=0;
    if(!draft && previous)for(size_t i=0;i<root.products.size();++i)if(Binding(*previous,i) && previous->currentUvOwners_[i].detached) {
      const auto &owner=previous->currentUvOwners_[i];
      if(owner.materialCount>UINT64_MAX-materials)return fail(AdmissionCode::ByteOverflow,"Detached certificate proof extent overflow");
      materials+=owner.materialCount;
    }
    const auto bound=PreparedStaticWorld::CurrentUvWitnessBound(root.products.size(),count,materials);
    if(bound==UINT64_MAX)return fail(AdmissionCode::ByteOverflow,"Current UV witness byte extent overflow");
    if(p.ownedPayloadBytes>limits.payloadBytes || bound>limits.payloadBytes-p.ownedPayloadBytes)
      return fail(AdmissionCode::CapacityExceeded,"Current UV witness exceeds preparation capacity",bound);
    p.currentUvOwners_.reserve(root.products.size());p.currentUvSurfaces_.reserve(size_t(count));p.currentRemapSurfaces_.reserve(size_t(materials));
    p.currentUvCatalogue_=p.catalogue;
    for(size_t i=0;i<root.products.size();++i) {
      const auto &v=*root.products[i];const auto &m=p.members[i];
      if(!m.certificate || !(m.instance.handle==v.instance.handle) || !(m.instance.source==v.instance.source) ||
         m.certificate->opaqueSurfaces.size()!=v.opaqueSurfaces.size())return fail(AdmissionCode::InvalidIdentity,"Current UV witness source binding differs");
      Owner owner;if(draft)owner=p.currentUvOwners_[i];
      else if(previous && Binding(*previous,i) && SameOwner(previous->catalogue,p.catalogue) && SameOwner(previous->currentUvOwners_[i].source,m.certificate)) {
        owner=previous->currentUvOwners_[i];
        if(owner.detached){const auto first=owner.materialFirst;owner.materialFirst=p.currentRemapSurfaces_.size();
          p.currentRemapSurfaces_.insert(p.currentRemapSurfaces_.end(),previous->currentRemapSurfaces_.begin()+first,
              previous->currentRemapSurfaces_.begin()+first+owner.materialCount);}
      } else owner.sourceMember=SIZE_MAX;
      owner.source=m.certificate;owner.handle=v.instance.handle;owner.key=v.instance.source;
      if(owner.sourceMember==SIZE_MAX && i<p.catalogue->members.size() && SameOwner(p.catalogue->members[i].certificate,owner.source))
        owner.sourceMember=i;
      if(owner.sourceMember==SIZE_MAX)for(size_t source=0;source<p.catalogue->members.size();++source)
        if(SameOwner(p.catalogue->members[source].certificate,owner.source)){owner.sourceMember=source;break;}
      if(owner.sourceMember==SIZE_MAX)return fail(AdmissionCode::InvalidIdentity,"Current UV witness certificate is outside its source catalogue");
      owner.first=p.currentUvSurfaces_.size();owner.count=v.opaqueSurfaces.size();
      for(size_t s=0;s<v.opaqueSurfaces.size();++s) {
        const auto &a=v.opaqueSurfaces[s];
        if(a.ordinal!=m.certificate->opaqueSurfaces[s].ordinal)return fail(AdmissionCode::InvalidIdentity,"Current UV witness surface ordinal differs");
        Surface row;row.ordinal=a.ordinal;row.hasPrimaryUv=a.hasPrimaryUv;row.hasNormalUv=a.hasNormalUv;
        row.primaryUvMatrix=a.primaryUvMatrix;row.normalUvMatrix=a.normalUvMatrix;p.currentUvSurfaces_.push_back(row);
      }
      if(owner.detachedBytes>UINT64_MAX-detachedBytes)return fail(AdmissionCode::ByteOverflow,"Detached certificate byte extent overflow");
      detachedBytes+=owner.detachedBytes;
      if(draft)p.currentUvOwners_[i]=std::move(owner);else p.currentUvOwners_.push_back(std::move(owner));
    }
    const auto bytes=p.CurrentUvWitnessBytes();
    if(bytes>limits.payloadBytes-p.ownedPayloadBytes || detachedBytes>limits.payloadBytes-p.ownedPayloadBytes-bytes)
      return fail(AdmissionCode::CapacityExceeded,"Current certificate/witness backing exceeds preparation capacity",bytes);
    p.ownedPayloadBytes+=bytes+detachedBytes;p.currentUvWitness_=true;
    if(!p.CurrentUvWitnessBindingValid())return fail(AdmissionCode::InvalidIdentity,"Current certificate source graph binding differs");
    p.certificatePreparation.originalCurrent=0;p.certificatePreparation.detached=0;p.certificatePreparation.sourceWitness=0;
    for(const auto &owner:p.currentUvOwners_)if(owner.detached)++p.certificatePreparation.detached;else ++p.certificatePreparation.sourceWitness;
    return {};
  }
};
bool PreparedStaticWorld::CurrentUvWitnessBindingValid() const noexcept {
  if(!currentUvWitness_)return currentUvOwners_.empty() && currentUvSurfaces_.empty() && currentRemapSurfaces_.empty() && !currentUvCatalogue_;
  if(currentUvOwners_.size()!=members.size())return false;
  for(size_t i=0;i<members.size();++i)if(!PreparedCurrentUvFactory::Binding(*this,i))return false;
  return true;
}
namespace prepare_owned {
namespace a=image_lease_audit;
using owned_output::Sum;using owned_output::Multiply;
// Diagnostic plans only: these never validate/select a material, change a
// Builder charge, or replace an authoritative packing/identity check.
uint64_t Tables(uint64_t members,uint64_t draws,uint64_t geometries,bool sourceDraws) noexcept {
  return Sum({owned_output::BulkGrowthPeak<PreparedStaticMember>(members),
    owned_output::BulkGrowthPeak<PreparedStaticDraw>(draws),
    sourceDraws?owned_output::BulkGrowthPeak<uint32_t>(draws):0,
    owned_output::BulkGrowthPeak<gpu::SceneInstance>(draws),
    owned_output::BulkGrowthPeak<gpu::SceneGeometry>(geometries),
    owned_output::BulkGrowthPeak<gpu::CandidateRoute>(draws),
    owned_output::BulkGrowthPeak<gpu::AlphaRoute>(draws)});
}
uint64_t Materials(const OwnedNativeRoot &root) noexcept {
  uint64_t surfaces=0,rgba=0;
  for(const auto &owner:root.products) {
    if(!owner)return a::UnknownBytes;
    surfaces=Sum({surfaces,owner->surfaceMaterials.size()});
    // Only the flat path converts RGBA; counting every diffuse occurrence is a
    // conservative bound even when tint/revision interning reuses an earlier row.
    for(const auto &binding:owner->surfaceMaterials)if(!binding.diagnosticOmitted && !binding.material.sky && binding.image)
      rgba=Sum({rgba,owned_output::VectorRequest<float>(binding.image->rgba.size())});
  }
  return Sum({owned_output::BulkGrowthPeak<uint32_t>(Multiply(surfaces,28)),
    owned_output::BulkGrowthPeak<uint32_t>(Multiply(surfaces,12)),
    owned_output::BulkGrowthPeak<uint32_t>(surfaces),
    owned_output::BulkGrowthPeak<PreparedStaticTexture>(Multiply(surfaces,5)),rgba});
}
uint64_t World(const OwnedNativeRoot &root,uint64_t vertices,uint64_t indices,uint64_t surfaces,bool local) noexcept {
  uint64_t raw=0,draws=0,geometries=0;
  bool normalUv=false;
  for(const auto &owner:root.products) {
    if(!owner)return a::UnknownBytes;
    for(const auto &surface:owner->opaqueSurfaces)normalUv|=surface.hasNormalUv||surface.hasPrimaryUv;
    if(owner->completedEmptyStaticArea){draws=Sum({draws,1});continue;}
    uint64_t selected=0,children=0;
    const auto &g=owner->GeometryData();
    for(size_t i=0;i<owner->surfaceMaterials.size();++i)if(!owner->surfaceMaterials[i].diagnosticOmitted) {
      if(i>=g.surfaces.size())return a::UnknownBytes;
      selected=Sum({selected,g.surfaces[i].indexCount});
      if(g.surfaces[i].indexCount)children=Sum({children,1});
    }
    const bool rigid=local && !owner->nativeStaticArea && !owner->completedEmptyStaticArea;
    draws=Sum({draws,rigid?children:1});
    geometries=Sum({geometries,rigid?children:Sum({selected/3,255})/256});
  }
  for(uint32_t attr=0;attr<gpu::AttributeCount;++attr) {
    if(attr==gpu::PreviousPosition || attr==gpu::Color || (attr==gpu::NormalUv && !normalUv))continue;
    raw=Sum({raw,15});if(raw==a::UnknownBytes)return raw;raw&=~15ull;
    raw=Sum({raw,Multiply(vertices,gpu::Strides[attr])});
  }
  raw=Sum({raw,15});if(raw==a::UnknownBytes)return raw;raw&=~15ull;
  (void)surfaces;
  return Sum({Tables(root.products.size(),draws,geometries,false),
    owned_output::VectorRequest<uint32_t>(raw/4),owned_output::NativePushGrowthPeak<uint32_t>(indices),
    owned_output::NativePushGrowthPeak<gpu::TriangleFact>(indices/3),
    owned_output::NativePushGrowthPeak<gpu::CandidatePolicy>(indices/3),
    owned_output::NativePushGrowthPeak<std::shared_ptr<const PreparedSkinBind>>(root.products.size()),Materials(root)});
}
uint64_t Uvs(const OwnedNativeRoot &root,const PreparedStaticWorld &p) noexcept {
  uint64_t indices=0;for(const auto &draw:p.draws)indices=Sum({indices,draw.indexCount});
  return Sum({owned_output::NativePushGrowthPeak<PreparedStaticWorld::UvMember>(root.products.size()),
    owned_output::NativePushGrowthPeak<PreparedStaticWorld::UvDraw>(p.draws.size()),
    owned_output::BulkGrowthPeak<uint32_t>(indices)});
}
uint64_t CopyTables(const PreparedStaticWorld &p,const OwnedNativeRoot *current=nullptr) noexcept {
  return Sum({owned_output::VectorRequest<PreparedStaticMember>(p.members.size()),
    owned_output::VectorRequest<PreparedStaticDraw>(p.draws.size()),
    owned_output::VectorRequest<uint32_t>(p.sourceDraws.empty()?p.draws.size():p.sourceDraws.size()),
    owned_output::VectorRequest<gpu::SceneInstance>(p.instances.size()),
    owned_output::VectorRequest<gpu::SceneGeometry>(p.geometries.size()),
    owned_output::VectorRequest<gpu::CandidateRoute>(p.routes.size()),
    owned_output::VectorRequest<gpu::AlphaRoute>(p.alpha.size()),current?PreparedCurrentUvFactory::Plan(*current):0});
}
uint64_t Append(const PreparedStaticWorld &current,const PreparedStaticWorld &packed) noexcept {
  return Sum({owned_output::BulkGrowthPeak<PreparedStaticMember>(Sum({current.members.size(),packed.members.size()})),
    owned_output::BulkGrowthPeak<PreparedStaticDraw>(Sum({current.draws.size(),packed.draws.size()})),
    owned_output::BulkGrowthPeak<gpu::SceneInstance>(Sum({current.instances.size(),packed.instances.size()})),
    owned_output::BulkGrowthPeak<gpu::SceneGeometry>(Sum({current.geometries.size(),packed.geometries.size()})),
    owned_output::BulkGrowthPeak<gpu::CandidateRoute>(Sum({current.routes.size(),packed.routes.size()})),
    owned_output::BulkGrowthPeak<gpu::AlphaRoute>(Sum({current.alpha.size(),packed.alpha.size()})),
    owned_output::BulkGrowthPeak<std::shared_ptr<const RigidSourceBatch>>(Sum({current.rigidBatches.size(),1})),
    owned_output::BulkGrowthPeak<std::shared_ptr<const PreparedSkinBind>>(Sum({current.skinSources.size(),packed.skinSources.size()}))});
}
uint64_t Membership(const OwnedNativeRoot &root,const PreparedStaticWorld &catalogue) noexcept {
  struct Counts {uint64_t draws=0,geometries=0;bool unknown=false;};
  // Diagnostic scratch is reserved before its fresh vector and outlives that
  // backing. Refusal grants no plan and performs no uncredited allocation.
  auto scratch=a::ReserveOwnedBody(owned_output::VectorRequest<Counts>(catalogue.members.size()));
  if(!scratch)return a::UnknownBytes;
  try {
    std::vector<Counts> counts(catalogue.members.size());
    for(size_t d=0;d<catalogue.draws.size();++d) {
      const auto parent=catalogue.draws[d].parent;
      if(parent>=counts.size())continue; // Existing orphan rows were ignored.
      auto &candidate=counts[parent];
      if(d>=catalogue.instances.size()){candidate.unknown=true;continue;}
      candidate.draws=Sum({candidate.draws,1});
      candidate.geometries=Sum({candidate.geometries,catalogue.instances[d].geometryCount});
    }
    uint64_t draws=0,geometries=0;
    for(const auto &owner:root.products) {
      if(!owner)return a::UnknownBytes;
      uint64_t maxDraws=0,maxGeometry=0;
      // Bound every possible matching source without selecting it. A malformed
      // row invalidates the plan only when that source is actually queried.
      for(size_t source=0;source<catalogue.members.size();++source) {
        if(!(catalogue.members[source].instance.source==owner->instance.source))continue;
        const auto &candidate=counts[source];if(candidate.unknown)return a::UnknownBytes;
        maxDraws=std::max(maxDraws,candidate.draws);maxGeometry=std::max(maxGeometry,candidate.geometries);
      }
      draws=Sum({draws,maxDraws});geometries=Sum({geometries,maxGeometry});
    }
    return Sum({Tables(root.products.size(),draws,geometries,true),PreparedCurrentUvFactory::Plan(root)});
  } catch(const std::bad_alloc &) {return a::UnknownBytes;
  } catch(const std::length_error &) {return a::UnknownBytes;}
}
}
// Shared full-range/reference and disjoint-lane kernel. No allocation,
// ownership change, clock or error formatting occurs inside numeric work.
static const char *FillMaterialUvRange(const native_frontend::Products &p,
    PreparedStaticWorld::UvPlanes &planes,size_t begin,size_t end) noexcept {
  const auto &g=p.GeometryData();const bool skin=g.skinJointCount!=0;
  if(begin>end || end>g.vertices.size() || planes.normal.size()!=g.vertices.size() ||
      (!skin && planes.primary.size()!=g.vertices.size()))return "Current UV numeric range is invalid";
  for(size_t i=begin;i<end;++i) {
    planes.normal[i]={g.vertices[i].uv[0],g.vertices[i].uv[1]};
    if(!skin)planes.primary[i]=planes.normal[i];
  }
  for(const auto &m:p.opaqueSurfaces) {
    auto s=std::find_if(g.surfaces.begin(),g.surfaces.end(),[&](const auto &v){return v.ordinal==m.ordinal;});
    if(s==g.surfaces.end() || !gpu::RangeValid(s->firstVertex,s->vertexCount,uint32_t(g.vertices.size())))return "Current UV surface range is invalid";
    for(uint32_t i=uint32_t(std::max<size_t>(s->firstVertex,begin));i<std::min<size_t>(size_t(s->firstVertex)+s->vertexCount,end);++i) {
      const auto &uv=g.vertices[i].uv;
      for(unsigned row=0;row<2;++row) {
        if(!skin && m.hasPrimaryUv)planes.primary[i][row]=uv[0]*m.primaryUvMatrix[row*3]+uv[1]*m.primaryUvMatrix[row*3+1]+m.primaryUvMatrix[row*3+2];
        if(m.hasNormalUv)planes.normal[i][row]=uv[0]*m.normalUvMatrix[row*3]+uv[1]*m.normalUvMatrix[row*3+1]+m.normalUvMatrix[row*3+2];
        if(!std::isfinite(planes.normal[i][row]) || (!skin && !std::isfinite(planes.primary[i][row])))return "Current UV transform overflow";
      }
    }
  }
  return nullptr;
}
#include "PreparedMaterialUvs.inl"

// Mutable drafts never escape this translation unit. Sealed public owners have
// const data, private constructors and no mutable alias to encoded bytes/images.
struct PreparedRgbaMaterialData {
  std::shared_ptr<const PreparedStaticWorld> catalogue;
  uint32_t fixedMaterialCount=0,fixedImageCount=0;
  std::vector<uint32_t> responses,coverage,skyMaterialFlags;
  std::vector<PreparedStaticTexture> textures;
  native_frontend::Image::Sampler sampler;
  bool hasSampler=false;
  uint64_t ownedPayloadBytes=0;
};
struct PreparedRgbaMaterialWitness {
  struct Surface {
    uint32_t ordinal=0,stages=0,diffuse=0,selected=0,condition=0,color[4]{};
    bool omitted=false,anchor=false,sky=false;
    std::string declaration;
    std::shared_ptr<const native_frontend::Image> image;
  };
  struct Owner {
    InstanceHandle handle;SourceKey source;bool area=false,empty=false;
    std::shared_ptr<const native_frontend::GeometryRevision> geometry; // Private immutable bind receipt; no geometry copy.
    std::vector<Surface> surfaces;
  };
  std::vector<Owner> owners;
  std::vector<std::shared_ptr<const native_frontend::Image>> images;
  std::vector<PreparedStaticDraw> draws;
  std::vector<gpu::SceneInstance> instances;
  std::vector<gpu::SceneGeometry> geometries;
  std::vector<gpu::CandidateRoute> routes;
  std::vector<gpu::AlphaRoute> alpha;
  std::vector<uint32_t> sourceDraws;
  gpu::CompactPool compact;
  gpu::SceneCounts counts{};
  const PreparedStaticWorld *sourceBase=nullptr; // Identity only; never dereferenced. Outer catalogue/plan owns it.
  std::vector<std::shared_ptr<const RigidSourceBatch>> sourceBatches; // Flat immutable source owners, no frame chain.
  uint64_t ownedBytes=0;
};
namespace prepare_owned {
uint64_t Witness(const OwnedNativeRoot &root,const PreparedStaticWorld &p,
    const PreparedRgbaMaterialPayload *payload,const PreparedStaticWorld &catalogue) noexcept {
  using W=PreparedRgbaMaterialWitness;
  uint64_t nested=0,images=payload?payload->textures.size():0;
  for(const auto &owner:root.products) {
    if(!owner)return a::UnknownBytes;
    images=Sum({images,owner->surfaceMaterials.size()});
    nested=Sum({nested,owned_output::VectorRequest<W::Surface>(owner->surfaceMaterials.size())});
    for(const auto &surface:owner->surfaceMaterials)
      nested=Sum({nested,owned_output::StringRequest(surface.material.declaration.size())});
  }
  return Sum({owned_output::VectorRequest<W::Owner>(root.products.size()),nested,
    owned_output::NativePushGrowthPeak<std::shared_ptr<const native_frontend::Image>>(images),
    owned_output::VectorRequest<PreparedStaticDraw>(p.draws.size()),
    owned_output::VectorRequest<gpu::SceneInstance>(p.instances.size()),
    owned_output::VectorRequest<gpu::SceneGeometry>(p.geometries.size()),
    owned_output::VectorRequest<gpu::CandidateRoute>(p.routes.size()),
    owned_output::VectorRequest<gpu::AlphaRoute>(p.alpha.size()),
    owned_output::VectorRequest<uint32_t>(p.sourceDraws.size()),
    owned_output::VectorRequest<std::shared_ptr<const RigidSourceBatch>>(catalogue.rigidBatches.size())});
}
}
struct PreparedRgbaMaterialFactory {
  // The draft's advance body reservation follows its vectors into the payload.
  // Destruction order is essential: payload backing is freed before the moved-
  // empty draft owner releases its body ticket. Only audit-enabled sealing uses
  // this wrapper; public layouts and the ordinary new/control path stay intact.
  struct PayloadOwner {
    std::shared_ptr<PreparedRgbaMaterialData> draft;
    PreparedRgbaMaterialPayload payload;
    explicit PayloadOwner(std::shared_ptr<PreparedRgbaMaterialData> d)
      :draft(std::move(d)),payload(std::move(*draft)){}
  };
  static bool Matches(const OwnedNativeRoot &,const PreparedStaticWorld &,const PreparedRgbaMaterialVersion *version=nullptr);
  static bool SourcesMatch(const PreparedStaticWorld &,const PreparedStaticWorld *,
      const std::vector<std::shared_ptr<const RigidSourceBatch>> &,const std::vector<std::shared_ptr<const RigidSourceBatch>> *);
  static void Attach(PreparedStaticWorld &p,std::shared_ptr<const PreparedRgbaMaterialVersion> v) {
    p.rgbaReceipt_=std::move(v);p.rgbaMaterials=p.rgbaReceipt_ && p.rgbaReceipt_->payload?p.rgbaReceipt_:nullptr;
  }
  static std::shared_ptr<const PreparedRgbaMaterialPayload> Seal(const OwnedNativeRoot &,const StaticPrepareLimits &,
      const std::shared_ptr<PreparedRgbaMaterialData> &,const PreparedRgbaMaterialVersion *,uint64_t);
  static std::shared_ptr<const PreparedRgbaMaterialVersion> Version(const OwnedNativeRoot &,const PreparedStaticWorld &,
      std::shared_ptr<const PreparedRgbaMaterialPayload>,const StaticPrepareLimits &,const PreparedRgbaMaterialVersion *,const PreparedStaticWorld &);
};
PreparedRgbaMaterialPayload::PreparedRgbaMaterialPayload(PreparedRgbaMaterialData &&d):catalogue(std::move(d.catalogue)),
  fixedMaterialCount(d.fixedMaterialCount),fixedImageCount(d.fixedImageCount),responses(std::move(d.responses)),
  coverage(std::move(d.coverage)),skyMaterialFlags(std::move(d.skyMaterialFlags)),textures(std::move(d.textures)),
  sampler(d.sampler),hasSampler(d.hasSampler),ownedPayloadBytes(d.ownedPayloadBytes){}
PreparedRgbaMaterialVersion::PreparedRgbaMaterialVersion(RootStamp s,std::shared_ptr<const PreparedRgbaMaterialPayload> p,
    std::shared_ptr<const PreparedRgbaMaterialWitness> w,uint64_t bytes):witness_(std::move(w)),stamp(s),payload(std::move(p)),ownedPayloadBytes(bytes){}
namespace {
struct Failure {
  AdmissionError error;
};
AdmissionError Md5CountError(RootStamp stamp,InstanceHandle entity,uint64_t used,
                            uint64_t additional,uint64_t limit,const char *reason) {
  if(additional>UINT64_MAX-used)
    return {AdmissionCode::ByteOverflow,stamp,entity,additional,UINT64_MAX-used,
            "MD5 count addition overflow","Correct current source extents"};
  if(used+additional<=limit)return {};
  AdmissionError e{AdmissionCode::CapacityExceeded,stamp,entity,used+additional,limit,
                   reason,"Provide explicit capacity for the complete current scene; no actor omission or stale reuse"};
  e.used=used;e.additional=additional;e.countCapacity=true;return e;
}
struct Builder {
  const OwnedNativeRoot &root;
  const StaticPrepareLimits &limit;
  InstanceHandle entity{};
  uint64_t bytes = 0;
  void Need(bool ok, AdmissionCode code, const char *why, uint64_t observed = 0,
            uint64_t maximum = 0) const {
    if (!ok)
      throw Failure{{code, root.snapshot.stamp, entity, observed, maximum, why,
                     "Supply complete supported current products and explicit "
                     "preparation capacity; no partial/stale scene"}};
  }
  void Charge(uint64_t n, uint64_t size) {
    Need(!size || n <= (UINT64_MAX - bytes) / size, AdmissionCode::ByteOverflow,
         "Static preparation byte extent overflow");
    bytes += n * size;
    Need(bytes <= limit.payloadBytes, AdmissionCode::CapacityExceeded,
         "Static preparation payload capacity exceeded", bytes,
         limit.payloadBytes);
  }
};
#include "PreparedMaterialEncoding.inl"

uint32_t StableSurface(const RootStamp &stamp, const InstanceSnapshot &instance,
                       uint32_t ordinal, const native_frontend::MaterialDeclaration &declaration) {
  uint64_t h = 1469598103934665603ull;
  auto byte = [&](uint8_t n) {
    h ^= n;
    h *= 1099511628211ull;
  };
  for (uint64_t n : {stamp.world, instance.source.asset, instance.source.reload,
                     instance.source.topology, uint64_t(ordinal)})
    for (unsigned k = 0; k < 8; ++k)
      byte(uint8_t(n >> (k * 8)));
  for (unsigned char c : declaration)
    byte(c);
  uint32_t id = uint32_t(h) ^ uint32_t(h >> 32);
  return id ? id : 1;
}
bool SameResidentImage(const std::shared_ptr<const native_frontend::Image> &a,
                       const std::shared_ptr<const native_frontend::Image> &b) {
  if(!a || !b || !a->revision.Valid() || !(a->revision==b->revision)) return false;
  if(a==b) return true;
  return a->width==b->width && a->height==b->height && a->filter==b->filter &&
      a->address==b->address && a->sampler.minLinear==b->sampler.minLinear &&
      a->sampler.magLinear==b->sampler.magLinear && a->sampler.mipLinear==b->sampler.mipLinear &&
      a->sampler.repeat==b->sampler.repeat && a->sampler.anisotropy==b->sampler.anisotropy &&
      a->rgba==b->rgba && a->packed==b->packed && a->packedFormat==b->packedFormat &&
      a->encoding==b->encoding && a->usage==b->usage && a->nativeRmao==b->nativeRmao && a->nativeBlackSpecular==b->nativeBlackSpecular && a->mips.size()==b->mips.size() &&
      (a->mips.empty() || !std::memcmp(a->mips.data(),b->mips.data(),a->mips.size()*sizeof(native_frontend::Image::Mip)));
}
struct ResidentMaterialOwner {size_t member=SIZE_MAX;uint32_t ordinal=0;};
uint32_t ResidentMaterial(const native_frontend::Products &p,uint32_t surface,
                          const PreparedStaticWorld &base,const PreparedStaticWorld *materialPrefix=nullptr,
                          ResidentMaterialOwner *owner=nullptr) {
  if(surface>=p.surfaceMaterials.size()) return gpu::Absent;
  const auto &x=p.surfaceMaterials[surface]; const auto &m=x.material;
  if(x.diagnosticOmitted || m.sky || m.staticWorldAnchor || !x.image || !(x.imageRevision==x.image->revision)) return gpu::Absent;
  // Dynamic energy rows belong to an independent current owner/surface lease.
  // A new source cannot borrow another owner's mutable emissive response row.
  for(const auto &o:p.opaqueSurfaces)if(o.ordinal==surface && o.emission)return gpu::Absent;
  auto opaque=[](const native_frontend::Products &v,uint32_t ordinal) {
    const native_frontend::OpaqueSurface *out=nullptr;
    for(const auto &o:v.opaqueSurfaces) if(o.ordinal==ordinal) out=&o;
    return out;
  };
  for(const auto &draw:base.draws) {
    if(!draw.indexCount) continue;
    const auto &q=*base.members.at(draw.parent).certificate;
    const auto &facts=base.baseStorage?base.baseStorage->facts:base.facts;
    uint64_t triangle=draw.firstTriangle;
    for(size_t ordinal=draw.rigid?draw.surface:0;
        ordinal<(draw.rigid?size_t(draw.surface)+1:q.surfaceMaterials.size());++ordinal) {
    if(ordinal>=q.surfaceMaterials.size() || q.surfaceMaterials[ordinal].diagnosticOmitted)continue;
    uint32_t material=draw.material;
    if(!draw.rigid) {
      if(triangle>=facts.size())continue;
      material=facts[size_t(triangle)].materialIndex;
      triangle+=q.GeometryData().surfaces.at(ordinal).indexCount/3;
    }
    if(ShadingFlags(materialPrefix?*materialPrefix:base,material)&8u)continue;
    const auto &y=q.surfaceMaterials[ordinal];const auto &n=y.material;
    if(y.diagnosticOmitted || m.declaration!=n.declaration || m.stages!=n.stages ||
       m.SelectedStageCount()!=n.SelectedStageCount() ||
       m.diffuseStage!=n.diffuseStage || !(x.imageRevision==y.imageRevision) ||
       !SameResidentImage(x.image,y.image) || m.conditionRegister>=m.registers.size() ||
       n.conditionRegister>=n.registers.size() || m.registers[m.conditionRegister]!=n.registers[n.conditionRegister]) continue;
    bool equal=true;
    for(unsigned c=0;c<4;++c) equal=equal && m.colorRegisters[c]<m.registers.size() &&
        n.colorRegisters[c]<n.registers.size() && (base.rgbaColorVersions && x.image->packed.empty() ?
          Word(m.registers[m.colorRegisters[c]])==Word(n.registers[n.colorRegisters[c]]) :
          m.registers[m.colorRegisters[c]]==n.registers[n.colorRegisters[c]]);
    const auto *a=opaque(p,surface),*b=opaque(q,uint32_t(ordinal));
    if(bool(a)!=bool(b)) equal=false;
    if(a&&b) equal=equal && a->normalRevision==b->normalRevision && a->specularRevision==b->specularRevision &&
        bool(a->normal)==bool(b->normal) && bool(a->specular)==bool(b->specular) &&
        (a->normal ? a->normalRevision==a->normal->revision && SameResidentImage(a->normal,b->normal) : !a->normalRevision.identity && !a->normalRevision.revision) &&
        (a->specular ? a->specularRevision==a->specular->revision && SameResidentImage(a->specular,b->specular) : !a->specularRevision.identity && !a->specularRevision.revision) &&
        a->coverageRevision==b->coverageRevision && a->alphaCutoff==b->alphaCutoff &&
        a->specularUsesSecondaryUv==b->specularUsesSecondaryUv &&
        a->emissionRevision==b->emissionRevision && a->emissionStage==b->emissionStage &&
        a->emissionLightCandidate==b->emissionLightCandidate && a->implicitSpecular==b->implicitSpecular &&
        bool(a->emission)==bool(b->emission) && (!a->emission ||
          (a->emissionRevision==a->emission->revision && SameResidentImage(a->emission,b->emission))) &&
        bool(a->coverage)==bool(b->coverage) && (!a->coverage ||
          (a->coverageRevision==a->coverage->revision && SameResidentImage(a->coverage,b->coverage)));
    if(equal) {if(owner)*owner={draw.parent,uint32_t(ordinal)};return material;}
    }
  }
  return gpu::Absent;
}
} // namespace
namespace {
bool CompleteImageEqual(const std::shared_ptr<const native_frontend::Image> &a,const std::shared_ptr<const native_frontend::Image> &b) {
  if(!a || !b)return bool(a)==bool(b);
  // Equal immutable pointees have equal complete values. This is only a value
  // shortcut; revision/admission checks and exact owner binding remain separate.
  if(a.get()==b.get())return true;
  return a->width==b->width && a->height==b->height && a->filter==b->filter && a->address==b->address &&
      a->sampler.minLinear==b->sampler.minLinear && a->sampler.magLinear==b->sampler.magLinear &&
      a->sampler.mipLinear==b->sampler.mipLinear && a->sampler.repeat==b->sampler.repeat &&
      !std::memcmp(&a->sampler.anisotropy,&b->sampler.anisotropy,sizeof(float)) && a->revision==b->revision &&
      a->packedFormat==b->packedFormat && a->encoding==b->encoding && a->usage==b->usage &&
      a->nativeRmao==b->nativeRmao && a->nativeBlackSpecular==b->nativeBlackSpecular && a->rgba==b->rgba && a->packed==b->packed &&
      a->program==b->program && a->binaryName==b->binaryName && a->resolvedBinaryPath==b->resolvedBinaryPath &&
      a->mips.size()==b->mips.size() && (a->mips.empty() || !std::memcmp(a->mips.data(),b->mips.data(),a->mips.size()*sizeof(a->mips[0])));
}
bool EmptyInlinePayload(const native_frontend::Products &p) {
  return p.geometry.vertices.empty() && p.geometry.indices.empty() && p.geometry.surfaces.empty() &&
      p.geometry.skinInfluences.empty() && p.geometry.completedDrawVertexBytes.empty() && !p.image.DynamicPayloadBytes();
}
const native_frontend::OpaqueSurface *OpaqueAt(const native_frontend::Products &p,uint32_t ordinal) {
  for(const auto &surface:p.opaqueSurfaces)if(surface.ordinal==ordinal)return &surface;
  return nullptr;
}
bool UniqueOpaqueOrdinals(const native_frontend::Products &p) {
  for(size_t i=0;i<p.opaqueSurfaces.size();++i){if(p.opaqueSurfaces[i].ordinal>=p.surfaceMaterials.size())return false;
    for(size_t j=0;j<i;++j)if(p.opaqueSurfaces[i].ordinal==p.opaqueSurfaces[j].ordinal)return false;}
  return true;
}
bool CompleteGeometryEqual(const native_frontend::Geometry &a,const native_frontend::Geometry &b) {
  if(&a==&b)return true;
  return a.skinJointCount==b.skinJointCount && a.indices==b.indices && a.vertices.size()==b.vertices.size() &&
      a.surfaces.size()==b.surfaces.size() && a.skinInfluences.size()==b.skinInfluences.size() &&
      a.completedDrawVertexBytes==b.completedDrawVertexBytes &&
      (a.vertices.empty() || !std::memcmp(a.vertices.data(),b.vertices.data(),a.vertices.size()*sizeof(a.vertices[0]))) &&
      (a.surfaces.empty() || !std::memcmp(a.surfaces.data(),b.surfaces.data(),a.surfaces.size()*sizeof(a.surfaces[0]))) &&
      (a.skinInfluences.empty() || !std::memcmp(a.skinInfluences.data(),b.skinInfluences.data(),a.skinInfluences.size()*sizeof(a.skinInfluences[0])));
}
native_frontend::Material DetachedMaterial(const native_frontend::Material &source) {
  native_frontend::Material value;value.stages=source.stages;value.diffuseStage=source.diffuseStage;
  value.conditionRegister=source.conditionRegister;value.selectedStages=source.selectedStages;value.colorRegisters=source.colorRegisters;
  value.staticWorldAnchor=source.staticWorldAnchor;value.sky=source.sky;
  value.registers=std::vector<float>(source.registers.begin(),source.registers.end());
  value.declaration=owned_output::CopyDeclaration(source.declaration);return value;
}
uint64_t DetachedProductBound(const native_frontend::Products &source) {
  uint64_t bytes=owned_output::Sum({sizeof(native_frontend::Products)+256,
      owned_output::VectorRequest<native_frontend::SurfaceMaterial>(source.surfaceMaterials.size()),
      owned_output::VectorRequest<native_frontend::OpaqueSurface>(source.opaqueSurfaces.size())});
  auto material=[&](const native_frontend::Material &m){bytes=owned_output::Sum({bytes,sizeof(std::string)+256,
      owned_output::VectorRequest<float>(m.registers.size()),std::max<uint64_t>(16,owned_output::StringRequest(m.declaration.size()))});};
  material(source.material);for(const auto &s:source.surfaceMaterials)material(s.material);return bytes;
}
uint64_t DetachedProductBytes(const native_frontend::Products &source) {
  uint64_t bytes=owned_output::Sum({sizeof(source)+256,
      uint64_t(source.surfaceMaterials.capacity())*sizeof(source.surfaceMaterials[0]),
      uint64_t(source.opaqueSurfaces.capacity())*sizeof(source.opaqueSurfaces[0])});
  auto material=[&](const native_frontend::Material &m){bytes=owned_output::Sum({bytes,sizeof(std::string)+256,
      uint64_t(m.registers.capacity())*sizeof(float),m.declaration.Value().capacity()+1});};
  material(source.material);for(const auto &s:source.surfaceMaterials)material(s.material);return bytes;
}
}
bool PreparedCurrentUvFactory::DetachedBinding(const PreparedStaticWorld &p,size_t i) {
  const auto &w=p.currentUvOwners_[i];const auto &q=*w.source;const auto &catalogue=*p.currentUvCatalogue_;
  if(w.sourceMember>=catalogue.members.size() || w.materialFirst>p.currentRemapSurfaces_.size() ||
     w.materialCount>p.currentRemapSurfaces_.size()-w.materialFirst || w.materialCount!=q.surfaceMaterials.size() ||
     q.sourceRevision || q.skinPose || !EmptyInlinePayload(q) || !q.material.registers.FrozenWitness().expired())return false;
  const auto &fixed=catalogue.members[w.sourceMember].certificate;
  if(!fixed || !SameOwner(w.geometryOwner,fixed) || !q.geometryRevision || !SameOwner(q.geometryRevision,fixed->geometryRevision) ||
     !(q.instance.source==fixed->instance.source))return false;
  for(size_t s=0;s<q.surfaceMaterials.size();++s) {
    const auto &row=p.currentRemapSurfaces_[w.materialFirst+s];const auto &material=q.surfaceMaterials[s];
    if(material.sky || material.material.sky || !material.material.registers.FrozenWitness().expired())return false;
    if(material.diagnosticOmitted) {if(row.member!=SIZE_MAX || row.source || material.image || OpaqueAt(q,material.ordinal))return false;continue;}
    if(row.member>=catalogue.members.size())return false;
    const auto &owner=catalogue.members[row.member].certificate;
    if(!owner || !SameOwner(row.source,owner) || row.ordinal>=owner->surfaceMaterials.size())return false;
    const auto &before=owner->surfaceMaterials[row.ordinal];
    if(before.ordinal!=row.ordinal || !SameOwner(material.image,before.image))return false;
    bool routed=false;
    for(size_t d=0;d<p.draws.size();++d)if(p.draws[d].parent==i && p.draws[d].surface==s && p.draws[d].indexCount) {
      if(p.draws[d].material!=row.material || d>=p.sourceDraws.size() || p.sourceDraws[d]>=catalogue.draws.size())return false;
      const auto &source=catalogue.draws[p.sourceDraws[d]];
      if(source.parent!=w.sourceMember || source.surface!=p.draws[d].surface || source.firstIndex!=p.draws[d].firstIndex ||
         source.indexCount!=p.draws[d].indexCount || source.rigid!=p.draws[d].rigid || d>=p.routes.size() || p.routes[d].uniformMaterial!=row.material)return false;
      routed=true;
    }
    if(!routed || !fixed->geometryRevision->NativeSurfaceValidated(material.ordinal) || !fixed->geometryRevision->NativeIndicesValidated(material.ordinal))return false;
    const auto *a=OpaqueAt(q,material.ordinal),*b=OpaqueAt(*owner,row.ordinal);
    if(bool(a)!=bool(b))return false;
    if(a && (!SameOwner(a->normal,b->normal) || !SameOwner(a->specular,b->specular) ||
       !SameOwner(a->coverage,b->coverage) || !SameOwner(a->emission,b->emission)))return false;
  }
  return DetachedProductBytes(q)==w.detachedBytes;
}
bool PreparedCurrentUvFactory::TryDetach(const OwnedNativeRoot &root,const StaticPrepareLimits &limits,PreparedStaticWorld &p) {
  using Reason=PreparedStaticWorld::CertificateFallback;
  auto decline=[&](size_t i,Reason reason) {
    if(i<root.products.size())p.certificatePreparation.firstFallback=root.products[i]->instance.handle;
    p.certificatePreparation.fallbackReason=reason;
    std::vector<Owner>().swap(p.currentUvOwners_);std::vector<RemapSurface>().swap(p.currentRemapSurfaces_);return false;
  };
  if(!DetachedRemapCertificatesEnabled())return decline(SIZE_MAX,Reason::Disabled);
  if(!p.catalogue || !NoRgbaFixedSources(*p.catalogue))return decline(SIZE_MAX,Reason::FixedGraph);
  const auto &catalogue=*p.catalogue;uint64_t materials=0,certificateBound=0,opaque=0;
  for(const auto &v:root.products){materials=owned_output::Sum({materials,v->surfaceMaterials.size()});opaque=owned_output::Sum({opaque,v->opaqueSurfaces.size()});}
  const auto proofBound=PreparedStaticWorld::CurrentUvWitnessBound(root.products.size(),opaque,materials);
  Builder budget{root,limits};budget.bytes=p.ownedPayloadBytes;
  auto reserveDetached=[&](uint64_t bytes,const char *reason) {
    budget.Need(bytes!=UINT64_MAX && bytes<=UINT64_MAX-budget.bytes,AdmissionCode::ByteOverflow,"Detached certificate/proof reservation extent overflow");
    budget.bytes+=bytes;budget.Need(budget.bytes<=limits.payloadBytes,AdmissionCode::CapacityExceeded,reason,budget.bytes,limits.payloadBytes);
  };
  // Preflight the entire cohort before constructing or publishing any detached
  // Product or proof allocation. Unknown roles preserve the original fallback
  // even close to its capacity boundary. The immutable second pass records the
  // same proven slots after reserving all proof/certificate storage.
  for(unsigned pass=0;pass<2;++pass) {
  if(pass){reserveDetached(proofBound,"Detached source proof reservation exceeds capacity");reserveDetached(certificateBound,"Detached current certificate reservation exceeds capacity");
    p.currentUvOwners_.reserve(root.products.size());p.currentRemapSurfaces_.reserve(size_t(materials));}
  for(size_t i=0;i<root.products.size();++i) {
    const auto &v=*root.products[i];Owner row;row.source=p.members[i].certificate;row.sourceMember=SIZE_MAX;
    for(size_t fixed=0;fixed<catalogue.members.size();++fixed)if(SameOwner(row.source,catalogue.members[fixed].certificate)){row.sourceMember=fixed;break;}
    if(row.sourceMember!=SIZE_MAX){if(pass)p.currentUvOwners_.push_back(std::move(row));continue;}
    if(!SameOwner(row.source,root.products[i]) || v.sourceRevision || !EmptyInlinePayload(v) || !UniqueOpaqueOrdinals(v) || !v.geometryRevision ||
       !v.geometryRevision->HasNativeValidation())return decline(i,Reason::NativeShape);
    for(size_t d=0;d<p.draws.size();++d)if(p.draws[d].parent==i && p.draws[d].indexCount) {
      if(d>=p.sourceDraws.size() || p.sourceDraws[d]>=catalogue.draws.size())return decline(i,Reason::Geometry);
      const auto source=catalogue.draws[p.sourceDraws[d]].parent;
      if(row.sourceMember!=SIZE_MAX && row.sourceMember!=source)return decline(i,Reason::Geometry);
      row.sourceMember=source;
    }
    if(row.sourceMember>=catalogue.members.size())return decline(i,Reason::Geometry);
    const auto &fixed=*catalogue.members[row.sourceMember].certificate;
    if(!fixed.geometryRevision || !fixed.geometryRevision->HasNativeValidation() || fixed.sourceRevision ||
       !(fixed.instance.source==v.instance.source) || !CompleteGeometryEqual(v.GeometryData(),fixed.GeometryData()))return decline(i,Reason::Geometry);
    row.detached=true;row.materialFirst=p.currentRemapSurfaces_.size();row.materialCount=v.surfaceMaterials.size();
    row.geometryOwner=catalogue.members[row.sourceMember].certificate;
    for(size_t s=0;s<v.surfaceMaterials.size();++s) {
      const auto &now=v.surfaceMaterials[s];RemapSurface proof;proof.member=SIZE_MAX;
      if(now.ordinal!=s)return decline(i,Reason::NativeShape);
      if(now.sky || now.material.sky)return decline(i,Reason::UnsupportedShading);
      if(now.diagnosticOmitted){if(now.image || OpaqueAt(v,now.ordinal))return decline(i,Reason::UnsupportedShading);if(pass)p.currentRemapSurfaces_.push_back(proof);continue;}
      if(!fixed.geometryRevision->NativeSurfaceValidated(now.ordinal) || !fixed.geometryRevision->NativeIndicesValidated(now.ordinal))return decline(i,Reason::Geometry);
      ResidentMaterialOwner owner;const auto material=ResidentMaterial(v,uint32_t(s),catalogue,nullptr,&owner);
      bool routed=false;for(const auto &draw:p.draws)if(draw.parent==i && draw.surface==s && draw.indexCount && draw.material==material)routed=true;
      if(material==gpu::Absent || !routed || owner.member>=catalogue.members.size())return decline(i,Reason::MaterialSource);
      const auto &before=*catalogue.members[owner.member].certificate;
      if(owner.ordinal>=before.surfaceMaterials.size() || before.surfaceMaterials[owner.ordinal].ordinal!=owner.ordinal || !UniqueOpaqueOrdinals(before) ||
         !CompleteImageEqual(now.image,before.surfaceMaterials[owner.ordinal].image))return decline(i,Reason::ImageValue);
      const auto *a=OpaqueAt(v,now.ordinal),*b=OpaqueAt(before,owner.ordinal);
      if(bool(a)!=bool(b))return decline(i,Reason::MaterialSource);
      if(a && (a->emission || !CompleteImageEqual(a->normal,b->normal) || !CompleteImageEqual(a->specular,b->specular) ||
          !CompleteImageEqual(a->coverage,b->coverage) || !CompleteImageEqual(a->emission,b->emission)))return decline(i,Reason::ImageValue);
      proof.source=catalogue.members[owner.member].certificate;proof.member=owner.member;proof.ordinal=owner.ordinal;proof.material=material;if(pass)p.currentRemapSurfaces_.push_back(proof);
    }
    for(const auto &surface:v.opaqueSurfaces)if(surface.ordinal>=v.surfaceMaterials.size() || v.surfaceMaterials[surface.ordinal].diagnosticOmitted)
      return decline(i,Reason::NativeShape);
    if(pass)p.currentUvOwners_.push_back(std::move(row));else certificateBound=owned_output::Sum({certificateBound,DetachedProductBound(v)});
  }
  }
  for(size_t i=0;i<root.products.size();++i) {
    auto &owner=p.currentUvOwners_[i];if(!owner.detached)continue;const auto &v=*root.products[i];
    uint64_t body=owned_output::Sum({owned_output::VectorRequest<native_frontend::SurfaceMaterial>(v.surfaceMaterials.size()),owned_output::VectorRequest<native_frontend::OpaqueSurface>(v.opaqueSurfaces.size()),owned_output::VectorRequest<float>(v.material.registers.size())});
    for(const auto &s:v.surfaceMaterials)body=owned_output::Sum({body,owned_output::VectorRequest<float>(s.material.registers.size())});
    auto value=image_lease_audit::MakeSharedOwned<native_frontend::Products>(image_lease_audit::OwnedTrackingActive()?body:0);
    value->geometry=v.geometry;value->image=v.image;value->material=DetachedMaterial(v.material);value->instance=v.instance;
    value->producerProcessId=v.producerProcessId;value->modelLoads=v.modelLoads;value->materialEvaluations=v.materialEvaluations;
    value->imageLoads=v.imageLoads;value->nativeWarnings=v.nativeWarnings;value->mutableModelDestroyed=v.mutableModelDestroyed;
    value->nativeServicesShutdown=v.nativeServicesShutdown;value->completedEmptyStaticArea=v.completedEmptyStaticArea;value->nativeStaticArea=v.nativeStaticArea;
    value->geometryRevision=catalogue.members[owner.sourceMember].certificate->geometryRevision;
    value->surfaceMaterials.reserve(v.surfaceMaterials.size());value->opaqueSurfaces.reserve(v.opaqueSurfaces.size());
    for(size_t s=0;s<v.surfaceMaterials.size();++s) {
      const auto &now=v.surfaceMaterials[s];const auto &proof=p.currentRemapSurfaces_[owner.materialFirst+s];native_frontend::SurfaceMaterial row;
      row.ordinal=now.ordinal;row.material=DetachedMaterial(now.material);row.imageRevision=now.imageRevision;row.diagnosticOmitted=now.diagnosticOmitted;
      if(!now.diagnosticOmitted)row.image=catalogue.members[proof.member].certificate->surfaceMaterials[proof.ordinal].image;
      value->surfaceMaterials.push_back(std::move(row));
    }
    for(const auto &now:v.opaqueSurfaces) {
      const auto &proof=p.currentRemapSurfaces_[owner.materialFirst+now.ordinal];const auto &before=*OpaqueAt(*catalogue.members[proof.member].certificate,proof.ordinal);
      native_frontend::OpaqueSurface row;row.ordinal=now.ordinal;row.normalRevision=now.normalRevision;row.specularRevision=now.specularRevision;
      row.coverageRevision=now.coverageRevision;row.emissionRevision=now.emissionRevision;row.normal=before.normal;row.specular=before.specular;
      row.coverage=before.coverage;row.emission=before.emission;row.alphaCutoff=now.alphaCutoff;row.emissionColor=now.emissionColor;
      row.emissionStage=now.emissionStage;row.emissionEnabled=now.emissionEnabled;row.emissionLightCandidate=now.emissionLightCandidate;
      row.normalUvMatrix=now.normalUvMatrix;row.hasNormalUv=now.hasNormalUv;row.primaryUvMatrix=now.primaryUvMatrix;
      row.hasPrimaryUv=now.hasPrimaryUv;row.implicitSpecular=now.implicitSpecular;value->opaqueSurfaces.push_back(std::move(row));
    }
    owner.detachedBytes=DetachedProductBytes(*value);owner.source=std::move(value);
  }
  for(size_t i=0;i<p.members.size();++i)p.members[i].certificate=p.currentUvOwners_[i].source;
  return true;
}
AdmissionError MeasureMd5Demand(const OwnedNativeRoot &root,const StaticPrepareLimits &limits,Md5Demand &out) {
  out={};out.stamp=root.snapshot.stamp;
  if(root.products.size()!=root.snapshot.instances.size())
    return {AdmissionCode::IncompleteScene,out.stamp,{},0,0,"Incomplete root for MD5 count measurement","Capture complete current membership"};
  std::map<std::tuple<uint64_t,uint64_t,uint64_t>,std::pair<uint64_t,uint64_t>> sources;
  AdmissionError first;
  for(size_t i=0;i<root.products.size();++i) {
    const auto &p=root.products[i];
    if(!p || !(p->instance.handle==root.snapshot.instances[i].handle))
      return {AdmissionCode::MissingGeometry,out.stamp,root.snapshot.instances[i].handle,0,0,"Current product missing for MD5 measurement","Capture complete immutable current products"};
    const auto &g=p->GeometryData();if(!g.skinJointCount)continue;
    if(!first && (!limits.skin.vertices || !limits.skin.indices || !limits.skin.surfaces || !limits.skin.joints || !limits.skin.bytes))
      first={AdmissionCode::CapacityUnconfigured,out.stamp,p->instance.handle,0,0,
             "Complete explicit MD5 capacities required","Supply current-scene counts and dedicated byte scope"};
    if(!p->skinPose || !p->instance.source.Valid())
      return {AdmissionCode::InvalidEvaluation,out.stamp,p->instance.handle,0,0,"Current MD5 pose/source missing for measurement","Capture completed bind data and current pose"};
    const Md5Counts add{uint64_t(g.vertices.size()),uint64_t(g.indices.size()),
      uint64_t(std::count_if(p->surfaceMaterials.begin(),p->surfaceMaterials.end(),[](const auto &s){return !s.diagnosticOmitted;})),
      uint64_t(p->skinPose->joints.size())};
    auto count=[&](uint64_t &used,uint64_t n,uint64_t limit,const char *reason) {
      auto e=Md5CountError(out.stamp,p->instance.handle,used,n,limit,reason);
      if(e.code==AdmissionCode::ByteOverflow){first=e;return false;}
      if(!first && e)first=e;
      used+=n;return true;
    };
    if(!count(out.current.vertices,add.vertices,limits.skin.vertices,"Current MD5 vertex capacity exceeded") ||
       !count(out.current.indices,add.indices,limits.skin.indices,"Current MD5 index capacity exceeded") ||
       !count(out.current.surfaces,add.surfaces,limits.skin.surfaces,"Current MD5 surface capacity exceeded") ||
       !count(out.current.joints,add.joints,limits.skin.joints,"Current MD5 joint capacity exceeded"))return first;
    ++out.owners;
    const auto key=std::make_tuple(p->instance.source.asset,p->instance.source.reload,p->instance.source.topology);
    const auto found=sources.emplace(key,std::make_pair(add.vertices,add.indices));
    if(found.second) {
      if(add.vertices>UINT64_MAX-out.bind.vertices || add.indices>UINT64_MAX-out.bind.indices)
        return {AdmissionCode::ByteOverflow,out.stamp,p->instance.handle,0,0,"MD5 bind demand overflow","Correct source extents"};
      out.bind.vertices+=add.vertices;out.bind.indices+=add.indices;++out.sources;
    } else if(found.first->second!=std::make_pair(add.vertices,add.indices))
      return {AdmissionCode::InvalidIdentity,out.stamp,p->instance.handle,0,0,"One MD5 source revision has conflicting extents","Publish one immutable source revision"};
  }
  out.complete=true;return first;
}
bool Md5CompactLayout(uint32_t physical,uint32_t current,uint32_t previous,gpu::CompactPool &out) {
  out={};if(current>physical || previous>physical)return false;
  out.extent=current;out.previousExtent=previous;out.flags=2u|8u|(previous?4u:0u);
  uint64_t bytes=0;
  for(uint32_t a=0;a<gpu::AttributeCount;++a) {
    auto &stream=out.streams[a];stream.stride=gpu::Strides[a];
    if(a==gpu::Color){stream.offset=gpu::Absent;continue;}
    bytes=(bytes+15)&~uint64_t(15);if(bytes>UINT32_MAX)return false;
    stream.offset=uint32_t(bytes);stream.count=a==gpu::PreviousPosition?previous:current;
    bytes+=uint64_t(physical)*stream.stride;
  }
  bytes=(bytes+15)&~uint64_t(15);if(bytes>UINT32_MAX)return false;
  out.reserved0=uint32_t(bytes);out.reserved1=64;bytes+=uint64_t(physical)*64;
  if(bytes>UINT32_MAX)return false;
  out.bytes=uint32_t(bytes);return true;
}
AdmissionError PlanMd5Buffers(const StaticPrepareLimits::SkinCapacity &c,uint32_t slots,Md5BufferPlan &out) {
  out={};out.slots=slots;
  auto fail=[&](AdmissionCode code,uint64_t observed,uint64_t limit,const char *why) {
    return AdmissionError{code,{},{},observed,limit,why,"Supply explicit bounded MD5 counts, slots and byte scope"};
  };
  if(!c.vertices || c.indices<3 || !c.surfaces || !c.joints || !c.bytes || !slots)
    return fail(AdmissionCode::CapacityUnconfigured,0,0,"Complete MD5 buffer capacities required");
  if(!Md5CompactLayout(c.vertices,0,0,out.pool))
    return fail(AdmissionCode::ByteOverflow,c.vertices,UINT32_MAX,"MD5 compact addressing exceeds uint32");
  out.bindBytes=uint64_t(c.vertices)*112;out.indexBytes=uint64_t(c.indices)*4;
  const uint64_t hot=uint64_t(c.vertices)*48,joints=uint64_t(c.joints)*48,
      dispatch=uint64_t(c.surfaces)*176,route=uint64_t(c.surfaces)*80,
      triangles=std::max<uint64_t>(uint64_t(c.indices/3)*36,16),policy=std::max<uint64_t>(uint64_t(c.indices/3)*16,16);
  out.perSlotBytes=out.pool.bytes+hot+joints*2+dispatch+route+triangles+policy+128+512;
  out.largestBufferBytes=std::max({out.bindBytes,out.indexBytes,uint64_t(out.pool.bytes),hot,joints,dispatch,route,triangles,policy,uint64_t(512)});
  out.allocations=2+uint64_t(slots)*10;
  const uint64_t shared=out.bindBytes+out.indexBytes;
  if(out.perSlotBytes>(UINT64_MAX-shared)/slots)
    return fail(AdmissionCode::ByteOverflow,out.perSlotBytes,slots,"MD5 per-slot byte sum overflow");
  out.totalBytes=shared+out.perSlotBytes*slots;
  if(out.totalBytes>c.bytes)
    return fail(AdmissionCode::GpuBudgetExceeded,out.totalBytes,c.bytes,"MD5 requested buffer bytes exceed explicit scope");
  return {};
}
#include "SceneDemand.inl"
static AdmissionError PrepareStaticWorldImpl(
    const OwnedNativeRoot &root, const StaticPrepareLimits &limits,
    std::shared_ptr<const PreparedStaticWorld> &output, bool objectLocalRigid,
    const PreparedStaticWorld *reuseMaterials, bool compiledMap,
    const std::vector<uint32_t>* compiledSources = nullptr,
    std::vector<uint32_t>* compiledDraws = nullptr, bool allowMergedRigid = false,
    const std::vector<CompiledPropBinding>& variantBindings = {},
    const std::vector<uint32_t>& moverVariants = {},
    uint32_t reservedRigidSlots = 0,
    uint32_t reservedSkinSlots = 0,
    UnifiedShadingAppend *preEncodedShading = nullptr,
    const native_frontend::Image::Sampler *preEncodedSampler = nullptr) {
  output.reset();
  Builder b{root, limits};
  try {
    b.Need(limits.members && limits.vertices && limits.indices &&
               limits.surfaces && limits.materials && limits.textures &&
               limits.imagePixels && limits.payloadBytes,
           AdmissionCode::CapacityUnconfigured,
           "Explicit static geometry/material preparation limits required");
    b.Need(!limits.rgbaMaterialVersions || limits.rgbaMaterialVersions>=3,AdmissionCode::CapacityUnconfigured,"RGBA material versions must be zero or at least three");
    b.Need(root.snapshot.stamp.Valid() &&
               root.products.size() == root.snapshot.instances.size(),
           AdmissionCode::IncompleteScene,
           "Static root membership is incomplete");
    b.Need(root.products.size() <= limits.members &&
               root.products.size() < gpu::CustomIdLimit,
           AdmissionCode::CapacityExceeded, "Static member capacity exceeded",
           root.products.size(), limits.members);
    const size_t firstSkinMember = root.products.size();
    const auto optionalWeapon = [](size_t) { return false; };
    const auto mergedOptionalWeapon = [](size_t) { return false; };
    const auto mergedCharacter = [](size_t) { return false; };
    uint64_t nv = 0, ni = 0, ns = 0, skinVertices=0,skinIndices=0,skinSurfaces=0,skinJoints=0;
    for (size_t i = 0; i < root.products.size(); ++i) {
      b.entity = root.snapshot.instances[i].handle;
      b.Need(bool(root.products[i]), AdmissionCode::MissingGeometry,
             "Required static product absent");
      const auto &p = *root.products[i];
      const auto &g = p.GeometryData();
      const bool actor=i>=firstSkinMember;
      if(compiledMap && !actor) {
        const auto count=p.surfaceMaterials.size();
        bool supportedRigid=objectLocalRigid && count==1 && p.opaqueSurfaces.size()==1;
        if(objectLocalRigid && allowMergedRigid && !p.nativeStaticArea) {
          size_t next=0;
          supportedRigid=count==g.surfaces.size() && !p.opaqueSurfaces.empty();
          for(size_t ordinal=0;supportedRigid && ordinal<count;++ordinal) {
            if(p.surfaceMaterials[ordinal].diagnosticOmitted)continue;
            supportedRigid=next<p.opaqueSurfaces.size() && p.opaqueSurfaces[next].ordinal==ordinal;
            ++next;
          }
          supportedRigid=supportedRigid && next==p.opaqueSurfaces.size();
        }
        b.Need(!p.skinPose && !g.skinJointCount && (p.nativeStaticArea || supportedRigid),
               AdmissionCode::UnsupportedGeometry,"Compiled map requires immutable areas and supported fixed rigid sources");
      }
      if(g.skinJointCount) {
        b.Need((p.skinPose || actor) && objectLocalRigid && limits.skin.vertices && limits.skin.indices &&
               limits.skin.surfaces && limits.skin.joints && limits.skin.bytes,AdmissionCode::CapacityUnconfigured,
               "Complete MD5 pose and explicit deformation capacities required");
        const uint64_t selected=(mergedCharacter(i) || mergedOptionalWeapon(i))?1:
            std::count_if(p.surfaceMaterials.begin(),p.surfaceMaterials.end(),[](const auto &s){return !s.diagnosticOmitted;});
        for(const auto &e:{Md5CountError(root.snapshot.stamp,b.entity,skinVertices,g.vertices.size(),limits.skin.vertices,"Current MD5 vertex capacity exceeded"),
                           Md5CountError(root.snapshot.stamp,b.entity,skinIndices,g.indices.size(),limits.skin.indices,"Current MD5 index capacity exceeded"),
                           Md5CountError(root.snapshot.stamp,b.entity,skinSurfaces,selected,limits.skin.surfaces,"Current MD5 surface capacity exceeded"),
                           Md5CountError(root.snapshot.stamp,b.entity,skinJoints,actor?((uint64_t(g.skinJointCount)+1)&~1ull):p.skinPose->joints.size(),limits.skin.joints,"Current MD5 joint capacity exceeded")})
          if(e)throw Failure{e};
        skinVertices+=g.vertices.size();skinIndices+=g.indices.size();skinJoints+=actor?((uint64_t(g.skinJointCount)+1)&~1ull):p.skinPose->joints.size();
        skinSurfaces+=selected;
      }
      b.Need(p.instance.handle == b.entity &&
                 p.instance.source == root.snapshot.instances[i].source &&
                 p.completedEmptyStaticArea ==
                     root.snapshot.instances[i].completedEmptyStaticArea &&
                 std::memcmp(&p.instance.transform,
                             &root.snapshot.instances[i].transform, 48) == 0,
             AdmissionCode::InvalidIdentity,
             "Static snapshot/product identity mismatch");
      b.Need(b.entity.world == root.snapshot.stamp.world &&
                 b.entity.slot < UINT32_MAX && b.entity.generation &&
                 b.entity.generation <= UINT32_MAX &&
                 p.instance.source.Valid() &&
                 p.instance.source.topology <= UINT32_MAX,
             AdmissionCode::InvalidIdentity,
             "Static GPU identity namespace exhausted");
      for (size_t j = 0; j < i; ++j)
        b.Need(root.snapshot.instances[j].handle.slot != b.entity.slot,
               AdmissionCode::InvalidIdentity,
               "Duplicate current static native slot");
      if (p.completedEmptyStaticArea) {
        b.Need(g.vertices.empty() && g.indices.empty() && g.surfaces.empty() &&
                   p.surfaceMaterials.empty() && p.opaqueSurfaces.empty() &&
                   !p.geometryRevision && !p.sourceRevision &&
                   !p.ImageData().DynamicPayloadBytes() &&
                   !p.ImageData().width && !p.ImageData().height &&
                   !p.ImageData().revision.identity &&
                   !p.ImageData().revision.revision && !p.material.stages && !p.material.selectedStages &&
                   !p.material.staticWorldAnchor && !p.material.sky,
               AdmissionCode::UnsupportedGeometry,
               "Completed empty area carries stale render payload");
        continue;
      }
      b.Need(!g.vertices.empty() && !g.indices.empty() &&
                 g.indices.size() % 3 == 0 && !g.surfaces.empty() &&
                 g.surfaces.size() == p.surfaceMaterials.size(),
             AdmissionCode::MissingGeometry,
             "Complete native surface bindings required");
      for (const auto &o : p.opaqueSurfaces)
        b.Need(o.ordinal < g.surfaces.size() &&
                   !p.surfaceMaterials[o.ordinal].diagnosticOmitted, AdmissionCode::InvalidIdentity,
               "Ordinary binding names an absent native surface");
      uint64_t selectedIndices = 0;
      for (size_t s = 0; s < p.surfaceMaterials.size(); ++s) {
        const auto &binding = p.surfaceMaterials[s];
        if (binding.diagnosticOmitted) {
          b.Need(
              root.filteredStaticDiagnostic && !binding.image &&
                  !binding.imageRevision.Valid() && !binding.sky && !binding.material.sky && !binding.material.stages && !binding.material.selectedStages,
              AdmissionCode::UnsupportedMaterial,
              "Omitted surface is only valid in an explicit diagnostic root");
        } else {
          b.Need(g.surfaces[s].indexCount <= g.indices.size() - selectedIndices,
                 AdmissionCode::UnsupportedGeometry,
                 "Selected surface extent exceeds native geometry");
          selectedIndices += g.surfaces[s].indexCount;
        }
      }
      b.Need(selectedIndices != 0, AdmissionCode::UnsupportedGeometry,
             "Nonempty admitted member has no selected diagnostic surfaces");
      b.Need(g.vertices.size() <= limits.vertices - nv &&
                 selectedIndices <= limits.indices - ni &&
                 g.surfaces.size() <= limits.surfaces - ns,
             AdmissionCode::CapacityExceeded,
             "Static aggregate geometry/surface capacity exceeded");
      nv += g.vertices.size();
      ni += selectedIndices;
      ns += g.surfaces.size();
      b.Need(nv <= UINT32_MAX && ni <= UINT32_MAX && ni / 3 < 0x800000u &&
                 ns <= UINT32_MAX,
             AdmissionCode::ByteOverflow,
             "Static wire addressing extent overflow");
    }
    auto result = image_lease_audit::MakeSharedOwned<PreparedStaticWorld>(image_lease_audit::OwnedTrackingActive()?prepare_owned::World(root,nv,ni,ns,objectLocalRigid):0);
    result->stamp = root.snapshot.stamp;
    result->objectLocalRigid = objectLocalRigid;
    result->rgbaColorVersions=limits.rgbaMaterialVersions && RgbaMaterialReceiptEligible(root);
    result->externalMaterials = reuseMaterials != nullptr;
    result->preEncodedMaterials = (compiledMap && preEncodedShading != nullptr);
    if (result->preEncodedMaterials) {
      b.Need(preEncodedShading->responses.size() % 28 == 0 &&
                 preEncodedShading->coverage.size() == (preEncodedShading->responses.size() / 28) * 12 &&
                 preEncodedShading->skyMaterialFlags.size() == preEncodedShading->responses.size() / 28,
             AdmissionCode::UnsupportedMaterial,
             "Pre-encoded unified shading tables are misaligned");
      b.Need(preEncodedShading->responses.size() / 28 <= limits.materials &&
                 preEncodedShading->textures.size() <= limits.textures,
             AdmissionCode::CapacityExceeded,
             "Pre-encoded unified shading exceeds static preparation capacity");
      result->responses = std::move(preEncodedShading->responses);
      result->coverage = std::move(preEncodedShading->coverage);
      result->skyMaterialFlags = std::move(preEncodedShading->skyMaterialFlags);
      result->textures = std::move(preEncodedShading->textures);
      if (preEncodedSampler) {
        result->sampler = *preEncodedSampler;
        result->hasSampler = true;
      }
      b.Charge(result->responses.size() / 28, 164);
      b.Charge(result->textures.size(), sizeof(PreparedStaticTexture));
    }
    if(reuseMaterials) {
      const auto &base=reuseMaterials->baseStorage?*reuseMaterials->baseStorage:*reuseMaterials;
      result->hasSampler=base.hasSampler;result->sampler=base.sampler;
    }
    b.Charge(nv, 32);
    b.Charge(ni, 4);
    b.Charge(ni / 3, sizeof(gpu::TriangleFact) + sizeof(gpu::CandidatePolicy));
    b.Charge(root.products.size(),
             sizeof(PreparedStaticMember) + sizeof(gpu::SceneInstance) +
                 sizeof(gpu::CandidateRoute) + sizeof(gpu::AlphaRoute));
    auto &pool = result->compact;
    pool.extent = uint32_t(nv);
    pool.generationLo = uint32_t(result->stamp.root);
    pool.generationHi = uint32_t(result->stamp.root >> 32);
    const bool normalUv = std::any_of(root.products.begin(),root.products.end(),[](const auto &p) {
      return std::any_of(p->opaqueSurfaces.begin(),p->opaqueSurfaces.end(),[](const auto &o){return o.hasNormalUv || o.hasPrimaryUv;});
    });
    uint64_t bytes = 0;
    for (uint32_t a = 0; a < gpu::AttributeCount; ++a) {
      if (a == gpu::PreviousPosition || a == gpu::Color || (a == gpu::NormalUv && !normalUv)) {
        pool.streams[a] = {gpu::Absent, gpu::Strides[a], 0};
        continue;
      }
      bytes = (bytes + 15) & ~15ull;
      b.Need(bytes <= UINT32_MAX && nv * gpu::Strides[a] <= UINT32_MAX - bytes,
             AdmissionCode::ByteOverflow,
             "Static compact stream byte offset overflow");
      pool.streams[a] = {uint32_t(bytes), gpu::Strides[a], uint32_t(nv)};
      bytes += nv * gpu::Strides[a];
    }
    bytes = (bytes + 15) & ~15ull;
    b.Need(bytes <= UINT32_MAX, AdmissionCode::ByteOverflow,
           "Static compact buffer extent overflow");
    pool.bytes = uint32_t(bytes);
    result->raw.resize(size_t(bytes / 4));
    if (bytes > nv * 32)
      b.Charge(bytes - nv * 32, 1);
    Textures textures{b, MaterialOutput(*result), {},reuseMaterials};
    const uint32_t materialBase=reuseMaterials?reuseMaterials->geometryCounts.responseCount:0;
    std::map<std::pair<std::vector<uint32_t>, std::vector<uint32_t>>, uint32_t>
        materialIndices;
    std::map<uint32_t, std::tuple<SourceKey, uint32_t, native_frontend::MaterialDeclaration>> stableIds;
    uint32_t firstVertex = 0, firstIndex = 0, firstTriangle = 0;
    for (size_t ordinal = 0; ordinal < root.products.size(); ++ordinal) {
      const auto &owned = root.products[ordinal];
      const auto &p = *owned;
      const auto &g = p.GeometryData();
      const bool actor=ordinal>=firstSkinMember;
      if(g.skinJointCount) {
        b.Need(objectLocalRigid,AdmissionCode::UnsupportedGeometry,"MD5 requires the coherent object-local source/publication pipeline");
        b.Need(limits.skin.Enabled() && limits.skin.vertices && limits.skin.indices && limits.skin.surfaces && limits.skin.joints && limits.skin.bytes,
               AdmissionCode::CapacityUnconfigured,"Explicit MD5 deformation capacities are required");
        b.Need((actor || (p.skinPose && p.skinPose->source==p.instance.source)) && p.geometryRevision &&
               g.skinInfluences.size()==g.vertices.size(),AdmissionCode::InvalidEvaluation,"Current MD5 pose/bind source is incomplete");
        auto found=std::find_if(result->skinSources.begin(),result->skinSources.end(),[&](const auto &s){return s->source==p.instance.source;});
        if(found==result->skinSources.end()) {
          b.Charge(g.vertices.size(),sizeof(gpu::SkinBindVertex112));
          const auto skinBody=image_lease_audit::OwnedTrackingActive()?owned_output::Sum({
              image_lease_audit::PlanVectorBytes<gpu::SkinBindVertex112>(g.vertices.size()),
              owned_output::PushGrowthPeak<std::array<float,4>>(g.surfaces.size())}):0;
          auto skin=image_lease_audit::MakeSharedOwned<PreparedSkinBind>(skinBody);skin->source=p.instance.source;skin->geometry=p.geometryRevision;
          skin->vertices.resize(g.vertices.size());
          for(size_t v=0;v<g.vertices.size();++v) {
            const auto &native=g.vertices[v];const auto &weights=g.skinInfluences[v];auto &wire=skin->vertices[v];
            std::copy(native.position,native.position+3,wire.position);wire.position[3]=1;
            std::copy(native.normal,native.normal+3,wire.normal);
            std::copy(native.tangent,native.tangent+3,wire.tangent);wire.tangent[3]=native.sign;
            wire.uv[0]=wire.uv[2]=native.uv[0];wire.uv[1]=wire.uv[3]=native.uv[1];
            for(unsigned k=0;k<4;++k) {
              b.Need(weights.weights[k]>=0 && std::isfinite(weights.weights[k]) &&
                     (!weights.weights[k] || weights.joints[k]<g.skinJointCount),AdmissionCode::InvalidEvaluation,"MD5 joint/weight is invalid");
              wire.color[k]=float(weights.joints[k])/255.f;
              wire.joints[k]=weights.joints[k]<g.skinJointCount?weights.joints[k]:0;
              wire.weights[k]=weights.joints[k]<g.skinJointCount?weights.weights[k]:0;
            }
          }
          b.Charge(g.surfaces.size(),sizeof(std::array<float,4>));
          for(const auto &surface:g.surfaces) {
            std::array<float,4> bounds{FLT_MAX,FLT_MAX,-FLT_MAX,-FLT_MAX};
            b.Need(gpu::RangeValid(surface.firstVertex,surface.vertexCount,uint32_t(g.vertices.size())),
                   AdmissionCode::UnsupportedGeometry,"MD5 UV bound range invalid");
            for(uint32_t v=0;v<surface.vertexCount;++v) {
              const auto &uv=g.vertices[size_t(surface.firstVertex)+v].uv;
              for(unsigned k=0;k<2;++k){b.Need(std::isfinite(uv[k]),AdmissionCode::InvalidEvaluation,"MD5 source UV is nonfinite");
                bounds[k]=std::min(bounds[k],uv[k]);bounds[2+k]=std::max(bounds[2+k],uv[k]);}
            }
            skin->uvBounds.push_back(bounds);
          }
          result->skinSources.push_back(std::move(skin));
        }
      }
      const bool rigid = objectLocalRigid && !p.nativeStaticArea &&
                         !p.completedEmptyStaticArea;
      const bool singleRigidFrontCutout=p.opaqueSurfaces.size()==1 &&
          p.opaqueSurfaces.front().coverage && p.opaqueSurfaces.front().frontCutout &&
          p.opaqueSurfaces.front().noEmitterShadow;
      const bool mergedRigid=compiledMap && allowMergedRigid && rigid && !actor &&
          (p.opaqueSurfaces.size()>1 || singleRigidFrontCutout);
      const bool mixedSkin = false;
      const bool mergedViewmodel = false;
      const uint32_t mergedSkinVertices = 0u;
      const size_t firstDraw = result->draws.size();
      b.entity = p.instance.handle;
      gpu::SceneInstance instance{};
      instance.instanceKind = 0;
      instance.firstGeometry = uint32_t(result->geometries.size());
      instance.currentTransformIndex = instance.previousTransformIndex =
          instance.previousPositionPool = instance.previousPositionBase =
              gpu::Absent;
      instance.stableInstanceIdLo = b.entity.slot + 1;
      instance.stableInstanceIdHi = uint32_t(b.entity.generation);
      instance.topologyEpoch = uint32_t(p.instance.source.topology);
      PreparedStaticMember member;
      member.instance = p.instance;
      member.certificate = owned;
      if(std::any_of(p.surfaceMaterials.begin(),p.surfaceMaterials.end(),[](const auto &s){return bool(s.sky);})) {
        // The permanent geometry catalogue owns a structural certificate, not
        // the initial view's GPU cube. Only submitted frame/material owners
        // retain a sky snapshot through its last reader.
        auto source=owned_output::CloneProduct(p);
        uint64_t certificateBytes=sizeof(native_frontend::Products)+p.surfaceMaterials.size()*sizeof(native_frontend::SurfaceMaterial)+
          p.opaqueSurfaces.size()*sizeof(native_frontend::OpaqueSurface);
        for(const auto &surface:p.surfaceMaterials)certificateBytes+=surface.material.registers.size()*4+surface.material.declaration.size();
        b.Charge(certificateBytes,1);
        for(auto &surface:source->surfaceMaterials)if(surface.sky) {
          b.Charge(1,sizeof(NativeSkyStage)+sizeof(NativeSkyImage));
          auto stage=image_lease_audit::MakeSharedOwned<NativeSkyStage>(0,*surface.sky);
          auto image=image_lease_audit::MakeSharedOwned<NativeSkyImage>(0,*stage->image);image->gpu.reset();
          stage->image=std::move(image);surface.sky=std::move(stage);
        }
        member.certificate=std::move(source);
      }
      if(p.skinPose) {
        // A source certificate must never pin the initial per-frame pose.
        uint64_t certificateBytes=sizeof(native_frontend::Products)+p.surfaceMaterials.size()*sizeof(native_frontend::SurfaceMaterial)+
          p.opaqueSurfaces.size()*sizeof(native_frontend::OpaqueSurface);
        for(const auto &surface:p.surfaceMaterials)certificateBytes+=surface.material.registers.size()*4+surface.material.declaration.size();
        b.Charge(certificateBytes,1);
        auto source=owned_output::CloneProduct(p);source->skinPose.reset();member.certificate=std::move(source);
      }
      member.firstGeometry = instance.firstGeometry;
      if (p.completedEmptyStaticArea) {
        result->draws.push_back({uint32_t(ordinal)});
        result->members.push_back(std::move(member));
        result->instances.push_back(instance);
        result->routes.push_back({});
        result->alpha.push_back({});
        continue;
      }
      const gpu::Affine identity{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
      const auto &t = rigid ? identity : p.instance.transform;
      const auto &actual = p.instance.transform;
      const float *actualRows[] = {actual.row0, actual.row1, actual.row2};
      for (unsigned a = 0; a < 3; ++a) {
        b.Need(std::isfinite(actualRows[a][3]),
               AdmissionCode::InvalidEvaluation, "Nonfinite native transform");
        for (unsigned c = 0; c < 3; ++c) {
          float dot = 0;
          for (unsigned k = 0; k < 3; ++k)
            dot += actualRows[a][k] * actualRows[c][k];
          b.Need(std::isfinite(dot) &&
                     std::abs(dot - (a == c ? 1.f : 0.f)) < 1e-4f,
                 AdmissionCode::UnsupportedGeometry,
                 "Nonrigid native transform");
        }
      }
      const float det = actual.row0[0] * (actual.row1[1] * actual.row2[2] -
                                          actual.row1[2] * actual.row2[1]) -
                        actual.row0[1] * (actual.row1[0] * actual.row2[2] -
                                          actual.row1[2] * actual.row2[0]) +
                        actual.row0[2] * (actual.row1[0] * actual.row2[1] -
                                          actual.row1[1] * actual.row2[0]);
      b.Need(det > 0, AdmissionCode::UnsupportedGeometry,
             "Reflected native transform");
      const float *rows[] = {t.row0, t.row1, t.row2};
      for (unsigned r = 0; r < 3; ++r)
        for (unsigned c = 0; c < 3; ++c) {
          float dot = 0;
          for (unsigned k = 0; k < 3; ++k)
            dot += rows[r][k] * rows[c][k];
          b.Need(std::isfinite(dot) &&
                     std::abs(dot - (r == c ? 1.0f : 0.0f)) < 1e-4f,
                 AdmissionCode::UnsupportedGeometry,
                 "Non-rigid native static transform");
        }
      const float determinant =
          t.row0[0] * (t.row1[1] * t.row2[2] - t.row1[2] * t.row2[1]) -
          t.row0[1] * (t.row1[0] * t.row2[2] - t.row1[2] * t.row2[0]) +
          t.row0[2] * (t.row1[0] * t.row2[1] - t.row1[1] * t.row2[0]);
      b.Need(determinant > 0, AdmissionCode::UnsupportedGeometry,
             "Reflected static transforms require separate support");
      for (size_t v = 0; v < g.vertices.size(); ++v) {
        const auto &source = g.vertices[v];
        float position[3], normal[3], tangent[3], bitangent[3];
        for (unsigned r = 0; r < 3; ++r) {
          position[r] = rows[r][3];
          normal[r] = tangent[r] = bitangent[r] = 0;
          for (unsigned k = 0; k < 3; ++k) {
            position[r] += rows[r][k] * source.position[k];
            normal[r] += rows[r][k] * source.normal[k];
            tangent[r] += rows[r][k] * source.tangent[k];
            bitangent[r] += rows[r][k] * source.bitangent[k];
          }
          b.Need(std::isfinite(position[r]) && std::isfinite(normal[r]) &&
                     std::isfinite(tangent[r]) && std::isfinite(bitangent[r]),
                 AdmissionCode::InvalidEvaluation,
                 "Nonfinite static vertex/frame");
        }
        b.Need(std::isfinite(source.uv[0]) && std::isfinite(source.uv[1]) &&
                   (source.sign == 1 || source.sign == -1),
               AdmissionCode::InvalidEvaluation,
               "Invalid static UV/tangent sign");
        const uint32_t vertex = firstVertex + uint32_t(v);
        auto raw = reinterpret_cast<uint8_t *>(result->raw.data());
        std::memcpy(raw + pool.streams[gpu::Position].offset + vertex * 12,
                    position, 12);
        std::memcpy(raw + pool.streams[gpu::Uv].offset + vertex * 8, source.uv,
                    8);
        if(normalUv)std::memcpy(raw+pool.streams[gpu::NormalUv].offset+vertex*8,source.uv,8);
        result->raw[(pool.streams[gpu::Normal].offset + vertex * 4) / 4] =
            Basis(normal);
        result->raw[(pool.streams[gpu::Tangent].offset + vertex * 4) / 4] =
            Basis(tangent) | (source.sign > 0 ? 0x7f000000u : 0x81000000u);
        result->raw[(pool.streams[gpu::Bitangent].offset + vertex * 4) / 4] =
            Basis(bitangent);
      }
      uint32_t localVertex = 0, localIndex = 0;
      size_t fixedBinding = 0;
      for (size_t s = 0; s < g.surfaces.size(); ++s) {
        const auto &range = g.surfaces[s];
        const auto &binding = p.surfaceMaterials[s];
        const auto &m = binding.material;
        const native_frontend::OpaqueSurface *ordinary = nullptr;
        if(compiledMap && allowMergedRigid && rigid) {
          if(!binding.diagnosticOmitted)ordinary=&p.opaqueSurfaces[fixedBinding++];
        } else {
          for (const auto &o : p.opaqueSurfaces)
            if (o.ordinal == s) {
              b.Need(!ordinary, AdmissionCode::InvalidIdentity,
                     "Duplicate ordinary surface binding");
              ordinary = &o;
            }
        }
        const bool emptyOmitted = root.filteredStaticDiagnostic &&
                                  binding.diagnosticOmitted &&
                                  !range.vertexCount && !range.indexCount;
        b.Need(range.ordinal == s && binding.ordinal == s &&
                   range.firstVertex == localVertex &&
                   range.firstIndex == localIndex &&
                   ((range.vertexCount && range.indexCount &&
                     range.indexCount % 3 == 0) ||
                    emptyOmitted) &&
                   gpu::RangeValid(range.firstVertex, range.vertexCount,
                                   uint32_t(g.vertices.size())) &&
                   gpu::RangeValid(range.firstIndex, range.indexCount,
                                   uint32_t(g.indices.size())),
               AdmissionCode::UnsupportedGeometry,
               "Native surface ranges are incomplete or overlapping");
        if (binding.diagnosticOmitted) {
          localVertex += range.vertexCount;
          localIndex += range.indexCount;
          continue;
        }
        // Keep native source vertices immutable. Primary and normal coordinates
        // are separate static attribute streams, matching the prototype bake.
        if(ordinary) {
          const auto &o=*ordinary;
          const std::array<float,6> identityUv{1,0,0,0,1,0};
          b.Need((o.hasNormalUv &&
                  std::all_of(o.normalUvMatrix.begin(),o.normalUvMatrix.end(),[](float f){return std::isfinite(f);})) ||
                 (!o.hasNormalUv && o.normalUvMatrix==identityUv),
                 AdmissionCode::UnsupportedMaterial,"Uncertified static normal-UV matrix");
          b.Need((o.hasPrimaryUv &&
                  std::all_of(o.primaryUvMatrix.begin(),o.primaryUvMatrix.end(),[](float f){return std::isfinite(f);})) ||
                 (!o.hasPrimaryUv && o.primaryUvMatrix==identityUv),
                 AdmissionCode::UnsupportedMaterial,"Uncertified static primary-UV matrix");
          if(o.hasPrimaryUv && !g.skinJointCount)for(uint32_t v=0;v<range.vertexCount;++v) {
            const uint32_t local=range.firstVertex+v;const auto &uv=g.vertices[local].uv;float transformed[2];
            for(unsigned r=0;r<2;++r) {
              transformed[r]=uv[0]*o.primaryUvMatrix[r*3]+uv[1]*o.primaryUvMatrix[r*3+1]+o.primaryUvMatrix[r*3+2];
              b.Need(std::isfinite(transformed[r]),AdmissionCode::InvalidEvaluation,"Static primary-UV transform overflow");
            }
            std::memcpy(reinterpret_cast<uint8_t*>(result->raw.data())+pool.streams[gpu::Uv].offset+(firstVertex+local)*8,transformed,8);
          }
          if(o.hasNormalUv && !g.skinJointCount)for(uint32_t v=0;v<range.vertexCount;++v) {
            const uint32_t local=range.firstVertex+v;const auto &uv=g.vertices[local].uv;
            float transformed[2];
            for(unsigned r=0;r<2;++r) {
              transformed[r]=uv[0]*o.normalUvMatrix[r*3]+uv[1]*o.normalUvMatrix[r*3+1]+o.normalUvMatrix[r*3+2];
              b.Need(std::isfinite(transformed[r]),AdmissionCode::InvalidEvaluation,"Static normal-UV transform overflow");
            }
            if (o.flowSlot != gpu::Absent) {
              const auto &flowPosition = g.vertices[local].position;
              gpu::FlowBasis(gpu::FlowPhase(flowPosition[0],flowPosition[1],flowPosition[2],o.flowDomain),transformed[0],transformed[1]);
            }
            std::memcpy(reinterpret_cast<uint8_t*>(result->raw.data())+pool.streams[gpu::NormalUv].offset+(firstVertex+local)*8,transformed,8);
          }
        }
        float color[4]{1,1,1,1};
        uint32_t material = gpu::Absent;
        bool isCutoutSurface = false;
        if (result->preEncodedMaterials) {
          const uint32_t preMat = binding.preResolvedMaterial;
          const uint32_t totalPreMats = uint32_t(result->responses.size() / 28);
          b.Need(preMat < totalPreMats, AdmissionCode::UnsupportedMaterial,
                 "Pre-resolved unified static material index out of range");
          if (m.sky) {
            b.Need(p.nativeStaticArea && !rigid && binding.sky && binding.sky->image &&
                   binding.sky->image->gpu,
                   AdmissionCode::SourceRevisionUnready,"Native sky surface lacks its owned GPU revision");
          }
          material = preMat;
          isCutoutSurface = (result->responses[size_t(material) * 28 + 14] & 1u) != 0u;
        } else {
        if(m.sky) {
          b.Need(p.nativeStaticArea && !rigid && binding.sky && binding.sky->image &&
                 binding.sky->image->gpu && !binding.image && !binding.imageRevision.Valid(),
                 AdmissionCode::SourceRevisionUnready,"Native sky surface lacks its owned GPU revision");
        } else {
        b.Need(binding.image && binding.imageRevision.Valid() &&
                   binding.image->revision == binding.imageRevision &&
                   m.diffuseStage < m.stages &&
                   m.SelectedStageCount()<=m.stages &&
                   m.conditionRegister < m.registers.size() &&
                   m.registers[m.conditionRegister] != 0,
               AdmissionCode::SourceRevisionUnready,
               "Native surface evaluation/image revision unavailable");
        for (unsigned c = 0; c < 4; ++c) {
          b.Need(m.colorRegisters[c] < m.registers.size(),
                 AdmissionCode::InvalidEvaluation,
                 "Material color register out of range");
          color[c] = m.registers[m.colorRegisters[c]];
          b.Need(std::isfinite(color[c]) && color[c] >= 0 && color[c] <= 1,
                 AdmissionCode::UnsupportedMaterial,
                 "Unsupported static diffuse tint");
        }
        b.Need(color[3] == 1, AdmissionCode::UnsupportedMaterial,
               "Nonopaque static material");
        }
        if(reuseMaterials) {
          b.Need(rigid,AdmissionCode::UnsupportedGeometry,"Append sources must be object-local rigid geometry");
          material=ResidentMaterial(p,uint32_t(s),*reuseMaterials);
        }
        if(material==gpu::Absent && (!actor || (mergedSkinVertices && !mergedViewmodel)))
          material=EncodeMaterial(b,MaterialOutput(*result),textures,materialIndices,materialBase,
              p.instance,g.skinJointCount!=0,binding,m.sky?nullptr:ordinary,color,compiledMap,
              compiledMap && p.nativeStaticArea,compiledMap && mergedRigid);
        isCutoutSurface = ordinary && bool(ordinary->coverage);
        }
        const uint32_t stable = StableSurface(root.snapshot.stamp, p.instance,
                                              uint32_t(s), m.declaration);
        auto id =
            std::make_tuple(p.instance.source, uint32_t(s), m.declaration);
        auto collision = stableIds.find(stable);
        b.Need(collision == stableIds.end() || collision->second == id,
               AdmissionCode::InvalidIdentity,
               "Static surface identity hash collision");
        stableIds.emplace(stable, std::move(id));
        if (rigid && !mergedRigid && !mergedSkinVertices) {
          b.Need(result->draws.size() < 0x800000u - 2,
                 AdmissionCode::CapacityExceeded,
                 "Rigid child custom IDs exhausted");
          result->draws.push_back(
              {uint32_t(ordinal), uint32_t(s), uint32_t(result->indices.size()),
               range.indexCount, uint32_t(result->facts.size()), material,
               stable, true});
        }
        for (uint32_t j = 0; j < range.indexCount; ++j) {
          uint32_t index = g.indices[range.firstIndex + j];
          b.Need(index >= range.firstVertex &&
                     index - range.firstVertex < range.vertexCount,
                 AdmissionCode::UnsupportedGeometry,
                 "Native surface index escapes its own vertex range");
          result->indices.push_back(firstVertex + index);
        }
        const bool uniformNoncaster=compiledMap && rigid && !actor && !mergedRigid &&
            p.opaqueSurfaces.size()==1 && ordinary && ordinary->noEmitterShadow &&
            !isCutoutSurface && !ordinary->frontCutout && !ordinary->emission && !m.sky;
        const uint32_t candidateFlags = compiledMap && m.sky ? gpu::CandidateSkyAperture :
            isCutoutSurface
            ? 3u | (ordinary && ordinary->noEmitterShadow ? gpu::CandidateNoEmitterShadow : 0u) |
                  (ordinary && ordinary->animatedUv ? gpu::MaterialAnimatedUv : 0u)
            : (uniformNoncaster ? gpu::CandidateNoEmitterShadow : 0u);
        const bool frontCutout=ordinary && ordinary->frontCutout;
        const bool viewFrontCutout=compiledMap && actor && frontCutout && optionalWeapon(ordinal) &&
            !mergedViewmodel && ordinary->noEmitterShadow;
        const bool perTriangleCutout=compiledMap &&
            (p.nativeStaticArea || (mergedRigid && frontCutout) || mixedSkin || viewFrontCutout);
        b.Need(!ordinary || !ordinary->noEmitterShadow || uniformNoncaster || (perTriangleCutout && isCutoutSurface),
               AdmissionCode::UnsupportedMaterial,"Emitter shadow override requires compiled coverage or a single fixed rigid range");
        b.Need(!frontCutout || (perTriangleCutout && isCutoutSurface &&
                   (ordinary->noEmitterShadow || p.nativeStaticArea || mergedRigid)),
               AdmissionCode::UnsupportedMaterial,"Front-side coverage requires a compiled per-triangle route");
        for (uint32_t triangle = 0; triangle < range.indexCount / 3;
             ++triangle) {
          uint32_t source = uint32_t(result->facts.size());
          const uint32_t canonical=(mergedRigid || mergedSkinVertices)?source-firstTriangle:source;
          const uint32_t triangleClass=((mergedRigid || mergedSkinVertices)?1u:0u) |
              (frontCutout?gpu::CompiledFrontCutout:0u) |
              (p.nativeStaticArea && isCutoutSurface && ordinary && ordinary->cutoutShadow
                  ? gpu::CompiledCutoutShadow : 0u);
          result->facts.push_back({material, stable, triangleClass, canonical});
          result->policies.push_back({material, triangleClass, candidateFlags, canonical});
        }
        localVertex += range.vertexCount;
        localIndex += range.indexCount;
      }
      b.Need(localVertex == g.vertices.size() && localIndex == g.indices.size(),
             AdmissionCode::IncompleteScene,
             "Native surface ranges omit required geometry");
      const uint32_t selectedIndices =
          uint32_t(result->indices.size()) - firstIndex;
      const uint32_t triangles = selectedIndices / 3,
                     chunks = (triangles + 255) / 256;
      member.firstVertex = firstVertex;
      member.vertexCount = uint32_t(g.vertices.size());
      member.firstIndex = firstIndex;
      member.indexCount = selectedIndices;
      member.firstTriangle = firstTriangle;
      member.triangleCount = triangles;
      member.geometryCount = chunks;
      if(mergedSkinVertices) {
        const auto firstOrdinal=p.opaqueSurfaces.front().ordinal;
        result->draws.push_back({uint32_t(ordinal),firstOrdinal,firstIndex,selectedIndices,
                                firstTriangle,gpu::Absent,0,true,mergedSkinVertices});
        if(mixedSkin)result->draws.back().firstSkinSectionIndices=g.surfaces.at(firstOrdinal).indexCount;
      }
      if(mergedRigid) {
        b.Need(result->draws.size()<0x800000u-2 && triangles &&
                   result->facts.size()-firstTriangle==triangles && result->policies.size()==result->facts.size(),
               AdmissionCode::UnsupportedGeometry,"Merged rigid span must match the selected triangle facts");
        // Absent uniform material selects a shared mesh-local triangle fact.
        const uint32_t drawSurface=singleRigidFrontCutout ? p.opaqueSurfaces.front().ordinal : 0;
        result->draws.push_back({uint32_t(ordinal),drawSurface,firstIndex,selectedIndices,firstTriangle,gpu::Absent,0,true});
      }
      if (rigid) {
        member.firstGeometry = uint32_t(result->geometries.size());
        member.geometryCount = uint32_t(result->draws.size() - firstDraw);
        for (size_t child = firstDraw; child < result->draws.size(); ++child) {
          const auto &draw = result->draws[child];
          auto row = instance;
          row.instanceKind = 2;
          row.firstGeometry = uint32_t(result->geometries.size());
          row.geometryCount = 1;
          row.currentTransformIndex = row.previousTransformIndex =
              result->rigidCount;
          row.legacyCustomInstanceId = 2 + result->rigidCount;
          if(actor) {
            row.instanceKind=3;
            row.currentTransformIndex=row.previousTransformIndex=gpu::Absent;
          } else ++result->rigidCount;
          // Stable parent incarnation + original surface ordinal, never dense
          // ID.
          uint64_t id = 1469598103934665603ull;
          for (uint64_t word :
               {root.snapshot.stamp.world, uint64_t(b.entity.slot),
                b.entity.generation, uint64_t(draw.surface)})
            for (unsigned byte = 0; byte < 8; ++byte) {
              id ^= uint8_t(word >> (byte * 8));
              id *= 1099511628211ull;
            }
          row.stableInstanceIdLo = uint32_t(id);
          row.stableInstanceIdHi = uint32_t(id >> 32);
          gpu::SceneGeometry geometry{};
          geometry.attributePool = 2;
          geometry.indexBase = draw.firstIndex;
          geometry.indexCount = draw.indexCount;
          geometry.vertexCount = uint32_t(nv);
          geometry.primitiveCount = draw.indexCount / 3;
          geometry.uniformMaterialIndex = draw.material;
          geometry.uniformStableMaterialId = draw.stableMaterial;
          geometry.uniformTriangleClassFlags = 1u;
          if(actor && optionalWeapon(ordinal) && !mergedViewmodel)
            geometry.uniformTriangleClassFlags |= result->facts.at(draw.firstTriangle).triangleClassAndFlags & gpu::CompiledFrontCutout;
          if(mergedRigid) {
            geometry.triangleFactBase=draw.firstTriangle;
            geometry.geometryFlags=1;
          }
          result->geometries.push_back(geometry);
          result->instances.push_back(row);
          result->routes.push_back({row.legacyCustomInstanceId, 2,
                                    draw.indexCount / 3, 1, mergedRigid?draw.firstTriangle:0u, draw.material, 1,
                                    mergedRigid ? 0u : result->policies.at(draw.firstTriangle).materialFlags});
          result->alpha.push_back({draw.firstIndex, draw.indexCount, 0,
                                   uint32_t(nv), draw.indexCount / 3, 2, 0, 0});
          b.Charge(1, sizeof(gpu::SceneInstance) + sizeof(gpu::SceneGeometry) +
                          sizeof(gpu::CandidateRoute) +
                          sizeof(gpu::AlphaRoute) + sizeof(PreparedStaticDraw));
        }
      } else {
        result->draws.push_back(
            {uint32_t(ordinal), 0, firstIndex, selectedIndices, firstTriangle});
        instance.geometryCount = chunks;
        instance.legacyCustomInstanceId = gpu::StaticBucketInstanceBit | firstTriangle;
        b.Charge(chunks, sizeof(gpu::SceneGeometry));
        for (uint32_t chunk = 0; chunk < chunks; ++chunk) {
          uint32_t base = chunk * 256, count = std::min(256u, triangles - base);
          gpu::SceneGeometry geometry{};
          geometry.attributePool = 0;
          geometry.indexBase = firstIndex + base * 3;
          geometry.indexCount = count * 3;
          geometry.vertexCount = uint32_t(nv);
          geometry.triangleFactBase = firstTriangle + base;
          geometry.legacyPrimitiveBase = base;
          geometry.primitiveCount = count;
          geometry.geometryFlags = 1;
          result->geometries.push_back(geometry);
        }
        result->routes.push_back({instance.legacyCustomInstanceId, 0, triangles,
                                  chunks, firstTriangle, 0, 0, 0});
        result->alpha.push_back({firstIndex, member.indexCount, 0, uint32_t(nv),
                                 triangles, 0, 0, 0});
        result->instances.push_back(instance);
      }
      result->members.push_back(std::move(member));
      firstVertex += uint32_t(g.vertices.size());
      firstIndex += selectedIndices;
      firstTriangle += triangles;
    }
    if (compiledSources && !compiledSources->empty()) {
      const size_t base = result->draws.size();
      std::vector<uint32_t> sourceDraw(root.products.size(), UINT32_MAX);
      for (uint32_t i = 0; i < base; ++i)
        if (result->draws[i].rigid) sourceDraw[result->draws[i].parent] = i;
      std::vector<bool> used(base);
      b.Need(moverVariants.empty() || moverVariants.size()==compiledSources->size(),
             AdmissionCode::InvalidIdentity,"Compiled prop bindings and placements disagree");
      // A merged recipe owns metadata, while each placement keeps the original BLAS.
      struct OrderedRoute {
        uint32_t source = gpu::Absent;
        uint32_t geometry = gpu::Absent;
        uint32_t firstTriangle = 0;
      };
      std::map<uint32_t,OrderedRoute> orderedRoutes;
      for (size_t placement=0; placement<compiledSources->size(); ++placement) {
        const auto member = (*compiledSources)[placement];
        const auto variant = moverVariants.empty() ? gpu::Absent : moverVariants[placement];
        const auto source = sourceDraw.at(member);
        b.Need(source < base, AdmissionCode::InvalidIdentity, "Compiled mover source draw missing");
        if (!used[source]) {
          b.Need(variant==gpu::Absent,AdmissionCode::InvalidIdentity,
                 "Fixed skin variant requires an admitted default source");
          used[source] = true;
          compiledDraws->push_back(source);
          continue;
        }
        b.Charge(1, sizeof(PreparedStaticDraw) + sizeof(gpu::SceneInstance) +
            sizeof(gpu::CandidateRoute) + sizeof(gpu::AlphaRoute) + 2*sizeof(uint32_t));
        auto draw = result->draws[source];
        auto instance = result->instances[source];
        instance.currentTransformIndex = instance.previousTransformIndex = result->rigidCount;
        instance.legacyCustomInstanceId = 2 + result->rigidCount++;
        instance.stableInstanceIdLo = 0;
        instance.stableInstanceIdHi = 0;
        auto route = result->routes[source];
        route.legacyCustomId = instance.legacyCustomInstanceId;
        const auto alpha = result->alpha[source];
        if (variant!=gpu::Absent) {
          const auto& binding = variantBindings.at(variant);
          const auto& product = *root.products[member];
          auto geometry = result->geometries.at(instance.firstGeometry);
          if (binding.ordered.empty()) {
            b.Need(instance.geometryCount==1 && !geometry.geometryFlags &&
                       !route.policyBase && draw.material!=gpu::Absent &&
                       binding.surface.ordinal==draw.surface && binding.ordinary.ordinal==draw.surface &&
                       binding.surface.image && binding.surface.image->revision==binding.surface.imageRevision &&
                       !binding.ordinary.coverage && !binding.ordinary.emission,
                   AdmissionCode::UnsupportedMaterial,"Fixed skin variant requires uniform opaque routing");
            const float white[]{1,1,1,1};
            draw.material = EncodeMaterial(b,MaterialOutput(*result),textures,materialIndices,materialBase,
                product.instance,false,binding.surface,&binding.ordinary,white);
            const auto& declaration = binding.surface.material.declaration;
            draw.stableMaterial = StableSurface(root.snapshot.stamp,product.instance,draw.surface,declaration);
            const auto id = std::make_tuple(product.instance.source,draw.surface,declaration);
            auto [found,inserted] = stableIds.emplace(draw.stableMaterial,id);
            b.Need(inserted || found->second==id,AdmissionCode::InvalidIdentity,"Fixed skin variant hash collision");
            geometry.uniformMaterialIndex = draw.material;
            geometry.uniformStableMaterialId = draw.stableMaterial;
            route.uniformMaterial = draw.material;
            b.Charge(1,sizeof(gpu::SceneGeometry));
            instance.firstGeometry = uint32_t(result->geometries.size());
            result->geometries.push_back(geometry);
          } else {
            b.Need(instance.geometryCount == 1 && geometry.geometryFlags == 1 &&
                       draw.material == gpu::Absent && route.uniformMaterial == gpu::Absent &&
                       binding.ordered.size() == product.opaqueSurfaces.size(),
                   AdmissionCode::UnsupportedMaterial, "Ordered binding requires a merged rigid source");
            auto [found, inserted] = orderedRoutes.try_emplace(variant);
            auto &packed = found->second;
            if (inserted) {
              const uint32_t triangles = draw.indexCount / 3;
              b.Need(result->facts.size() <= UINT32_MAX - triangles &&
                         result->policies.size() == result->facts.size(),
                     AdmissionCode::CapacityExceeded, "Ordered rigid metadata extent exceeded");
              b.Charge(triangles, sizeof(gpu::TriangleFact) + sizeof(gpu::CandidatePolicy));
              const auto recipeTriangleBase = uint32_t(result->facts.size());
              uint32_t primitive = 0;
              for (size_t rangeIndex = 0; rangeIndex < binding.ordered.size(); ++rangeIndex) {
                const auto &range = binding.ordered[rangeIndex];
                const auto ordinal = range.surface.ordinal;
                const auto &original = product.opaqueSurfaces[rangeIndex];
                b.Need(ordinal == original.ordinal && range.ordinary.ordinal == ordinal &&
                           !original.coverage && !original.emission &&
                           !range.ordinary.coverage && !range.ordinary.emission,
                       AdmissionCode::UnsupportedMaterial, "Ordered rigid binding changed a submitted ordinal or policy");
                const auto &nativeRange = product.GeometryData().surfaces.at(ordinal);
                const uint32_t count = nativeRange.indexCount / 3;
                b.Need(nativeRange.ordinal == ordinal && count && count <= triangles - primitive,
                       AdmissionCode::UnsupportedGeometry, "Ordered rigid range exceeds source geometry");
                const float white[]{1,1,1,1};
                const auto material = EncodeMaterial(b, MaterialOutput(*result), textures, materialIndices,
                    materialBase, product.instance, false, range.surface, &range.ordinary, white, compiledMap);
                const auto &name = range.surface.material.declaration;
                const auto stable = StableSurface(root.snapshot.stamp, product.instance, ordinal, name);
                const auto identity = std::make_tuple(product.instance.source, ordinal, name);
                const auto [match, fresh] = stableIds.emplace(stable, identity);
                b.Need(fresh || match->second == identity, AdmissionCode::InvalidIdentity,
                       "Ordered rigid surface identity hash collision");
                for (uint32_t end = primitive + count; primitive < end; ++primitive) {
                  auto fact = result->facts.at(draw.firstTriangle + primitive);
                  auto policy = result->policies.at(draw.firstTriangle + primitive);
                  b.Need(fact.legacyCanonicalPrimitive == primitive && policy.sourcePrimitive == primitive &&
                             policy.materialFlags == 0,
                         AdmissionCode::UnsupportedMaterial, "Ordered rigid source requires ordinary opaque policy");
                  fact.materialIndex = policy.materialIndex = material;
                  fact.stableMaterialId = stable;
                  result->facts.push_back(fact);
                  result->policies.push_back(policy);
                }
              }
              b.Need(primitive == triangles, AdmissionCode::UnsupportedGeometry,
                     "Ordered rigid binding omitted submitted triangles");
              geometry.triangleFactBase = recipeTriangleBase;
              b.Charge(1, sizeof(gpu::SceneGeometry) + sizeof(OrderedRoute));
              packed = {source, uint32_t(result->geometries.size()), recipeTriangleBase};
              result->geometries.push_back(geometry);
            }
            b.Need(packed.source == source, AdmissionCode::InvalidIdentity,
                   "Ordered rigid binding reused with a different source");
            instance.firstGeometry = packed.geometry;
            draw.firstTriangle = route.policyBase = packed.firstTriangle;
          }
        }
        compiledDraws->push_back(uint32_t(result->draws.size()));
        result->compiledSharedDraws.push_back(source);
        result->draws.push_back(draw);
        result->instances.push_back(instance);
        result->routes.push_back(route);
        result->alpha.push_back(alpha);
      }
    }
    if (compiledMap && reservedRigidSlots) {
      b.Need(compiledDraws != nullptr, AdmissionCode::InvalidIdentity,
             "Reserved rigid slots require compiled draw index output");
      b.Charge(reservedRigidSlots, sizeof(PreparedStaticDraw) + sizeof(gpu::SceneInstance) +
          sizeof(gpu::CandidateRoute) + sizeof(gpu::AlphaRoute) + sizeof(uint32_t));
      for (uint32_t slot = 0; slot < reservedRigidSlots; ++slot) {
        PreparedStaticDraw draw{};
        draw.rigid = true;
        gpu::SceneInstance instance{};
        instance.instanceKind = 2;
        instance.currentTransformIndex = instance.previousTransformIndex = result->rigidCount;
        instance.legacyCustomInstanceId = 2 + result->rigidCount++;
        gpu::CandidateRoute route{};
        route.pool = 2;
        route.legacyCustomId = instance.legacyCustomInstanceId;
        route.uniformMaterial = gpu::Absent;
        route.uniformClass = 1;
        gpu::AlphaRoute alpha{};
        compiledDraws->push_back(uint32_t(result->draws.size()));
        result->draws.push_back(draw);
        result->instances.push_back(instance);
        result->routes.push_back(route);
        result->alpha.push_back(alpha);
      }
    }
    if (compiledMap && reservedSkinSlots) {
      b.Charge(reservedSkinSlots, sizeof(PreparedStaticDraw) + sizeof(gpu::SceneInstance) +
          sizeof(gpu::CandidateRoute) + sizeof(gpu::AlphaRoute) + 2 * sizeof(gpu::SceneGeometry));
      result->unifiedSkinDrawBase = uint32_t(result->draws.size());
      result->unifiedSkinGeomBase = uint32_t(result->geometries.size());
      result->unifiedSkinSlots = reservedSkinSlots;
      for (uint32_t slot = 0; slot < reservedSkinSlots; ++slot) {
        PreparedStaticDraw draw{};
        gpu::SceneInstance instance{};
        instance.instanceKind = 3;
        instance.firstGeometry = result->unifiedSkinGeomBase + slot * 2u;
        instance.geometryCount = 0;
        instance.currentTransformIndex = instance.previousTransformIndex = gpu::Absent;
        instance.legacyCustomInstanceId = 2 + result->rigidCount + slot;
        gpu::SceneGeometry geom{};
        geom.attributePool = 3;
        geom.uniformMaterialIndex = gpu::Absent;
        geom.uniformTriangleClassFlags = 2u;
        geom.geometryFlags = 1u;
        result->geometries.push_back(geom);
        result->geometries.push_back(geom);
        gpu::CandidateRoute route{};
        route.pool = 3;
        route.legacyCustomId = instance.legacyCustomInstanceId;
        route.uniformMaterial = gpu::Absent;
        route.uniformClass = 2;
        gpu::AlphaRoute alpha{};
        alpha.pool = 3;
        result->draws.push_back(draw);
        result->instances.push_back(instance);
        result->routes.push_back(route);
        result->alpha.push_back(alpha);
      }
    }
    auto &counts = result->geometryCounts;
    counts.abiVersion = gpu::SceneAbi;
    counts.instanceCount = uint32_t(result->instances.size());
    counts.geometryCount = uint32_t(result->geometries.size());
    counts.publicationGeneration = uint32_t(root.snapshot.stamp.root);
    counts.responseCount = counts.coverageCount =
        materialBase+uint32_t(result->responses.size() / 28);
    counts.pools[0] = {uint32_t(nv), uint32_t(ni), uint32_t(ni / 3), 1};
    if (objectLocalRigid) {
      counts.pools[2] = counts.pools[0];
      // The rigid fact extent can exceed the physical triangle extent. Primary
      // and committed secondary check their physical index ranges separately.
      if (compiledMap && result->facts.size() > ni / 3)
        counts.pools[2].z = uint32_t(result->facts.size());
      counts.currentTransformCount = counts.previousTransformCount =
          result->rigidCount;
    }
    b.Need(result->instances.size() < gpu::CustomIdLimit,
           AdmissionCode::CapacityExceeded,
           "GPU child mapping extent exhausted");
    std::set<std::pair<uint32_t,uint32_t>> childIdentities;
    for (const auto &row:result->instances) if(row.geometryCount && (!compiledMap || row.stableInstanceIdLo || row.stableInstanceIdHi))
      b.Need(childIdentities.emplace(row.stableInstanceIdLo,row.stableInstanceIdHi).second,
             AdmissionCode::InvalidIdentity,"GPU child identity collision");
    result->ownedPayloadBytes = b.bytes;
    // For an immutable map the base compact pool already contains both
    // baked UV streams. Versioned UV buffers would force per-slot mutation of
    // the same StaticGpuScene and invalidate sibling slots' raw binding rows.
    if(!compiledMap && !result->externalMaterials)
      if(auto error=PrepareMaterialUvs(root,limits,*result))return error;
    if(limits.rgbaMaterialVersions && RgbaMaterialReceiptEligible(root)) {
      auto receiptLimits=limits;receiptLimits.payloadBytes=limits.payloadBytes-result->ownedPayloadBytes;
      auto receipt=PreparedRgbaMaterialFactory::Version(root,*result,nullptr,receiptLimits,nullptr,*result);
      b.Need(receipt->ownedPayloadBytes<=limits.payloadBytes-result->ownedPayloadBytes,AdmissionCode::CapacityExceeded,"Initial RGBA binding receipt exceeds preparation capacity");
      result->ownedPayloadBytes+=receipt->ownedPayloadBytes;PreparedRgbaMaterialFactory::Attach(*result,std::move(receipt));
    }
    result->certificatePreparation.sourceWitness=uint32_t(result->members.size());output = std::move(result);
    return {};
  } catch (const Failure &e) {
    return e.error;
  } catch (const std::bad_alloc &) {
    return {AdmissionCode::AllocationExhausted,
            root.snapshot.stamp,
            b.entity,
            0,
            limits.payloadBytes,
            "Static preparation allocation unavailable",
            "Reject this attempt; no partial output or automatic retry"};
  } catch (const std::length_error &) {
    return {AdmissionCode::ByteOverflow,
            root.snapshot.stamp,
            b.entity,
            0,
            limits.payloadBytes,
            "Static container extent is not addressable",
            "Correct explicit capacities; no partial output"};
  }
}
AdmissionError PrepareStaticWorld(const OwnedNativeRoot &root,const StaticPrepareLimits &limits,
    std::shared_ptr<const PreparedStaticWorld> &output,bool objectLocalRigid,
    const PreparedStaticWorld *reuseMaterials) {
  return PrepareStaticWorldImpl(root,limits,output,objectLocalRigid,reuseMaterials,false);
}
AdmissionError PrepareCompiledStaticWorld(const OwnedNativeRoot &map,const StaticPrepareLimits &limits,
    const std::vector<uint32_t>& sourceMembers,std::vector<uint32_t>& moverDraws,
    std::shared_ptr<const PreparedStaticWorld> &output,bool allowMergedRigid,
    const std::vector<CompiledPropBinding>& variantBindings,const std::vector<uint32_t>& moverVariants,
    uint32_t reservedRigidSlots,uint32_t reservedSkinSlots,
    UnifiedShadingAppend *preEncodedShading,
    const native_frontend::Image::Sampler *preEncodedSampler) {
  const bool objectLocal = !sourceMembers.empty() || reservedRigidSlots != 0 || reservedSkinSlots != 0;
  return PrepareStaticWorldImpl(map,limits,output,objectLocal,nullptr,true,
      &sourceMembers,&moverDraws,allowMergedRigid,variantBindings,moverVariants,
      reservedRigidSlots,reservedSkinSlots,preEncodedShading,preEncodedSampler);
}
bool OwnedAreaPreparationReceipt::Covers(const OwnedNativeRoot &root,
    const PreparedStaticWorld &prepared,size_t row) const noexcept {
  if(row>=64 || !(rows_&(uint64_t(1)<<row)))return false;
  const auto r=root_.lock();const auto s=prepared_.lock();
  if(r.get()!=&root || s.get()!=&prepared || row>=root.products.size() ||
      row>=prepared.members.size())return false;
  const auto &p=root.products[row],&q=prepared.members[row].certificate;
  if(!p || p!=q || p.owner_before(q) || q.owner_before(p) ||
      !p->HasPrivateOwnedAreaOrigin(p))return false;
  consumed_.fetch_or(uint64_t(1)<<row,std::memory_order_relaxed);
  return true;
}
bool ValidateOwnedAreaStructure(const std::shared_ptr<const native_frontend::Products> &p,
                                bool filtered) noexcept {
  if(!p || !p->HasPrivateOwnedAreaOrigin(p) || !p->nativeStaticArea ||
      p->completedEmptyStaticArea || p->skinPose || p->GeometryData().skinJointCount)return false;
  // Self comparison of a closed immutable record. All FP value operations stay
  // on the record owner in their original order; this job uses no FP context.
  for(const auto &x:p->surfaceMaterials) {
    const auto &m=x.material;
    if(x.diagnosticOmitted) {
      if(!filtered || x.image || x.imageRevision.Valid() || m.stages ||
         m.selectedStages || m.staticWorldAnchor || m.sky || x.sky)return false;
      continue;
    }
    if(m.sky || x.sky || !x.image || !x.imageRevision.Valid() ||
       !(x.imageRevision==x.image->revision) || m.conditionRegister>=m.registers.size())return false;
    for(auto c:m.colorRegisters)if(c>=m.registers.size())return false;
  }
  for(const auto &x:p->opaqueSurfaces) {
    if((x.normal ? !x.normalRevision.Valid() || !(x.normalRevision==x.normal->revision) :
                  x.normalRevision.identity || x.normalRevision.revision) ||
       (x.specular ? !x.specularRevision.Valid() || !(x.specularRevision==x.specular->revision) :
                    x.specularRevision.identity || x.specularRevision.revision) ||
       (x.emission && (!x.emissionRevision.Valid() || !(x.emissionRevision==x.emission->revision))) ||
       (x.coverage && (!x.coverageRevision.Valid() || !(x.coverageRevision==x.coverage->revision))))return false;
  }
  return true;
}
static bool StaticPreparationMatchesImpl(const OwnedNativeRoot &root,
                              const PreparedStaticWorld &prepared,bool geometryOnly,
                              bool selectionIndependent=false,const char **difference=nullptr,
                              uint32_t *differentSurface=nullptr,bool ignoreCurrentUvs=false,bool ignoreRgbaTint=false,
                              const OwnedAreaPreparationReceipt *area=nullptr) {
  auto fail=[&](const char *why,uint32_t surface=gpu::Absent) {
    if(difference)*difference=why;
    if(differentSurface)*differentSurface=surface;
    return false;
  };
  if (root.snapshot.stamp.world != prepared.stamp.world ||
      root.snapshot.stamp.config != prepared.stamp.config ||
      root.snapshot.stamp.history != prepared.stamp.history ||
      root.products.size() != prepared.members.size() ||
      root.snapshot.instances.size() != prepared.members.size())
    return fail("root_or_membership");
  auto sameImage = [](const std::shared_ptr<const native_frontend::Image> &a,
                      const std::shared_ptr<const native_frontend::Image> &b) {
    if (!a || !b || !a->revision.Valid() || !(a->revision == b->revision))
      return false;
    if (a == b)
      return true;
    return a->width == b->width && a->height == b->height &&
           a->filter == b->filter && a->address == b->address &&
           a->sampler.minLinear == b->sampler.minLinear &&
           a->sampler.magLinear == b->sampler.magLinear &&
           a->sampler.mipLinear == b->sampler.mipLinear &&
           a->sampler.repeat == b->sampler.repeat &&
           a->sampler.anisotropy == b->sampler.anisotropy &&
           a->rgba == b->rgba && a->packed == b->packed &&
           a->packedFormat == b->packedFormat && a->encoding == b->encoding &&
           a->usage == b->usage && a->mips.size() == b->mips.size() &&
           (a->mips.empty() ||
            std::memcmp(a->mips.data(), b->mips.data(),
                        a->mips.size() * sizeof(native_frontend::Image::Mip)) ==
                0);
  };
  for (size_t i = 0; i < root.products.size(); ++i) {
    if (!root.products[i] || !prepared.members[i].certificate)
      return fail("missing_product");
    const auto &p = *root.products[i], &q = *prepared.members[i].certificate;
    const auto &instance = root.snapshot.instances[i];
    if (!(p.instance.handle == instance.handle) ||
        !(p.instance.source == instance.source) ||
        !(instance.handle == prepared.members[i].instance.handle) ||
        !(instance.source == q.instance.source) ||
        p.nativeStaticArea != q.nativeStaticArea ||
        p.completedEmptyStaticArea != q.completedEmptyStaticArea ||
        instance.completedEmptyStaticArea != p.completedEmptyStaticArea)
      return fail("identity_or_source_category");
    if(std::memcmp(&instance.transform,&p.instance.transform,48) ||
       ((!prepared.objectLocalRigid || p.nativeStaticArea) &&
        std::memcmp(&instance.transform,&q.instance.transform,48)))
      return fail("transform_receipt");
    if (prepared.objectLocalRigid && !p.nativeStaticArea) {
      const auto &t = instance.transform;
      const float *rows[] = {t.row0, t.row1, t.row2};
      for (unsigned a = 0; a < 3; ++a) {
        if (!std::isfinite(rows[a][3]))
          return fail("nonfinite_transform");
        for (unsigned c = 0; c < 3; ++c) {
          float dot = 0;
          for (unsigned k = 0; k < 3; ++k)
            dot += rows[a][k] * rows[c][k];
          if (!std::isfinite(dot) ||
              std::abs(dot - (a == c ? 1.f : 0.f)) >= 1e-4f)
            return fail("nonrigid_transform");
        }
      }
      const float det =
          t.row0[0] * (t.row1[1] * t.row2[2] - t.row1[2] * t.row2[1]) -
          t.row0[1] * (t.row1[0] * t.row2[2] - t.row1[2] * t.row2[0]) +
          t.row0[2] * (t.row1[0] * t.row2[1] - t.row1[1] * t.row2[0]);
      if (!(det > 0))
        return fail("reflected_transform");
    }
    const auto &a = p.GeometryData(), &b = q.GeometryData();
    if (&a != &b &&
        (a.skinJointCount!=b.skinJointCount || a.skinInfluences.size()!=b.skinInfluences.size() ||
         (!a.skinInfluences.empty() && std::memcmp(a.skinInfluences.data(),b.skinInfluences.data(),a.skinInfluences.size()*sizeof(native_frontend::Geometry::SkinInfluence))) ||
         a.indices != b.indices || a.vertices.size() != b.vertices.size() ||
         a.surfaces.size() != b.surfaces.size() ||
         (!a.vertices.empty() &&
          std::memcmp(a.vertices.data(), b.vertices.data(),
                      a.vertices.size() * sizeof(native_frontend::Vertex))) ||
         (!a.surfaces.empty() &&
          std::memcmp(a.surfaces.data(), b.surfaces.data(),
                      a.surfaces.size() *
                          sizeof(native_frontend::Geometry::SurfaceRange)))))
      return fail("bind_geometry");
    if (p.surfaceMaterials.size() != q.surfaceMaterials.size() ||
        (selectionIndependent ? p.surfaceMaterials.size()!=a.surfaces.size() :
         p.opaqueSurfaces.size() != q.opaqueSurfaces.size()))
      return fail("surface_binding_extent");
    // Geometry may be shared across UV changes. Current frame certificates
    // still compare exact matrices before versioned delivery is recorded.
    auto sameNormalUv=[geometryOnly,ignoreCurrentUvs](const auto &now,const auto &before) {
      for(const auto &x:now) {
        // A lookup has no bearing on geometry-only checks or identity UVs.
        // Preserve the original first-match behavior whenever a current
        // non-identity matrix actually needs the matching prior surface.
        auto y=before.end();
        if(!geometryOnly && !ignoreCurrentUvs && (x.hasNormalUv || x.hasPrimaryUv))
          y=std::find_if(before.begin(),before.end(),[&](const auto &v){return v.ordinal==x.ordinal;});
        const std::array<float,6> identity{1,0,0,0,1,0};
        if(x.hasNormalUv) {
          if(!std::all_of(x.normalUvMatrix.begin(),x.normalUvMatrix.end(),[](float f){return std::isfinite(f);}) ||
             (!geometryOnly && !ignoreCurrentUvs && (y==before.end() || !y->hasNormalUv || std::memcmp(x.normalUvMatrix.data(),y->normalUvMatrix.data(),6*sizeof(float)))))return false;
        } else if(x.normalUvMatrix!=identity)return false;
        if(x.hasPrimaryUv) {
          if(!std::all_of(x.primaryUvMatrix.begin(),x.primaryUvMatrix.end(),[](float f){return std::isfinite(f);}))return false;
          // Writable attribute/deformation versions own current coordinates;
          // source reuse must not freeze an earlier material winner/matrix.
          if(!geometryOnly && !ignoreCurrentUvs &&
             (y==before.end() || !y->hasPrimaryUv ||
              std::memcmp(x.primaryUvMatrix.data(),y->primaryUvMatrix.data(),6*sizeof(float))))return false;
        } else if(x.primaryUvMatrix!=identity)return false;
      }
      return true;
    };
    if(prepared.HasCurrentUvWitness()) {
      const auto rows=PreparedCurrentUvFactory::Rows(prepared,i);
      if(!rows.valid || !sameNormalUv(p.opaqueSurfaces,rows) || !sameNormalUv(rows,p.opaqueSurfaces))return fail("static_normal_uv");
    } else if(!sameNormalUv(p.opaqueSurfaces,q.opaqueSurfaces) || !sameNormalUv(q.opaqueSurfaces,p.opaqueSurfaces))return fail("static_normal_uv");
    if(geometryOnly) {
      if(selectionIndependent) {
        // Only the explicit filtered MD5 route can alter selected membership.
        // Full immutable bind geometry remains checked above. No unsupported
        // surface may carry a hidden shading payload into current publication.
        auto validOmission=[](const native_frontend::SurfaceMaterial &v) {
          const auto &m=v.material;
          return !v.image && !v.imageRevision.identity && !v.imageRevision.revision &&
            !v.sky && !m.sky && !m.stages && !m.selectedStages && !m.staticWorldAnchor;
        };
        for(size_t s=0;s<p.surfaceMaterials.size();++s) {
          const auto &x=p.surfaceMaterials[s],&y=q.surfaceMaterials[s];
          if(x.ordinal!=s || y.ordinal!=s)return fail("surface_ordinal",uint32_t(s));
          if((x.diagnosticOmitted || y.diagnosticOmitted) &&
             (!root.filteredStaticDiagnostic || (x.diagnosticOmitted && !validOmission(x)) ||
              (y.diagnosticOmitted && !validOmission(y))))
            return fail("invalid_omitted_payload",uint32_t(s));
        }
        for(size_t s=0;s<p.opaqueSurfaces.size();++s) {
          const auto ordinal=p.opaqueSurfaces[s].ordinal;
          if(ordinal>=p.surfaceMaterials.size() || p.surfaceMaterials[ordinal].diagnosticOmitted)
            return fail("invalid_auxiliary_surface",ordinal);
          for(size_t before=0;before<s;++before)
            if(p.opaqueSurfaces[before].ordinal==ordinal)return fail("duplicate_auxiliary_surface",ordinal);
        }
        continue;
      }
      for(size_t s=0;s<p.surfaceMaterials.size();++s) {
        const auto &x=p.surfaceMaterials[s],&y=q.surfaceMaterials[s];
        const auto &m=x.material,&n=y.material;
        if(x.ordinal!=y.ordinal || x.diagnosticOmitted!=y.diagnosticOmitted)
          return fail("surface_selection",uint32_t(s));
        if(x.diagnosticOmitted && (!root.filteredStaticDiagnostic || x.image || y.image ||
            x.imageRevision.Valid() || y.imageRevision.Valid() || m.stages || n.stages ||
            m.selectedStages || n.selectedStages || m.staticWorldAnchor || n.staticWorldAnchor ||
            m.sky || n.sky || x.sky || y.sky))return fail("invalid_omitted_payload",uint32_t(s));
      }
      continue;
    }
    const bool areaStructure=area && area->Covers(root,prepared,i);
    if (prepared.preEncodedMaterials) {
      for (size_t s = 0; s < p.surfaceMaterials.size(); ++s) {
        const auto &x = p.surfaceMaterials[s], &y = q.surfaceMaterials[s];
        if (x.ordinal != y.ordinal || x.diagnosticOmitted != y.diagnosticOmitted ||
            x.preResolvedMaterial != y.preResolvedMaterial ||
            x.material.sky != y.material.sky || x.material.declaration != y.material.declaration)
          return false;
      }
      for (size_t s = 0; s < p.opaqueSurfaces.size(); ++s) {
        const auto &now = p.opaqueSurfaces[s], &before = q.opaqueSurfaces[s];
        if (now.ordinal != before.ordinal || now.frontCutout != before.frontCutout ||
            now.noEmitterShadow != before.noEmitterShadow || now.cutoutShadow != before.cutoutShadow ||
            !(now.emissionRevision == before.emissionRevision) ||
            now.emissionStage != before.emissionStage ||
            now.emissionEnabled != before.emissionEnabled ||
            now.emissionLightCandidate != before.emissionLightCandidate)
          return false;
      }
      continue;
    }
    for (size_t s = 0; s < p.surfaceMaterials.size(); ++s) {
      const auto &x = p.surfaceMaterials[s], &y = q.surfaceMaterials[s];
      const auto &m = x.material, &n = y.material;
      if (x.diagnosticOmitted || y.diagnosticOmitted) {
        if(areaStructure)continue;
        if (!root.filteredStaticDiagnostic || x.ordinal != y.ordinal ||
            x.diagnosticOmitted != y.diagnosticOmitted || x.image || y.image ||
            x.imageRevision.Valid() || y.imageRevision.Valid() || m.stages ||
            n.stages || m.selectedStages || n.selectedStages || m.staticWorldAnchor || n.staticWorldAnchor || m.sky || n.sky || x.sky || y.sky)
          return false;
        continue;
      }
      if(m.sky || n.sky) {
        // Current sky energy/cube/matrix is a separate certified publication;
        // none of it changes immutable geometry or the terminal material kind.
        if(!m.sky || !n.sky || !x.sky || !y.sky || !x.sky->image || !y.sky->image ||
           !x.sky->image->gpu || x.image || y.image ||
           x.imageRevision.Valid() || y.imageRevision.Valid() || x.ordinal!=y.ordinal ||
           m.declaration!=n.declaration || x.sky->stage!=y.sky->stage ||
           m.stages!=n.stages || m.SelectedStageCount()!=n.SelectedStageCount())return false;
        continue;
      }
      if(x.sky || y.sky)return false;
      if ((!areaStructure && (x.ordinal != y.ordinal || !(x.imageRevision == y.imageRevision) ||
          !x.image || !(x.imageRevision == x.image->revision) ||
          !sameImage(x.image, y.image) || m.stages != n.stages ||
          m.SelectedStageCount() != n.SelectedStageCount() ||
          m.staticWorldAnchor != n.staticWorldAnchor ||
          m.diffuseStage != n.diffuseStage || m.declaration != n.declaration ||
          m.conditionRegister >= m.registers.size() ||
          n.conditionRegister >= n.registers.size())) ||
          m.registers[m.conditionRegister] != n.registers[n.conditionRegister])
        return false;
      const bool rgbaTint=ignoreRgbaTint && !p.nativeStaticArea && !a.skinJointCount &&
        !m.staticWorldAnchor && !n.staticWorldAnchor && x.image->packed.empty() &&
        x.image->encoding==native_frontend::Image::Encoding::Rgba &&
        std::none_of(p.opaqueSurfaces.begin(),p.opaqueSurfaces.end(),[&](const auto &o){return o.ordinal==s;});
      for (unsigned c = 0; c < 4; ++c)
        if ((!areaStructure && (m.colorRegisters[c] >= m.registers.size() ||
            n.colorRegisters[c] >= n.registers.size())) ||
            ((!rgbaTint || c==3) && (prepared.rgbaColorVersions && x.image->packed.empty() ?
            Word(m.registers[m.colorRegisters[c]])!=Word(n.registers[n.colorRegisters[c]]) :
            m.registers[m.colorRegisters[c]]!=n.registers[n.colorRegisters[c]])))
          return false;
    }
    for (size_t s = 0; s < p.opaqueSurfaces.size(); ++s) {
      const auto &now = p.opaqueSurfaces[s], &before = q.opaqueSurfaces[s];
      if(areaStructure) {
        if(now.alphaCutoff!=before.alphaCutoff)return false;
        continue;
      }
      if (now.ordinal != before.ordinal ||
          !(now.normalRevision == before.normalRevision) ||
          !(now.specularRevision == before.specularRevision) ||
          bool(now.normal)!=bool(before.normal) || bool(now.specular)!=bool(before.specular) ||
          (now.normal ? !(now.normalRevision == now.normal->revision) : now.normalRevision.identity || now.normalRevision.revision) ||
          (now.specular ? !(now.specularRevision == now.specular->revision) : now.specularRevision.identity || now.specularRevision.revision) ||
          (now.normal && !sameImage(now.normal, before.normal)) ||
          (now.specular && !sameImage(now.specular, before.specular)) ||
          !(now.emissionRevision==before.emissionRevision) || now.emissionStage!=before.emissionStage ||
          now.emissionLightCandidate!=before.emissionLightCandidate || now.implicitSpecular!=before.implicitSpecular ||
          bool(now.emission)!=bool(before.emission) ||
          (now.emission && (!(now.emissionRevision==now.emission->revision) || !sameImage(now.emission,before.emission))) ||
          !(now.coverageRevision==before.coverageRevision) || now.alphaCutoff!=before.alphaCutoff ||
          bool(now.coverage)!=bool(before.coverage) ||
          (now.coverage && (!(now.coverageRevision==now.coverage->revision) || !sameImage(now.coverage,before.coverage))))
        return false;
    }
  }
  return true;
}
namespace {
uint64_t RgbaImageBytes(const native_frontend::Image &i) {
  return sizeof(i)+uint64_t(i.rgba.capacity())+i.packed.capacity()+uint64_t(i.mips.capacity())*sizeof(i.mips[0])+
    i.program.capacity()+i.binaryName.capacity()+i.resolvedBinaryPath.capacity();
}
template<class T> bool RgbaRowsEqual(const std::vector<T> &a,const std::vector<T> &b) {
  return a.size()==b.size() && (a.empty() || !std::memcmp(a.data(),b.data(),a.size()*sizeof(T)));
}
bool RgbaGeometryEqual(const native_frontend::Geometry &a,const native_frontend::Geometry &b) {
  return &a==&b || (a.skinJointCount==b.skinJointCount && a.indices==b.indices &&
    RgbaRowsEqual(a.vertices,b.vertices) && RgbaRowsEqual(a.surfaces,b.surfaces) &&
    RgbaRowsEqual(a.skinInfluences,b.skinInfluences) && a.completedDrawVertexBytes==b.completedDrawVertexBytes);
}
bool RgbaEmptyGeometry(const native_frontend::Geometry &g) {
  return !g.skinJointCount && g.vertices.empty() && g.indices.empty() && g.surfaces.empty() &&
    g.skinInfluences.empty() && g.completedDrawVertexBytes.empty();
}
}
bool PreparedRgbaMaterialFactory::Matches(const OwnedNativeRoot &root,const PreparedStaticWorld &p,const PreparedRgbaMaterialVersion *v) {
  if(!v) {
    v=p.RgbaMaterialReceipt();
    if(!v || p.rgbaMaterials.get()!=(v->payload?v:nullptr))return false;
  }
  if(!v || !v->witness_ || root.emission.Enabled() || root.sky.Enabled())return false;
  const auto &w=*v->witness_;
  if(w.owners.size()!=root.products.size() || !RgbaRowsEqual(w.draws,p.draws) || !RgbaRowsEqual(w.instances,p.instances) ||
     !RgbaRowsEqual(w.geometries,p.geometries) || !RgbaRowsEqual(w.routes,p.routes) || !RgbaRowsEqual(w.alpha,p.alpha) ||
     w.sourceDraws!=p.sourceDraws || std::memcmp(&w.compact,&p.compact,sizeof(p.compact)) ||
     std::memcmp(&w.counts,&p.geometryCounts,sizeof(p.geometryCounts)))return false;
  for(size_t i=0;i<w.owners.size();++i) {
    if(!root.products[i])return false;const auto &a=*root.products[i];const auto &b=w.owners[i];
    if(!(a.instance.handle==b.handle) || !(a.instance.source==b.source) || a.nativeStaticArea!=b.area ||
       a.completedEmptyStaticArea!=b.empty || a.surfaceMaterials.size()!=b.surfaces.size() || !a.opaqueSurfaces.empty() || a.skinPose)return false;
    if(b.empty) {
      if(b.geometry || !RgbaEmptyGeometry(a.GeometryData()))return false;
    } else {
      // Public Products and membership certificates can be replaced together.
      // Their agreement is not a receipt for the fixed GPU bind source.
      if(!a.geometryRevision || !b.geometry || !a.geometryRevision->HasNativeValidation() ||
         !(a.geometryRevision->Source()==b.source) || !(b.geometry->Source()==b.source))return false;
      if(a.geometryRevision!=b.geometry && !RgbaGeometryEqual(a.GeometryData(),b.geometry->Data()))return false;
    }
    for(size_t j=0;j<b.surfaces.size();++j) {
      const auto &x=a.surfaceMaterials[j];const auto &y=b.surfaces[j];const auto &m=x.material;
      if(x.ordinal!=y.ordinal || x.diagnosticOmitted!=y.omitted || m.stages!=y.stages || m.diffuseStage!=y.diffuse ||
         m.SelectedStageCount()!=y.selected || m.staticWorldAnchor!=y.anchor || m.sky!=y.sky || m.declaration.Value()!=y.declaration || x.sky)return false;
      if(y.omitted){if(x.image || x.imageRevision.Valid())return false;continue;}
      if(!x.image || !(x.imageRevision==x.image->revision) || !SameResidentImage(x.image,y.image) ||
         m.conditionRegister>=m.registers.size() || Word(m.registers[m.conditionRegister])!=y.condition)return false;
      for(unsigned c=0;c<4;++c)if(m.colorRegisters[c]>=m.registers.size() || Word(m.registers[m.colorRegisters[c]])!=y.color[c])return false;
    }
  }
  return true;
}
bool PreparedRgbaMaterialFactory::SourcesMatch(const PreparedStaticWorld &p,const PreparedStaticWorld *base,
    const std::vector<std::shared_ptr<const RigidSourceBatch>> &before,
    const std::vector<std::shared_ptr<const RigidSourceBatch>> *additional) {
  const auto &v=p.RgbaMaterialReceipt();if(!v || !v->witness_)return false;
  const auto &w=*v->witness_;const size_t extra=additional?additional->size():0;
  if(w.sourceBase!=base || extra>SIZE_MAX-before.size() || w.sourceBatches.size()!=before.size()+extra)return false;
  for(size_t i=0;i<before.size();++i)if(w.sourceBatches[i]!=before[i])return false;
  for(size_t i=0;i<extra;++i)if(w.sourceBatches[before.size()+i]!=(*additional)[i])return false;
  return true;
}
bool RgbaMaterialSourcesMatch(const PreparedStaticWorld &p,const PreparedStaticWorld *base,
    const std::vector<std::shared_ptr<const RigidSourceBatch>> &before,
    const std::vector<std::shared_ptr<const RigidSourceBatch>> *additional) {
  return PreparedRgbaMaterialFactory::SourcesMatch(p,base,before,additional);
}
std::shared_ptr<const PreparedRgbaMaterialPayload> PreparedRgbaMaterialFactory::Seal(const OwnedNativeRoot &root,
    const StaticPrepareLimits &limits,const std::shared_ptr<PreparedRgbaMaterialData> &draft,const PreparedRgbaMaterialVersion *previous,uint64_t available) {
  auto &d=*draft;
  Builder b{root,limits};b.Need(d.ownedPayloadBytes<=available,AdmissionCode::CapacityExceeded,"RGBA sealed payload exceeds packing reservation");
  uint64_t bytes=d.ownedPayloadBytes;
  for(size_t i=0;i<d.textures.size();++i) {
    const auto source=d.textures[i].source;std::shared_ptr<const native_frontend::Image> owned;
    for(size_t j=0;j<i && !owned;++j)if(SameResidentImage(source,d.textures[j].source))owned=d.textures[j].source;
    if(!owned && previous && previous->witness_)for(const auto &old:previous->witness_->images)
      if(SameResidentImage(source,old)){owned=old;break;}
    if(!owned) {
      b.Need(source && RgbaImageBytes(*source)<=available-bytes,AdmissionCode::CapacityExceeded,"Private RGBA image snapshot exceeds packing reservation");
      owned=image_lease_audit::MakeSharedOwned<const native_frontend::Image>(image_lease_audit::OwnedTrackingActive()?owned_output::NativeImageCopy(*source):0,*source);
    }
    bool first=true;for(size_t j=0;j<i;++j)if(d.textures[j].source==owned){first=false;break;}
    if(first){const auto n=RgbaImageBytes(*owned);b.Need(n<=available-bytes,AdmissionCode::CapacityExceeded,"Private RGBA image owner exceeds payload capacity");bytes+=n;}
    d.textures[i].source=std::move(owned);
  }
  d.ownedPayloadBytes=bytes;
  if(image_lease_audit::OwnedTrackingActive()) {
    auto owner=image_lease_audit::MakeSharedOwned<PayloadOwner>(0,draft);
    return std::shared_ptr<const PreparedRgbaMaterialPayload>(owner,&owner->payload);
  }
  return std::shared_ptr<const PreparedRgbaMaterialPayload>(new PreparedRgbaMaterialPayload(std::move(d)));
}
std::shared_ptr<const PreparedRgbaMaterialVersion> PreparedRgbaMaterialFactory::Version(const OwnedNativeRoot &root,
    const PreparedStaticWorld &p,std::shared_ptr<const PreparedRgbaMaterialPayload> payload,const StaticPrepareLimits &limits,
    const PreparedRgbaMaterialVersion *previous,const PreparedStaticWorld &catalogue) {
  const auto *sourceBase=catalogue.baseStorage?catalogue.baseStorage.get():&catalogue;
  if(previous && previous->witness_ && previous->witness_->sourceBase==sourceBase &&
     previous->witness_->sourceBatches==catalogue.rigidBatches && previous->payload==payload && Matches(root,p,previous))
    return image_lease_audit::MakeOwnedUnique<const PreparedRgbaMaterialVersion>(
      image_lease_audit::ReserveOwnedBody(container_audit::NativeRequest(sizeof(PreparedRgbaMaterialVersion))),[&] {
        return std::unique_ptr<PreparedRgbaMaterialVersion>(new PreparedRgbaMaterialVersion(root.snapshot.stamp,std::move(payload),previous->witness_,previous->ownedPayloadBytes));
      });
  Builder b{root,limits};b.Charge(sizeof(PreparedRgbaMaterialVersion)+sizeof(PreparedRgbaMaterialWitness),1);
  // Reserve a conservative actual-root witness bound before allocating rows or
  // copying any image. No geometry or native service is consulted here.
  for(const auto &owner:root.products) {
    b.Need(owner && owner->opaqueSurfaces.empty() && !owner->skinPose,AdmissionCode::UnsupportedMaterial,"Current RGBA witness requires the existing flat-bump cohort");
    b.Charge(sizeof(PreparedRgbaMaterialWitness::Owner),1);
    b.Charge(owner->surfaceMaterials.size(),sizeof(PreparedRgbaMaterialWitness::Surface));
    for(const auto &surface:owner->surfaceMaterials){b.Charge(surface.material.declaration.size()+32,1);if(surface.image)b.Charge(RgbaImageBytes(*surface.image),1);}
  }
  b.Charge(p.draws.size(),sizeof(PreparedStaticDraw));b.Charge(p.instances.size(),sizeof(gpu::SceneInstance));
  b.Charge(p.geometries.size(),sizeof(gpu::SceneGeometry));b.Charge(p.routes.size(),sizeof(gpu::CandidateRoute));
  b.Charge(p.alpha.size(),sizeof(gpu::AlphaRoute));b.Charge(p.sourceDraws.size(),sizeof(uint32_t));
  b.Charge(catalogue.rigidBatches.size(),sizeof(std::shared_ptr<const RigidSourceBatch>));
  auto w=image_lease_audit::MakeSharedOwned<PreparedRgbaMaterialWitness>(image_lease_audit::OwnedTrackingActive()?prepare_owned::Witness(root,p,payload.get(),catalogue):0);w->owners.resize(root.products.size());
  w->sourceBase=sourceBase;w->sourceBatches=catalogue.rigidBatches;
  if(payload)for(const auto &t:payload->textures)if(std::find(w->images.begin(),w->images.end(),t.source)==w->images.end())w->images.push_back(t.source);
  // A public catalogue view cannot certify its own altered resident recipes.
  // Resolve prefix rows from the immutable base and flat source packs actually
  // named by this catalogue; only current tail rows use the new encoder output.
  if(&catalogue!=&p) {
    ShadingParts(catalogue,[&](const auto &part,uint32_t,uint32_t) {
      const auto &source=part.RgbaMaterialReceipt();
      b.Need(source && source->witness_ && source->witness_->sourceBase==&part && source->witness_->sourceBatches.empty(),
          AdmissionCode::InvalidIdentity,"RGBA fixed material part is not its original factory-sealed source owner");
    });
    for(const auto &draw:p.draws)if(draw.rigid && draw.indexCount && draw.material<catalogue.geometryCounts.responseCount) {
      b.Need(draw.parent<root.products.size(),AdmissionCode::InvalidIdentity,"RGBA prefix draw parent is invalid");
      uint32_t resident=gpu::Absent;
      ShadingParts(catalogue,[&](const auto &part,uint32_t,uint32_t) {
        if(resident==gpu::Absent)resident=ResidentMaterial(*root.products[draw.parent],draw.surface,part,&catalogue);
      });
      b.Need(resident==draw.material,AdmissionCode::SourceRevisionUnready,"Current RGBA prefix recipe is absent from the fixed source packs");
    }
    for(size_t parent=0;parent<root.products.size();++parent)if(root.products[parent]->nativeStaticArea) {
      OwnedNativeRoot one;one.filteredStaticDiagnostic=root.filteredStaticDiagnostic;one.snapshot.stamp=root.snapshot.stamp;
      one.snapshot.instances.push_back(root.snapshot.instances[parent]);one.products.push_back(root.products[parent]);
      bool found=false;
      ShadingParts(catalogue,[&](const auto &part,uint32_t,uint32_t) {
        for(const auto &member:part.members)if(!found && member.certificate && member.certificate->nativeStaticArea &&
            member.instance.handle==one.snapshot.instances[0].handle) {
          PreparedStaticWorld certificate;certificate.stamp=part.stamp;certificate.objectLocalRigid=true;certificate.rgbaColorVersions=true;
          certificate.members.push_back(member);certificate.members[0].instance=one.snapshot.instances[0];
          found=StaticPreparationMatchesImpl(one,certificate,false,false,nullptr,nullptr,true);
        }
      });
      b.Need(found,AdmissionCode::SourceRevisionUnready,"Current RGBA area recipe differs from the fixed source packs");
    }
  }
  for(size_t i=0;i<root.products.size();++i) {
    const auto &a=*root.products[i];auto &owner=w->owners[i];owner.handle=a.instance.handle;owner.source=a.instance.source;
    owner.area=a.nativeStaticArea;owner.empty=a.completedEmptyStaticArea;owner.surfaces.resize(a.surfaceMaterials.size());
    if(owner.empty) {
      b.Need(RgbaEmptyGeometry(a.GeometryData()),AdmissionCode::InvalidIdentity,"Completed-empty RGBA owner contains geometry");
    } else {
      b.Need(a.geometryRevision && a.geometryRevision->HasNativeValidation() && a.geometryRevision->Source()==a.instance.source,
          AdmissionCode::UnsupportedGeometry,"Current RGBA colors require an immutable native-validated geometry receipt");
      std::shared_ptr<const native_frontend::GeometryRevision> fixed;
      // Bind against the actual immutable fixed source catalogue, rather than
      // the public membership certificate whose source could be forged too.
      ShadingParts(catalogue,[&](const auto &part,uint32_t,uint32_t) {
      for(const auto &source:part.members)if(!fixed && source.certificate && source.instance.source==a.instance.source &&
          source.certificate->nativeStaticArea==a.nativeStaticArea &&
          (!a.nativeStaticArea || source.instance.handle==a.instance.handle)) {
        const auto &candidate=source.certificate->geometryRevision;
        if(candidate && candidate->HasNativeValidation() && candidate->Source()==a.instance.source &&
           RgbaGeometryEqual(a.GeometryData(),candidate->Data())){fixed=candidate;break;}
      }});
      b.Need(bool(fixed),AdmissionCode::SourceRevisionUnready,"Current RGBA geometry differs from its fixed source catalogue");
      owner.geometry=a.geometryRevision; // A legitimate equal-valued reseed may have a new receipt owner.
    }
    for(size_t j=0;j<a.surfaceMaterials.size();++j) {
      const auto &x=a.surfaceMaterials[j];const auto &m=x.material;auto &y=owner.surfaces[j];
      y.ordinal=x.ordinal;y.omitted=x.diagnosticOmitted;y.stages=m.stages;y.diffuse=m.diffuseStage;y.selected=m.SelectedStageCount();
      y.anchor=m.staticWorldAnchor;y.sky=m.sky;y.declaration.assign(m.declaration.data(),m.declaration.size());
      if(y.omitted)continue;
      b.Need(x.image && m.conditionRegister<m.registers.size(),AdmissionCode::InvalidEvaluation,"RGBA witness lacks current image/condition");
      y.condition=Word(m.registers[m.conditionRegister]);
      for(unsigned c=0;c<4;++c){b.Need(m.colorRegisters[c]<m.registers.size(),AdmissionCode::InvalidEvaluation,"RGBA witness color register invalid");y.color[c]=Word(m.registers[m.colorRegisters[c]]);}
      for(const auto &image:w->images)if(SameResidentImage(x.image,image)){y.image=image;break;}
      if(!y.image && previous && previous->witness_)for(const auto &image:previous->witness_->images)
        if(SameResidentImage(x.image,image)){y.image=image;break;}
      if(!y.image)y.image=image_lease_audit::MakeSharedOwned<const native_frontend::Image>(image_lease_audit::OwnedTrackingActive()?owned_output::NativeImageCopy(*x.image):0,*x.image);
      if(std::find(w->images.begin(),w->images.end(),y.image)==w->images.end())w->images.push_back(y.image);
    }
  }
  w->draws=p.draws;w->instances=p.instances;w->geometries=p.geometries;w->routes=p.routes;w->alpha=p.alpha;w->sourceDraws=p.sourceDraws;
  w->compact=p.compact;w->counts=p.geometryCounts;
  uint64_t bytes=sizeof(*w);auto add=[&](const auto &v){const uint64_t n=uint64_t(v.capacity())*sizeof(v[0]);b.Need(n<=UINT64_MAX-bytes,AdmissionCode::ByteOverflow,"RGBA witness byte extent overflow");bytes+=n;};
  add(w->owners);add(w->images);add(w->draws);add(w->instances);add(w->geometries);add(w->routes);add(w->alpha);add(w->sourceDraws);add(w->sourceBatches);
  for(const auto &owner:w->owners){add(owner.surfaces);for(const auto &surface:owner.surfaces){b.Need(surface.declaration.capacity()<=UINT64_MAX-bytes,AdmissionCode::ByteOverflow,"RGBA witness declaration overflow");bytes+=surface.declaration.capacity();}}
  for(const auto &image:w->images) {
    const bool inPayload=payload && std::any_of(payload->textures.begin(),payload->textures.end(),[&](const auto &t){return t.source==image;});
    if(!inPayload){const auto n=RgbaImageBytes(*image);b.Need(n<=UINT64_MAX-bytes,AdmissionCode::ByteOverflow,"RGBA witness image overflow");bytes+=n;}
  }
  b.Need(bytes<=limits.payloadBytes && sizeof(PreparedRgbaMaterialVersion)<=limits.payloadBytes-bytes,
         AdmissionCode::CapacityExceeded,"Private current RGBA binding witness exceeds capacity");
  w->ownedBytes=bytes;
  return image_lease_audit::MakeOwnedUnique<const PreparedRgbaMaterialVersion>(
    image_lease_audit::ReserveOwnedBody(container_audit::NativeRequest(sizeof(PreparedRgbaMaterialVersion))),[&] {
      return std::unique_ptr<PreparedRgbaMaterialVersion>(new PreparedRgbaMaterialVersion(root.snapshot.stamp,std::move(payload),std::move(w),sizeof(PreparedRgbaMaterialVersion)+bytes));
    });
}
bool StaticPreparationMatchesWithOwnedArea(const OwnedNativeRoot &root,const PreparedStaticWorld &prepared,
                              const OwnedAreaPreparationReceipt *area) {
  const auto &receipt=prepared.RgbaMaterialReceipt();
  if(prepared.rgbaMaterials && !receipt)return false;
  if(receipt) {
    const auto &v=*receipt;const auto &p=v.payload;
    if(!PreparedRgbaMaterialFactory::Matches(root,prepared) || !(prepared.stamp==root.snapshot.stamp) || !(v.stamp==root.snapshot.stamp))return false;
    if(p && (!prepared.catalogue || p->catalogue!=prepared.catalogue ||
       p->fixedMaterialCount!=prepared.catalogue->geometryCounts.responseCount ||
       prepared.geometryCounts.responseCount!=uint64_t(p->fixedMaterialCount)+p->responses.size()/28 ||
       prepared.geometryCounts.coverageCount!=prepared.geometryCounts.responseCount ||
       p->responses.size()%28 || p->coverage.size()!=p->responses.size()/28*12 ||
       p->skyMaterialFlags.size()!=p->responses.size()/28))return false;
  }
  return StaticPreparationMatchesImpl(root,prepared,false,false,nullptr,nullptr,false,false,area);
}
bool StaticPreparationMatches(const OwnedNativeRoot &root,const PreparedStaticWorld &prepared) {
  return StaticPreparationMatchesWithOwnedArea(root,prepared,nullptr);
}
bool StaticPreparationGeometryMatches(const OwnedNativeRoot &root,const PreparedStaticWorld &prepared) {
  return StaticPreparationMatchesImpl(root,prepared,true);
}
gpu::CompactPool RigidArenaPool(const RigidArenaLimits &caps,uint32_t extent,bool includeNormalUv) {
  gpu::CompactPool pool{};pool.extent=extent;pool.bytes=0;pool.flags=1;
  uint64_t offset=0;
  for(uint32_t a=0;a<gpu::AttributeCount;++a) {
    if(a==gpu::PreviousPosition || a==gpu::Color || (a==gpu::NormalUv && !includeNormalUv)) {
      pool.streams[a]={gpu::Absent,gpu::Strides[a],0};continue;
    }
    offset=(offset+15)&~15ull;
    if(offset>UINT32_MAX || uint64_t(caps.vertices)*gpu::Strides[a]>UINT32_MAX-offset)
      throw std::overflow_error("Rigid arena stream byte offsets exceed GPU addressing");
    pool.streams[a]={uint32_t(offset),gpu::Strides[a],extent};
    offset+=uint64_t(caps.vertices)*gpu::Strides[a];
  }
  offset=(offset+15)&~15ull;
  if(offset>UINT32_MAX) throw std::overflow_error("Rigid arena byte extent overflow");
  pool.bytes=uint32_t(offset);return pool;
}
AdmissionError CheckRigidArena(const RootStamp &stamp,const RigidArenaLimits &caps,
                               uint64_t vertices,uint64_t indices,uint64_t sources,bool includeNormalUv) {
  auto fail=[&](AdmissionCode code,uint64_t n,uint64_t limit,const char *why) {
    return AdmissionError{code,stamp,{},n,limit,why,
      "Supply explicit rigid GPU arena capacities; full/unready rejects the current root without growth or eviction"};
  };
  if(!caps.vertices || !caps.indices || !caps.sources || !caps.bytes)
    return fail(AdmissionCode::CapacityUnconfigured,0,0,"Rigid GPU arena capacities are not configured");
  if(vertices>caps.vertices)return fail(AdmissionCode::CapacityExceeded,vertices,caps.vertices,"Rigid GPU vertex arena is full");
  if(indices>caps.indices)return fail(AdmissionCode::CapacityExceeded,indices,caps.indices,"Rigid GPU index arena is full");
  if(sources>caps.sources)return fail(AdmissionCode::CapacityExceeded,sources,caps.sources,"Rigid GPU source arena is full");
  try {
    const auto p=RigidArenaPool(caps,uint32_t(vertices),includeNormalUv);
    const uint64_t required=p.bytes+uint64_t(caps.vertices)*48+uint64_t(caps.indices)*4;
    if(required>caps.bytes)return fail(AdmissionCode::CapacityExceeded,required,caps.bytes,"Rigid GPU arena reservation exceeds its explicit byte scope");
  } catch(const std::overflow_error &) {
    return fail(AdmissionCode::ByteOverflow,vertices,caps.vertices,"Rigid GPU arena address extent overflow");
  }
  return {};
}
bool StaticPreparationUvVariantMatches(const OwnedNativeRoot &root,const PreparedStaticWorld &previous) {
  return StaticPreparationMatchesImpl(root,previous,false,false,nullptr,nullptr,true);
}
static AdmissionError PrepareStaticUvVariantImpl(const OwnedNativeRoot &root,std::shared_ptr<const PreparedStaticWorld> previous,
    const StaticPrepareLimits &limits,std::shared_ptr<PreparedStaticWorld> &out,bool numeric) {
  out.reset();
  auto fail=[&](AdmissionCode code,const char *why){return AdmissionError{code,root.snapshot.stamp,{},0,limits.payloadBytes,why,"Provide complete current source/response membership and explicit UV preparation capacity"};};
  if(previous && previous->RgbaMaterialReceipt() && limits.rgbaMaterialVersions<3)return fail(AdmissionCode::CapacityUnconfigured,"Current RGBA UV variants require at least three explicit versions");
  if(!previous || !previous->objectLocalRigid || !StaticPreparationUvVariantMatches(root,*previous))return fail(AdmissionCode::SourceRevisionUnready,"Current UV variant changes source membership or response recipe");
  const uint64_t bytes=sizeof(PreparedStaticWorld)+previous->members.size()*sizeof(PreparedStaticMember)+
    previous->draws.size()*(sizeof(PreparedStaticDraw)+sizeof(uint32_t))+previous->instances.size()*sizeof(gpu::SceneInstance)+
    previous->geometries.size()*sizeof(gpu::SceneGeometry)+previous->routes.size()*sizeof(gpu::CandidateRoute)+previous->alpha.size()*sizeof(gpu::AlphaRoute);
  const bool sourceBound=PreparedCurrentUvFactory::SourceBound(*previous);
  if(bytes>limits.payloadBytes || (!sourceBound && root.ownedPayloadBytes>limits.payloadBytes-bytes))return fail(AdmissionCode::CapacityExceeded,"Current UV metadata capacity exceeded");
  try {
    auto v=image_lease_audit::MakeSharedOwned<PreparedStaticWorld>(image_lease_audit::OwnedTrackingActive()?prepare_owned::CopyTables(*previous,sourceBound?&root:nullptr):0);
    v->certificatePreparation=previous->certificatePreparation;
    v->catalogue=previous->catalogue?previous->catalogue:previous;v->objectLocalRigid=true;v->rgbaColorVersions=previous->rgbaColorVersions;v->rigidCount=previous->rigidCount;
    v->stamp=root.snapshot.stamp;v->geometryCounts=previous->geometryCounts;v->compact=previous->compact;
    v->members=previous->members;v->draws=previous->draws;v->instances=previous->instances;v->geometries=previous->geometries;
    v->routes=previous->routes;v->alpha=previous->alpha;v->sourceDraws=previous->sourceDraws;
    if(v->sourceDraws.empty()){v->sourceDraws.resize(v->draws.size());for(uint32_t i=0;i<v->sourceDraws.size();++i)v->sourceDraws[i]=i;}
    for(size_t i=0;i<v->members.size();++i){v->members[i].instance=root.products[i]->instance;if(!sourceBound)v->members[i].certificate=root.products[i];}
    if(!sourceBound){v->certificatePreparation.originalCurrent=uint32_t(v->members.size());v->certificatePreparation.detached=0;v->certificatePreparation.sourceWitness=0;}
    v->ownedPayloadBytes=bytes+(sourceBound?0:root.ownedPayloadBytes);
    if(sourceBound)if(auto error=PreparedCurrentUvFactory::Seal(root,limits,*v,previous.get()))return error;
    if(previous->RgbaMaterialReceipt()) {
      if(!PreparedRgbaMaterialFactory::Matches(root,*previous))return fail(AdmissionCode::InvalidIdentity,"Current RGBA recipe differs from its private binding witness");
      auto current=PreparedRgbaMaterialFactory::Version(root,*v,previous->RgbaMaterialReceipt()->payload,limits,
          previous->RgbaMaterialReceipt(),*v->catalogue);
      const uint64_t extra=current->ownedPayloadBytes+(current->payload?current->payload->ownedPayloadBytes:0);
      if(extra>limits.payloadBytes-v->ownedPayloadBytes)return fail(AdmissionCode::CapacityExceeded,"Current RGBA wrapper exceeds preparation capacity");
      v->ownedPayloadBytes+=extra;PreparedRgbaMaterialFactory::Attach(*v,std::move(current));
    }
    if(numeric)if(auto error=PrepareMaterialUvs(root,limits,*v,previous.get()))return error;
    out=std::move(v);return {};
  } catch(const Failure &e){return e.error;
  } catch(const std::bad_alloc &){return fail(AdmissionCode::AllocationExhausted,"Current UV metadata allocation failed");}
}
AdmissionError PrepareStaticUvVariant(const OwnedNativeRoot &root,std::shared_ptr<const PreparedStaticWorld> previous,
    const StaticPrepareLimits &limits,std::shared_ptr<const PreparedStaticWorld> &out) {
  out.reset();std::shared_ptr<PreparedStaticWorld> result;
  auto error=PrepareStaticUvVariantImpl(root,std::move(previous),limits,result,true);
  if(!error)out=std::move(result);return error;
}
namespace {
uint64_t UvVariantTableBytes(const PreparedStaticWorld &previous) noexcept {
  using owned_output::Sum;using owned_output::Multiply;
  return Sum({sizeof(PreparedStaticWorld),Multiply(previous.members.size(),sizeof(PreparedStaticMember)),
    Multiply(previous.draws.size(),sizeof(PreparedStaticDraw)+sizeof(uint32_t)),Multiply(previous.instances.size(),sizeof(gpu::SceneInstance)),
    Multiply(previous.geometries.size(),sizeof(gpu::SceneGeometry)),Multiply(previous.routes.size(),sizeof(gpu::CandidateRoute)),
    Multiply(previous.alpha.size(),sizeof(gpu::AlphaRoute))});
}
bool UvCategoryLimitsEqual(const StaticPrepareLimits &a,const StaticPrepareLimits &b) noexcept {
  return a.members==b.members && a.vertices==b.vertices && a.indices==b.indices && a.surfaces==b.surfaces &&
    a.materials==b.materials && a.textures==b.textures && a.imagePixels==b.imagePixels && a.payloadBytes==b.payloadBytes &&
    a.rigidArena.vertices==b.rigidArena.vertices && a.rigidArena.indices==b.rigidArena.indices &&
    a.rigidArena.sources==b.rigidArena.sources && a.rigidArena.bytes==b.rigidArena.bytes &&
    a.rgbaMaterialVersions==b.rgbaMaterialVersions && a.skin.vertices==b.skin.vertices && a.skin.indices==b.skin.indices &&
    a.skin.surfaces==b.skin.surfaces && a.skin.joints==b.skin.joints && a.skin.bytes==b.skin.bytes;
}
AdmissionError UvCategoryMismatch(const OwnedNativeRoot *root) {
  return {AdmissionCode::InvalidIdentity,root?root->snapshot.stamp:RootStamp{},{},0,0,
    "Private current UV category binding is unavailable","Run the complete original serial UV variant path"};
}
}
PreparedStaticUvDraft::PreparedStaticUvDraft(std::shared_ptr<const OwnedNativeRoot> root,
    std::shared_ptr<const PreparedStaticWorld> previous,const StaticPrepareLimits &limits,uint64_t base)
    :root_(std::move(root)),previous_(std::move(previous)),limits_(limits),projectedBaseBytes_(base) {}
uint64_t PreparedStaticUvDraft::RequiredBytes(uint64_t owners) noexcept {
  // Extra packet plus its one bounded task vector; final UV backing replaces
  // serial output. No geometry payload or second plane buffer is retained.
  // This logical owner allowance is not an allocator/process-RAM claim.
  return owned_output::Sum({container_audit::NativeRequest(sizeof(PreparedStaticUvDraft)),256,
    owned_output::VectorRequest<FillTask>(owners)});
}
bool PreparedStaticUvDraft::Projection(const std::shared_ptr<const OwnedNativeRoot> &root,
    const std::shared_ptr<const PreparedStaticWorld> &previous,const StaticPrepareLimits &limits,
    uint64_t &baseBytes,uint64_t &uvUpperBytes) noexcept {
  baseBytes=uvUpperBytes=0;
  if(!root || !previous || !previous->objectLocalRigid || previous->RgbaMaterialReceipt() || previous->rgbaMaterials ||
      !PreparedCurrentUvFactory::NoRgbaFixedSources(*previous) || root->products.size()!=root->snapshot.instances.size() ||
      root->products.size()!=previous->members.size() || root->products.size()>limits.members)return false;
  using U=PreparedStaticWorld;using owned_output::Sum;using owned_output::Multiply;
  const bool sourceBound=PreparedCurrentUvFactory::SourceBound(*previous);
  uint64_t base=UvVariantTableBytes(*previous);
  base=Sum({base,sourceBound?PreparedCurrentUvFactory::VariantWitnessBytes(*root,*previous):root->ownedPayloadBytes});
  if(base==image_lease_audit::UnknownBytes || base>limits.payloadBytes)return false;
  uint64_t vertices=0,logical=sizeof(U::MaterialUvs),physical=NativeSharedRequestBytes<U::MaterialUvs>();
  physical=Sum({physical,prepare_owned::Uvs(*root,*previous)});
  for(const auto &p:root->products) {
    if(!p)return false;
    const auto n=p->GeometryData().vertices.size();vertices=Sum({vertices,n});
    logical=Sum({logical,sizeof(U::UvMember),sizeof(U::UvPlanes),Multiply(n,16)});
    physical=Sum({physical,NativeSharedRequestBytes<U::UvPlanes>(),
      owned_output::VectorRequest<std::array<float,2>>(n),owned_output::VectorRequest<std::array<float,2>>(n)});
  }
  uint64_t indices=0;
  for(const auto &draw:previous->draws) {
    if(draw.parent>=root->products.size())return false;
    indices=Sum({indices,draw.indexCount});
    logical=Sum({logical,sizeof(U::UvDraw),Multiply(draw.indexCount,4)});
  }
  if(vertices==image_lease_audit::UnknownBytes || vertices>limits.vertices || indices==image_lease_audit::UnknownBytes ||
      indices>limits.indices || logical==image_lease_audit::UnknownBytes || physical==image_lease_audit::UnknownBytes)return false;
  baseBytes=base;uvUpperBytes=std::max(logical,physical);return true;
}
bool PreparedStaticUvDraft::Matches(const std::shared_ptr<const OwnedNativeRoot> &root,
    const std::shared_ptr<const PreparedStaticWorld> &previous,const StaticPrepareLimits &limits) const noexcept {
  return root && previous && PreparedCurrentUvFactory::SameOwner(root_,root) &&
    PreparedCurrentUvFactory::SameOwner(previous_,previous) && UvCategoryLimitsEqual(limits_,limits);
}
AdmissionError PreparedStaticUvDraft::Build(std::shared_ptr<const OwnedNativeRoot> root,
    std::shared_ptr<const PreparedStaticWorld> previous,const StaticPrepareLimits &limits,
    std::unique_ptr<PreparedStaticUvDraft> &out) {
  out.reset();uint64_t base=0,bound=0;
  if(!Projection(root,previous,limits,base,bound))return {}; // Optional miss, never new rejection.
  try {out.reset(new PreparedStaticUvDraft(std::move(root),std::move(previous),limits,base));}
  catch(const std::bad_alloc &){return {};}
  // Plan owns every fresh plane and the bounded tasks before numeric jobs.
  // No source/UV reader can observe their unfinished private elements.
  try {out->tasks_.reserve(out->root_->products.size());}
  catch(const std::bad_alloc &){out.reset();return {};}
  if(out->tasks_.capacity()>out->root_->products.size()){out.reset();return {};}
  out->startedNs_=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
  auto record=[](void *context,const native_frontend::Products &p,const std::shared_ptr<PreparedStaticWorld::UvPlanes> &planes) {
    auto &draft=*static_cast<PreparedStaticUvDraft*>(context);
    if(draft.tasks_.size()>=draft.tasks_.capacity())return false;
    draft.tasks_.push_back({&p,planes});return true;
  };
  out->error_=BuildMaterialUvs(*out->root_,limits,*out->previous_,base,out->previous_.get(),out->uvs_,out->uvBytes_,record,out.get());
  return out->error_;
}
bool PreparedStaticUvDraft::Fill(PreparedStaticUvDraft &draft,uint32_t lane,uint32_t lanes,uint64_t &numericVertices) noexcept {
  numericVertices=0;
  // The contained scheduler issues exactly one job per lane after the plan
  // barrier. Other lanes read this vector but write disjoint plane elements
  // and their own state cell; no metadata is mutated or shared-pointer copied.
  if(lanes!=2 || lane>=lanes || draft.error_ || draft.lanes_[lane].completed)return false;
  auto &state=draft.lanes_[lane];state.success=false;
  for(const auto &task:draft.tasks_) {
    const auto n=task.product->GeometryData().vertices.size();
    const auto begin=n*lane/lanes,end=n*(lane+1)/lanes;
    numericVertices+=end-begin;
    if(FillMaterialUvRange(*task.product,*task.planes,begin,end)) {
      state.vertices=numericVertices;state.completed=true;return false;
    }
  }
  state.vertices=numericVertices;state.success=true;state.completed=true;return true;
}
AdmissionError PreparedStaticUvDraft::Metadata(std::shared_ptr<const OwnedNativeRoot> root,
    std::shared_ptr<const PreparedStaticWorld> previous,const StaticPrepareLimits &limits,
    std::shared_ptr<PreparedStaticWorld> &out) {
  out.reset();
  if(!root || !previous || previous->RgbaMaterialReceipt() || previous->rgbaMaterials ||
      !PreparedCurrentUvFactory::NoRgbaFixedSources(*previous))return UvCategoryMismatch(root.get());
  // The same ordered checks, tables and private witness as the serial API;
  // only its final UV builder is deferred to the independent category.
  return PrepareStaticUvVariantImpl(*root,std::move(previous),limits,out,false);
}
AdmissionError PreparedStaticUvDraft::Finish(std::shared_ptr<const OwnedNativeRoot> root,
    std::shared_ptr<const PreparedStaticWorld> previous,const StaticPrepareLimits &limits,
    const std::shared_ptr<PreparedStaticWorld> &metadata,std::unique_ptr<PreparedStaticUvDraft> &draft,
    std::shared_ptr<const PreparedStaticWorld> &out) {
  out.reset();
  const auto catalogue=previous?(previous->catalogue?previous->catalogue:previous):nullptr;
  if(!draft || !draft->Matches(root,previous,limits) || !metadata ||
      !(metadata->stamp==root->snapshot.stamp) || metadata->members.size()!=root->products.size() || metadata->materialUvs ||
      !PreparedCurrentUvFactory::SameOwner(metadata->catalogue,catalogue) || metadata->RgbaMaterialReceipt() || metadata->rgbaMaterials ||
      metadata->ownedPayloadBytes!=draft->projectedBaseBytes_ ||
      !draft->lanes_[0].completed || !draft->lanes_[0].success ||
      !draft->lanes_[1].completed || !draft->lanes_[1].success)return UvCategoryMismatch(root.get());
  auto ready=std::move(draft);
  // Caller reaches Finish only after successful metadata. A saved late numeric
  // error never overtakes an earlier original metadata/witness failure.
  if(ready->error_)return ready->error_;
  if(metadata->ownedPayloadBytes>limits.payloadBytes || ready->uvBytes_>limits.payloadBytes-metadata->ownedPayloadBytes)
    return UvCategoryMismatch(root.get());
  // Drop every private mutable plane alias before exposing the final const
  // owner. preparationUs is this category's Plan-to-joined-Finish WALL span;
  // per-lane execution/overlap is recorded separately by the scheduler trace.
  ready->tasks_.clear();
  if(ready->uvs_ && root->timings.captureProfile.enabled) {
    const auto end=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    ready->uvs_->preparationUs=(end-ready->startedNs_)/1000;
  }
  metadata->ownedPayloadBytes+=ready->uvBytes_;metadata->materialUvs=std::move(ready->uvs_);
  out=metadata;return {};
}
AdmissionError PreparedStaticUvDraft::FinishSerial(std::shared_ptr<const OwnedNativeRoot> root,
    std::shared_ptr<const PreparedStaticWorld> previous,const StaticPrepareLimits &limits,
    const std::shared_ptr<PreparedStaticWorld> &metadata,std::shared_ptr<const PreparedStaticWorld> &out) {
  out.reset();
  const auto catalogue=previous?(previous->catalogue?previous->catalogue:previous):nullptr;
  if(!root || !previous || !metadata || !(metadata->stamp==root->snapshot.stamp) ||
      metadata->members.size()!=root->products.size() || metadata->materialUvs ||
      !PreparedCurrentUvFactory::SameOwner(metadata->catalogue,catalogue) || metadata->RgbaMaterialReceipt() || metadata->rgbaMaterials ||
      !PreparedCurrentUvFactory::NoRgbaFixedSources(*previous))return UvCategoryMismatch(root.get());
  const bool sourceBound=PreparedCurrentUvFactory::SourceBound(*previous);
  if(!sourceBound && metadata->HasCurrentUvWitness())return UvCategoryMismatch(root.get());
  const auto base=owned_output::Sum({UvVariantTableBytes(*previous),sourceBound?
      PreparedCurrentUvFactory::VariantActualWitnessBytes(*metadata):root->ownedPayloadBytes});
  if(base==image_lease_audit::UnknownBytes || base!=metadata->ownedPayloadBytes || base>limits.payloadBytes)
    return UvCategoryMismatch(root.get());
  // Optional projection/allocation/context misses reuse this already validated
  // metadata. The caller restores its metadata-exit FP/errno state first;
  // no packet allocation or metadata replay precedes the original UV builder.
  if(auto error=PrepareMaterialUvs(*root,limits,*metadata,previous.get()))return error;
  out=metadata;return {};
}
AdmissionError PrepareRigidSources(const OwnedNativeRoot &root,
    std::shared_ptr<const PreparedStaticWorld> current,const StaticPrepareLimits &limits,
    std::shared_ptr<const PreparedStaticWorld> &out) {
  out.reset();
  auto fail=[&](AdmissionCode code,InstanceHandle h,const char *why) {
    return AdmissionError{code,root.snapshot.stamp,h,0,0,why,
      "Use completed registered rigid sources, supported current material/image bindings and explicit capacities"};
  };
  if(!root.snapshot.stamp.Valid() || root.products.size()!=root.snapshot.instances.size())
    return fail(AdmissionCode::IncompleteScene,{},"Rigid source root membership is incomplete");
  if(!current || current->catalogue || !current->objectLocalRigid ||
     root.snapshot.stamp.world!=current->stamp.world ||
     root.snapshot.stamp.config!=current->stamp.config || root.snapshot.stamp.history!=current->stamp.history)
    return fail(AdmissionCode::StaleCurrentRoot,{},"Rigid source catalogue belongs to another world/configuration");
  OwnedNativeRoot additions;additions.filteredStaticDiagnostic=root.filteredStaticDiagnostic;
  additions.emission=root.emission; // Preserve the current validated cohort controls through source-only packing.
  additions.snapshot.stamp=root.snapshot.stamp;
  std::set<std::tuple<uint64_t,uint64_t,uint64_t>> keys;
  for(size_t i=0;i<root.products.size();++i) {
    const auto &p=root.products[i];
    if(!p || i>=root.snapshot.instances.size() || !(p->instance.handle==root.snapshot.instances[i].handle) ||
       !(p->instance.source==root.snapshot.instances[i].source))
      return fail(AdmissionCode::InvalidIdentity,{},"Rigid source product/instance mismatch");
    const auto key=p->instance.source;
    if(std::any_of(current->members.begin(),current->members.end(),[&](const auto &m){return m.instance.source==key;}))continue;
    if(!key.Valid() || p->nativeStaticArea || p->completedEmptyStaticArea)
      return fail(AdmissionCode::UnsupportedGeometry,p->instance.handle,"Only new nonempty object-local rigid sources can append");
    if(keys.emplace(key.asset,key.reload,key.topology).second) {
      additions.products.push_back(p);additions.snapshot.instances.push_back(p->instance);
    }
  }
  if(additions.products.empty()){out=std::move(current);return {};}
  const auto base=current->baseStorage?current->baseStorage:current;
  uint64_t vertices=current->geometryCounts.pools[2].x,indices=current->geometryCounts.pools[2].y,sourceCount=0;
  for(const auto &b:current->rigidBatches)sourceCount+=b->packed->members.size();
  sourceCount+=additions.products.size();
  for(const auto &p:additions.products) {
    const auto &g=p->GeometryData();
    if(p->surfaceMaterials.empty() || p->surfaceMaterials.size()!=g.surfaces.size())
      return fail(AdmissionCode::UnsupportedMaterial,p->instance.handle,"New source requires complete native surface ordinals");
    uint64_t selectedIndices=0;
    for(size_t surface=0;surface<p->surfaceMaterials.size();++surface) {
      if(p->surfaceMaterials[surface].diagnosticOmitted) {
        if(!root.filteredStaticDiagnostic)
          return fail(AdmissionCode::UnsupportedMaterial,p->instance.handle,"Normal scene source cannot omit required native surfaces");
        continue;
      }
      if(g.surfaces[surface].indexCount>UINT64_MAX-selectedIndices)
        return fail(AdmissionCode::ByteOverflow,p->instance.handle,"Selected source index count overflow");
      selectedIndices+=g.surfaces[surface].indexCount;
    }
    if(p->GeometryData().vertices.size()>UINT64_MAX-vertices ||
       selectedIndices>UINT64_MAX-indices)
      return fail(AdmissionCode::ByteOverflow,p->instance.handle,"Rigid source count overflow");
    // The compact draw arena stores selected indices, exactly as initial
    // preparation does. MD5 immutable bind/index capacity below still covers
    // the complete original source and its original surface offsets.
    vertices+=g.vertices.size();indices+=selectedIndices;
  }
  uint64_t skinVertices=0,skinIndices=0;
  for(const auto &source:current->skinSources) {
    skinVertices+=source->vertices.size();skinIndices+=source->geometry->Data().indices.size();
  }
  for(const auto &p:additions.products)if(p->GeometryData().skinJointCount) {
    const auto &g=p->GeometryData();
    if(skinVertices>limits.skin.vertices || g.vertices.size()>limits.skin.vertices-skinVertices ||
       skinIndices>limits.skin.indices || g.indices.size()>limits.skin.indices-skinIndices)
      return fail(AdmissionCode::CapacityExceeded,p->instance.handle,"Append-only MD5 bind/index arena is full");
    skinVertices+=g.vertices.size();skinIndices+=g.indices.size();
  }
  auto capacity=CheckRigidArena(root.snapshot.stamp,limits.rigidArena,vertices,indices,sourceCount);
  if(capacity){capacity.entity=additions.products.front()->instance.handle;return capacity;}
  try {
    std::shared_ptr<const PreparedStaticWorld> packed;
    auto error=PrepareStaticWorld(additions,limits,packed,true,current.get());
    if(error)return error;
    // Stable material words retain their source namespace even when a new
    // surface reuses a resident shading descriptor. Reject hash collisions.
    for(const auto &draw:packed->draws)
      for(const auto &before:current->draws)
        if(draw.stableMaterial==before.stableMaterial)
          return fail(AdmissionCode::InvalidIdentity,{},"Appended stable surface identity collides with resident source");
    auto batch=image_lease_audit::MakeSharedOwned<RigidSourceBatch>(image_lease_audit::OwnedTrackingActive()?owned_output::VectorRequest<uint32_t>(packed->indices.size()):0);batch->packed=packed;
    batch->vertexBase=current->geometryCounts.pools[2].x;
    batch->indexBase=current->geometryCounts.pools[2].y;
    batch->triangleBase=current->geometryCounts.pools[2].z;
    batch->indices=packed->indices;
    for(auto &index:batch->indices) {
      if(index>=packed->compact.extent || index>UINT32_MAX-batch->vertexBase)
        return fail(AdmissionCode::ByteOverflow,{},"Appended index is outside its source extent");
      index+=batch->vertexBase;
    }
    batch->ownedBytes=packed->ownedPayloadBytes+uint64_t(batch->indices.capacity())*4;
    auto next=image_lease_audit::MakeSharedOwned<PreparedStaticWorld>(image_lease_audit::OwnedTrackingActive()?prepare_owned::Append(*current,*packed):0);next->baseStorage=base;
    next->skinSources=current->skinSources;
    next->skinSources.insert(next->skinSources.end(),packed->skinSources.begin(),packed->skinSources.end());
    next->objectLocalRigid=true;next->rgbaColorVersions=current->rgbaColorVersions;next->externalMaterials=true;next->stamp=root.snapshot.stamp;
    next->compact=current->compact;next->compact.extent=uint32_t(vertices);
    next->geometryCounts=current->geometryCounts;
    next->geometryCounts.responseCount=packed->geometryCounts.responseCount;
    next->geometryCounts.coverageCount=packed->geometryCounts.coverageCount;
    next->geometryCounts.pools[2]={uint32_t(vertices),uint32_t(indices),uint32_t(indices/3),1};
    next->members=current->members;next->draws=current->draws;next->instances=current->instances;
    next->geometries=current->geometries;next->routes=current->routes;next->alpha=current->alpha;
    next->rigidCount=current->rigidCount;next->rigidBatches=current->rigidBatches;
    next->rigidBatches.push_back(batch);
    const uint32_t parentBase=uint32_t(next->members.size()),geometryBase=uint32_t(next->geometries.size());
    for(auto member:packed->members) {
      member.firstVertex+=batch->vertexBase;member.firstIndex+=batch->indexBase;
      member.firstTriangle+=batch->triangleBase;member.firstGeometry+=geometryBase;
      next->members.push_back(std::move(member));
    }
    for(size_t i=0;i<packed->draws.size();++i) {
      auto draw=packed->draws[i];draw.parent+=parentBase;draw.firstIndex+=batch->indexBase;
      draw.firstTriangle+=batch->triangleBase;
      auto row=packed->instances[i];row.firstGeometry+=geometryBase;
      row.currentTransformIndex=row.previousTransformIndex=next->rigidCount;
      row.legacyCustomInstanceId=2+next->rigidCount++;
      auto route=packed->routes[i];route.legacyCustomId=row.legacyCustomInstanceId;
      auto alpha=packed->alpha[i];alpha.indexBase+=batch->indexBase;alpha.vertexCount=uint32_t(vertices);
      next->draws.push_back(draw);next->instances.push_back(row);next->routes.push_back(route);next->alpha.push_back(alpha);
    }
    for(auto geometry:packed->geometries) {
      geometry.indexBase+=batch->indexBase;geometry.vertexCount=uint32_t(vertices);
      next->geometries.push_back(geometry);
    }
    next->geometryCounts.instanceCount=uint32_t(next->instances.size());
    next->geometryCounts.geometryCount=uint32_t(next->geometries.size());
    next->geometryCounts.currentTransformCount=next->geometryCounts.previousTransformCount=next->rigidCount;
    uint64_t bytes=0;
    auto count=[&](const auto &v){bytes+=uint64_t(v.capacity())*sizeof(v[0]);};
    count(next->members);count(next->draws);count(next->instances);count(next->geometries);
    count(next->routes);count(next->alpha);count(next->rigidBatches);
    count(next->skinSources);
    for(const auto &b:next->rigidBatches) {
      if(b->ownedBytes>limits.payloadBytes-std::min(limits.payloadBytes,bytes))
        return fail(AdmissionCode::CapacityExceeded,{},"Rigid source CPU payload scope is full");
      bytes+=b->ownedBytes;
    }
    if(bytes>limits.payloadBytes)return fail(AdmissionCode::CapacityExceeded,{},"Rigid source catalogue metadata scope is full");
    next->ownedPayloadBytes=bytes;next->certificatePreparation.sourceWitness=uint32_t(next->members.size());out=std::move(next);return {};
  } catch(const std::exception &) {
    return fail(AdmissionCode::AllocationExhausted,{},"Rigid append preparation allocation failed");
  }
}
static AdmissionError
PrepareStaticMembershipImpl(const OwnedNativeRoot &root,
                        std::shared_ptr<const PreparedStaticWorld> catalogue,
                        const StaticPrepareLimits &limits,
                        std::shared_ptr<const PreparedStaticWorld> &out,
                        const PreparedStaticWorld *previousUvs,bool rgbaVariant) {
  out.reset();
  auto error = [&](AdmissionCode code, InstanceHandle entity, uint64_t observed,
                   uint64_t limit, const char *reason) {
    return AdmissionError{code,
                          root.snapshot.stamp,
                          entity,
                          observed,
                          limit,
                          reason,
                          "Supply complete preloaded current sources "
                          "and explicit membership capacity"};
  };
  if (!catalogue || catalogue->catalogue || !catalogue->objectLocalRigid ||
      root.snapshot.stamp.world != catalogue->stamp.world ||
      root.snapshot.stamp.config != catalogue->stamp.config ||
      root.snapshot.stamp.history != catalogue->stamp.history ||
      root.products.size() != root.snapshot.instances.size())
    return error(AdmissionCode::SourceRevisionUnready, {}, 0, 0,
                 "Current membership requires the same immutable catalogue");
  if (!limits.members || !limits.surfaces || !limits.payloadBytes ||
      root.products.size() > limits.members || limits.members > UINT32_MAX ||
      limits.surfaces > UINT32_MAX - limits.members)
    return error(AdmissionCode::CapacityExceeded, {}, root.products.size(),
                 limits.members, "Current member capacity exceeded");
  try {
    const uint64_t perMember = sizeof(PreparedStaticMember);
    if (root.products.size() > limits.payloadBytes / perMember)
      return error(AdmissionCode::CapacityExceeded, {}, root.products.size(),
                   limits.payloadBytes / perMember,
                   "Current member metadata exceeds payload capacity");
    std::set<std::tuple<uint64_t, uint32_t, uint64_t>> handles;
    for (const auto &instance : root.snapshot.instances)
      if (instance.handle.world != root.snapshot.stamp.world ||
          !instance.handle.generation ||
          !handles
               .emplace(instance.handle.world, instance.handle.slot,
                        instance.handle.generation)
               .second)
        return error(
            AdmissionCode::InvalidIdentity, instance.handle, 0, 0,
            "Current membership contains an invalid or duplicate incarnation");
    if(rgbaVariant && limits.rgbaMaterialVersions<3)
      return error(AdmissionCode::CapacityUnconfigured,{},limits.rgbaMaterialVersions,3,
                   "Current RGBA tails require at least three explicit versions");
    if(rgbaVariant && !RgbaMaterialReceiptEligible(root))
      return error(AdmissionCode::UnsupportedMaterial,{},0,0,"Current root is outside the immutable native flat-material receipt domain");
    const bool reuseRgba=rgbaVariant && previousUvs && previousUvs->rgbaMaterials &&
      previousUvs->rgbaMaterials->payload && previousUvs->rgbaMaterials->payload->catalogue==catalogue &&
      StaticPreparationUvVariantMatches(root,*previousUvs) && PreparedRgbaMaterialFactory::Matches(root,*previousUvs);
    std::shared_ptr<PreparedRgbaMaterialData> freshRgba;
    Builder materialBuilder{root,limits};MaterialIndices materialIndices;
    std::unique_ptr<Textures> rgbaTextures;
    auto currentMaterial=[&](const native_frontend::Products &p,uint32_t surface,uint32_t parent) {
      if(reuseRgba)for(const auto &d:previousUvs->draws)
        if(d.parent==parent && d.surface==surface && d.indexCount)return d.material;
      if(!freshRgba) {
        // Bound packing map/key/vector scratch before allocating it. Every tail
        // row is charged again at finalized capacity below; no geometry work.
        uint64_t n=0;for(const auto &owner:root.products) {
          materialBuilder.Need(owner && owner->surfaceMaterials.size()<=UINT64_MAX-n,AdmissionCode::ByteOverflow,"RGBA surface scratch extent overflow");
          n+=owner->surfaceMaterials.size();
        }
        materialBuilder.Need(n<=(UINT64_MAX-2048)/1024,AdmissionCode::ByteOverflow,"RGBA material scratch extent overflow");
        materialBuilder.Charge(n*1024+2048,1);
        freshRgba=image_lease_audit::MakeSharedOwned<PreparedRgbaMaterialData>(image_lease_audit::OwnedTrackingActive()?prepare_owned::Materials(root):0);freshRgba->catalogue=catalogue;
        freshRgba->fixedMaterialCount=catalogue->geometryCounts.responseCount;
        ShadingParts(*catalogue,[&](const auto &part,uint32_t,uint32_t first){freshRgba->fixedImageCount=first+uint32_t(part.textures.size());});
        const auto &base=catalogue->baseStorage?*catalogue->baseStorage:*catalogue;
        freshRgba->sampler=base.sampler;freshRgba->hasSampler=base.hasSampler;
        rgbaTextures=std::make_unique<Textures>(Textures{materialBuilder,MaterialOutput(*freshRgba),{},catalogue.get()});
      }
      const auto &m=p.surfaceMaterials.at(surface).material;float color[4];
      materialBuilder.entity=p.instance.handle;
      for(unsigned c=0;c<4;++c) {
        materialBuilder.Need(m.colorRegisters[c]<m.registers.size(),AdmissionCode::InvalidEvaluation,"RGBA color register out of range");
        color[c]=m.registers[m.colorRegisters[c]];
        materialBuilder.Need(std::isfinite(color[c]) && color[c]>=0 && color[c]<=1,AdmissionCode::UnsupportedMaterial,"Unsupported static diffuse tint");
      }
      materialBuilder.Need(color[3]==1,AdmissionCode::UnsupportedMaterial,"Nonopaque static material");
      return EncodeMaterial(materialBuilder,MaterialOutput(*freshRgba),*rgbaTextures,materialIndices,
                            freshRgba->fixedMaterialCount,p.instance,p.GeometryData().skinJointCount!=0,
                            p.surfaceMaterials[surface],nullptr,color);
    };
    auto version = image_lease_audit::MakeSharedOwned<PreparedStaticWorld>(image_lease_audit::OwnedTrackingActive()?prepare_owned::Membership(root,*catalogue):0);
    version->catalogue = catalogue;
    version->objectLocalRigid = true;
    version->rgbaColorVersions=catalogue->rgbaColorVersions;
    version->stamp = root.snapshot.stamp;
    version->compact = catalogue->compact;
    version->geometryCounts = catalogue->geometryCounts;
    // Validate effective material/image revisions against the same checked
    // comparator used for unchanged frames. No raw geometry/image recopy.
    OwnedNativeRoot one;
    one.filteredStaticDiagnostic = root.filteredStaticDiagnostic;
    one.snapshot.stamp = root.snapshot.stamp;
    one.snapshot.instances.resize(1);
    one.products.resize(1);
    PreparedStaticWorld certificate;
    certificate.stamp = catalogue->stamp;
    certificate.objectLocalRigid = true;
    certificate.rgbaColorVersions=catalogue->rgbaColorVersions;
    certificate.members.resize(1);
    std::vector<bool> present(catalogue->members.size());
    std::vector<bool> emissionLeased(catalogue->members.size());
    // Per-call indexes refer only to this immutable catalogue. Source candidates
    // and each member's draws retain their original order, including duplicate
    // source revisions and empty rows. No index survives a catalogue change.
    auto sourceKey=[](const SourceKey &s){return std::make_tuple(s.asset,s.reload,s.topology);};
    std::vector<size_t> sourceOrder(catalogue->members.size());
    std::iota(sourceOrder.begin(),sourceOrder.end(),size_t(0));
    std::sort(sourceOrder.begin(),sourceOrder.end(),[&](size_t a,size_t b){
      const auto x=sourceKey(catalogue->members[a].instance.source);
      const auto y=sourceKey(catalogue->members[b].instance.source);
      return x==y?a<b:x<y;
    });
    std::vector<size_t> drawOffsets(catalogue->members.size()+1,0);
    for(const auto &draw:catalogue->draws)
      if(draw.parent<catalogue->members.size())++drawOffsets[size_t(draw.parent)+1];
    std::partial_sum(drawOffsets.begin(),drawOffsets.end(),drawOffsets.begin());
    auto drawCursor=drawOffsets;
    std::vector<size_t> memberDraws(drawOffsets.back());
    for(size_t i=0;i<catalogue->draws.size();++i){const auto parent=catalogue->draws[i].parent;
      if(parent<catalogue->members.size())memberDraws[drawCursor[parent]++]=i;
    }
    std::map<uint32_t,std::tuple<SourceKey,uint32_t,native_frontend::MaterialDeclaration>> stableMaterials;
    bool retainsCurrentProducts=false,anyRemapped=false;
    const bool sourceUv=SourceUvWitnessEnabled() && !rgbaVariant && PreparedCurrentUvFactory::NoRgbaFixedSources(*catalogue);
    for (size_t parent = 0; parent < root.products.size(); ++parent) {
      const auto &instance = root.snapshot.instances[parent];
      const auto &product = root.products[parent];
      if (!product)
        return error(AdmissionCode::IncompleteScene, instance.handle, 0, 0,
                     "Null current native product");
      size_t selected = SIZE_MAX;
      uint64_t sourceCandidates=0,geometryCandidates=0;
      uint64_t occupiedEmissionCandidates=0;
      const bool hasEmission=std::any_of(product->opaqueSurfaces.begin(),product->opaqueSurfaces.end(),
        [](const auto &o){return bool(o.emission);});
      const char *geometryDifference="identity_or_source_category";
      uint32_t unresolvedSurface=gpu::Absent;
      const native_frontend::Products *before=nullptr;
      std::vector<uint32_t> resolvedMaterials;
      bool remapped=false;
      one.snapshot.instances[0] = instance;
      one.products[0] = product;
      const auto key=sourceKey(instance.source);
      const auto firstSource=std::lower_bound(sourceOrder.begin(),sourceOrder.end(),key,
        [&](size_t i,const auto &k){return sourceKey(catalogue->members[i].instance.source)<k;});
      const auto lastSource=std::upper_bound(firstSource,sourceOrder.end(),key,
        [&](const auto &k,size_t i){return k<sourceKey(catalogue->members[i].instance.source);});
      for (auto candidateSource=firstSource;candidateSource!=lastSource;++candidateSource) {
        const size_t source=*candidateSource;
        const auto &member = catalogue->members[source];
        if (!(member.instance.source == instance.source))
          continue;
        ++sourceCandidates;if(!geometryCandidates)before=member.certificate.get();
        if(product->nativeStaticArea && !(member.instance.handle==instance.handle))continue;
        certificate.members[0] = member;
        certificate.members[0].instance = instance;
        if (StaticPreparationMatchesImpl(one, certificate,false,false,nullptr,nullptr,true)) {
          // Initial/append packing creates independent energy rows. Lease a
          // compatible resident set once per current owner; past GPU versions
          // retain their own response bytes. Never alias two current colors.
          if(hasEmission && emissionLeased[source]){++occupiedEmissionCandidates;continue;}
          selected = source;
          break;
        }
        // A material variant is independent of immutable object-local source
        // geometry. Reuse only complete already-resident shading recipes; no
        // stale recipe, geometry recopy, descriptor mutation or implicit load.
        if(product->nativeStaticArea || product->completedEmptyStaticArea)continue;
        const bool selectionIndependent=bool(product->skinPose) && root.filteredStaticDiagnostic;
        uint32_t mismatch=gpu::Absent;
        const char *candidateDifference=nullptr;
        if(!StaticPreparationMatchesImpl(one,certificate,true,selectionIndependent,&candidateDifference,&mismatch)) {
          if(!geometryCandidates){geometryDifference=candidateDifference;unresolvedSurface=mismatch;}
          continue;
        }
        ++geometryCandidates;before=member.certificate.get();
        const bool currentRgba=rgbaVariant && !product->nativeStaticArea && !product->GeometryData().skinJointCount &&
          StaticPreparationMatchesImpl(one,certificate,false,false,nullptr,nullptr,true,true);
        geometryDifference="material_cohort";unresolvedSurface=gpu::Absent;
        std::vector<uint32_t> candidate(product->surfaceMaterials.size(),gpu::Absent);
        bool complete=true;
        for(uint32_t surface=0;surface<candidate.size();++surface) {
          if(product->surfaceMaterials[surface].diagnosticOmitted)continue;
          // Selected ranges must have an immutable resident draw. Never alias
          // another surface address or silently admit unprepared geometry.
          if(selectionIndependent && std::none_of(catalogue->draws.begin(),catalogue->draws.end(),
              [&](const auto &d){return d.parent==source && d.surface==surface && d.indexCount;})) {
            unresolvedSurface=surface;geometryDifference="selected_surface_not_resident";complete=false;break;
          }
          candidate[surface]=ResidentMaterial(*product,surface,*catalogue);
          if(candidate[surface]==gpu::Absent && currentRgba)
            candidate[surface]=currentMaterial(*product,surface,uint32_t(parent));
          if(candidate[surface]==gpu::Absent){unresolvedSurface=surface;complete=false;break;}
        }
        if(complete){selected=source;resolvedMaterials=std::move(candidate);remapped=true;break;}
      }
      if (selected == SIZE_MAX) {
        if(occupiedEmissionCandidates)
          return error(AdmissionCode::CapacityExhausted,instance.handle,
                       occupiedEmissionCandidates+1,occupiedEmissionCandidates,
                       "Concurrent emissive owners exceed independent resident material row sets");
        auto e=error(AdmissionCode::SourceRevisionUnready, instance.handle,
                     instance.source.reload, 0,
                     !std::strcmp(geometryDifference,"selected_surface_not_resident")?"Current selected MD5 surface range is not resident":
                     geometryCandidates?"Current evaluated material/image cohort is not resident":
                     sourceCandidates?"Current geometry, transform or surface selection differs from resident source":
                     "Current source revision is not resident");
        // Do not label surface zero as the failing surface when only an
        // owner/bind/transform mismatch is known. Absent and -1 mean unknown.
        const uint32_t surface=unresolvedSurface;
        const auto *current=surface<product->surfaceMaterials.size()?&product->surfaceMaterials[surface]:nullptr;
        const auto *previous=before && surface<before->surfaceMaterials.size()?&before->surfaceMaterials[surface]:nullptr;
        const char *difference=!sourceCandidates?"source_absent":!geometryCandidates?geometryDifference:
          !std::strcmp(geometryDifference,"selected_surface_not_resident")?geometryDifference:"other_material_state";
        if(geometryCandidates && current && previous && std::strcmp(difference,"selected_surface_not_resident")) {
          const auto &m=current->material,&n=previous->material;
          if(m.declaration!=n.declaration)difference="declaration";
          else if(!(current->imageRevision==previous->imageRevision))difference="diffuse_image_revision";
          else if(m.stages!=n.stages || m.SelectedStageCount()!=n.SelectedStageCount() || m.diffuseStage!=n.diffuseStage)difference="stage_layout";
          else if(m.conditionRegister>=m.registers.size() || n.conditionRegister>=n.registers.size() ||
                  m.registers[m.conditionRegister]!=n.registers[n.conditionRegister])difference="condition";
          else for(unsigned c=0;c<4;++c)if(m.colorRegisters[c]>=m.registers.size() || n.colorRegisters[c]>=n.registers.size() ||
                  m.registers[m.colorRegisters[c]]!=n.registers[n.colorRegisters[c]]){difference="diffuse_color";break;}
        }
        char detail[768];
        std::snprintf(detail,sizeof(detail),
          "source=%llu/%llu/%llu family=%s source_candidates=%llu geometry_candidates=%llu surface=%u candidate_difference=%s omitted=%d resident_omitted=%d material='%.96s' resident_material='%.96s' image_program='%.96s' image=%llu/%llu resident_image=%llu/%llu",
          static_cast<unsigned long long>(instance.source.asset),static_cast<unsigned long long>(instance.source.reload),
          static_cast<unsigned long long>(instance.source.topology),product->nativeStaticArea?"area":product->GeometryData().skinJointCount?"MD5":"rigid",
          static_cast<unsigned long long>(sourceCandidates),static_cast<unsigned long long>(geometryCandidates),surface,difference,
          current?int(current->diagnosticOmitted):-1,previous?int(previous->diagnosticOmitted):-1,
          current?current->material.declaration.c_str():"",previous?previous->material.declaration.c_str():"",
          current && current->image?current->image->program.c_str():"",
          static_cast<unsigned long long>(current?current->imageRevision.identity:0),static_cast<unsigned long long>(current?current->imageRevision.revision:0),
          static_cast<unsigned long long>(previous?previous->imageRevision.identity:0),static_cast<unsigned long long>(previous?previous->imageRevision.revision:0));
        e.context=std::make_shared<const std::string>(detail);return e;
      }
      present[selected] = true;
      if(hasEmission)emissionLeased[selected]=true;
      auto member = catalogue->members[selected];
      member.instance = instance;
      // A current UV receipt belongs to this view, even when immutable geometry
      // and the exact response recipe match the source catalogue.
      auto hasUvs=[](const auto &p){return std::any_of(p.opaqueSurfaces.begin(),p.opaqueSurfaces.end(),[](const auto &m){return m.hasNormalUv||m.hasPrimaryUv;});};
      anyRemapped|=remapped;
      if(remapped){++version->certificatePreparation.sourceRemapped;
        if(version->certificatePreparation.firstFallback.slot==UINT32_MAX)version->certificatePreparation.firstFallback=instance.handle;}
      if(remapped || (!sourceUv && (hasUvs(*product) || hasUvs(*member.certificate)))){member.certificate=product;retainsCurrentProducts=true;}
      member.firstGeometry = uint32_t(version->geometries.size());
      version->members.push_back(member);
      const size_t firstDraw=version->draws.size();
      for (size_t drawIndex=drawOffsets[selected];drawIndex<drawOffsets[selected+1];++drawIndex) {
        const size_t sourceDraw=memberDraws[drawIndex];
        auto draw = catalogue->draws[sourceDraw];
        if (draw.parent != selected)
          continue;
        if(product->skinPose && draw.indexCount &&
           product->surfaceMaterials.at(draw.surface).diagnosticOmitted)
          continue; // No stale current TLAS/route entry for an excluded surface.
        if(remapped && draw.indexCount) {
          if(!draw.rigid || draw.surface>=resolvedMaterials.size() || resolvedMaterials[draw.surface]==gpu::Absent)
            return error(AdmissionCode::InvalidIdentity,instance.handle,draw.surface,resolvedMaterials.size(),"Resident material remap lacks a complete rigid surface route");
          draw.material=resolvedMaterials[draw.surface];
          draw.stableMaterial=StableSurface(root.snapshot.stamp,instance,draw.surface,product->surfaceMaterials[draw.surface].material.declaration);
          const auto identity=std::make_tuple(instance.source,draw.surface,product->surfaceMaterials[draw.surface].material.declaration);
          for(const auto &old:catalogue->draws)if(old.rigid && old.indexCount && old.stableMaterial==draw.stableMaterial) {
            const auto &oldMember=catalogue->members.at(old.parent);
            const auto oldId=std::make_tuple(oldMember.instance.source,old.surface,oldMember.certificate->surfaceMaterials.at(old.surface).material.declaration);
            if(oldId!=identity)return error(AdmissionCode::InvalidIdentity,instance.handle,draw.stableMaterial,0,"Resident material remap stable surface identity collision");
          }
        }
        if(draw.rigid && draw.indexCount) {
          const auto identity=std::make_tuple(instance.source,draw.surface,product->surfaceMaterials.at(draw.surface).material.declaration);
          const auto found=stableMaterials.emplace(draw.stableMaterial,identity);
          if(!found.second && found.first->second!=identity)
            return error(AdmissionCode::InvalidIdentity,instance.handle,draw.stableMaterial,0,"Current material surface identity collision");
        }
        if (version->draws.size() >= limits.surfaces + limits.members ||
            version->draws.size() >= 0x800000u - 2)
          return error(AdmissionCode::CapacityExceeded, instance.handle,
                       version->draws.size() + 1,
                       limits.surfaces + limits.members,
                       "Current GPU child capacity exceeded");
        draw.parent = uint32_t(parent);
        auto row = catalogue->instances.at(sourceDraw);
        const uint32_t oldGeometry = row.firstGeometry;
        row.firstGeometry = uint32_t(version->geometries.size());
        if (draw.rigid) {
          if (version->rigidCount >= limits.surfaces)
            return error(AdmissionCode::CapacityExceeded, instance.handle,
                         version->rigidCount + 1, limits.surfaces,
                         "Current rigid surface capacity exceeded");
          row.currentTransformIndex = row.previousTransformIndex =
              version->rigidCount;
          row.legacyCustomInstanceId = 2 + version->rigidCount++;
          uint64_t id = 1469598103934665603ull;
          for (uint64_t word :
               {root.snapshot.stamp.world, uint64_t(instance.handle.slot),
                instance.handle.generation, uint64_t(draw.surface)})
            for (unsigned byte = 0; byte < 8; ++byte) {
              id ^= uint8_t(word >> (byte * 8));
              id *= 1099511628211ull;
            }
          row.stableInstanceIdLo = uint32_t(id);
          row.stableInstanceIdHi = uint32_t(id >> 32);
        }
        for (uint32_t g = 0; g < row.geometryCount; ++g) {
          auto geometry=catalogue->geometries.at(oldGeometry+g);
          if(remapped){geometry.uniformMaterialIndex=draw.material;geometry.uniformStableMaterialId=draw.stableMaterial;}
          version->geometries.push_back(geometry);
        }
        auto route = catalogue->routes.at(sourceDraw);
        route.legacyCustomId = row.legacyCustomInstanceId;
        if(remapped)route.uniformMaterial=draw.material;
        version->draws.push_back(draw);
        version->sourceDraws.push_back(uint32_t(sourceDraw));
        version->instances.push_back(row);
        version->routes.push_back(route);
        version->alpha.push_back(catalogue->alpha.at(sourceDraw));
      }
      if(product->skinPose) {
        auto &current=version->members.back();
        current.geometryCount=uint32_t(version->geometries.size())-current.firstGeometry;
        current.indexCount=current.triangleCount=0;
        for(size_t i=firstDraw;i<version->draws.size();++i) {
          const auto &d=version->draws[i];
          current.indexCount+=d.indexCount;current.triangleCount+=d.indexCount/3;
        }
        if(!current.indexCount)
          return error(AdmissionCode::UnsupportedGeometry,instance.handle,0,1,
                       "Current MD5 member has no selected surfaces; capture explicit diagnostic membership");
      }
    }
    for (size_t i = 0; i < present.size(); ++i)
      if (catalogue->members[i].certificate->nativeStaticArea && !present[i])
        return error(AdmissionCode::IncompleteScene,
                     catalogue->members[i].instance.handle, 0, 1,
                     "A required preloaded world area is absent");
    std::shared_ptr<const PreparedRgbaMaterialPayload> rgbaPayload;
    if(reuseRgba)rgbaPayload=previousUvs->rgbaMaterials->payload;
    else if(freshRgba && !freshRgba->responses.empty()) {
      uint64_t bytes=sizeof(*freshRgba);
      auto add=[&](const auto &v){const uint64_t n=uint64_t(v.capacity())*sizeof(v[0]);materialBuilder.Need(n<=UINT64_MAX-bytes,AdmissionCode::ByteOverflow,"RGBA payload capacity overflow");bytes+=n;};
      add(freshRgba->responses);add(freshRgba->coverage);add(freshRgba->skyMaterialFlags);add(freshRgba->textures);
      for(const auto &t:freshRgba->textures)add(t.rgba32f);
      freshRgba->ownedPayloadBytes=bytes;
      rgbaPayload=PreparedRgbaMaterialFactory::Seal(root,limits,freshRgba,
          previousUvs?previousUvs->RgbaMaterialReceipt():nullptr,limits.payloadBytes-materialBuilder.bytes);
      materialBuilder.Charge(rgbaPayload->ownedPayloadBytes,1);
    }
    const bool rgbaReceipt=limits.rgbaMaterialVersions &&
      (catalogue->RgbaMaterialReceipt() || (catalogue->baseStorage && catalogue->baseStorage->RgbaMaterialReceipt()));
    if(rgbaPayload || rgbaReceipt) {
      const uint64_t count=rgbaPayload?uint64_t(rgbaPayload->fixedMaterialCount)+rgbaPayload->responses.size()/28:catalogue->geometryCounts.responseCount;
      if(count>limits.materials || count>UINT32_MAX)return error(AdmissionCode::CapacityExceeded,{},count,limits.materials,"Current RGBA material count exceeds capacity");
      version->geometryCounts.responseCount=version->geometryCounts.coverageCount=uint32_t(count);
      version->geometryCounts.instanceCount=uint32_t(version->instances.size());version->geometryCounts.geometryCount=uint32_t(version->geometries.size());
      version->geometryCounts.currentTransformCount=version->geometryCounts.previousTransformCount=version->rigidCount;
      auto witnessLimits=limits;
      witnessLimits.payloadBytes=limits.payloadBytes-materialBuilder.bytes; // Packing maps/drafts still coexist with the private witness.
      auto current=PreparedRgbaMaterialFactory::Version(root,*version,std::move(rgbaPayload),witnessLimits,
          previousUvs?previousUvs->RgbaMaterialReceipt():nullptr,*catalogue);
      const uint64_t payloadBytes=current->payload?current->payload->ownedPayloadBytes:0;
      if(payloadBytes>limits.payloadBytes || current->ownedPayloadBytes>limits.payloadBytes-payloadBytes)
        return error(AdmissionCode::CapacityExceeded,{},payloadBytes,limits.payloadBytes,"Current RGBA payload/wrapper exceeds capacity");
      version->ownedPayloadBytes=current->ownedPayloadBytes+payloadBytes;
      PreparedRgbaMaterialFactory::Attach(*version,std::move(current));
    }
    // Explicitly charge all owned table payload, including vector capacity.
    if(sizeof(*version)>limits.payloadBytes-std::min(limits.payloadBytes,version->ownedPayloadBytes))
      return error(AdmissionCode::CapacityExceeded,{},sizeof(*version),limits.payloadBytes,"Current membership header exceeds capacity");
    version->ownedPayloadBytes+=sizeof(*version);
    auto charge = [&](const auto &v) {
      const uint64_t bytes = uint64_t(v.capacity()) * sizeof(v[0]);
      if (bytes > limits.payloadBytes -
                      std::min(limits.payloadBytes, version->ownedPayloadBytes))
        return false;
      version->ownedPayloadBytes += bytes;
      return true;
    };
    if (!charge(version->members) || !charge(version->draws) ||
        !charge(version->sourceDraws) || !charge(version->instances) ||
        !charge(version->geometries) || !charge(version->routes) ||
        !charge(version->alpha))
      return error(AdmissionCode::CapacityExceeded, {},
                   version->ownedPayloadBytes, limits.payloadBytes,
                   "Current membership table payload exceeds capacity");
    bool detached=false;
    if(sourceUv && anyRemapped)detached=PreparedCurrentUvFactory::TryDetach(root,limits,*version);
    if(detached){retainsCurrentProducts=false;version->certificatePreparation.firstFallback={};}
    if(sourceUv && anyRemapped && !detached) {
      // A mixed/resident-remapped membership keeps the original complete
      // current-product graph and its conservative whole-root charge.
      for(size_t i=0;i<version->members.size();++i) {
        auto &member=version->members[i];const auto &product=root.products[i];
        auto hasUvs=[](const auto &p){return std::any_of(p.opaqueSurfaces.begin(),p.opaqueSurfaces.end(),[](const auto &m){return m.hasNormalUv||m.hasPrimaryUv;});};
        if(hasUvs(*product) || hasUvs(*member.certificate)){member.certificate=product;retainsCurrentProducts=true;}
      }
    }
    if(retainsCurrentProducts) {
      // These shared products (including a possible current pose) can outlive
      // the queue's root. Charge its complete captured payload conservatively
      // once; do not lose their retention charge or copy their geometry bytes.
      const auto remaining=limits.payloadBytes-std::min(limits.payloadBytes,version->ownedPayloadBytes);
      if(root.ownedPayloadBytes>remaining)
        return error(AdmissionCode::CapacityExceeded,{},root.ownedPayloadBytes,remaining,
                     "Resident material certificate retention exceeds CPU payload capacity");
      version->ownedPayloadBytes+=root.ownedPayloadBytes;
    }
    if(sourceUv && (!anyRemapped || detached)) {if(auto e=PreparedCurrentUvFactory::Seal(root,limits,*version))return e;}
    else {
      for(size_t i=0;i<version->members.size();++i)if(version->members[i].certificate==root.products[i])++version->certificatePreparation.originalCurrent;
      version->certificatePreparation.sourceWitness=uint32_t(version->members.size())-version->certificatePreparation.originalCurrent;
      if(!sourceUv){version->certificatePreparation.fallbackReason=PreparedStaticWorld::CertificateFallback::FixedGraph;
        if(version->certificatePreparation.firstFallback.slot==UINT32_MAX)for(size_t i=0;i<root.products.size();++i)
          if(version->members[i].certificate==root.products[i]){version->certificatePreparation.firstFallback=root.products[i]->instance.handle;break;}}
    }
    version->geometryCounts.instanceCount = uint32_t(version->instances.size());
    version->geometryCounts.geometryCount =
        uint32_t(version->geometries.size());
    version->geometryCounts.currentTransformCount = version->rigidCount;
    version->geometryCounts.previousTransformCount = version->rigidCount;
    if(auto e=PrepareMaterialUvs(root,limits,*version,previousUvs))return e;
    out = std::move(version);
    return {};
  } catch(const Failure &e) {return e.error;
  } catch (const std::exception &) {
    return error(AdmissionCode::AllocationExhausted, {}, 0, 0,
                 "Current membership preparation failed");
  }
}
AdmissionError PrepareStaticMembership(const OwnedNativeRoot &root,std::shared_ptr<const PreparedStaticWorld> catalogue,
    const StaticPrepareLimits &limits,std::shared_ptr<const PreparedStaticWorld> &out,const PreparedStaticWorld *previous) {
  return PrepareStaticMembershipImpl(root,std::move(catalogue),limits,out,previous,false);
}
AdmissionError PrepareStaticRgbaMaterialVariant(const OwnedNativeRoot &root,std::shared_ptr<const PreparedStaticWorld> catalogue,
    const StaticPrepareLimits &limits,std::shared_ptr<const PreparedStaticWorld> &out,const PreparedStaticWorld *previous) {
  return PrepareStaticMembershipImpl(root,std::move(catalogue),limits,out,previous,true);
}
} // namespace renderer_clean
