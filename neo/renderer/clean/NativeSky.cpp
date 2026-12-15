// SPDX-License-Identifier: GPL-3.0-or-later
#include "StaticWorldPrepare.h"
#include <algorithm>
#include <cstring>
#include <set>
#include <stdexcept>
namespace renderer_clean {
namespace {
uint32_t Bits(float f){uint32_t u;std::memcpy(&u,&f,4);return u;}
void Hash(uint64_t &h,uint64_t n){for(unsigned b=0;b<8;++b){h^=uint8_t(n>>(b*8));h*=1099511628211ull;}}
void Bytes(uint64_t &h,const void *p,size_t n){const auto *s=static_cast<const uint8_t*>(p);for(size_t i=0;i<n;++i){h^=s[i];h*=1099511628211ull;}}
struct Certificates {uint64_t signature=1469598103934665603ull,geometry=1469598103934665603ull,material=1469598103934665603ull,
  staticGeometry=1469598103934665603ull,staticMaterial=1469598103934665603ull,radiance=1469598103934665603ull;};
Certificates Certificate(const OwnedNativeRoot &r,const PreparedStaticWorld &p) {
  Certificates c;Hash(c.geometry,r.snapshot.stamp.world);Hash(c.staticGeometry,r.snapshot.stamp.world);
  Hash(c.radiance,r.snapshot.stamp.history);Hash(c.radiance,r.sky.material);Hash(c.radiance,r.sky.environment);Hash(c.radiance,Bits(r.sky.brightness));
  bool hasAnchor=false;
  for(const auto &ptr:r.products) {
    if(!ptr){Hash(c.geometry,UINT64_MAX);continue;}
    const auto &v=*ptr;uint64_t g=1469598103934665603ull,m=g,energy=g;
    for(uint64_t n:{v.instance.handle.world,uint64_t(v.instance.handle.slot),v.instance.handle.generation,v.instance.source.asset,v.instance.source.reload,v.instance.source.topology})Hash(g,n);
    Bytes(g,&v.instance.transform,48);Hash(g,v.completedEmptyStaticArea);
    if(v.skinPose && !v.skinPose->joints.empty())Bytes(g,v.skinPose->joints.data(),v.skinPose->joints.size()*sizeof(v.skinPose->joints[0]));
    bool anchor=false;
    for(const auto &b:v.surfaceMaterials) {
      Hash(m,b.ordinal);Hash(m,b.diagnosticOmitted);Hash(m,b.material.sky);Hash(m,b.material.staticWorldAnchor);
      Bytes(m,b.material.declaration.data(),b.material.declaration.size());
      Hash(m,b.imageRevision.identity);Hash(m,b.imageRevision.revision);
      // Current native register results can affect material response/coverage.
      if(!b.material.sky)for(float f:b.material.registers)Hash(m,Bits(f));
      anchor|=b.material.staticWorldAnchor;
      if(b.sky) {
        Hash(energy,b.ordinal);Hash(energy,b.sky->stage);Hash(energy,b.sky->enabled);Hash(energy,b.sky->vertexMode);Hash(energy,b.sky->wobbleRow);
        for(const auto *a:{&b.sky->color})for(float f:*a)Hash(energy,Bits(f));
        for(const auto *a:{&b.sky->rows,&b.sky->localRows})for(float f:*a)Hash(energy,Bits(f));
        if(b.sky->image){Hash(energy,b.sky->image->identity);Hash(energy,b.sky->image->revision);}
      }
    }
    for(const auto &o:v.opaqueSurfaces) {
      for(const auto &rev:{o.normalRevision,o.specularRevision,o.coverageRevision,o.emissionRevision}){Hash(m,rev.identity);Hash(m,rev.revision);}
      Hash(m,Bits(o.alphaCutoff));
    }
    Hash(c.geometry,g);Hash(c.material,m);Hash(c.radiance,energy);
    if(anchor){hasAnchor=true;Hash(c.staticGeometry,g);Hash(c.staticMaterial,m);}
  }
  Hash(c.signature,c.geometry);Hash(c.signature,c.material);Hash(c.signature,c.radiance);
  for(uint64_t n:{uint64_t(r.sky.sources),uint64_t(r.sky.versions),r.sky.gpuBytes,uint64_t(r.sky.cached),uint64_t(r.sky.sourceResponse),
      uint64_t(r.sky.visibility),uint64_t(r.sky.approximation),uint64_t(r.sky.activity),uint64_t(p.geometryCounts.responseCount)})Hash(c.signature,n);
  if(!hasAnchor)c.staticGeometry=c.staticMaterial=0;
  return c;
}
}
bool NativeSkyMatches(const OwnedNativeRoot &r,const PreparedStaticWorld &p,const PreparedSky &s) {
  return r.sky.Valid() && s.signature==Certificate(r,p).signature;
}
static AdmissionError PrepareNativeSkyImpl(const OwnedNativeRoot &r,const PreparedStaticWorld &p,uint64_t limit,std::shared_ptr<const PreparedSky> &out,const Certificates *checked) {
  out.reset();auto fail=[&](AdmissionCode code,const char *why){return AdmissionError{code,r.snapshot.stamp,{},0,limit,why,
    "Supply complete current native sky products and explicit CPU capacity; no stale or partial publication"};};
  if(!r.sky.Valid())return fail(AdmissionCode::CapacityUnconfigured,"Native sky controls/capacity are invalid");
  try {
    const uint64_t minimum=sizeof(PreparedSky)+uint64_t(p.geometryCounts.responseCount)*128;
    if(minimum>limit)return fail(AdmissionCode::CapacityExceeded,"Native sky material record capacity exhausted");
    auto s=std::make_shared<PreparedSky>();s->settings=r.sky;s->ownedBytes=minimum;
    const auto cert=checked?*checked:Certificate(r,p);s->signature=cert.signature;s->visibilityGeometry=cert.geometry;s->visibilityMaterial=cert.material;
    s->staticGeometry=cert.staticGeometry;s->staticMaterial=cert.staticMaterial;s->radiance=cert.radiance;
    s->records.resize(p.geometryCounts.responseCount);
    const auto &catalogue=p.catalogue?*p.catalogue:p;const auto &base=catalogue.baseStorage?*catalogue.baseStorage:catalogue;
    uint32_t first=0;
    auto defaults=[&](const PreparedStaticWorld &part){for(uint32_t flags:part.skyMaterialFlags){auto &row=s->records.at(first++);row[0]=flags;
      for(unsigned c=0;c<4;++c)row[4+c]=Bits(1);
      for(unsigned d=0;d<3;++d)row[8+d*4+d]=row[20+d*4+d]=Bits(1);}};
    defaults(base);if(catalogue.baseStorage)for(const auto &b:catalogue.rigidBatches)defaults(*b->packed);
    if(first!=s->records.size())return fail(AdmissionCode::IncompleteScene,"Native sky response/material table mismatch");
    std::set<uint32_t> seen;
    for(const auto &draw:p.draws) {
      if(!draw.indexCount)continue;
      const auto &owner=*r.products.at(draw.parent);uint32_t local=0;
      for(const auto &range:owner.GeometryData().surfaces) {
        const auto &b=owner.surfaceMaterials.at(range.ordinal);if(b.diagnosticOmitted)continue;
        if(b.material.sky) {
          if(draw.rigid || !owner.nativeStaticArea || !b.sky || !b.sky->image || !b.sky->image->gpu || b.image || b.imageRevision.Valid())
            return fail(AdmissionCode::SourceRevisionUnready,"Sky requires current owned native static-area cube data");
          const uint32_t material=base.facts.at(draw.firstTriangle+local).materialIndex;
          if(!seen.insert(material).second)return fail(AdmissionCode::InvalidIdentity,"Independent sky surfaces share a current material row");
          const auto &stage=*b.sky;auto found=std::find_if(s->cubes.begin(),s->cubes.end(),[&](const auto &i){return i->identity==stage.image->identity && i->revision==stage.image->revision;});
          const auto cube=uint32_t(found-s->cubes.begin());
          if(found==s->cubes.end()){if(cube>=r.sky.sources)return fail(AdmissionCode::CapacityExceeded,"Current sky cube membership exceeds capacity");s->cubes.push_back(stage.image);}
          auto &row=s->records.at(material);row={};row[0]=r.sky.material?3u:1u;row[1]=cube;row[2]=stage.vertexMode;row[3]=stage.wobbleRow;
          for(unsigned i=0;i<4;++i)row[4+i]=Bits(stage.enabled?stage.color[i]:0);
          for(unsigned i=0;i<12;++i){row[8+i]=Bits(stage.rows[i]);row[20+i]=Bits(stage.localRows[i]);}
          PreparedSky::Response response;response.material=material;
          for(unsigned i=0;i<4;++i)response.color[i]=r.sky.material?1.f:(stage.enabled?stage.color[i]:0);
          s->responses.push_back(response);
        }
        local+=range.indexCount/3;
      }
    }
    const uint64_t extra=s->cubes.size()*sizeof(s->cubes[0])+s->responses.size()*sizeof(PreparedSky::Response);
    if(extra>limit-minimum)return fail(AdmissionCode::CapacityExceeded,"Native sky CPU ownership capacity exhausted");
    if(!r.sky.material){s->records.resize(1);s->records[0]={};} // Exact retained disabled-provider sentinel.
    s->ownedBytes+=extra;out=std::move(s);return {};
  }catch(const std::exception &){return fail(AdmissionCode::AllocationExhausted,"Native sky preparation allocation or table mapping failed");}
}
AdmissionError PrepareNativeSky(const OwnedNativeRoot &r,const PreparedStaticWorld &p,uint64_t limit,std::shared_ptr<const PreparedSky> &out) {
  return PrepareNativeSkyImpl(r,p,limit,out,nullptr);
}
AdmissionError RefreshNativeSky(const OwnedNativeRoot &r,const PreparedStaticWorld &p,uint64_t limit,std::shared_ptr<const PreparedSky> &inout) {
  // A same-call calculation only: no pointer/stamp memo is carried to other
  // roots or to the backend, which still performs its own validation.
  if(!inout || !r.sky.Valid())return PrepareNativeSky(r,p,limit,inout);
  const auto checked=Certificate(r,p);
  if(inout->signature==checked.signature)return {};
  return PrepareNativeSkyImpl(r,p,limit,inout,&checked);
}
}
