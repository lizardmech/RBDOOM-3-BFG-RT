// SPDX-License-Identifier: GPL-3.0-or-later
// Speculative warm recording, including MD5 state and rollback before submission.
// Included by ConnectedStaticGpu.cpp in its private implementation context.

static bool RootWithoutMd5_96(const OwnedNativeRoot *root) noexcept {
  if(!root)return true;
  for(const auto &product:root->products)
    if(!product || product->skinPose || product->GeometryData().skinJointCount)return false;
  if(root->preparedStatic) {
    const auto &prepared=*root->preparedStatic;
    const auto &catalogue=prepared.catalogue?*prepared.catalogue:prepared;
    if(!catalogue.skinSources.empty())return false;
  }
  return true;
}
static bool EmptyMd5Runtime96(const Md5GpuOwner *skin) noexcept {
  if(!skin)return true;
  if(!skin->sourcesUploaded || !skin->sources.empty() || !skin->bind.empty() || !skin->indices.empty() ||
     skin->sourceVertexCount || skin->sourceIndexCount || skin->sourceUploadBytes)return false;
  for(const auto &slot:skin->slots)
    if(!slot || !slot->currentPose.empty() || !slot->previousPose.empty() || !slot->rows.empty() ||
       !slot->headers.empty() || !slot->meshes.empty() || !slot->retained.empty() ||
       slot->extent || slot->previousExtent || slot->triCount || slot->maxVertices || slot->lastRouteCount ||
       slot->builds || slot->updates || slot->released || slot->continuous || slot->changedPoses || slot->blasBytes ||
       slot->triangleTables.GeneratedTriangles() || slot->triangleTables.ReusedTriangles())return false;
  return true;
}

struct Md5Working97 {
  struct SceneRow {
    size_t draw=0,geometry=0;
    gpu::SceneInstance instance{};gpu::SceneGeometry shape{};
    gpu::CandidateRoute route{};gpu::AlphaRoute alpha{};
    VkAccelerationStructureInstanceKHR hardware{};
  };
  std::shared_ptr<Md5GpuOwner::Slot> original,working;
  Md5TriangleTables::StableState triangles;
  std::vector<SceneRow> rows;
  std::vector<uint32_t> bases;
  std::vector<std::shared_ptr<void>> oldOwners;
  uint64_t logicalBytes=0,mapEstimateBytes=0,vectorBytes=0;
  uint32_t joints=0,vertices=0,rowCount=0;
  bool installed=false,tablesMoved=false;
};
// Optional extra CPU metadata, separate from both ordinary root payload and GPU
// allocations. No admission credit is granted by this 32-MiB scheduling bound.
constexpr uint64_t Md5RollbackBound97=32ull*1024ull*1024ull;
static bool StableMd5Inputs97(const Pipeline &p,const OwnedNativeRoot &root,
                             const LightingFrame &lighting,const Md5Working97 &work) {
#if defined(NVRHI_WITH_RTXMU)
  return false; // PopulateUpdateCommandList has independent manager state.
#else
  if(!p.skin || !p.skin->sourcesUploaded || !p.skin->bind.empty() || !p.skin->indices.empty() ||
     lighting.slot>=p.skin->slots.size() || p.skin->slots[lighting.slot]!=work.original ||
     root.products.size()!=work.bases.size() || !root.preparedStatic)return false;
  const auto &prepared=*root.preparedStatic;
  const auto &catalogue=prepared.catalogue?*prepared.catalogue:prepared;
  for(const auto &source:catalogue.skinSources) {
    if(!source)return false;
    const auto found=p.skin->sources.find(Md5SourceKey(source->source));
    if(found==p.skin->sources.end() || found->second.prepared!=source)return false;
  }
  uint64_t vertices=0,joints=0;
  for(size_t i=0;i<root.products.size();++i) {
    const auto &product=root.products[i];if(!product)return false;
    const auto &g=product->GeometryData();
    if(!g.skinJointCount){if(product->skinPose)return false;continue;}
    if(!product->skinPose || work.bases[i]!=vertices)return false;
    const auto found=p.skin->sources.find(Md5SourceKey(product->instance.source));
    if(found==p.skin->sources.end() || !found->second.prepared || !found->second.prepared->geometry ||
       &g!=&found->second.prepared->geometry->Data())return false;
    vertices+=g.vertices.size();joints+=product->skinPose->joints.size();
    if(vertices>p.skin->capacity.vertices || joints>p.skin->capacity.joints)return false;
  }
  if(vertices!=work.vertices || joints!=work.joints || work.rows.size()!=work.original->retained.size())return false;
  uint32_t firstTriangle=0;
  for(const auto &saved:work.rows) {
    if(saved.draw>=prepared.draws.size())return false;
    const auto &draw=prepared.draws[saved.draw];
    if(draw.parent>=root.products.size() || !draw.indexCount)return false;
    const auto &product=*root.products[draw.parent];if(!product.skinPose)return false;
    Md5GpuOwner::Slot::MeshKey key{product.instance.handle.slot,product.instance.handle.generation,
        product.instance.source.asset,product.instance.source.reload,product.instance.source.topology,draw.surface};
    const auto mesh=work.original->retained.find(key);
    if(mesh==work.original->retained.end() || !mesh->second || !mesh->second->as || !mesh->second->built)return false;
    const auto material=std::find_if(product.opaqueSurfaces.begin(),product.opaqueSurfaces.end(),
        [&](const auto &m){return m.ordinal==draw.surface;});
    const uint32_t flags=material==product.opaqueSurfaces.end()?0u:(2u|(material->coverage?1u:0u));
    const uint32_t count=draw.indexCount/3;
    if(!work.original->triangleTables.CanReuseRun(firstTriangle,count,draw.stableMaterial,draw.material,flags))return false;
    if(count>UINT32_MAX-firstTriangle)return false;firstTriangle+=count;
  }
  return work.original->triangleTables.Metadata().size()==uint64_t(firstTriangle)*9 &&
      work.original->triangleTables.Policies().size()==uint64_t(firstTriangle)*4;
#endif
}
static std::unique_ptr<Md5Working97> BuildMd5Working97(const Pipeline &p,
    const OwnedNativeRoot &root,const LightingFrame &lighting) {
#if defined(NVRHI_WITH_RTXMU)
  return {};
#else
  if(!p.skin || !p.skin->sourcesUploaded || lighting.slot>=p.skin->slots.size())return {};
  auto result=std::make_unique<Md5Working97>();auto &w=*result;
  w.original=p.skin->slots[lighting.slot];
  if(!w.original || w.original.use_count()!=2 || !w.original->rows.size() ||
     root.products.size()>SIZE_MAX/sizeof(uint32_t))return {};
  w.bases.assign(root.products.size(),gpu::Absent);
  uint64_t vertices=0,joints=0;
  for(size_t i=0;i<root.products.size();++i)if(root.products[i] && root.products[i]->skinPose) {
    w.bases[i]=uint32_t(vertices);vertices+=root.products[i]->GeometryData().vertices.size();
    joints+=root.products[i]->skinPose->joints.size();
    if(vertices>p.skin->capacity.vertices || joints>p.skin->capacity.joints)return {};
  }
  w.vertices=uint32_t(vertices);w.joints=uint32_t(joints);
  const auto &prepared=*root.preparedStatic;const auto &scene=*lighting.scene;
  const uint64_t skinRows=std::count_if(prepared.draws.begin(),prepared.draws.end(),[&](const auto &draw){
    return draw.parent<root.products.size() && root.products[draw.parent] && root.products[draw.parent]->skinPose && draw.indexCount;});
  if(!skinRows || skinRows>p.skin->capacity.surfaces || skinRows!=w.original->rows.size() ||
     skinRows!=w.original->meshes.size() || skinRows!=w.original->lastRouteCount ||
     skinRows!=scene.deformationOwners.size())return {};
  // Map node cost is a named estimate, not an allocator/physical measurement.
  const uint64_t node=sizeof(std::pair<const Md5GpuOwner::Slot::MeshKey,std::shared_ptr<Md5Blas>>)+4*sizeof(void*);
  const uint64_t upper=sizeof(Md5Working97)+sizeof(Md5GpuOwner::Slot)+
      joints*2*sizeof(gpu::Affine)+skinRows*(sizeof(Md5Dispatch176)+80+sizeof(std::shared_ptr<Md5Blas>)+
      sizeof(Md5Working97::SceneRow)+sizeof(Md5Blas)+node)+w.bases.size()*4+
      scene.deformationOwners.capacity()*sizeof(std::shared_ptr<void>);
  if(upper>Md5RollbackBound97)return {};
  w.rows.reserve(size_t(skinRows));
  for(size_t i=0;i<prepared.draws.size();++i) {
    const auto &draw=prepared.draws[i];if(!draw.indexCount || !root.products.at(draw.parent)->skinPose)continue;
    if(i>=scene.layout.instances.size() || i>=scene.layout.routes.size() || i>=scene.layout.alpha.size() ||
       i>=scene.hardwareRecords.size())return {};
    const auto &row=scene.layout.instances[i];if(row.firstGeometry>=scene.layout.geometries.size())return {};
    w.rows.push_back({i,row.firstGeometry,row,scene.layout.geometries[row.firstGeometry],
        scene.layout.routes[i],scene.layout.alpha[i],scene.hardwareRecords[i]});
    const auto &product=*root.products[draw.parent];
    Md5GpuOwner::Slot::MeshKey key{product.instance.handle.slot,product.instance.handle.generation,
        product.instance.source.asset,product.instance.source.reload,product.instance.source.topology,draw.surface};
    const auto found=w.original->retained.find(key);
    if(found==w.original->retained.end() || !found->second || !found->second->as || !found->second->built ||
       w.original->meshes[w.rows.size()-1]!=found->second ||
       scene.hardwareRecords[i].accelerationStructureReference!=found->second->as->getDeviceAddress())return {};
    const auto &mesh=*found->second;
    if(mesh.sectionCount!=1 || mesh.geometry[0].geometryType!=nvrhi::rt::GeometryType::Triangles || mesh.geometry[0].useTransform ||
       mesh.geometry[0].flags!=nvrhi::rt::GeometryFlags::None ||
       (mesh.as->getDesc().buildFlags&nvrhi::rt::AccelStructBuildFlags::AllowUpdate)==nvrhi::rt::AccelStructBuildFlags::None)return {};
    const auto &t=mesh.geometry[0].geometryData.triangles;
    const auto &g=product.GeometryData();
    const auto source=p.skin->sources.find(Md5SourceKey(product.instance.source));
    const auto range=std::find_if(g.surfaces.begin(),g.surfaces.end(),[&](const auto &s){return s.ordinal==draw.surface;});
    if(source==p.skin->sources.end() || range==g.surfaces.end() || range->indexCount!=draw.indexCount ||
       t.vertexBuffer!=w.original->raw || t.indexBuffer!=p.skin->indexBuffer || t.vertexStride!=12 ||
       t.vertexFormat!=nvrhi::Format::RGB32_FLOAT || t.indexFormat!=nvrhi::Format::R32_UINT ||
       t.vertexOffset!=Md5GpuOwner::Layout(p.skin->capacity.vertices,0,0).streams[0].offset+uint64_t(w.bases[draw.parent])*12 ||
       t.vertexCount!=g.vertices.size() || t.indexOffset!=uint64_t(source->second.index+range->firstIndex)*4 ||
       t.indexCount!=draw.indexCount || t.opacityMicromap || t.ommIndexBuffer || t.numOmmUsageCounts)return {};
    for(size_t slot=0;slot<p.skin->slots.size();++slot)if(slot!=lighting.slot)
      for(const auto &other:p.skin->slots[slot]->retained)
        if(other.second && other.second->as==mesh.as)return {};
  }
  if(!StableMd5Inputs97(p,root,lighting,w) || !w.original->triangleTables.CaptureStableState(w.triangles))return {};
  w.rowCount=uint32_t(w.rows.size());
  w.working=std::make_shared<Md5GpuOwner::Slot>();auto &d=*w.working;const auto &s=*w.original;
  d.raw=s.raw;d.hot=s.hot;d.layout=s.layout;d.hotLayout=s.hotLayout;d.joints=s.joints;d.previousJoints=s.previousJoints;
  d.dispatch=s.dispatch;d.route=s.route;d.triangles=s.triangles;d.policy=s.policy;d.computeBinding=s.computeBinding;
  d.pool=s.pool;d.lastRouteCount=s.lastRouteCount;d.blasBytes=s.blasBytes;
  d.currentPose.reserve(w.joints);d.previousPose.reserve(w.joints);d.rows.reserve(size_t(skinRows));
  d.headers.reserve(size_t(skinRows)*20);d.meshes.reserve(size_t(skinRows));
  for(const auto &entry:s.retained)d.retained.emplace(entry.first,std::make_shared<Md5Blas>(*entry.second));
  w.vectorBytes=d.currentPose.capacity()*sizeof(gpu::Affine)+d.previousPose.capacity()*sizeof(gpu::Affine)+
      d.rows.capacity()*sizeof(Md5Dispatch176)+d.headers.capacity()*4+d.meshes.capacity()*sizeof(std::shared_ptr<Md5Blas>)+
      w.rows.capacity()*sizeof(Md5Working97::SceneRow)+w.bases.capacity()*4+
      scene.deformationOwners.capacity()*sizeof(std::shared_ptr<void>);
  w.mapEstimateBytes=d.retained.size()*node;
  w.logicalBytes=sizeof(Md5Working97)+sizeof(Md5GpuOwner::Slot)+d.retained.size()*sizeof(Md5Blas)+w.vectorBytes+w.mapEstimateBytes;
  if(w.logicalBytes>Md5RollbackBound97)return {};
  return result;
#endif
}

struct WarmRecord96::State {
  WarmRecordControl96 control;
  SceneTimeline::WarmCheckpoint checkpoint;
  std::shared_ptr<Pipeline> pipeline;
  std::shared_ptr<LightingFrame> lighting;
  std::shared_ptr<const OwnedNativeRoot> candidate;
  std::shared_ptr<const ShadingVersion> shading,beforeShading;
  std::unique_ptr<Md5Working97> md5;
  nvrhi::CommandListHandle command;
  nvrhi::IDevice *device=nullptr;
  std::string shaders;
  uint32_t width=0,height=0,flights=0,lightCapacity=0,gpuVersions=0;
  uint64_t budget=0,version=0,uploadedEmission=0,commitBytes=0,globalBytes=0;
  uint32_t previousCount=0,inputLightCount=0,lastRigidCount=0,tlasBuilds=0;
  uint32_t descriptorSetsCreated=0,descriptorVersionsReused=0;
  uint64_t descriptorNs=0;
  gpu::SceneCounts counts{};
  bool emptySkin=false;
  gpu::CompactPool emptySkinPool{},sceneSkinPool{};
  Md5TriangleTables emptyTriangleTables;
  uint32_t emptySkinRigids=0,sceneSkinRigids=0,sceneSkinCount=0,sceneSkinTriangles=0,sceneSkinIndices=0;
  uint64_t emptySkinUploadBytes=0;
  bool rigidInitialized=false,active=false,staged=false,open=false,savedInfo=false,terminal=false;
  GpuAttemptProfile attempts;
  GpuFrameInfo beforeInfo;
  DisplayResult result;
};
// At most one warm transaction exists. Refused abandonment must retain its
// command and protection through process teardown, not destroy them at static
// shutdown after the device. A verified recovery protocol is deliberately absent.
WarmRecord96::State *WarmRecord96::quarantine_=nullptr;
const char *WarmRecordDeclineName(WarmRecordDecline reason) noexcept {
  static constexpr const char *names[]={"none","initial","domain","source","sky","emission","no_writable","slot_state",
    "uv_unsupported","binding","metadata_capacity","md5","command","checkpoint","allocation"};
  static_assert(sizeof(names)/sizeof(names[0])==static_cast<unsigned>(WarmRecordDecline::Count));
  const auto index=static_cast<unsigned>(reason);
  return index<sizeof(names)/sizeof(names[0])?names[index]:"unknown";
}
WarmRecord96::WarmRecord96(std::unique_ptr<State> state):state_(std::move(state)) {}
WarmRecord96::~WarmRecord96() {
  AbortNeverExecuted();
  if(state_ && state_->terminal) {
    if(quarantine_ && quarantine_!=state_.get())std::terminate();
    quarantine_=state_.release();
  }
}

std::unique_ptr<WarmRecord96> WarmRecord96::Begin(
    std::shared_ptr<const OwnedNativeRoot> candidate,nvrhi::IDevice *device,
    uint32_t width,uint32_t height,const std::string &shaders,uint64_t budget,
    uint32_t flights,uint32_t lightCapacity,uint32_t gpuVersions,WarmRecordDecline *decline) noexcept {
  struct Report {
    WarmRecordDecline *out;WarmRecordDecline reason=WarmRecordDecline::Initial;
    ~Report(){if(out)*out=reason;}
  } report{decline};
  try {
    if(warmRecord96 || privateTransactionActive || privateBackendTerminal || pending ||
       !candidate || !device || !current || current->privateMetadata || current->requiresReset ||
       !current->frames || !current->committedRoot || !candidate->preparedStatic ||
       !candidate->preparedStatic->objectLocalRigid ||
       (candidate->preparedStatic->materialUvs && (report.reason=WarmRecordDecline::UvUnsupported,true)) ||
       candidate->preparedStatic->rgbaMaterials || candidate->preparedStatic->RgbaMaterialReceipt() ||
       !width || !height || flights<2 || heldRoots.size()>=flights ||
       heldRoots.capacity()<flights || retired.capacity()<flights) return {};
    auto &p=*current;
    report.reason=WarmRecordDecline::Md5;
    const bool emptySkinRuntime=EmptyMd5Runtime96(p.skin.get()) && RootWithoutMd5_96(candidate.get()) &&
       RootWithoutMd5_96(p.committedRoot.get()) && RootWithoutMd5_96(p.predecessorRoot.get()) &&
       RootWithoutMd5_96(p.initialRoot.get());
    if(!emptySkinRuntime && !p.skin)return {};
    const auto &stamp=candidate->snapshot.stamp;
    const auto &accepted=p.committedRoot.root->snapshot.stamp;
    const auto frame=GpuFrameHandle::Public(candidate).Read();
    report.reason=WarmRecordDecline::Domain;
    if(!stamp.Valid() || stamp.world!=accepted.world || stamp.config!=accepted.config ||
       stamp.history!=accepted.history || device!=p.context.device.Get() ||
       !p.Matches(frame,width,height) || (gpuVersions?gpuVersions:flights)!=p.physicalVersions ||
       lightCapacity!=p.lightCapacity || candidate->lights.size()>p.lightCapacity ||
       p.rgbaReceiptRequired || !p.shading || p.shading->rgbaManaged || p.shading->rgbaPayload ||
       p.descriptorProfiling!=candidate->timings.captureProfile.enabled ||
       p.emissionCapacity!=(candidate->emission.Enabled()?candidate->emission.triangles:0)) return {};
    const auto &prepared=*candidate->preparedStatic;
    const auto &catalogue=prepared.catalogue?*prepared.catalogue:prepared;
    report.reason=WarmRecordDecline::Source;
    if(catalogue.rigidBatches.size()!=p.uploadedBatches.size())return {};
    for(size_t i=0;i<p.uploadedBatches.size();++i)
      if(catalogue.rigidBatches[i]!=p.uploadedBatches[i])return {};
    for(const auto &product:candidate->products)if(!product)return {};
    report.reason=WarmRecordDecline::Sky;
    if(candidate->sky.Enabled() && !WarmSkyMetadata97(p.shading->nativeSky,candidate->preparedSky))return {};
    report.reason=WarmRecordDecline::Emission;
    if(candidate->emission.Enabled() && (!candidate->preparedEmission ||
       p.shading->emissionSignature!=candidate->preparedEmission->materialSignature))return {};
    const auto complete=p.context.backend->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics);
    const auto available=std::find_if(p.lightFrames.begin(),p.lightFrames.end(),
        [&](const auto &f){return f->storage->CanWrite(complete);});
    report.reason=WarmRecordDecline::NoWritable;
    if(available==p.lightFrames.end())return {};
    const auto &lighting=*available;
    const auto &scene=*lighting->scene;
    const bool pooled=candidate->emission.Enabled() && bool(p.shading->responseStorage);
    const bool skyMetadata=candidate->sky.Enabled() && p.shading->nativeSky!=candidate->preparedSky;
    report.reason=WarmRecordDecline::SlotState;
    if(!lighting->version || !lighting->storage->Matches(lighting->version) ||
       candidate->snapshot.instances.size()>scene.instanceCapacity ||
       scene.membership!=candidate->preparedStatic || scene.sourceCohort!=p.sourceMeshes ||
       (scene.materialUvs && (report.reason=WarmRecordDecline::UvUnsupported,true)) || !scene.rigidInitialized || !scene.tlasBuilds ||
       scene.skinEnabled!=bool(p.skin) ||
       (emptySkinRuntime && (!scene.deformationOwners.empty() || scene.skinCount || scene.skinTriangles || scene.skinIndices)) ||
       !lighting->shading || lighting->bindings.empty() || lighting->boundScene!=&scene ||
       lighting->boundSceneRevision!=scene.bindingRevision)return {};
    report.reason=WarmRecordDecline::Binding;
    if(pooled) {
      const auto bytes=uint64_t(p.shading->materials)*112;
      if(!lighting->pooledResponse || lighting->pooledResponse==p.shading->response ||
         lighting->pooledResponse->getDesc().byteSize<bytes ||
         lighting->shading->response!=lighting->pooledResponse ||
         !SameNonResponseBindings(*lighting->shading,*p.shading))return {};
    } else if(!SameShadingBindings(*lighting->shading,*p.shading))return {};
    report.reason=WarmRecordDecline::MetadataCapacity;
    if((pooled || skyMetadata) && (p.sourceUploads.size()>=p.sourceUploads.capacity() ||
        p.shadingVersions.size()>=p.shadingVersions.capacity()))return {};
    report.reason=WarmRecordDecline::SlotState;
    if(p.skin) {
      // Empty Prepare rewrites these rigid addresses. Prove those stores are
      // identical so abort needs no copy of layout/routes/hardware arrays.
      if(prepared.draws.size()>scene.layout.instances.size() ||
         prepared.draws.size()>scene.layout.routes.size() ||
         prepared.draws.size()>scene.hardwareRecords.size())return {};
      uint32_t rigid=0;
      for(size_t i=0;i<prepared.draws.size();++i)if(prepared.draws[i].rigid &&
          !candidate->products.at(prepared.draws[i].parent)->skinPose) {
        const auto &row=scene.layout.instances[i];const auto custom=2u+rigid;
        if(row.legacyCustomInstanceId!=custom || row.currentTransformIndex!=rigid ||
           row.previousTransformIndex!=rigid || scene.layout.routes[i].legacyCustomId!=custom ||
           scene.hardwareRecords[i].instanceCustomIndex!=custom)return {};
        ++rigid;
      }
    }
    auto result=std::unique_ptr<WarmRecord96>(new WarmRecord96(std::make_unique<State>()));
    auto &s=*result->state_;
    s.pipeline=current;s.lighting=lighting;s.candidate=std::move(candidate);
    s.shading=p.shading;s.beforeShading=lighting->shading;
    s.device=device;s.width=width;s.height=height;s.shaders=shaders;s.budget=budget;
    s.flights=flights;s.lightCapacity=lightCapacity;s.gpuVersions=gpuVersions;
    s.control.complete=complete;s.control.target=lighting.get();
    s.control.retainedPayload=RetainedGpuPayload();s.control.retainedRoots=RetainedGpuRoots();
    s.version=lighting->version;s.previousCount=lighting->previousCount;
    s.uploadedEmission=lighting->uploadedEmission;
    s.descriptorSetsCreated=lighting->descriptorSetsCreated;
    s.descriptorVersionsReused=lighting->descriptorVersionsReused;s.descriptorNs=lighting->descriptorNs;
    s.inputLightCount=p.plan->arena->lightCount;s.commitBytes=p.rgbaCommitMetadataBytes;s.globalBytes=p.rgbaGlobalMetadataBytes;
    s.counts=scene.counts;s.rigidInitialized=scene.rigidInitialized;
    s.lastRigidCount=scene.lastRigidCount;s.tlasBuilds=scene.tlasBuilds;s.attempts=gpuAttemptProfile;
    report.reason=WarmRecordDecline::Md5;
    if(!emptySkinRuntime) {
      s.md5=BuildMd5Working97(p,*s.candidate,*lighting);
      if(!s.md5)return {};
    }
    if(p.skin) {
      const auto &slot=*p.skin->slots.at(lighting->slot);
      if(!s.md5) {
        if(!slot.triangleTables.Metadata().empty() || !slot.triangleTables.Policies().empty())return {};
        s.emptySkin=true;s.emptySkinPool=slot.pool;s.emptySkinRigids=slot.rigids;
        s.emptySkinUploadBytes=slot.uploadBytes;s.emptyTriangleTables=slot.triangleTables;
      }
      s.sceneSkinPool=scene.skinPool;s.sceneSkinRigids=scene.skinRigidCount;
      s.sceneSkinCount=scene.skinCount;s.sceneSkinTriangles=scene.skinTriangles;s.sceneSkinIndices=scene.skinIndices;
    }
    // This is command/upload allocator storage, the same separate driver scope
    // as the engine command list. It is not credited to the owned-root budget.
    if(p.warmCommand96) {
      // A retained accepted handle must never alias a later private attempt.
      const auto refs=p.warmCommand96->AddRef();p.warmCommand96->Release();
      if(refs!=2)p.warmCommand96=nullptr;
    }
    report.reason=WarmRecordDecline::Command;
    if(!p.warmCommand96) {
      nvrhi::CommandListParameters desc;
      desc.enableImmediateExecution=false;desc.uploadChunkSize=64u*1024u*1024u;
      p.warmCommand96=device->createCommandList(desc);
    }
    s.command=p.warmCommand96;
    if(!s.command)return {};
    s.command->open();s.open=true;
    report.reason=WarmRecordDecline::Checkpoint;
    if(!p.timeline->BeginWarmRecording(lighting->storage,complete,s.checkpoint))return {};
    s.active=true;warmRecord96=&s.control;
    report.reason=WarmRecordDecline::None;
    return result;
  } catch(...) {report.reason=WarmRecordDecline::Allocation;return {};} // Optional setup cannot reject capture.
}

AdmissionError WarmRecord96::StageRecord() noexcept {
  if(!state_ || !state_->active || state_->staged || warmRecord96!=&state_->control)
    return Error(state_?state_->candidate.get():nullptr,"Warm command recording is not active");
  auto &s=*state_;
  const auto &p=*s.pipeline;
  // The slot/root can be borrowed only through this closed interval. Recheck
  // resource-changing branches before the first recorded effect as well.
  if(current!=s.pipeline || p.shading!=s.shading || s.lighting->shading!=s.beforeShading ||
     !s.candidate->preparedStatic || s.lighting->scene->membership!=s.candidate->preparedStatic ||
     !s.candidate->preparedStatic->objectLocalRigid ||
     s.candidate->preparedStatic->materialUvs || s.candidate->preparedStatic->rgbaMaterials ||
     s.candidate->preparedStatic->RgbaMaterialReceipt() ||
     (!s.md5 && (!EmptyMd5Runtime96(p.skin.get()) || !RootWithoutMd5_96(s.candidate.get()) ||
      !RootWithoutMd5_96(p.committedRoot.get()) || !RootWithoutMd5_96(p.predecessorRoot.get()))) ||
     p.rgbaReceiptRequired || p.shading->rgbaManaged || p.shading->rgbaPayload ||
     (s.candidate->sky.Enabled() && !WarmSkyMetadata97(p.shading->nativeSky,s.candidate->preparedSky)) ||
     (s.candidate->emission.Enabled() && (!s.candidate->preparedEmission ||
      s.candidate->preparedEmission->materialSignature!=p.shading->emissionSignature))) {
    s.staged=true;s.result.error=Error(s.candidate.get(),"Warm source or shading binding changed before recording");
    return s.result.error;
  }
  const auto &prepared=*s.candidate->preparedStatic;
  const auto &catalogue=prepared.catalogue?*prepared.catalogue:prepared;
  bool sourceChanged=(!s.md5 && !catalogue.skinSources.empty()) || catalogue.rigidBatches.size()!=p.uploadedBatches.size();
  if(!sourceChanged)for(size_t i=0;i<p.uploadedBatches.size();++i)
    if(catalogue.rigidBatches[i]!=p.uploadedBatches[i]){sourceChanged=true;break;}
  for(const auto &product:s.candidate->products)
    if(!product || (!s.md5 && (product->skinPose || product->GeometryData().skinJointCount))){sourceChanged=true;break;}
  if(s.md5)try {sourceChanged=sourceChanged || !StableMd5Inputs97(p,*s.candidate,*s.lighting,*s.md5);}
    catch(...) {sourceChanged=true;}
  if(sourceChanged) {
    s.staged=true;s.result.error=Error(s.candidate.get(),"Warm source prefix changed before recording");
    return s.result.error;
  }
  s.staged=true;s.beforeInfo=std::move(pendingInfo);s.savedInfo=true;
  if(s.md5) {
    auto &m=*s.md5;
    // Optional draft allocation finished before the producer; original Prepare
    // still owns its ordinary temporary vectors/maps and driver scratch. Move
    // the sole large table backing only under active checkpoint ownership.
    m.working->triangleTables=std::move(m.original->triangleTables);m.tablesMoved=true;
    if(!m.working->triangleTables.RequireStableReuse()) {
      s.result.error=Error(s.candidate.get(),"Stable MD5 table could not enter read-only reuse");return s.result.error;
    }
    m.oldOwners=std::move(s.lighting->scene->deformationOwners);
    s.pipeline->skin->slots[s.lighting->slot]=m.working;m.installed=true;
  }
  s.control.recording=true;
  try {
    s.result=RecordGpuFrame(GpuFrameHandle::Public(s.candidate),s.device,s.command,
        s.width,s.height,s.shaders,s.budget,s.flights,s.lightCapacity,false,s.gpuVersions);
    if(!s.result.error && s.md5) {
      auto &profile=pendingInfo.recordProfile;const auto &m=*s.md5;
      profile.md5RollbackWorkspaceBytes=m.logicalBytes;profile.md5RollbackVectorBytes=m.vectorBytes;
      profile.md5RollbackHighwaterBytes=m.logicalBytes;
      profile.md5RollbackSceneRowBytes=m.rows.capacity()*sizeof(Md5Working97::SceneRow);
      profile.md5RollbackMapEstimateBytes=m.mapEstimateBytes;profile.md5RollbackRows=m.rows.size();profile.md5RollbackJoints=m.joints;
    }
    if(!s.result.error) {s.command->close();s.open=false;}
  } catch(...) {
    s.result.error=Error(s.candidate.get(),"Private warm command segment could not be closed");
  }
  s.control.recording=false;
  return s.result.error;
}

bool WarmRecord96::Accept(const std::shared_ptr<const OwnedNativeRoot>& actual,
                         DisplayResult& result,nvrhi::CommandListHandle& segment) noexcept {
  segment=nullptr;
  if(!state_ || !state_->active || !state_->staged || warmRecord96!=&state_->control ||
     !actual || actual!=state_->candidate || current!=state_->pipeline ||
     (pending && (pending!=state_->pipeline || pendingRoot.root!=actual ||
                  pendingLighting!=state_->lighting || pendingCommand!=state_->command.Get()))) {
    AbortNeverExecuted();
    result={}; // Optional miss: the actual gate runs its original GPU recording.
    return false;
  }
  auto &s=*state_;
  if(s.result.error) {
    AbortNeverExecuted();
    result={};
    return false; // No speculative rejection can precede current CPU application.
  }
  if(!pendingComplete || !pendingRecorded || s.open ||
     !s.pipeline->timeline->AllowWarmRetirement(s.checkpoint)) {
    AbortNeverExecuted();
    result={};
    return false;
  }
  // C.End/Queue and the actual Take have now completed. Perform the exact
  // ordinary post-capture retirement while this target's recorded-use pins
  // still protect it. A fallback may keep these legitimate completed drops.
  const auto retirementFp=WarmRetirementFp96::Read();
  warmRecord96=nullptr;
  try {
    PollGpuRetirement();
    const auto complete=s.pipeline->context.backend->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics);
    s.pipeline->timeline->Retire(complete,s.flights);
    retired.erase(std::remove_if(retired.begin(),retired.end(),
        [&](const auto &r){return r.first<=complete;}),retired.end());
    heldRoots.erase(std::remove_if(heldRoots.begin(),heldRoots.end(),
        [&](const auto &r){return r.first<=complete;}),heldRoots.end());
  } catch(...) {
    warmRecord96=&s.control;
    AbortNeverExecuted();result={};return false;
  }
  warmRecord96=&s.control;
  if(!retirementFp.Same(WarmRetirementFp96::Read())) {
    AbortNeverExecuted();result={};return false;
  }
  if(!s.pipeline->timeline->AcceptWarmRecording(s.checkpoint)) {
    AbortNeverExecuted();result={};return false;
  }
  if(s.md5 && (!s.md5->installed || !s.md5->tablesMoved ||
      !s.md5->working->triangleTables.CommitStableReuse(s.md5->triangles)))std::terminate();
  const auto recordUs=pendingInfo.timings.recordUs;
  pendingInfo.timings=actual->timings;pendingInfo.timings.recordUs=recordUs;
  result=std::move(s.result);segment=std::move(s.command);
  warmRecord96=nullptr;s.active=false;
  // Drop pins added solely for the overlap interval at the original gate.
  s.beforeShading.reset();s.shading.reset();s.candidate.reset();
  s.lighting.reset();
  if(s.md5) {
    s.md5->original.reset();s.md5->working.reset();
    std::vector<Md5Working97::SceneRow>().swap(s.md5->rows);
    std::vector<uint32_t>().swap(s.md5->bases);
    std::vector<std::shared_ptr<void>>().swap(s.md5->oldOwners);
  }
  // Those pins may have kept otherwise expired shading wrappers/allocations
  // alive in the first poll. This final collection does not allocate or query a
  // newer completion watermark. The pending target remains protected.
  CollectShadingLedgers96(*s.pipeline);
  pendingInfo.materialUvGpuBytes=s.pipeline->MaterialUvBytes();
  pendingInfo.knownGpuBytes=s.pipeline->knownGpuBytes+pendingInfo.materialUvGpuBytes+
      (pendingSource?pendingSource->addedGpuBytes:0)+(s.pipeline->skin?s.pipeline->skin->BlasBytes():0);
  // Checkpoint acceptance is irreversible. Include the final owner/driver
  // releases above in the verified context before returning the segment.
  if(!retirementFp.Same(WarmRetirementFp96::Read()))std::terminate();
  // The accepted batch lease retains this pipeline/device/timeline until actual
  // submission bookkeeping or verified command abandonment/drain.
  return true;
}

void WarmRecord96::AbortNeverExecuted() noexcept {
  if(!state_)return;
  auto &s=*state_;
  if(s.terminal)return;
  // close() preserves the command-buffer self reference and can flush pending
  // barriers. Only the verified terminal discard may release write protection.
  if(s.command) {
    bool abandoned=false;
    try {abandoned=s.command->abandon();}catch(...) {}
    if(!abandoned) {
      s.terminal=true;privateBackendTerminal=true;
      s.control.recording=false;warmRecord96=&s.control;
      return;
    }
  }
  s.open=false;
  if(s.pipeline && s.pipeline->warmCommand96==s.command)s.pipeline->warmCommand96=nullptr;
  s.command=nullptr;
  if(!s.active)return;
  s.result={};
  if(s.md5 && s.md5->tablesMoved) {
    auto &m=*s.md5;
    if((m.installed && s.pipeline->skin->slots[s.lighting->slot]!=m.working) || !m.original || !m.working) {
      s.terminal=true;privateBackendTerminal=true;s.control.recording=false;warmRecord96=&s.control;return;
    }
    m.original->triangleTables=std::move(m.working->triangleTables);
    if(!m.original->triangleTables.RestoreStableState(m.triangles)) {
      s.terminal=true;privateBackendTerminal=true;s.control.recording=false;warmRecord96=&s.control;return;
    }
    if(m.installed) {
      s.pipeline->skin->slots[s.lighting->slot]=m.original;
      auto &scene=*s.lighting->scene;scene.deformationOwners=std::move(m.oldOwners);
      for(const auto &row:m.rows) {
        scene.layout.instances[row.draw]=row.instance;scene.layout.geometries[row.geometry]=row.shape;
        scene.layout.routes[row.draw]=row.route;scene.layout.alpha[row.draw]=row.alpha;
        scene.hardwareRecords[row.draw]=row.hardware;
      }
    }
    m.tablesMoved=m.installed=false;
  }
  const bool restored=s.pipeline->timeline->AbortWarmRecording(s.checkpoint);
  if(!restored) {
    s.terminal=true;privateBackendTerminal=true;
    s.control.recording=false;warmRecord96=&s.control;
    return;
  }
  s.pipeline->plan->arena->lightCount=s.inputLightCount;
  s.pipeline->rgbaCommitMetadataBytes=s.commitBytes;s.pipeline->rgbaGlobalMetadataBytes=s.globalBytes;
  auto &lighting=*s.lighting;auto &scene=*lighting.scene;
  lighting.version=s.version;lighting.previousCount=s.previousCount;lighting.uploadedEmission=s.uploadedEmission;
  lighting.descriptorSetsCreated=s.descriptorSetsCreated;
  lighting.descriptorVersionsReused=s.descriptorVersionsReused;lighting.descriptorNs=s.descriptorNs;
  lighting.shading=s.beforeShading;
  scene.counts=s.counts;scene.rigidInitialized=s.rigidInitialized;
  scene.lastRigidCount=s.lastRigidCount;scene.tlasBuilds=s.tlasBuilds;
  if(s.emptySkin) {
    auto &slot=*s.pipeline->skin->slots.at(lighting.slot);
    slot.pool=s.emptySkinPool;slot.rigids=s.emptySkinRigids;slot.uploadBytes=s.emptySkinUploadBytes;
    // Both triangle arrays were proved empty and remain empty. Copy assignment
    // restores the private flags/counters without duplicating any table backing.
    slot.triangleTables=s.emptyTriangleTables;
  }
  if(s.emptySkin || s.md5) {
    scene.skinPool=s.sceneSkinPool;scene.skinRigidCount=s.sceneSkinRigids;
    scene.skinCount=s.sceneSkinCount;scene.skinTriangles=s.sceneSkinTriangles;scene.skinIndices=s.sceneSkinIndices;
  }
  pendingSource.reset();pendingCommand=nullptr;pending.reset();pendingRoot.reset();pendingLighting.reset();pendingCompiledEmitters.reset();
  pendingComplete=pendingRecorded=false;
  if(s.savedInfo)pendingInfo=std::move(s.beforeInfo);
  gpuAttemptProfile=s.attempts;
  warmRecord96=nullptr;s.active=false;
  s.beforeShading.reset();s.shading.reset();s.candidate.reset();
  s.lighting.reset();s.pipeline.reset();
  s.md5.reset();
}
bool WarmRecord96::Staged() const noexcept { return state_ && state_->staged; }
bool WarmRecord96::AbortSafe() const noexcept {
  return !Terminal() && (!state_ || (!state_->terminal && !state_->active && !state_->command));
}
bool WarmRecord96::Terminal() noexcept { return privateBackendTerminal || quarantine_; }
bool WarmRecord96::RequiresSerialFallback() const noexcept {
  return !Terminal() && (!state_ || !state_->active || !state_->staged || bool(state_->result.error));
}
uint64_t WarmRecord96::FrozenRetainedPayload() const noexcept { return state_?state_->control.retainedPayload:0; }
uint32_t WarmRecord96::FrozenRetainedRoots() const noexcept { return state_?state_->control.retainedRoots:0; }
uint64_t WarmRecord96::Md5RollbackWorkspaceBytes() const noexcept { return state_ && state_->md5?state_->md5->logicalBytes:0; }
uint64_t WarmRecord96::Md5RollbackHighwaterBytes() const noexcept { return Md5RollbackWorkspaceBytes(); }
uint32_t WarmRecord96::Md5RollbackRows() const noexcept { return state_ && state_->md5?state_->md5->rowCount:0; }
