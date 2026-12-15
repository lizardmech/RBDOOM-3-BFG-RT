// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "StaticWorldPrepare.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace renderer_clean::connected {
// The native recipe retains all declaration ordinals. A borrowed bind may
// physically contain only its selected prefix. Keep the packer's dense
// range/ordinal contract and require positive native non-draw proof for the tail.
inline bool ProjectSharedMd5Bindings(const native_frontend::Products &donor,
    native_frontend::Products &current, uint32_t nativeNonDrawn,
    uint64_t selectedIndices, uint32_t joints) {
  if(!donor.geometryRevision || !(current.instance.source==donor.instance.source) ||
     !(donor.geometryRevision->Source()==current.instance.source))return false;
  const auto &geometry=donor.GeometryData();
  const auto count=geometry.surfaces.size();
  if(!count || count!=donor.surfaceMaterials.size() || count!=donor.opaqueSurfaces.size() ||
     count!=current.opaqueSurfaces.size() || count>current.surfaceMaterials.size() ||
     current.surfaceMaterials.size()>32 || !joints || geometry.skinJointCount!=joints ||
     geometry.indices.size()!=selectedIndices)return false;
  for(size_t i=0;i<current.surfaceMaterials.size();++i) {
    const auto &binding=current.surfaceMaterials[i];
    if(binding.ordinal!=i)return false;
    if(i>=count) {
      if(!binding.diagnosticOmitted || !(nativeNonDrawn & (uint32_t(1)<<i)))return false;
      continue;
    }
    const auto &range=geometry.surfaces[i];
    const auto &resident=donor.surfaceMaterials[i];
    const auto &a=current.opaqueSurfaces[i];
    const auto &b=donor.opaqueSurfaces[i];
    if(range.ordinal!=i || !range.vertexCount || !range.indexCount || range.indexCount%3 ||
       resident.ordinal!=i || binding.diagnosticOmitted || resident.diagnosticOmitted ||
       a.ordinal!=i || b.ordinal!=i || !binding.image ||
       binding.image!=resident.image || !(binding.imageRevision==resident.imageRevision) ||
       binding.sky || resident.sky || binding.material.sky || resident.material.sky ||
       binding.material.declaration!=resident.material.declaration ||
       binding.material.stages!=resident.material.stages ||
       binding.material.diffuseStage!=resident.material.diffuseStage ||
       binding.material.selectedStages!=resident.material.selectedStages ||
       !(binding.material.registers==resident.material.registers) ||
       !a.normal || !a.specular || a.normal!=b.normal || a.specular!=b.specular ||
       !(a.normalRevision==b.normalRevision) || !(a.specularRevision==b.specularRevision) ||
       a.coverage || b.coverage || a.noEmitterShadow || b.noEmitterShadow ||
       a.emission || b.emission || a.emissionEnabled || b.emissionEnabled ||
       a.implicitSpecular!=b.implicitSpecular ||
       a.hasPrimaryUv!=b.hasPrimaryUv || a.hasNormalUv!=b.hasNormalUv ||
       a.primaryUvMatrix!=b.primaryUvMatrix || a.normalUvMatrix!=b.normalUvMatrix)return false;
  }
  current.surfaceMaterials.resize(count);
  current.geometryRevision=donor.geometryRevision;
  return true;
}

// A merged draw reuses the original bind and index stream. The first selected
// range can start anywhere, but no intervening vertices or indices may be skipped.
inline uint32_t MergedMd5Vertices(const native_frontend::Products &product,bool mixed=false) {
  if(product.opaqueSurfaces.size()<2 || !product.geometryRevision ||
     (mixed && product.opaqueSurfaces.size()!=2))return 0;
  const auto &g=product.GeometryData();
  if(!g.skinJointCount || g.surfaces.size()!=product.surfaceMaterials.size())return 0;
  uint64_t vertex=0,index=0,total=0;
  size_t binding=0;
  unsigned cutouts=0;
  for(const auto &range:g.surfaces) {
    if(range.ordinal>=product.surfaceMaterials.size())return 0;
    const auto &material=product.surfaceMaterials[range.ordinal];
    if(material.diagnosticOmitted)continue;
    if(binding>=product.opaqueSurfaces.size())return 0;
    const auto &surface=product.opaqueSurfaces[binding];
    if(surface.ordinal!=range.ordinal || (surface.coverage && !mixed) || surface.emission ||
       surface.emissionEnabled || bool(surface.coverage)!=surface.noEmitterShadow || surface.frontCutout ||
       surface.hasPrimaryUv || surface.hasNormalUv || material.sky ||
       !range.indexCount || range.indexCount%3 || !range.vertexCount)return 0;
    cutouts+=unsigned(bool(surface.coverage));
    if(binding++ && (vertex!=range.firstVertex || index!=range.firstIndex))return 0;
    vertex=uint64_t(range.firstVertex)+range.vertexCount;
    index=uint64_t(range.firstIndex)+range.indexCount;
    if(vertex>g.vertices.size() || index>g.indices.size())return 0;
    total+=range.vertexCount;
  }
  return binding==product.opaqueSurfaces.size() && cutouts==unsigned(mixed) &&
      total<=UINT32_MAX ? uint32_t(total) : 0;
}
inline uint32_t MergedOpaqueMd5Vertices(const native_frontend::Products &product) {
  return MergedMd5Vertices(product);
}

// CPU staging only. Record still uploads both complete tables into the selected
// writable GPU bundle; this cache neither certifies inputs nor tracks GPU bytes.
class Md5TriangleTables {
  std::vector<uint32_t> metadata_, policies_;
  uint32_t triangles_=0, limit_=0;
  uint64_t generated_=0, reused_=0;
  bool valid_=false, canReuse_=false, building_=false, reuseOnly_=false;
public:
  class StableState {
    friend class Md5TriangleTables;
    const Md5TriangleTables *owner_=nullptr;
    uint32_t triangles_=0,limit_=0;uint64_t generated_=0,reused_=0;
    bool valid_=false,canReuse_=false,building_=false,reuseOnly_=false;
  public:
    StableState()=default;
    StableState(const StableState&)=delete;
    StableState& operator=(const StableState&)=delete;
  };
  bool CaptureStableState(StableState &s)const noexcept {
    if(s.owner_ || !valid_ || building_ || reuseOnly_)return false;
    s.owner_=this;s.triangles_=triangles_;s.limit_=limit_;s.generated_=generated_;s.reused_=reused_;
    s.valid_=valid_;s.canReuse_=canReuse_;s.building_=building_;s.reuseOnly_=reuseOnly_;return true;
  }
  bool CanReuseRun(uint32_t first,uint32_t count,uint32_t stableMaterial,uint32_t material,uint32_t flags)const noexcept {
    if(!valid_ || building_ || count>UINT32_MAX-first)return false;
    if(!count)return true;
    const size_t end=size_t(first)+count;
    if(uint64_t(first)+count>std::numeric_limits<size_t>::max()/9)return false;
    const uint32_t m[]={0,UINT32_MAX,stableMaterial,material,1,0,0,0,0},p[]={material,1,flags,0};
    return metadata_.size()>=end*9 && policies_.size()>=end*4 &&
      std::equal(m,m+9,metadata_.begin()+size_t(first)*9) &&
      std::equal(p,p+4,policies_.begin()+size_t(first)*4) &&
      metadata_[(end-1)*9]==count-1 && policies_[(end-1)*4+3]==count-1;
  }
  bool RequireStableReuse()noexcept {
    if(!valid_ || building_ || reuseOnly_)return false;reuseOnly_=true;return true;
  }
  bool CommitStableReuse(StableState &s)noexcept {
    if(!s.owner_ || !valid_ || building_ || !reuseOnly_ ||
       metadata_.size()!=size_t(s.triangles_)*9 || policies_.size()!=size_t(s.triangles_)*4)return false;
    reuseOnly_=false;s.owner_=nullptr;return true;
  }
  bool RestoreStableState(StableState &s)noexcept {
    if(s.owner_!=this || metadata_.size()!=size_t(s.triangles_)*9 ||
       policies_.size()!=size_t(s.triangles_)*4)return false;
    triangles_=s.triangles_;limit_=s.limit_;generated_=s.generated_;reused_=s.reused_;
    valid_=s.valid_;canReuse_=s.canReuse_;building_=s.building_;reuseOnly_=s.reuseOnly_;s.owner_=nullptr;return true;
  }
  void Begin(uint32_t limit) {
    canReuse_=valid_;
    valid_=false;building_=true;triangles_=0;limit_=limit;generated_=reused_=0;
  }
  void Append(uint32_t count,uint32_t stableMaterial,uint32_t material,uint32_t flags,
              uint32_t primitiveBase=0,uint32_t triangleClass=1u) {
    if(!building_)throw std::logic_error("MD5 triangle table build was not begun");
    if(count>limit_-triangles_ || uint64_t(triangles_)+count>std::numeric_limits<size_t>::max()/9) {
      building_=false;
      throw std::length_error("MD5 triangle table exceeds checked CPU extent");
    }
    if(!count)return;
    const size_t first=triangles_,end=first+count;
    const uint32_t firstMetadata[]={primitiveBase,UINT32_MAX,stableMaterial,material,triangleClass,0,0,0,0};
    const uint32_t firstPolicy[]={material,triangleClass,flags,primitiveBase};
    // Only this class writes these arrays. Every generated surface is a run of
    // identical fixed fields with local ordinals 0..count-1 in both tables.
    // A matching first row and last local ordinal prove this whole requested
    // segment lies in that one old run; an interior boundary would restart the
    // final ordinal below count-1. A shortened final run may reuse its prefix.
    // Earlier Append calls touch disjoint prefixes, never this segment.
    const bool same=canReuse_ && metadata_.size()>=end*9 && policies_.size()>=end*4 &&
      std::equal(firstMetadata,firstMetadata+9,metadata_.begin()+first*9) &&
      std::equal(firstPolicy,firstPolicy+4,policies_.begin()+first*4) &&
      metadata_[(end-1)*9]==primitiveBase+count-1 && policies_[(end-1)*4+3]==primitiveBase+count-1;
    if(same)reused_+=count;
    else {
      if(reuseOnly_){building_=false;throw std::logic_error("Stable MD5 triangle run changed during private recording");}
      try {
        if(metadata_.size()<end*9)metadata_.resize(end*9);
        if(policies_.size()<end*4)policies_.resize(end*4);
      } catch(...) {building_=false;throw;}
      for(uint32_t triangle=0;triangle<count;++triangle) {
        auto *m=metadata_.data()+(first+triangle)*9;
        m[0]=primitiveBase+triangle;m[1]=UINT32_MAX;m[2]=stableMaterial;m[3]=material;
        m[4]=triangleClass;m[5]=m[6]=m[7]=m[8]=0;
        auto *p=policies_.data()+(first+triangle)*4;
        p[0]=material;p[1]=triangleClass;p[2]=flags;p[3]=primitiveBase+triangle;
      }
      generated_+=count;
    }
    triangles_=uint32_t(end);
  }
  void Finish() {
    if(!building_)throw std::logic_error("MD5 triangle table build was not begun");
    if(reuseOnly_ && (metadata_.size()!=size_t(triangles_)*9 || policies_.size()!=size_t(triangles_)*4)) {
      building_=false;throw std::logic_error("Stable MD5 triangle extent changed during private recording");
    }
    metadata_.resize(size_t(triangles_)*9);policies_.resize(size_t(triangles_)*4);
    valid_=true;building_=false;
  }
  const std::vector<uint32_t> &Metadata() const {
    if(!valid_)throw std::logic_error("Incomplete MD5 triangle metadata");
    return metadata_;
  }
  const std::vector<uint32_t> &Policies() const {
    if(!valid_)throw std::logic_error("Incomplete MD5 triangle policies");
    return policies_;
  }
  uint64_t GeneratedTriangles() const {return generated_;}
  uint64_t ReusedTriangles() const {return reused_;}
};

// Per-call scratch, with pointers into the caller's retained committed root.
// Exact keys and original-order ties preserve the old first-match scan.
class Md5PreviousOwners {
  using Key=std::tuple<uint64_t,uint32_t,uint64_t,uint64_t,uint64_t,uint64_t,uint32_t>;
  struct Entry {Key key;const native_frontend::Products *product;size_t ordinal;};
  std::vector<Entry> entries_;
  static Key OwnerKey(const native_frontend::Products &p) {
    return {p.instance.handle.world,p.instance.handle.slot,p.instance.handle.generation,
      p.instance.source.asset,p.instance.source.reload,p.instance.source.topology,p.skinPose->jointCount};
  }
public:
  explicit Md5PreviousOwners(const std::vector<std::shared_ptr<const native_frontend::Products>> *previous) {
    if(!previous)return;
    const auto count=std::count_if(previous->begin(),previous->end(),[](const auto &p){return p && p->skinPose;});
    entries_.reserve(size_t(count));
    for(size_t i=0;i<previous->size();++i)if((*previous)[i] && (*previous)[i]->skinPose)
      entries_.push_back({OwnerKey(*(*previous)[i]),(*previous)[i].get(),i});
    std::sort(entries_.begin(),entries_.end(),[](const auto &a,const auto &b){
      return a.key==b.key?a.ordinal<b.ordinal:a.key<b.key;
    });
  }
  const native_frontend::Products *Find(const native_frontend::Products &p) const {
    if(!p.skinPose || p.instance.discontinuity)return nullptr;
    const auto key=OwnerKey(p);
    const auto i=std::lower_bound(entries_.begin(),entries_.end(),key,[](const auto &a,const Key &b){return a.key<b;});
    return i!=entries_.end() && i->key==key?i->product:nullptr;
  }
  size_t ScratchBytes() const {return entries_.capacity()*sizeof(Entry);}
};
} // namespace renderer_clean::connected
