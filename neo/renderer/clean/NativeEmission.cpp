// SPDX-License-Identifier: GPL-3.0-or-later
#include "StaticWorldPrepare.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <tuple>
namespace renderer_clean {
namespace {
uint32_t Bits(float f){uint32_t u;std::memcpy(&u,&f,4);return u;}
float Real(uint32_t u){float f;std::memcpy(&f,&u,4);return f;}
void Hash(uint64_t &h,uint64_t n){for(unsigned b=0;b<8;++b){h^=uint8_t(n>>(b*8));h*=1099511628211ull;}}
uint64_t Signature(const OwnedNativeRoot &root,const PreparedStaticWorld &prepared) {
  uint64_t h=1469598103934665603ull;Hash(h,root.snapshot.stamp.world);
  Hash(h,root.emission.triangles);Hash(h,root.emission.combinedLights);
  Hash(h,Bits(root.emission.scale));Hash(h,Bits(root.emission.blackFloor));Hash(h,Bits(root.emission.uniformMixture));
  Hash(h,root.products.size());
  for(const auto &ptr:root.products) {
    if(!ptr){Hash(h,UINT64_MAX);continue;}
    const auto &p=*ptr;Hash(h,p.instance.handle.slot);Hash(h,p.instance.handle.generation);
    Hash(h,p.instance.source.asset);Hash(h,p.instance.source.reload);Hash(h,p.instance.source.topology);
    // Preparation reads a transform only while constructing this product's
    // emissive triangles. Keep all source/membership/draw dependencies below:
    // moving an ordinary object must not invalidate unrelated emitters, but
    // disabled or non-candidate emissive surfaces remain conservative inputs.
    const bool hasEmission=std::any_of(p.opaqueSurfaces.begin(),p.opaqueSurfaces.end(),
        [](const native_frontend::OpaqueSurface &surface){return bool(surface.emission) || (surface.emissionEnabled && surface.emissionRevision.Valid());});
    if(hasEmission)
      for(const float *r:{p.instance.transform.row0,p.instance.transform.row1,p.instance.transform.row2})for(unsigned c=0;c<4;++c)Hash(h,Bits(r[c]));
    for(const auto &e:p.opaqueSurfaces)if(e.emission || (e.emissionEnabled && e.emissionRevision.Valid())) {
      Hash(h,e.ordinal);Hash(h,e.emissionStage);Hash(h,e.emissionEnabled);Hash(h,e.emissionLightCandidate);
      Hash(h,e.emissionStageRow);Hash(h,e.singleStageRow);Hash(h,e.emissionRepeat);
      Hash(h,e.hasPrimaryUv);for(float f:e.primaryUvMatrix)Hash(h,Bits(f));
      Hash(h,e.emissionRevision.identity);Hash(h,e.emissionRevision.revision);
      for(float c:e.emissionColor)Hash(h,Bits(c));
    }
  }
  Hash(h,prepared.draws.size());
  for(size_t i=0;i<prepared.draws.size();++i) {
    const auto &d=prepared.draws[i];Hash(h,d.parent);Hash(h,d.surface);Hash(h,d.firstTriangle);Hash(h,d.firstIndex);Hash(h,d.indexCount);
    Hash(h,d.material);Hash(h,d.stableMaterial);
    Hash(h,i<prepared.instances.size()?prepared.instances[i].legacyCustomInstanceId:UINT32_MAX);
  }
  return h?h:1;
}
using Point=std::array<float,3>;
Point Minus(Point a,Point b){return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
Point Cross(Point a,Point b){return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};}
uint32_t LookupHash(uint32_t i,uint32_t p){uint32_t v=i^(p+0x9e3779b9u+(i<<6)+(i>>2));v^=v>>16;v*=0x7feb352du;v^=v>>15;v*=0x846ca68bu;return v^(v>>16);}
auto Key(const EmissionTriangle &t){return std::make_tuple(t.owner.world,t.owner.slot,t.owner.generation,t.source.asset,t.source.reload,t.source.topology,t.surface,t.primitive,t.rigid);}
bool SameSurface(const EmissionTriangle &a,const EmissionTriangle &b) {
  return a.owner==b.owner && a.source==b.source && a.surface==b.surface;
}
bool SameEmissionHistory(const RootStamp &current,const RootStamp &previous) {
  return current.Valid() && previous.Valid() && current.world==previous.world &&
      current.config==previous.config && current.history==previous.history && previous.root<current.root;
}
bool ExactOrdinalMatch(const PreparedEmission &current,const PreparedEmission &previous,uint64_t world) {
  // Optional proof budget. These limits only send work to the checked path.
  constexpr size_t maxTriangles=32768, maxGroups=4096, tableSize=2*maxGroups, maxProbes=16;
  const size_t count=current.triangles.size();
  if(!count || count!=previous.triangles.size() || count>maxTriangles ||
      count>current.settings.triangles || count>previous.settings.triangles)return false;
  // Entries are 1-based offsets into the immutable predecessor, so lookup
  // compares the complete group key without copying any owner or triangle.
  std::array<uint32_t,tableSize> groupStart{};
  size_t groups=0;
  for(size_t i=0;i<count;++i) {
    const auto &old=previous.triangles[i];
    const auto &now=current.triangles[i];
    if(!SameSurface(old,now) || old.primitive!=now.primitive || old.rigid!=now.rigid || old.primitive==UINT32_MAX)return false;
    if(i && SameSurface(old,previous.triangles[i-1]) && old.rigid==previous.triangles[i-1].rigid) {
      if(old.primitive<=previous.triangles[i-1].primitive)return false;
      continue;
    }
    if(old.owner.world!=world || old.owner.slot==UINT32_MAX || !old.owner.generation ||
        !old.source.Valid() || old.surface==UINT32_MAX || ++groups>maxGroups)return false;
    uint64_t hash=1469598103934665603ull;
    Hash(hash,old.owner.world);Hash(hash,old.owner.slot);Hash(hash,old.owner.generation);
    Hash(hash,old.source.asset);Hash(hash,old.source.reload);Hash(hash,old.source.topology);Hash(hash,old.surface);
    Hash(hash,old.rigid?1u:0u);
    size_t bucket=size_t(hash)&(tableSize-1), probes=0;
    while(groupStart[bucket]) {
      const auto &prevGroup = previous.triangles[groupStart[bucket]-1];
      if((SameSurface(old,prevGroup) && old.rigid==prevGroup.rigid) || ++probes==maxProbes)return false;
      bucket=(bucket+1)&(tableSize-1);
    }
    groupStart[bucket]=uint32_t(i+1);
  }
  // Both streams are exactly equal, so proving uniqueness here proves it for
  // the current stream as well, even when the input pointer is identical.
  return true;
}
bool PackTriangle(EmissionTriangle &e, const Point (&points)[3],
                  const std::array<float,2> (&uv)[3], const float *color,
                  float lum, uint32_t material, uint32_t stableMaterial, uint32_t custom,
                  uint32_t canonical, uint32_t texture, uint32_t width, uint32_t height,
                  bool reverseNormal, bool rigid) {
  auto normal=Cross(Minus(points[1],points[0]),Minus(points[2],points[0]));
  const float twiceArea=std::sqrt(normal[0]*normal[0]+normal[1]*normal[1]+normal[2]*normal[2]);
  if(!std::isfinite(twiceArea) || twiceArea<=1e-6f)return false;
  if (reverseNormal) for (auto &c : normal) c = -c;
  const float area=twiceArea*.5f,weight=area*lum;
  uint64_t identity=1469598103934665603ull;
  for(uint64_t word:{e.owner.world,uint64_t(e.owner.slot),e.owner.generation,e.source.asset,e.source.reload,e.source.topology,uint64_t(e.surface),uint64_t(e.primitive)})Hash(identity,word);
  if (rigid) Hash(identity, 1);
  auto &l=e.record;l.type=1;l.sourceIndex=0u;l.flags=2u|8u|0x20000u;
  l.materialOrLightId=material;l.instanceId=custom;l.primitiveIndex=canonical;
  l.identityA=uint32_t(identity);l.identityB=uint32_t(identity>>32);l.padding0=1;l.previousIndex=UINT32_MAX;
  for(unsigned c=0;c<3;++c){l.positionAndRadius[c]=(points[0][c]+points[1][c]+points[2][c])/3;l.normalAndArea[c]=normal[c]/twiceArea;l.radianceAndLuminance[c]=color[c];}
  l.normalAndArea[3]=area;l.radianceAndLuminance[3]=lum;l.sourceWeight=lum>0.f?std::max(weight,std::max(lum,1e-6f)):0.f;
  l.uvOrDoomParams[0]=std::min({uv[0][0],uv[1][0],uv[2][0]});l.uvOrDoomParams[1]=std::min({uv[0][1],uv[1][1],uv[2][1]});
  l.uvOrDoomParams[2]=std::max({uv[0][0],uv[1][0],uv[2][0]});l.uvOrDoomParams[3]=std::max({uv[0][1],uv[1][1],uv[2][1]});
  auto &r=e.replay;
  for(unsigned c=0;c<3;++c){r[c]=Bits(l.positionAndRadius[c]);r[4+c]=Bits(l.normalAndArea[c]);r[16+c]=Bits(color[c]);}
  r[3]=Bits(area);r[7]=r[19]=Bits(lum);for(unsigned c=0;c<4;++c)r[8+c]=Bits(l.uvOrDoomParams[c]);
  r[12]=Bits((uv[0][0]+uv[1][0]+uv[2][0])/3);r[13]=Bits((uv[0][1]+uv[1][1]+uv[2][1])/3);r[14]=r[20]=Bits(weight);r[22]=Bits(area);
  r[24]=material;r[25]=l.instanceId;r[26]=l.primitiveIndex;r[27]=l.flags|(1u<<30);r[28]=texture;
  r[29]=width;
  r[30]=height;
  r[31]=stableMaterial;r[32]=gpu::Absent;r[33]=l.identityA;r[34]=l.identityB;
  auto &a=e.geometry;
  for(unsigned vertex=0;vertex<3;++vertex)for(unsigned c=0;c<3;++c)a[vertex*4+c]=Bits(points[vertex][c]);
  a[3]=Bits(uv[0][0]);a[7]=Bits(uv[0][1]);a[11]=Bits(uv[1][0]);a[12]=Bits(uv[1][1]);a[13]=l.identityA;a[14]=l.identityB;a[15]=0x47505545u;
  return true;
}
const uint32_t *MaterialResponse(const PreparedStaticWorld &catalogue,uint32_t material) {
  const uint32_t *out=nullptr;uint64_t first=0;
  auto visit=[&](const PreparedStaticWorld &part) {
    const uint64_t count=part.responses.size()/28;
    if(material>=first && material-first<count)out=part.responses.data()+size_t(material-first)*28;
    first+=count;
  };
  visit(catalogue.baseStorage?*catalogue.baseStorage:catalogue);
  if(catalogue.baseStorage)for(const auto &batch:catalogue.rigidBatches)visit(*batch->packed);
  return out;
}
}
bool BuildRigidEmissionTriangle(const RigidEmissionTriangle &local, const gpu::Affine &transform,
                               const InstanceHandle &owner, const SourceKey &source, uint32_t custom,
                               EmissionTriangle &out, const std::array<float,3> &entityRgb,
                               bool allowZeroRadiance) {
  const auto &color = local.usesEntityRgb ? entityRgb : local.color;
  const float luminance = color[0]*.2126f + color[1]*.7152f + color[2]*.0722f;
  if (!std::isfinite(luminance) || luminance < 0.0f || (!allowZeroRadiance && !(luminance > 0.0f))) return false;
  Point points[3];
  std::array<float,2> uv[3];
  const float *rows[] = {transform.row0, transform.row1, transform.row2};
  for (unsigned corner=0; corner<3; ++corner) {
    const auto &p = local.points[corner];
    for (unsigned r=0; r<3; ++r)
      points[corner][r] = rows[r][0]*p[0] + rows[r][1]*p[1] + rows[r][2]*p[2] + rows[r][3];
    uv[corner] = local.uv[corner];
  }
  out.owner = owner;
  out.source = source;
  out.surface = local.surface;
  out.primitive = local.primitive;
  out.rigid = true;
  out.editorMaterialKey = local.editorMaterialKey;
  out.panelStages = local.panelStages;
  out.emissionRepeat = local.emissionRepeat;
  const bool packed = PackTriangle(out, points, uv, color.data(), luminance, local.material,
                      local.stableMaterial, custom, local.canonical, local.texture,
                      local.width, local.height, local.reverseNormal, true);
  // The replay's redundant UV bounds lanes hold local phase for each corner.
  // The light record itself retains its bounds. Never use transformed positions.
  if (packed && local.flowSlot != gpu::Absent) {
    for (unsigned i=0;i<3;++i) {
      const auto &p=local.points[i];
      out.replay[8+i]=Bits(gpu::FlowPhase(p[0],p[1],p[2],local.flowDomain));
    }
    out.replay[11]=local.flowSlot;
    out.replay[27]|=0x10000000u;
  }
  if (packed && local.layered)
    out.replay[32] = (custom - 2u) * gpu::RigidConditionalBindingsPerSlot + local.conditionalBinding;
  return packed;
}

// Triangle choice uses an untextured proposal from authored stage colors.
// Retain those colors for owner modulation and replay. GPU region weights
// use the filtered, decoded endpoint evaluator, as does the sampled radiance.
bool NormalizeEmissionDistribution(PreparedEmission &prepared) {
  float totalWeight=0,totalArea=0;
  uint32_t activeCount=0;
  for(const auto &t:prepared.triangles){
    const float w=Real(t.replay[20]);
    if(w>0.f){totalWeight+=w;++activeCount;}
    totalArea+=t.record.normalAndArea[3];
  }
  if(!std::isfinite(totalWeight)||!std::isfinite(totalArea))return false;
  for(auto &t:prepared.triangles) {
    const float w=Real(t.replay[20]);
    const float uniform=activeCount?(1.f/float(activeCount)):0.f;
    const float power=(w>0.f && totalWeight>1e-8f)?(w/totalWeight):0.f;
    t.record.sourcePdf=w>0.f?((1-prepared.settings.uniformMixture)*power+prepared.settings.uniformMixture*uniform):0.f;
    t.replay[21]=t.replay[15]=Bits(t.record.sourcePdf);t.replay[23]=Bits(totalArea>1e-8f?t.record.normalAndArea[3]/totalArea:0);
  }
  return true;
}

bool NativeEmissionMatches(const OwnedNativeRoot &root,const PreparedStaticWorld &prepared,const PreparedEmission &e) {
  return root.emission.Valid() && e.signature==Signature(root,prepared);
}
AdmissionError PrepareNativeEmission(const OwnedNativeRoot &root,const PreparedStaticWorld &prepared,uint64_t byteLimit,
                                     std::shared_ptr<const PreparedEmission> &out) {
  out.reset();
  auto fail=[&](AdmissionCode code,const char *why,uint64_t n=0,uint64_t cap=0){return AdmissionError{code,root.snapshot.stamp,{},n,cap,why,"Supply complete current static/rigid emission products and explicit capacity; no stale or partial publication"};};
  if(!root.emission.Valid())return fail(AdmissionCode::CapacityUnconfigured,"Emissive preparation settings/capacity unavailable");
  try {
    auto next=std::make_shared<PreparedEmission>();next->settings=root.emission;next->signature=Signature(root,prepared);
    const auto &catalogue=prepared.catalogue?*prepared.catalogue:prepared;
    const auto &base=catalogue.baseStorage?*catalogue.baseStorage:catalogue;
    if(prepared.draws.size()!=prepared.instances.size())return fail(AdmissionCode::IncompleteScene,"Emission draw/instance mapping is incomplete");
    std::set<uint32_t> materials;
    uint64_t bytes=sizeof(PreparedEmission);
    for(size_t di=0;di<prepared.draws.size();++di) {
      const auto &draw=prepared.draws[di];
      if(!draw.indexCount)continue;
      if(draw.parent>=root.products.size() || !root.products[draw.parent])return fail(AdmissionCode::IncompleteScene,"Emission parent is absent");
      const auto &p=*root.products[draw.parent];const auto &g=p.GeometryData();
      uint32_t localTriangle=0;
      for(const auto &range:g.surfaces) {
        if(draw.rigid && draw.surface!=range.ordinal)continue;
        const auto &binding=p.surfaceMaterials.at(range.ordinal);
        if(binding.diagnosticOmitted)continue;
        const native_frontend::OpaqueSurface *em=nullptr;
        for(const auto &o:p.opaqueSurfaces)if(o.ordinal==range.ordinal && (o.emission || (o.emissionEnabled && o.emissionRevision.Valid())))em=&o;
        if(!em){localTriangle+=range.indexCount/3;continue;}
        if(g.skinJointCount || (!p.nativeStaticArea && !draw.rigid))return fail(AdmissionCode::UnsupportedGeometry,"Emission requires supported static or object-local rigid geometry; MD5 emission is unavailable");
        if(!em->emissionRevision.Valid() || (em->emission && !(em->emissionRevision==em->emission->revision)) ||
           em->emissionStage>=binding.material.stages)return fail(AdmissionCode::SourceRevisionUnready,"Current emissive image/stage revision is unavailable");
        gpu::TriangleFact fact{};
        if(draw.rigid) {fact.materialIndex=draw.material;fact.stableMaterialId=draw.stableMaterial;}
        else {
          if(uint64_t(draw.firstTriangle)+localTriangle>=base.facts.size())return fail(AdmissionCode::UnsupportedGeometry,"Static emissive source triangle mapping is unavailable");
          fact=base.facts[draw.firstTriangle+localTriangle];
        }
        const auto *response=MaterialResponse(catalogue,fact.materialIndex);
        if(!response || response[12]==gpu::Absent)return fail(AdmissionCode::SourceRevisionUnready,"Current emissive material/image response is not resident");
        if(!materials.insert(fact.materialIndex).second)return fail(AdmissionCode::InvalidIdentity,"Different emissive surfaces share one dynamic material row");
        EmissionMaterialUpdate update;update.material=fact.materialIndex;update.stage=em->emissionStage;
        update.owner=p.instance.handle;update.source=p.instance.source;update.surface=range.ordinal;update.image=em->emissionRevision;
        for(unsigned c=0;c<3;++c){if(!std::isfinite(em->emissionColor[c]) || em->emissionColor[c]<0)return fail(AdmissionCode::InvalidEvaluation,"Invalid current emissive color");update.color[c]=em->emissionEnabled?em->emissionColor[c]:0;}
        if(bytes>byteLimit || sizeof(update)>byteLimit-bytes)return fail(AdmissionCode::CapacityExceeded,"Emission material payload capacity exhausted",bytes,byteLimit);
        bytes+=sizeof(update);next->materials.push_back(update);
        const float lum=update.color[0]*.2126f+update.color[1]*.7152f+update.color[2]*.0722f;
        for(uint32_t t=0;t<range.indexCount/3 && em->emissionEnabled && em->emissionLightCandidate && (lum>0 || em->emissionStageRow!=gpu::Absent);++t) {
          if(next->triangles.size()>=root.emission.triangles)return fail(AdmissionCode::CapacityExceeded,"Explicit emissive triangle capacity exhausted",next->triangles.size()+1,root.emission.triangles);
          if(bytes>byteLimit || sizeof(EmissionTriangle)>byteLimit-bytes)return fail(AdmissionCode::CapacityExceeded,"Emission triangle CPU payload capacity exhausted",bytes,byteLimit);
          EmissionTriangle e;e.owner=p.instance.handle;e.source=p.instance.source;e.surface=range.ordinal;e.primitive=t;
          e.editorMaterialKey=uint16_t(response[25]>>16);
          e.panelStages=em->singleStageRow?1:0;
          e.emissionRepeat=em->emissionRepeat;
          Point points[3];std::array<float,2> uv[3];
          for(unsigned corner=0;corner<3;++corner) {
            const uint32_t index=g.indices.at(range.firstIndex+t*3+corner);const auto &v=g.vertices.at(index);
            const float *rows[]={p.instance.transform.row0,p.instance.transform.row1,p.instance.transform.row2};
            for(unsigned r=0;r<3;++r)points[corner][r]=rows[r][0]*v.position[0]+rows[r][1]*v.position[1]+rows[r][2]*v.position[2]+rows[r][3];
            uv[corner]={v.uv[0],v.uv[1]};
            if(em->hasPrimaryUv)for(unsigned r=0;r<2;++r) {
              uv[corner][r]=v.uv[0]*em->primaryUvMatrix[r*3]+v.uv[1]*em->primaryUvMatrix[r*3+1]+em->primaryUvMatrix[r*3+2];
              if(!std::isfinite(uv[corner][r]))return fail(AdmissionCode::InvalidEvaluation,"Emissive primary-UV transform overflow");
            }
          }
          if (!PackTriangle(e, points, uv, update.color.data(), lum, fact.materialIndex,
                  fact.stableMaterialId, prepared.instances[di].legacyCustomInstanceId,
                  draw.rigid?t:localTriangle+t, response[12],
                  em->emission ? em->emission->width : std::max(1u, em->emissionWidth),
                  em->emission ? em->emission->height : std::max(1u, em->emissionHeight), false, false))
            continue;
          if (em->flowSlot != gpu::Absent) {
            for (unsigned i=0;i<3;++i) {
              const auto &pos=g.vertices.at(g.indices.at(range.firstIndex+t*3+i)).position;
              e.replay[8+i]=Bits(gpu::FlowPhase(pos[0],pos[1],pos[2],em->flowDomain));
            }
            e.replay[11]=em->flowSlot;
            e.replay[27]|=0x10000000u;
          }
          if (em->emissionStageRow != gpu::Absent) e.replay[32] = em->emissionStageRow;
          e.record.sourceIndex=uint32_t(next->triangles.size());
          bytes+=sizeof(e);next->triangles.push_back(std::move(e));
          if(draw.rigid)++next->rigidTriangles;else ++next->staticTriangles;
        }
        localTriangle+=range.indexCount/3;
      }
    }
    if (!NormalizeEmissionDistribution(*next))
      return fail(AdmissionCode::InvalidEvaluation,"Emissive proposal power/area overflow");
    // Material bytes have a separate dependency from world-space emitter
    // geometry. Movement alone must not allocate/copy a response buffer.
    uint64_t materialSignature=1469598103934665603ull;Hash(materialSignature,root.snapshot.stamp.world);
    for(const auto &m:next->materials) {
      Hash(materialSignature,m.material);Hash(materialSignature,m.stage);
      Hash(materialSignature,m.owner.slot);Hash(materialSignature,m.owner.generation);
      Hash(materialSignature,m.source.asset);Hash(materialSignature,m.source.reload);Hash(materialSignature,m.source.topology);
      Hash(materialSignature,m.surface);Hash(materialSignature,m.image.identity);Hash(materialSignature,m.image.revision);
      for(float c:m.color)Hash(materialSignature,Bits(c));
    }
    next->materialSignature=materialSignature?materialSignature:1;
    next->ownedBytes=bytes;out=std::move(next);return {};
  } catch(const std::exception &) {return fail(AdmissionCode::AllocationExhausted,"Emission preparation input/extent or allocation failed");}
}
namespace {
bool PackCombinedEmissionLightsImpl(const PreparedEmission *current,const PreparedEmission *previous,
                                    const SphereLightTable &analytic,CombinedEmissionLights &out,
                                    uint64_t ordinalWorld,bool *usedOrdinal=nullptr) {
  if(usedOrdinal)*usedOrdinal=false;
  out={};
  try {
    const uint32_t n=current?uint32_t(current->triangles.size()):0,old=previous?uint32_t(previous->triangles.size()):0;
    if(current && (!current->settings.Valid() || uint64_t(n)+analytic.records.size()>current->settings.combinedLights))return false;
    out.emissiveCount=n;auto &p=out.packed;p.currentEligibleCount=n+analytic.currentEligibleCount;
    p.previousToCurrent.assign(size_t(old)+analytic.previousToCurrent.size(),UINT32_MAX);
    p.currentToPrevious.assign(size_t(n)+analytic.currentToPrevious.size(),UINT32_MAX);
    const bool exact=ordinalWorld && current && previous && ExactOrdinalMatch(*current,*previous,ordinalWorld);
    if(usedOrdinal)*usedOrdinal=exact;
    using TriangleKey=decltype(Key(EmissionTriangle{}));
    std::optional<std::map<TriangleKey,uint32_t>> before;
    std::optional<std::set<TriangleKey>> seen;
    if(!exact) {
      before.emplace();
      if(previous)for(uint32_t i=0;i<old;++i)if(!before->emplace(Key(previous->triangles[i]),i).second)return false;
      seen.emplace();
    }
    float cumulative=0;
    for(uint32_t i=0;i<n;++i) {
      const auto &t=current->triangles[i];
      uint32_t j=i;
      if(!exact) {
        const auto key=Key(t);
        if(!seen->insert(key).second)return false;
        const auto found=before->find(key);
        j=found==before->end()?UINT32_MAX:found->second;
      }
      auto l=t.record;
      l.sourceIndex=i;
      l.flags|=1u<<24;
      if(j!=UINT32_MAX) {
        const auto &b=previous->triangles[j];
        if(l.identityA!=b.record.identityA || l.identityB!=b.record.identityB)return false;
        l.previousIndex=j;p.previousToCurrent[j]=i;p.currentToPrevious[i]=j;
        const bool shape=t.geometry!=b.geometry;
        const bool energy=std::memcmp(l.radianceAndLuminance,b.record.radianceAndLuminance,16)!=0;
        l.padding0|=shape?2u:0u;l.padding0|=energy?4u:0u;
        const bool changed=shape || energy || l.sourcePdf!=b.record.sourcePdf || l.sourceWeight!=b.record.sourceWeight;
        l.flags|=changed?1u<<26:1u<<25;
      } else l.flags|=1u<<26;
      p.records.push_back(l);out.replay.insert(out.replay.end(),t.replay.begin(),t.replay.end());out.geometry.insert(out.geometry.end(),t.geometry.begin(),t.geometry.end());
      if(l.sourcePdf>0){cumulative+=l.sourcePdf;out.cdf.insert(out.cdf.end(),{i,Bits(cumulative),t.replay[20],i});++out.cdfCount;}
    }
    if(out.cdfCount)out.cdf[(out.cdfCount-1)*4+1]=Bits(1);
    if(n) {
      uint32_t capacity=1;while(capacity<uint64_t(n)*4){if(capacity>UINT32_MAX/2)return false;capacity*=2;}
      out.lookupCapacity=capacity;out.lookup.assign(size_t(capacity)*5,0);
      for(uint32_t i=0;i<n;++i){const auto &l=p.records[i];uint32_t slot=LookupHash(l.instanceId,l.primitiveIndex)&(capacity-1),probe=0;
        while(out.lookup[size_t(slot)*5+3] && probe<16){slot=(slot+1)&(capacity-1);++probe;}
        if(probe==16)return false;const size_t b=size_t(slot)*5;
        out.lookup[b]=l.instanceId;out.lookup[b+1]=l.primitiveIndex;out.lookup[b+2]=i;out.lookup[b+3]=1;out.lookup[b+4]=Bits(l.sourcePdf);
      }
    }
    for(size_t i=0;i<analytic.records.size();++i){auto l=analytic.records[i];if(l.previousIndex!=UINT32_MAX)l.previousIndex+=old;p.records.push_back(l);}
    for(size_t i=0;i<analytic.previousToCurrent.size();++i)if(analytic.previousToCurrent[i]!=UINT32_MAX)p.previousToCurrent[old+i]=n+analytic.previousToCurrent[i];
    for(size_t i=0;i<analytic.currentToPrevious.size();++i)if(analytic.currentToPrevious[i]!=UINT32_MAX)p.currentToPrevious[n+i]=old+analytic.currentToPrevious[i];
    return true;
  }catch(const std::exception &){out={};return false;}
}
}
bool PackCombinedEmissionLights(const PreparedEmission *current,const PreparedEmission *previous,
                                const SphereLightTable &analytic,CombinedEmissionLights &out) {
  return PackCombinedEmissionLightsImpl(current,previous,analytic,out,0);
}
bool PackCombinedEmissionLightsWithOrdinalMatch(const PreparedEmission *current,const PreparedEmission *previous,
                                                const SphereLightTable &analytic,CombinedEmissionLights &out,
                                                const RootStamp &currentStamp,const RootStamp &previousStamp,bool *usedOrdinal) {
  return PackCombinedEmissionLightsImpl(current,previous,analytic,out,
      SameEmissionHistory(currentStamp,previousStamp)?currentStamp.world:0,usedOrdinal);
}
}
