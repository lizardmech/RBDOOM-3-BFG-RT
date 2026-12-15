// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ConnectedMd5Preparation.h"
// Bounded GPU deformation alongside immutable rigid storage. No native pointers,
// service calls, submissions or waits. The caller must own a writable scene slot.
namespace renderer_clean::connected {
struct Md5Dispatch176 {
  uint32_t source,output,previous,vertices,currentJoints,previousJoints,surface,flags;
  uint32_t dynamicVertex,dynamicIndex,dynamicTriangle,triangles;
  float uv0[4],uv1[4];gpu::Affine currentTransform,previousTransform;
};
static_assert(sizeof(Md5Dispatch176)==176 && offsetof(Md5Dispatch176,currentTransform)==80 &&
              offsetof(Md5Dispatch176,previousTransform)==128 && offsetof(Md5Dispatch176,uv0)==48,"retained skin dispatch176");
using Md5Key=std::tuple<uint64_t,uint64_t,uint64_t>;
inline Md5Key Md5SourceKey(SourceKey s){return {s.asset,s.reload,s.topology};}
constexpr bool Md5BlasCanUpdate(bool submittedBuild,bool bootBuild,bool recordingBoot) noexcept {
  return submittedBuild || (bootBuild && recordingBoot);
}
static_assert(!Md5BlasCanUpdate(false,false,true));
static_assert(Md5BlasCanUpdate(false,true,true));
static_assert(!Md5BlasCanUpdate(false,true,false));
static_assert(Md5BlasCanUpdate(true,false,false));

struct Md5Blas {
  nvrhi::rt::AccelStructHandle as;
  std::array<nvrhi::rt::GeometryDesc,2> geometry;
  uint32_t sectionCount=1;

  void SetGeometry(nvrhi::rt::GeometryTriangles triangles,uint32_t firstSectionIndices=0) {
    sectionCount=firstSectionIndices ? 2 : 1;
    if(firstSectionIndices) {
      auto second=triangles;
      second.indexOffset+=uint64_t(firstSectionIndices)*4;
      second.indexCount-=firstSectionIndices;
      geometry[1].setTriangles(second);
      triangles.indexCount=firstSectionIndices;
    }
    geometry[0].setTriangles(triangles);
  }

  nvrhi::rt::AccelStructDesc BuildDesc(nvrhi::rt::AccelStructBuildFlags flags) const {
    nvrhi::rt::AccelStructDesc desc;
    for(uint32_t i=0;i<sectionCount;++i)desc.addBottomLevelGeometry(geometry[i]);
    return desc.setBuildFlags(flags);
  }

  bool MatchesGeometry(const nvrhi::rt::GeometryTriangles &triangles,uint32_t split) const {
    if(sectionCount!=(split?2u:1u))return false;
    for(uint32_t i=0;i<sectionCount;++i) {
      const auto &section=geometry[i];
      const auto &t=section.geometryData.triangles;
      if(section.flags!=nvrhi::rt::GeometryFlags::None ||
         t.vertexBuffer!=triangles.vertexBuffer || t.vertexOffset!=triangles.vertexOffset ||
         t.vertexCount!=triangles.vertexCount || t.vertexStride!=triangles.vertexStride ||
         t.vertexFormat!=triangles.vertexFormat || t.indexBuffer!=triangles.indexBuffer ||
         t.indexCount!=(split ? (i==0?split:triangles.indexCount-split) : triangles.indexCount) ||
         t.indexOffset!=triangles.indexOffset+uint64_t(i)*split*4 ||
         t.indexFormat!=triangles.indexFormat)return false;
    }
    return true;
  }
  bool built=false, bootBuildRecorded=false;
  uint64_t bytes=0;
};

struct Md5GpuOwner {
  struct Source {std::shared_ptr<const PreparedSkinBind> prepared;uint32_t vertex=0,index=0;};
  struct Append {
    std::map<Md5Key,Source> next;
    std::vector<Source> additions;
    uint32_t vertices=0,indices=0;
    uint64_t bytes=0;
  };
  struct Slot {
    nvrhi::BufferHandle raw,hot,layout,hotLayout,joints,previousJoints,dispatch,route,triangles,policy;
    nvrhi::BindingSetHandle computeBinding;
    gpu::CompactPool pool;
    std::vector<gpu::Affine> currentPose,previousPose;
    std::vector<Md5Dispatch176> rows;
    Words headers;
    Md5TriangleTables triangleTables;
    std::vector<std::shared_ptr<Md5Blas>> meshes;
    using MeshKey=std::tuple<uint32_t,uint64_t,uint64_t,uint64_t,uint64_t,uint32_t>;
    std::map<MeshKey,std::shared_ptr<Md5Blas>> retained;
    uint32_t extent=0,previousExtent=0,rigids=0,triCount=0,maxVertices=0,lastRouteCount=0;
    uint32_t builds=0,updates=0,released=0,continuous=0,changedPoses=0;
    uint64_t uploadBytes=0,blasBytes=0;
  };
  OfflineContext &context;
  StaticPrepareLimits::SkinCapacity capacity;
  std::map<Md5Key,Source> sources;
  std::vector<gpu::SkinBindVertex112> bind;
  std::vector<uint32_t> indices;
  nvrhi::BufferHandle bindBuffer,indexBuffer;
  nvrhi::BindingLayoutHandle computeLayout;
  nvrhi::ComputePipelineHandle pipeline;
  std::vector<std::shared_ptr<Slot>> slots;
  uint64_t bufferBytes=0,sourceUploadBytes=0;
  uint64_t outputInitBytes=0;
  uint32_t sourceVertexCount=0,sourceIndexCount=0;
  bool sourcesUploaded=false;

  static auto BlasFlags() {
    return nvrhi::rt::AccelStructBuildFlags::AllowUpdate|
           nvrhi::rt::AccelStructBuildFlags::PreferFastTrace;
  }
  uint64_t BlasBytes()const {uint64_t bytes=0;for(const auto &slot:slots)bytes+=slot->blasBytes;return bytes;}
  static gpu::CompactPool Layout(uint32_t physical,uint32_t current,uint32_t previous) {
    gpu::CompactPool p;Check(Md5CompactLayout(physical,current,previous,p),"MD5 compact/exception sidecar addressing exceeds uint32");return p;
  }
  [[noreturn]] void Fail(const OwnedNativeRoot &root,AdmissionCode code,const char *reason,uint64_t observed=0,uint64_t limit=0)const {
    throw AdmissionError{code,root.snapshot.stamp,{},observed,limit,reason,
      "Provide complete current native MD5 poses and explicit deformation capacity; no wait, stale pose or partial publication"};
  }
  std::shared_ptr<Append> PrepareAppend(const OwnedNativeRoot &root)const {
    const auto &catalogue=root.preparedStatic->catalogue?root.preparedStatic->catalogue:root.preparedStatic;
    std::shared_ptr<Append> append;
    for(const auto &prepared:catalogue->skinSources) {
      Check(prepared && prepared->geometry && prepared->source==prepared->geometry->Source(),"MD5 append worker receipt invalid");
      const auto key=Md5SourceKey(prepared->source);const auto old=sources.find(key);
      if(old!=sources.end()){Check(old->second.prepared==prepared,"MD5 immutable source prefix changed");continue;}
      if(!append){append=std::make_shared<Append>();append->next=sources;append->vertices=sourceVertexCount;append->indices=sourceIndexCount;}
      const auto &g=prepared->geometry->Data();
      if(prepared->vertices.size()>capacity.vertices-append->vertices || g.indices.size()>capacity.indices-append->indices)
        Fail(root,AdmissionCode::CapacityExceeded,"Append-only MD5 bind/index arena is full");
      Source source{prepared,append->vertices,append->indices};
      Check(append->next.emplace(key,source).second,"Duplicate appended MD5 source identity");
      append->additions.push_back(source);append->vertices+=uint32_t(prepared->vertices.size());append->indices+=uint32_t(g.indices.size());
      append->bytes+=uint64_t(prepared->vertices.size())*112+uint64_t(g.indices.size())*4;
    }
    return append;
  }
  void Validate(const OwnedNativeRoot &root,const Append *append=nullptr)const {
    const auto &available=append?append->next:sources;
    uint64_t vertices=0,joints=0,surfaces=0,triangles=0;
    for(const auto &p:root.products) {
      if(!p->GeometryData().skinJointCount){Check(!p->skinPose,"Static source carries a skin pose");continue;}
      if(!p->skinPose || !(p->skinPose->stamp==root.snapshot.stamp) || !(p->skinPose->handle==p->instance.handle) ||
         !(p->skinPose->source==p->instance.source) || p->skinPose->jointCount!=p->GeometryData().skinJointCount ||
         p->skinPose->joints.size()!=uint64_t((p->skinPose->jointCount+1u)&~1u))
        Fail(root,AdmissionCode::InvalidEvaluation,"Current MD5 pose/source receipt mismatch");
      auto found=available.find(Md5SourceKey(p->instance.source));
      if(found==available.end())Fail(root,AdmissionCode::SourceRevisionUnready,"Required MD5 bind revision has no completed append receipt");
      if(p->GeometryData().vertices.size()!=found->second.prepared->vertices.size())
        Fail(root,AdmissionCode::SourceRevisionUnready,"MD5 bind source extent changed");
      for(const auto &m:p->opaqueSurfaces)if(m.hasPrimaryUv) {
        const auto &g=p->GeometryData();
        const auto range=std::find_if(g.surfaces.begin(),g.surfaces.end(),[&](const auto &r){return r.ordinal==m.ordinal;});
        if(range==g.surfaces.end())Fail(root,AdmissionCode::InvalidEvaluation,"MD5 primary UV surface is absent");
        for(float f:m.primaryUvMatrix)if(!std::isfinite(f))Fail(root,AdmissionCode::InvalidEvaluation,"MD5 primary UV matrix is nonfinite");
        const size_t ordinal=size_t(range-g.surfaces.begin());const auto &bounds=found->second.prepared->uvBounds.at(ordinal);
        if(range->vertexCount)for(unsigned corner=0;corner<4;++corner)for(unsigned r=0;r<2;++r) {
          const auto *row=m.primaryUvMatrix.data()+r*3;
          if(!std::isfinite(bounds[(corner&1)?2:0]*row[0]+bounds[(corner&2)?3:1]*row[1]+row[2]))
            Fail(root,AdmissionCode::InvalidEvaluation,"MD5 primary UV transform overflow");
        }
      }
      vertices+=p->GeometryData().vertices.size();joints+=p->skinPose->joints.size();
      for(const auto &joint:p->skinPose->joints)for(const auto *row:{joint.row0,joint.row1,joint.row2})
        for(int k=0;k<4;++k)if(!std::isfinite(row[k]))Fail(root,AdmissionCode::InvalidEvaluation,"MD5 pose contains nonfinite matrices");
    }
    for(const auto &draw:root.preparedStatic->draws)if(root.products[draw.parent]->skinPose && draw.indexCount){++surfaces;triangles+=draw.indexCount/3;}
    if(vertices>capacity.vertices || joints>capacity.joints || surfaces>capacity.surfaces || triangles>capacity.indices/3)
      Fail(root,AdmissionCode::CapacityExceeded,"Current MD5 deformation exceeds explicit count capacity",std::max(vertices,joints),std::max(capacity.vertices,capacity.joints));
  }
  Md5GpuOwner(OfflineContext &c,const OwnedNativeRoot &root,const StaticGpuPlan &plan,uint32_t flights,const std::string &directory)
    :context(c),capacity(plan.skinCapacity) {
    Check(capacity.vertices && capacity.indices && capacity.surfaces && capacity.joints && capacity.bytes,"Explicit complete MD5 GPU capacities required");
    for(const auto &prepared:plan.prepared->skinSources) {
      Check(prepared && prepared->geometry && prepared->source==prepared->geometry->Source(),"MD5 worker bind receipt is invalid");
      const auto &g=prepared->geometry->Data();
      if(prepared->vertices.size()>capacity.vertices-bind.size() || g.indices.size()>capacity.indices-indices.size())
        Fail(root,AdmissionCode::CapacityExceeded,"Immutable MD5 bind catalogue exceeds capacity");
      Source source{prepared,uint32_t(bind.size()),uint32_t(indices.size())};
      Check(sources.emplace(Md5SourceKey(prepared->source),source).second,"Duplicate MD5 bind catalogue identity");
      bind.insert(bind.end(),prepared->vertices.begin(),prepared->vertices.end());indices.insert(indices.end(),g.indices.begin(),g.indices.end());
    }
    Validate(root);
    sourceVertexCount=uint32_t(bind.size());sourceIndexCount=uint32_t(indices.size());
    Md5BufferPlan bufferPlan;
    if(auto error=PlanMd5Buffers(capacity,flights,bufferPlan)) {
      error.root=root.snapshot.stamp;throw error;
    }
    const auto layout=bufferPlan.pool;
    auto buffer=[&](const char *name,uint64_t bytes,uint32_t stride=0,bool build=false) {
      Check(bytes<=context.properties.limits.maxStorageBufferRange,"MD5 buffer exceeds device storage-buffer range");
      nvrhi::BufferDesc d;d.debugName=name;d.byteSize=std::max<uint64_t>(bytes,stride?stride:16);
      d.structStride=stride;d.canHaveRawViews=true;d.canHaveUAVs=true;d.isAccelStructBuildInput=build;
      d.initialState=nvrhi::ResourceStates::ShaderResource;d.keepInitialState=true;
      auto b=context.device->createBuffer(d);Check(bool(b),"MD5 GPU buffer allocation exhausted");
      bufferBytes+=context.device->getBufferMemoryRequirements(b).size;return b;
    };
    bindBuffer=buffer("append-only MD5 bind112",uint64_t(capacity.vertices)*112,112);
    indexBuffer=buffer("append-only MD5 local indices",uint64_t(capacity.indices)*4,4,true);
    std::ifstream file(directory+"/md5-skinning.spv",std::ios::binary|std::ios::ate);Check(file.good(),"Retained MD5 shader binary missing");
    const auto size=file.tellg();Check(size>0,"Retained MD5 shader binary empty");std::vector<char> binary(static_cast<size_t>(size));
    file.seekg(0);file.read(binary.data(),size);Check(file.good(),"Retained MD5 shader read failed");
    nvrhi::ShaderDesc sd(nvrhi::ShaderType::Compute);sd.entryName="main";
    auto shader=context.device->createShader(sd,binary.data(),binary.size());Check(bool(shader),"Retained MD5 skinning shader unavailable");
    nvrhi::BindingLayoutDesc ld;ld.visibility=nvrhi::ShaderType::Compute;ld.registerSpaceIsDescriptorSet=false;
    ld.bindingOffsets=nvrhi::VulkanBindingOffsets().setShaderResourceOffset(0).setUnorderedAccessViewOffset(384);
    for(uint32_t i=0;i<4;++i)ld.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(i));
    ld.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(5)).addItem(nvrhi::BindingLayoutItem::RawBuffer_UAV(9));
    computeLayout=context.device->createBindingLayout(ld);
    nvrhi::ComputePipelineDesc pd;pd.CS=shader;pd.bindingLayouts={computeLayout};pipeline=context.device->createComputePipeline(pd);
    Check(bool(pipeline),"Retained MD5 compute pipeline unavailable");
    for(uint32_t i=0;i<flights;++i) {
      auto s=std::make_shared<Slot>();s->pool=layout;
      s->raw=buffer("writable MD5 compact/exception output",layout.bytes,0,true);s->hot=buffer("MD5 HOT48",uint64_t(capacity.vertices)*48);
      s->layout=buffer("MD5 compact layout128",128,128);
      s->hotLayout=buffer("MD5-only HOT48 pool layouts",512);
      s->joints=buffer("current MD5 joint48",uint64_t(capacity.joints)*48,48);
      s->previousJoints=buffer("submitted predecessor MD5 joint48",uint64_t(capacity.joints)*48,48);
      s->dispatch=buffer("MD5 dispatch176",uint64_t(capacity.surfaces)*176,176);
      s->route=buffer("MD5 route80",uint64_t(capacity.surfaces)*80);
      s->triangles=buffer("MD5 triangle36",uint64_t(capacity.indices/3)*36);
      s->policy=buffer("MD5 candidate policy16",uint64_t(capacity.indices/3)*16);
      nvrhi::BindingSetDesc bs;bs.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(0,bindBuffer))
        .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,s->dispatch)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2,s->joints))
        .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(3,s->previousJoints)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(5,s->layout))
        .addItem(nvrhi::BindingSetItem::RawBuffer_UAV(9,s->raw));
      s->computeBinding=context.device->createBindingSet(bs,computeLayout);Check(bool(s->computeBinding),"MD5 compute descriptors exhausted");
      slots.push_back(std::move(s));
    }
    if(bufferBytes>capacity.bytes)Fail(root,AdmissionCode::GpuBudgetExceeded,"MD5 actual buffer requirements exceed explicit scope",bufferBytes,capacity.bytes);
  }
  void Attach(StaticGpuScene &scene,uint32_t slot) {
    auto &s=*slots.at(slot);scene.skinEnabled=true;scene.skinPool=s.pool;scene.skinIndices=sourceIndexCount;
    scene.buffers["md5Indices"]=indexBuffer;scene.buffers["md5Raw"]=s.raw;scene.buffers["md5Hot"]=s.hot;
    scene.buffers["md5HotPools"]=s.hotLayout;
    scene.buffers["md5Route"]=s.route;scene.buffers["md5Triangles"]=s.triangles;scene.buffers["md5Policy"]=s.policy;
  }
  bool Initialize(nvrhi::ICommandList *cmd) {
    if(sourcesUploaded)return false;
    const gpu::SkinBindVertex112 zero{};
    cmd->writeBuffer(bindBuffer,bind.empty()?&zero:bind.data(),bind.empty()?sizeof(zero):bind.size()*112);
    const uint32_t indexZero=0;cmd->writeBuffer(indexBuffer,indices.empty()?&indexZero:indices.data(),indices.empty()?4:indices.size()*4);
    for(auto &s:slots) {
      Words zeros((s->pool.bytes+3)/4);cmd->writeBuffer(s->raw,zeros.data(),s->pool.bytes);
      Words headers(size_t(capacity.surfaces)*20);cmd->writeBuffer(s->route,headers.data(),headers.size()*4);
      cmd->setBufferState(s->route,nvrhi::ResourceStates::ShaderResource);
      outputInitBytes+=s->pool.bytes+headers.size()*4;
    }
    cmd->commitBarriers();
    sourceUploadBytes=bind.size()*112+indices.size()*4;sourcesUploaded=true;
    return true;
  }
  void RecordAppend(const Append &append,nvrhi::ICommandList *cmd) {
    for(const auto &source:append.additions) {
      const auto &p=*source.prepared;const auto &g=p.geometry->Data();
      cmd->writeBuffer(bindBuffer,p.vertices.data(),p.vertices.size()*112,uint64_t(source.vertex)*112);
      cmd->writeBuffer(indexBuffer,g.indices.data(),g.indices.size()*4,uint64_t(source.index)*4);
    }
  }
  void Prepare(uint32_t slot,StaticGpuScene &scene,const OwnedNativeRoot &root,const OwnedNativeRoot *previous,const Append *append=nullptr) {
    Validate(root,append);auto &s=*slots.at(slot);
    const auto &available=append?append->next:sources;
    s.currentPose.clear();s.previousPose.clear();s.rows.clear();s.meshes.clear();
    s.triangleTables.Begin(capacity.indices/3);
    s.extent=s.previousExtent=s.rigids=s.triCount=s.maxVertices=s.builds=s.updates=s.released=s.continuous=s.changedPoses=0;s.uploadBytes=0;
    std::set<typename Slot::MeshKey> selected;
    for(const auto &draw:root.preparedStatic->draws) {
      const auto &p=*root.products[draw.parent];if(!p.skinPose || !draw.indexCount)continue;
      selected.emplace(p.instance.handle.slot,p.instance.handle.generation,p.instance.source.asset,p.instance.source.reload,p.instance.source.topology,draw.surface);
    }
    scene.deformationOwners.clear();
    for(auto i=s.retained.begin();i!=s.retained.end();)if(!selected.count(i->first)){i=s.retained.erase(i);++s.released;}else ++i;
    std::vector<uint32_t> output(root.products.size(),UINT32_MAX),joint(root.products.size(),UINT32_MAX);
    std::vector<const native_frontend::Products*> predecessor(root.products.size(),nullptr);
    const bool previousEpoch=previous && previous->snapshot.stamp.world==root.snapshot.stamp.world &&
      previous->snapshot.stamp.config==root.snapshot.stamp.config && previous->snapshot.stamp.history==root.snapshot.stamp.history;
    const Md5PreviousOwners previousOwners(previousEpoch?&previous->products:nullptr);
    std::set<typename Slot::MeshKey> previousSelected;
    if(previous && previous->preparedStatic)
      for(const auto &d:previous->preparedStatic->draws)if(d.indexCount) {
        const auto &p=*previous->products.at(d.parent);
        if(p.skinPose && d.surface<p.surfaceMaterials.size() && !p.surfaceMaterials[d.surface].diagnosticOmitted)
          previousSelected.emplace(p.instance.handle.slot,p.instance.handle.generation,p.instance.source.asset,
                                   p.instance.source.reload,p.instance.source.topology,d.surface);
      }
    for(size_t parent=0;parent<root.products.size();++parent) {
      const auto &p=*root.products[parent];if(!p.skinPose)continue;
      output[parent]=s.extent;s.extent+=uint32_t(p.GeometryData().vertices.size());
      joint[parent]=uint32_t(s.currentPose.size());s.currentPose.insert(s.currentPose.end(),p.skinPose->joints.begin(),p.skinPose->joints.end());
      predecessor[parent]=previousOwners.Find(p);
      const auto &palette=predecessor[parent]?predecessor[parent]->skinPose->joints:p.skinPose->joints;
      if(predecessor[parent] && (palette.size()!=p.skinPose->joints.size() || std::memcmp(palette.data(),p.skinPose->joints.data(),palette.size()*48)))++s.changedPoses;
      s.previousPose.insert(s.previousPose.end(),palette.begin(),palette.end());
      if(predecessor[parent])s.previousExtent=s.extent;
    }
    for(size_t i=0;i<root.preparedStatic->draws.size();++i) {
      const auto &draw=root.preparedStatic->draws[i];
      if(draw.rigid && !root.products[draw.parent]->skinPose)++s.rigids;
    }
    uint32_t rigid=0;std::map<typename Slot::MeshKey,std::shared_ptr<Md5Blas>> retained;
    std::vector<std::shared_ptr<void>> owners;
    const uint32_t skinCount=uint32_t(std::count_if(root.preparedStatic->draws.begin(),root.preparedStatic->draws.end(),[&](const auto &d){return d.indexCount && bool(root.products[d.parent]->skinPose);}));
    s.headers.assign(size_t(std::max(s.lastRouteCount,skinCount))*20,0);
    for(size_t i=0;i<root.preparedStatic->draws.size();++i) {
      const auto &draw=root.preparedStatic->draws[i];
      auto &row=scene.layout.instances.at(i);const auto &p=*root.products[draw.parent];
      if(!p.skinPose) {
        if(draw.rigid) {row.legacyCustomInstanceId=2+rigid;row.currentTransformIndex=row.previousTransformIndex=rigid++;
          scene.layout.routes[i].legacyCustomId=row.legacyCustomInstanceId;scene.hardwareRecords[i].instanceCustomIndex=row.legacyCustomInstanceId;}
        continue;
      }
      if(!draw.indexCount)continue;
      const auto &source=available.at(Md5SourceKey(p.instance.source));const auto &g=p.GeometryData();
      const auto range=std::find_if(g.surfaces.begin(),g.surfaces.end(),[&](const auto &r){return r.ordinal==draw.surface;});
      Check(range!=g.surfaces.end() && range->indexCount==draw.indexCount,"MD5 surface topology differs from native bind range");
      const uint32_t ordinal=uint32_t(s.rows.size()),base=output[draw.parent],firstTriangle=s.triCount;
      typename Slot::MeshKey key{p.instance.handle.slot,p.instance.handle.generation,p.instance.source.asset,p.instance.source.reload,p.instance.source.topology,draw.surface};
      const bool continuous=predecessor[draw.parent] && previousSelected.count(key)!=0;
      row.instanceKind=3;row.legacyCustomInstanceId=2+s.rigids+ordinal;
      row.currentTransformIndex=row.previousTransformIndex=gpu::Absent;
      row.previousPositionPool=continuous?3u:gpu::Absent;row.previousPositionBase=continuous?base:gpu::Absent;
      row.previousPositionCount=continuous?uint32_t(g.vertices.size()):0;row.continuityFlags=continuous?3u:0u;
      const auto indexBase=source.index+range->firstIndex;
      const auto vertexCount=uint32_t(g.vertices.size());
      auto &geometry=scene.layout.geometries.at(row.firstGeometry);
      geometry.attributePool=3;geometry.indexBase=indexBase;geometry.indexCount=draw.indexCount;
      geometry.positionBase=geometry.normalBase=geometry.tangentBase=geometry.bitangentBase=
          geometry.uvBase=geometry.colorBase=geometry.colorAddBase=base;
      geometry.vertexCount=vertexCount;geometry.geometryFlags=0;
      scene.layout.routes[i]={row.legacyCustomInstanceId,3,draw.indexCount/3,1,firstTriangle,draw.material,1,0};
      scene.layout.alpha[i]={indexBase,draw.indexCount,base,vertexCount,draw.indexCount/3,3,0,0};
      Md5Dispatch176 dispatch{};dispatch.source=source.vertex+range->firstVertex;dispatch.output=base+range->firstVertex;
      dispatch.previous=continuous?dispatch.output:gpu::Absent;dispatch.vertices=range->vertexCount;
      dispatch.currentJoints=joint[draw.parent];dispatch.previousJoints=continuous?dispatch.currentJoints:gpu::Absent;
      dispatch.surface=ordinal;dispatch.flags=continuous?0x11u:0;dispatch.triangles=draw.indexCount/3;
      dispatch.currentTransform=p.instance.transform;dispatch.previousTransform=continuous?predecessor[draw.parent]->instance.transform:p.instance.transform;
      dispatch.uv0[0]=dispatch.uv1[1]=1;
      for(const auto &material:p.opaqueSurfaces)if(material.ordinal==draw.surface && material.hasPrimaryUv) {
        std::copy_n(material.primaryUvMatrix.data(),3,dispatch.uv0);
        std::copy_n(material.primaryUvMatrix.data()+3,3,dispatch.uv1);
        dispatch.flags|=0x20u;
      }
      s.rows.push_back(dispatch);s.maxVertices=std::max(s.maxVertices,dispatch.vertices);s.continuous+=continuous;
      const auto material=std::find_if(p.opaqueSurfaces.begin(),p.opaqueSurfaces.end(),[&](const auto &m){return m.ordinal==draw.surface;});
      const uint32_t flags=material==p.opaqueSurfaces.end()?0u:(2u|(material->coverage?1u:0u));
      s.triangleTables.Append(draw.indexCount/3,draw.stableMaterial,draw.material,flags);
      s.triCount+=draw.indexCount/3;
      auto *header=s.headers.data()+size_t(ordinal)*20;
      header[0]=row.legacyCustomInstanceId;header[1]=indexBase;header[2]=base;header[3]=continuous?base:gpu::Absent;
      header[4]=firstTriangle;header[5]=vertexCount;header[6]=draw.indexCount;header[7]=draw.indexCount/3;
      header[8]=2u|(continuous?1u:0u);header[9]=row.stableInstanceIdLo;header[10]=row.stableInstanceIdHi;
      header[11]=uint32_t(p.instance.source.asset);header[12]=uint32_t(p.instance.source.asset>>32);
      header[13]=uint32_t(p.instance.source.reload);header[14]=uint32_t(p.instance.source.reload>>32);
      header[15]=uint32_t(root.snapshot.stamp.root);header[16]=uint32_t(root.snapshot.stamp.root>>32);header[17]=skinCount;
      auto old=s.retained.find(key);
      auto mesh=(old==s.retained.end()?std::make_shared<Md5Blas>():old->second);
      nvrhi::rt::GeometryTriangles t;t.vertexBuffer=s.raw;t.vertexOffset=Layout(capacity.vertices,0,0).streams[0].offset+uint64_t(base)*12;
      t.vertexStride=12;t.vertexCount=vertexCount;t.vertexFormat=nvrhi::Format::RGB32_FLOAT;
      t.indexBuffer=indexBuffer;t.indexOffset=uint64_t(indexBase)*4;t.indexCount=draw.indexCount;t.indexFormat=nvrhi::Format::R32_UINT;
      mesh->SetGeometry(t);
      if(!mesh->as) {
        const auto d=mesh->BuildDesc(BlasFlags());
        mesh->as=context.device->createAccelStruct(d);Check(bool(mesh->as),"MD5 BLAS allocation exhausted");
        mesh->bytes=context.device->getAccelStructMemoryRequirements(mesh->as).size;
      }
      retained.emplace(key,mesh);
      s.meshes.push_back(mesh);owners.push_back(mesh);
      auto &hardware=scene.hardwareRecords[i];hardware.instanceCustomIndex=row.legacyCustomInstanceId;
      hardware.mask=255u;
      memset(&hardware.transform,0,sizeof(hardware.transform));hardware.transform.matrix[0][0]=hardware.transform.matrix[1][1]=hardware.transform.matrix[2][2]=1;
      hardware.accelerationStructureReference=mesh->as->getDeviceAddress();
    }
    Check(s.triCount<=capacity.indices/3 && s.rows.size()<=capacity.surfaces,"MD5 route extents exceed preflight");
    s.triangleTables.Finish();
    s.pool=Layout(capacity.vertices,s.extent,s.previousExtent);s.pool.generationLo=uint32_t(root.snapshot.stamp.root);s.pool.generationHi=uint32_t(root.snapshot.stamp.root>>32);
    for(size_t i=0;i<s.rows.size();++i){s.headers[i*20+18]=s.triCount;s.headers[i*20+19]=s.previousExtent;}
    s.retained=std::move(retained);s.lastRouteCount=skinCount;s.blasBytes=0;
    for(const auto &entry:s.retained)s.blasBytes+=entry.second->bytes;
    uint64_t bytes=bufferBytes;for(const auto &slotOwner:slots)bytes+=slotOwner->blasBytes;
    if(bytes>capacity.bytes)Fail(root,AdmissionCode::GpuBudgetExceeded,"MD5 live slot BLAS/buffers exceed explicit scoped bytes",bytes,capacity.bytes);
    scene.deformationOwners=std::move(owners);scene.skinPool=s.pool;scene.skinCount=skinCount;scene.skinTriangles=s.triCount;scene.skinRigidCount=s.rigids;
    scene.skinIndices=append?append->indices:sourceIndexCount;
  }
  void Record(uint32_t slot,nvrhi::ICommandList *cmd) {
    auto &s=*slots.at(slot);auto upload=[&](nvrhi::IBuffer *buffer,const void *data,size_t bytes){if(bytes){cmd->writeBuffer(buffer,data,bytes);s.uploadBytes+=bytes;}};
    upload(s.layout,&s.pool,128);upload(s.joints,s.currentPose.data(),s.currentPose.size()*48);upload(s.previousJoints,s.previousPose.data(),s.previousPose.size()*48);
    std::array<gpu::CompactPool,4> hotPools{};
    hotPools[3]=s.pool;
    upload(s.hotLayout,hotPools.data(),512);
    upload(s.dispatch,s.rows.data(),s.rows.size()*176);upload(s.route,s.headers.data(),s.headers.size()*4);
    const auto &metadata=s.triangleTables.Metadata(),&policies=s.triangleTables.Policies();
    upload(s.triangles,metadata.data(),metadata.size()*4);upload(s.policy,policies.data(),policies.size()*4);
    if(s.rows.empty())return;
    Check(1u+(s.maxVertices-1u)/64u<=context.properties.limits.maxComputeWorkGroupCount[0] && s.rows.size()<=context.properties.limits.maxComputeWorkGroupCount[1],"MD5 batched dispatch exceeds device limits");
    nvrhi::ComputeState state;state.pipeline=pipeline;state.bindings={s.computeBinding};cmd->setComputeState(state);cmd->dispatch(1u+(s.maxVertices-1u)/64u,uint32_t(s.rows.size()),1);
    cmd->setBufferState(s.raw,nvrhi::ResourceStates::AccelStructBuildInput);cmd->setBufferState(indexBuffer,nvrhi::ResourceStates::AccelStructBuildInput);
    for(auto &mesh:s.meshes)cmd->setAccelStructState(mesh->as,nvrhi::ResourceStates::AccelStructBuildBlas);
    cmd->commitBarriers();
    VkMemoryBarrier read{VK_STRUCTURE_TYPE_MEMORY_BARRIER};read.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;read.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    VkCommandBuffer cb=cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,0,1,&read,0,nullptr,0,nullptr);
    for(auto &mesh:s.meshes)cmd->setAccelStructState(mesh->as,nvrhi::ResourceStates::AccelStructBuildBlas|nvrhi::ResourceStates::AccelStructWrite);
    cmd->commitBarriers();
    struct Restore {nvrhi::ICommandList *cmd;~Restore(){cmd->setEnableAutomaticBarriers(true);}} restore{cmd};cmd->setEnableAutomaticBarriers(false);
    for(size_t i=0;i<s.meshes.size();++i) {
      const auto &mesh=s.meshes[i];
      auto flags=BlasFlags();
      if(mesh->built) {
        flags=flags|nvrhi::rt::AccelStructBuildFlags::PerformUpdate;
        ++s.updates;
      } else {
        ++s.builds;
      }
      cmd->buildBottomLevelAccelStruct(mesh->as,mesh->geometry.data(),mesh->sectionCount,flags);
    }
    cmd->setEnableAutomaticBarriers(true);
    for(auto &mesh:s.meshes)cmd->setAccelStructState(mesh->as,nvrhi::ResourceStates::AccelStructBuildBlas);
    cmd->setBufferState(s.raw,nvrhi::ResourceStates::ShaderResource);cmd->commitBarriers();
  }
  void Submitted(uint32_t slot,Append *append=nullptr) {
    if(append){sources.swap(append->next);sourceVertexCount=append->vertices;sourceIndexCount=append->indices;}
    for(auto &mesh:slots.at(slot)->meshes)mesh->built=true;
    std::vector<gpu::SkinBindVertex112>().swap(bind);std::vector<uint32_t>().swap(indices);
  }
};
} // namespace renderer_clean::connected
