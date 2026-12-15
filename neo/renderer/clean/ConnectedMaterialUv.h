// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Current attribute delivery only. The existing writable frame lease protects
// these buffers. Immutable source positions/BLAS and native owners are untouched.
namespace renderer_clean::connected {
struct MaterialUvGpu {
  std::map<std::string,nvrhi::BufferHandle> buffers;
  std::vector<std::pair<nvrhi::BufferHandle,uint64_t>> allocations;
  uint64_t bytes=0,uploadBytes=0,copyBytes=0;
  std::shared_ptr<const PreparedStaticWorld::MaterialUvs> lastData;
  std::shared_ptr<const PreparedStaticWorld::MaterialUvs> stagedData;
  std::array<gpu::CompactPool,4> lastLayouts{};
  std::array<gpu::CompactPool,4> stagedLayouts{};
  bool ready0=false,ready2=false;
  void Collect() {
    allocations.erase(std::remove_if(allocations.begin(),allocations.end(),[&](const auto &a){
      const auto refs=a.first->AddRef();a.first->Release();
      if(refs!=2)return false;bytes-=a.second;return true;
    }),allocations.end());
  }
  static bool Placement(const PreparedStaticWorld::UvMember &a,const PreparedStaticWorld::UvMember &b) {
    return a.pool==b.pool && a.source==b.source && a.sourceVertexBase==b.sourceVertexBase &&
      a.vertexBase==b.vertexBase && a.vertexCount==b.vertexCount;
  }
  bool WriteUv(const PreparedStaticWorld::UvMember &m)const {
    if(m.pool==3 || !(m.pool==0?ready0:ready2) || !lastData)return true;
    return std::none_of(lastData->members.begin(),lastData->members.end(),[&](const auto &old){return Placement(m,old) && m.planes==old.planes;});
  }
  bool SameRegions(const PreparedStaticWorld::MaterialUvs &data,unsigned pool)const {
    if(!(pool==0?ready0:ready2) || !lastData)return false;
    auto old=lastData->members.begin();
    for(const auto &m:data.members)if(m.pool==pool) {
      while(old!=lastData->members.end() && old->pool!=pool)++old;
      if(old==lastData->members.end() || !Placement(m,*old))return false;
      ++old;
    }
    return std::none_of(old,lastData->members.end(),[&](const auto &m){return m.pool==pool;});
  }
  static gpu::CompactPool Layout(gpu::CompactPool source,uint32_t extent) {
    uint64_t offset=0;source.flags|=2;source.extent=extent;source.previousExtent=0;
    for(unsigned a=0;a<8;++a) {
      auto &s=source.streams[a];
      if(a==gpu::PreviousPosition || (s.offset==gpu::Absent && a!=gpu::NormalUv)){s={gpu::Absent,gpu::Strides[a],0};continue;}
      Check(offset<=UINT32_MAX && uint64_t(extent)*gpu::Strides[a]<=UINT32_MAX-offset,"Current UV compact layout overflow");
      s={uint32_t(offset),gpu::Strides[a],extent};offset+=uint64_t(extent)*s.stride;
    }
    offset=(offset+15)&~15ull;Check(offset<=UINT32_MAX,"Current UV raw bytes overflow");source.bytes=uint32_t(offset);return source;
  }
  bool Prepare(OfflineContext &c,StaticGpuScene &scene,OfflineResources &r,const OwnedNativeRoot &root,uint64_t remaining,DescriptorEvents *events=nullptr) {
    return Prepare(c,scene,r,root,*root.preparedStatic,remaining,events);
  }
  bool Prepare(OfflineContext &c,StaticGpuScene &scene,OfflineResources &r,const OwnedNativeRoot &root,const PreparedStaticWorld &prepared,uint64_t remaining,DescriptorEvents *events=nullptr) {
    const auto next=prepared.materialUvs;const auto old=scene.materialUvs;
    bool changed=bool(next)!=bool(old) || (next && old && (next->staticPool!=old->staticPool || next->rigidPool!=old->rigidPool));
    if(changed)DescriptorMark(events,DescriptorEvent::UvMode);
    if(!next){scene.materialUvs.reset();scene.materialHotExtent=0;return changed;}
    Check(next->stamp.world==root.snapshot.stamp.world && next->stamp.config==root.snapshot.stamp.config && next->stamp.history==root.snapshot.stamp.history,
      "Current UV worker domain is stale"); // Exact current matrices/source revisions were checked against preparation above.
    std::map<std::string,nvrhi::BufferHandle> additions;uint64_t added=0;
    auto need=[&](const char *name,uint64_t count,uint32_t stride=0) {
      count=std::max<uint64_t>(count,stride?stride:16); // Typed physical padding is separate from logical zero.
      auto oldBuffer=buffers.find(name);if(oldBuffer!=buffers.end() && oldBuffer->second->getDesc().byteSize>=count)return;
      if(count>c.properties.limits.maxStorageBufferRange || added>remaining || count>remaining-added)
        throw AdmissionError{AdmissionCode::GpuBudgetExceeded,root.snapshot.stamp,{},count,remaining,"Current UV version exceeds explicit GPU scope or device range","Supply explicit scoped capacity; no stale attribute fallback"};
      nvrhi::BufferDesc d;d.debugName=name;d.byteSize=count;d.structStride=stride;d.canHaveRawViews=d.canHaveUAVs=true;
      d.initialState=nvrhi::ResourceStates::ShaderResource;d.keepInitialState=true;
      auto buffer=c.device->createBuffer(d);
      if(!buffer)throw AdmissionError{AdmissionCode::AllocationExhausted,root.snapshot.stamp,{},count,remaining,"Current UV buffer allocation failed","Provide available GPU memory within explicit scope; no partial scene"};
      const auto allocation=c.device->getBufferMemoryRequirements(buffer).size;
      if(allocation>remaining-added)throw AdmissionError{AdmissionCode::GpuBudgetExceeded,root.snapshot.stamp,{},added+allocation,remaining,"Current UV allocation alignment exceeds scoped capacity","Supply explicit scoped capacity"};
      added+=allocation;additions.emplace(name,std::move(buffer));
    };
    auto pools=r.input.pools;
    if(next->staticPool){pools[0]=Layout(pools[0],pools[0].extent);need("materialRaw0",pools[0].bytes);need("materialHot0",uint64_t(pools[0].extent)*48,48);}
    if(next->rigidPool){pools[2]=Layout(pools[2],next->rigidVertices);need("materialRaw2",pools[2].bytes);need("materialHot2",uint64_t(pools[2].extent)*48,48);need("materialIndices2",next->indices.size()*4);}
    need("materialHotPools",512);
    allocations.reserve(allocations.size()+additions.size());
    for(unsigned pool:{0u,2u})if(pool==0?next->staticPool:next->rigidPool) {
      if(std::memcmp(&pools[pool],&lastLayouts[pool],112)) {if(pool==0)ready0=false;else ready2=false;}
      pools[pool].generationLo=uint32_t(root.snapshot.stamp.root);pools[pool].generationHi=uint32_t(root.snapshot.stamp.root>>32);
    }
    if(!additions.empty())DescriptorMark(events,DescriptorEvent::UvBuffer);
    for(auto &item:additions){if(item.first=="materialRaw0" || item.first=="materialHot0")ready0=false;if(item.first=="materialRaw2" || item.first=="materialHot2")ready2=false;
      allocations.push_back({item.second,c.device->getBufferMemoryRequirements(item.second).size});buffers[item.first]=std::move(item.second);changed=true;}
    bytes+=added;for(const auto &item:buffers)scene.buffers[item.first]=item.second;
    scene.materialUvs=next;scene.materialPools=pools;scene.materialHotExtent=std::max(next->staticPool?pools[0].extent:0,next->rigidPool?pools[2].extent:0);
    for(const auto &draw:next->draws) {
      Check(draw.draw<scene.layout.instances.size(),"Current UV draw address invalid");
      auto &row=scene.layout.instances[draw.draw];auto &g=scene.layout.geometries.at(row.firstGeometry);
      g.positionBase=g.normalBase=g.tangentBase=g.bitangentBase=g.uvBase=g.colorBase=g.colorAddBase=draw.vertexBase;
      g.vertexCount=draw.vertexCount;g.indexBase=draw.indexBase;
      scene.layout.alpha[draw.draw].indexBase=draw.indexBase;scene.layout.alpha[draw.draw].vertexBase=draw.vertexBase;scene.layout.alpha[draw.draw].vertexCount=draw.vertexCount;
    }
    return changed;
  }
  void Record(StaticGpuScene &scene,OfflineResources &r,const OwnedNativeRoot &root,nvrhi::ICommandList *cmd) {
    Record(scene,r,root,*root.preparedStatic,cmd);
  }
  void Record(StaticGpuScene &scene,OfflineResources &r,const OwnedNativeRoot &root,const PreparedStaticWorld &prepared,nvrhi::ICommandList *cmd) {
    auto write=[&](nvrhi::IBuffer *buffer,const void *data,uint64_t bytes,uint64_t offset=0) {
      const auto &d=buffer->getDesc();
      if(offset>d.byteSize || bytes>d.byteSize-offset)
        throw std::runtime_error(std::string("Current UV upload exceeds ")+d.debugName+" bytes="+std::to_string(bytes)+" offset="+std::to_string(offset)+" capacity="+std::to_string(d.byteSize));
      cmd->writeBuffer(buffer,data,bytes,offset);
    };
    uploadBytes=copyBytes=0;const auto data=scene.materialUvs;if(!data)return;
    stagedData=data;stagedLayouts=scene.materialPools;
    const bool copy0=data->staticPool && !SameRegions(*data,0),copy2=data->rigidPool && !SameRegions(*data,2);
    bool write0=copy0,write2=copy2;
    for(const auto &m:data->members)if(WriteUv(m)){if(m.pool==0)write0=true;if(m.pool==2)write2=true;}
    scene.materialHot0=write0;scene.materialHot2=write2;
    scene.materialHotExtent=std::max(write0?scene.materialPools[0].extent:0,write2?scene.materialPools[2].extent:0);
    auto source=r.input.pools;source[2].extent=prepared.geometryCounts.pools[2].x;
    if(copy0)cmd->setBufferState(r.B("raw1"),nvrhi::ResourceStates::CopySource);
    if(copy2)cmd->setBufferState(r.B(r.buffers.count("rigidRaw")?"rigidRaw":"raw1"),nvrhi::ResourceStates::CopySource);
    if(write0)cmd->setBufferState(buffers.at("materialRaw0"),nvrhi::ResourceStates::CopyDest);
    if(write2)cmd->setBufferState(buffers.at("materialRaw2"),nvrhi::ResourceStates::CopyDest);
    if(data->rigidPool)cmd->setBufferState(buffers.at("materialIndices2"),nvrhi::ResourceStates::CopyDest);
    const bool skin=std::any_of(data->members.begin(),data->members.end(),[](const auto &m){return m.pool==3;});
    if(skin)cmd->setBufferState(scene.buffers.at("md5Raw"),nvrhi::ResourceStates::CopyDest);
    cmd->commitBarriers();
    struct Restore{nvrhi::ICommandList *cmd;~Restore(){cmd->setEnableAutomaticBarriers(true);}} restore{cmd};cmd->setEnableAutomaticBarriers(false);
    VkCommandBuffer cb=cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
    for(unsigned pool:{0u,2u}) {
      if(pool==0?!copy0:!copy2)continue;
      auto from=r.B(pool==0?"raw1":r.buffers.count("rigidRaw")?"rigidRaw":"raw1");auto to=buffers.at(pool==0?"materialRaw0":"materialRaw2");
      std::vector<VkBufferCopy> regions;
      for(const auto &member:data->members)if(member.pool==pool) {
        Check(gpu::RangeValid(member.sourceVertexBase,member.vertexCount,source[pool].extent),"Current UV source copy range invalid");
        for(unsigned a:{gpu::Position,gpu::Normal,gpu::Tangent,gpu::Bitangent,gpu::Color}) {
          const auto &s=source[pool].streams[a];if(s.offset==gpu::Absent)continue;
          const auto &d=scene.materialPools[pool].streams[a];
          regions.push_back({s.offset+uint64_t(member.sourceVertexBase)*s.stride,d.offset+uint64_t(member.vertexBase)*d.stride,uint64_t(member.vertexCount)*s.stride});copyBytes+=regions.back().size;
        }
      }
      if(!regions.empty())vkCmdCopyBuffer(cb,from->getNativeObject(nvrhi::ObjectTypes::VK_Buffer),to->getNativeObject(nvrhi::ObjectTypes::VK_Buffer),uint32_t(regions.size()),regions.data());
    }
    uint32_t skinBase=0;std::vector<uint32_t> skinOffsets(root.products.size());
    for(size_t p=0;p<root.products.size();++p)if(root.products[p]->skinPose){skinOffsets[p]=skinBase;skinBase+=uint32_t(root.products[p]->GeometryData().vertices.size());}
    for(const auto &m:data->members) {
      if(!WriteUv(m))continue;
      auto buffer=m.pool==3?scene.buffers.at("md5Raw"):buffers.at(m.pool==0?"materialRaw0":"materialRaw2");
      const auto &layout=m.pool==3?scene.skinPool:scene.materialPools[m.pool];const uint32_t base=m.pool==3?skinOffsets.at(m.parent):m.vertexBase;
      Check(bool(m.planes),"Current UV plane owner missing");const auto &planes=*m.planes;
      Check(planes.normal.size()==m.vertexCount && (m.pool==3?planes.primary.empty():planes.primary.size()==m.vertexCount) &&
        gpu::RangeValid(base,m.vertexCount,layout.extent),"Current UV plane extent is invalid");
      if(!planes.primary.empty()){write(buffer,planes.primary.data(),planes.primary.size()*8,layout.streams[gpu::Uv].offset+uint64_t(base)*8);uploadBytes+=planes.primary.size()*8;}
      if(!planes.normal.empty()){write(buffer,planes.normal.data(),planes.normal.size()*8,layout.streams[gpu::NormalUv].offset+uint64_t(base)*8);uploadBytes+=planes.normal.size()*8;}
    }
    if(!data->indices.empty()){write(buffers.at("materialIndices2"),data->indices.data(),data->indices.size()*4);uploadBytes+=data->indices.size()*4;}
    cmd->setEnableAutomaticBarriers(true);
    if(write0)cmd->setBufferState(buffers.at("materialRaw0"),nvrhi::ResourceStates::ShaderResource);
    if(write2)cmd->setBufferState(buffers.at("materialRaw2"),nvrhi::ResourceStates::ShaderResource);
    if(data->rigidPool)cmd->setBufferState(buffers.at("materialIndices2"),nvrhi::ResourceStates::ShaderResource);
    if(skin)cmd->setBufferState(scene.buffers.at("md5Raw"),nvrhi::ResourceStates::ShaderResource);
    cmd->commitBarriers();
  }
  void Submitted() {
    if(!stagedData)return;
    if(stagedData->staticPool)ready0=true;if(stagedData->rigidPool)ready2=true;
    lastData=std::move(stagedData);lastLayouts=stagedLayouts;
  }
};
}
