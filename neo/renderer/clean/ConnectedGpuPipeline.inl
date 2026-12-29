// SPDX-License-Identifier: GPL-3.0-or-later
// GPU pipeline, scene resources and append operations owned by a single map generation.
// Included by ConnectedStaticGpu.cpp in its private implementation context.

struct Pipeline {
  OrdinaryGlassGpu glass;
  SpectrumWritingGpu spectrum;
  struct ColdSetup {
    uint64_t checks=0, resources=0, uploads=0, geometry=0, rt=0, compute=0,
             stageHost=0, shadingAndSkin=0, slots=0, budget=0, total=0;
    uint64_t slowest=0;
    const char *slowestStage="none";
    bool measured=false;
  } coldSetup;
  // Keeps the private ledger alive for initial plan/certificate descendants
  // without pinning an obsolete frame envelope. Root aliases separately own
  // the exact pending/accepted/predecessor frames.
  std::shared_ptr<PrivateGpuMetadataOwner> privateMetadata;
  OfflineContext context;
  std::shared_ptr<StaticGpuPlan> plan;
  std::shared_ptr<const PreparedStaticWorld> rgbaSourceBase; // Immutable constructor source identity, independent of public plan edits.
  std::shared_ptr<OfflineResources> resources;
  std::shared_ptr<StaticGpuScene> scene;
  nvrhi::BufferHandle materialOverrides;
  uint64_t acceptedMaterialOverrideRevision = 0;
  std::shared_ptr<const MeshCohort> sourceMeshes;
  std::vector<std::shared_ptr<StaticGpuBlas>> unifiedRigidBlases;
  std::vector<cg::SceneGeometry> unifiedRigidGeometries;
  std::vector<RigidSlotDelta> unifiedRigidSlots;
  uint32_t unifiedRigidVertexHighwater = 0;
  uint32_t unifiedRigidIndexHighwater = 0;
  uint32_t unifiedRigidFactHighwater = 0;
  std::vector<std::shared_ptr<const RigidSourceBatch>> uploadedBatches;
  std::vector<std::pair<uint64_t,std::shared_ptr<SourceAppend>>> sourceUploads;
  std::shared_ptr<const ShadingVersion> shading;
  bool descriptorProfiling=false;
  std::vector<std::weak_ptr<const ShadingVersion>> shadingVersions;
  // Charges follow the physical allocations, including handles retained by
  // shared versions, descriptors, diagnostics and pending NVRHI commands.
  std::vector<std::pair<nvrhi::BufferHandle,uint64_t>> shadingAllocations;
  std::vector<std::pair<nvrhi::TextureHandle,uint64_t>> imageAllocations;
  std::map<std::string, std::unique_ptr<OfflineStage>> stages;
  std::unique_ptr<OfflineStage> primaryMirrors;
  std::unique_ptr<SceneTimeline> timeline;
  nvrhi::CommandListHandle warmCommand96;
  std::vector<std::shared_ptr<LightingFrame>> lightFrames;
  std::shared_ptr<LightingFrame> committedLighting;
  std::unique_ptr<Md5GpuOwner> skin;
  std::unique_ptr<UnifiedSkinnedGpu> unifiedSkin;
  uint32_t lightCapacity = 0;
  uint32_t physicalVersions = 0;
  uint32_t emissionCapacity = 0;
  uint64_t knownGpuBytes = 0;
  uint64_t rgbaCommitMetadataBytes=0,rgbaGlobalMetadataBytes=0,rgbaMetadataLimit=0;
  uint32_t rgbaVersionCapacity=0; // Constructor snapshot; mutable public plans cannot expand it.
  bool rgbaReceiptRequired=false; // Exact producer eligibility sampled from the constructor's owned root.
  // Logical CPU payload only: actual vector capacities and unique wrapper
  // objects. Driver descriptors, allocator headers and whole-process memory
  // are outside this scope. Scratch and old+new reserve backing are checked
  // against the explicit preparation-derived ceiling before allocation.
  template<bool Exact=true>
  uint64_t CommitMetadataBytes(RootStamp stamp,const SourceAppend *candidate=nullptr,uint64_t transient=0,
                               uint64_t globalOverride=UINT64_MAX) const {
    if(!rgbaVersionCapacity)return 0;
    const uint64_t limit=rgbaMetadataLimit;
    auto fail=[&](){throw AdmissionError{AdmissionCode::CapacityExceeded,stamp,{},limit,limit,
      "RGBA publication logical CPU metadata capacity exhausted","Supply explicit preparation payload capacity; no recording or history promotion"};};
    auto plus=[&](uint64_t &n,uint64_t v){if(v>UINT64_MAX-n)fail();n+=v;};
    auto vb=[&](const auto &v){if(v.capacity()>UINT64_MAX/sizeof(v[0]))fail();return uint64_t(v.capacity())*sizeof(v[0]);};
    uint64_t containers=0;plus(containers,vb(uploadedBatches));plus(containers,vb(sourceUploads));
    plus(containers,vb(shadingVersions));plus(containers,vb(shadingAllocations));plus(containers,vb(imageAllocations));
    auto walk=[&](auto visit) {
      auto cohort=[&](const auto &m){if(m)visit(m.get(),sizeof(*m)+vb(*m));};
      auto material=[&](const std::shared_ptr<const ShadingVersion> &m) {
        if(!m)return;visit(m.get(),sizeof(*m)+vb(m->images));
        for(const auto &im:m->images)if(im)visit(im.get(),sizeof(*im));
      };
      auto upload=[&](const SourceAppend *a) {
        if(!a)return;uint64_t bytes=sizeof(*a);
        plus(bytes,vb(a->batches));plus(bytes,vb(a->builds));plus(bytes,vb(a->metadataWords));
        plus(bytes,vb(a->hotBindings));plus(bytes,vb(a->newImages));plus(bytes,vb(a->newBuffers));
        visit(a,bytes);cohort(a->meshes);material(a->previousShading);material(a->newShading);
      };
      cohort(sourceMeshes);material(shading);
      for(const auto &w:shadingVersions)if(const auto m=w.lock())material(m);
      for(const auto &u:sourceUploads)upload(u.second.get());upload(candidate);
    };
    uint64_t upper=containers,nodes=0;
    walk([&](const void *,uint64_t bytes){plus(upper,bytes);plus(nodes,1);});
    if(nodes>SIZE_MAX/sizeof(const void *))fail();
    const uint64_t scratch=nodes*sizeof(const void *);
    uint64_t peak=upper;plus(peak,scratch);plus(peak,transient);plus(peak,globalOverride==UINT64_MAX?rgbaGlobalMetadataBytes:globalOverride);if(peak>limit)fail();
    if constexpr(!Exact)return 0;
    std::unique_ptr<const void *[]> seen(nodes?new const void *[size_t(nodes)]:nullptr);
    size_t count=0;uint64_t exact=containers;
    walk([&](const void *owner,uint64_t bytes) {
      for(size_t i=0;i<count;++i)if(seen[i]==owner)return;
      seen[count++]=owner;plus(exact,bytes);
    });
    return exact;
  }
  template<class T> void ReserveCommitVector(std::vector<T> &v,size_t required,RootStamp stamp,const SourceAppend *a=nullptr) {
    if(required<=v.capacity())return;
    if(required>v.max_size() || required>UINT64_MAX/sizeof(T))
      throw AdmissionError{AdmissionCode::ByteOverflow,stamp,{},required,0,"GPU commit metadata extent overflow","Correct explicit capacities"};
    CommitMetadataBytes(stamp,a,uint64_t(required)*sizeof(T)); // old + prospective new backing
    std::vector<T> next;next.reserve(required);
    const uint64_t backing=uint64_t(next.capacity())*sizeof(T);
    const uint64_t before=CommitMetadataBytes(stamp,a,backing); // actual allocator capacity, before mutation
    next.assign(v.begin(),v.end()); // reserved, all commit-record values have nonallocating copies
    const uint64_t oldBacking=uint64_t(v.capacity())*sizeof(T);
    v.swap(next);
    rgbaCommitMetadataBytes=rgbaVersionCapacity?before-oldBacking+backing:0;
  }
  void ReserveCommit(const SourceAppend *a,RootStamp stamp) {
    if(!a)return;
    auto need=[&](size_t n,size_t extra){if(extra>SIZE_MAX-n)throw AdmissionError{AdmissionCode::ByteOverflow,stamp,{},extra,0,"GPU commit entry count overflow","Correct explicit capacities"};return n+extra;};
    ReserveCommitVector(uploadedBatches,need(uploadedBatches.size(),a->batches.size()),stamp,a);
    ReserveCommitVector(sourceUploads,need(sourceUploads.size(),1),stamp,a);
    if(a->newShading) {
      ReserveCommitVector(shadingVersions,need(shadingVersions.size(),1),stamp,a);
      ReserveCommitVector(shadingAllocations,need(shadingAllocations.size(),a->newBuffers.size()),stamp,a);
      ReserveCommitVector(imageAllocations,need(imageAllocations.size(),a->newImages.size()),stamp,a);
    }
    rgbaCommitMetadataBytes=CommitMetadataBytes(stamp,a);
  }
  uint64_t MaterialUvBytes()const {uint64_t n=0;for(const auto &f:lightFrames)n+=f->materialUv.bytes;return n;}
  uint32_t releasedShadingVersions=0;
  NativeCameraSnapshot previousCamera;
  reconstruction::Targets reconstructionTargets;
  reconstruction::Configuration reconstructionRequest, refusedExtent;
  bool pixelHistoryValid = false;
  bool recordedFullReflections = true, acceptedFullReflections = true;
  float acceptedJitterX = 0, acceptedJitterY = 0;
  float recordedJitterX = 0, recordedJitterY = 0;
  bool recordedReconstruction = false, acceptedReconstruction = false;
  // Streamline evaluation can be recorded on a list that never submits.
  reconstruction::Mode recordedReconstructionMode = reconstruction::Mode::Off;
  reconstruction::Mode acceptedReconstructionMode = reconstruction::Mode::Off;
  bool reconstructionNeedsAcceptance = false;
  GpuFrameHandle initialRoot,committedRoot,predecessorRoot;
  uint64_t lastSubmission = 0, frames = 0;
  uint32_t width, height;
  uint32_t staticPositionCount = 0, staticIndexCount = 0, staticMaterialCount = 0;
  uint64_t releasedStaticTexCpuBytes = 0, releasedDynamicTexCpuBytes = 0, releasedArenaCpuBytes = 0;
  uint64_t staticTexturesGpuBytes = 0, dynamicTexturesGpuBytes = 0;
  uint64_t offlineBuffersGpuBytes = 0, offlineTargetsGpuBytes = 0;
  uint64_t rigidArenaGpuBytes = 0, blasTlasGpuBytes = 0;
  bool ordinary = false;
  bool requiresReset = false;
  // The pass name is the resource key. Only the binary gets variant suffixes.
  // Keep their order in sync with BuildPtShaders.py, including the unsuffixed fallback.
  static std::string StageBinaryName(const GpuFrameHandle &owner, std::string_view stageName,
                                     bool cutoutDirect) {
    std::string shaderName;
    if(owner.fixedMap && owner.fixedMap->mergedRigid)
      shaderName=std::string(stageName)+(cutoutDirect?"-cutout-merged-rigid":"-merged-rigid");
    else if(cutoutDirect)
      shaderName="direct-cutout";
    if(owner.fixedMap && owner.fixedMap->noShadowCutouts &&
       (cutoutDirect || stageName=="path" ||
        stageName=="temporal" || stageName=="spatial")) {
      if(shaderName.empty())shaderName=stageName;
      shaderName+="-no-shadow-cutout";
    }
    if(owner.fixedMap && owner.fixedMap->frontCutouts &&
       (cutoutDirect || stageName=="primary" || stageName=="path" ||
        stageName=="temporal" || stageName=="spatial")) {
      if(shaderName.empty())shaderName=stageName;
      shaderName+="-front-cutout";
    }
    if(owner.fixedMap && (owner.fixedMap->visibleSky || owner.fixedMap->unifiedRigid) &&
       (stageName=="primary" || stageName=="direct" ||
        stageName=="path" || stageName=="temporal" ||
        stageName=="spatial")) {
      if(shaderName.empty())shaderName=stageName;
      shaderName+="-visible-sky";
    }
    return shaderName;
  }

  // Build each layout beside its shader. Cutout direct borrows selected path
  // bindings, so mutating the shared reflection table would affect later passes.
  void CreateStages(const GpuFrameHandle &owner, const std::string &shaders, bool measureCold) {
    for (const auto &schema : OfflineInterfaces) {
      const std::string_view stageName = schema.name;
      if (stageName == "combined" || stageName == "startup" || stageName == "shift")
        continue;

      uint64_t createUs=0;
      const bool cutoutDirect=owner.fixedMap && (owner.fixedMap->cutouts || owner.fixedMap->mergedRigid || owner.fixedMap->visibleSky) &&
          stageName=="direct";
      const OfflineInterface *activeSchema=&schema;
      OfflineInterface cutoutSchema;
      OfflineInterface mergedSchema;
      if(cutoutDirect) {
        cutoutSchema=schema;
        const auto path=std::find_if(OfflineInterfaces.begin(),OfflineInterfaces.end(),
            [](const auto &s){return std::string_view(s.name)=="path";});
        Check(path!=OfflineInterfaces.end(),"Path coverage interface is unavailable");
        // Exact union reflected from direct-cutout.spv. Resources already
        // exist in the path pass and share the same scene owner.
        for(const auto &b:path->bindings)
          if((b.set==3 && (b.slot==517 || b.slot==535 || b.slot==544 ||
              b.slot==553 || b.slot==562 || (b.slot>=567 && b.slot<=571))) ||
              (b.set==4 && b.slot==582))cutoutSchema.bindings.push_back(b);
        Check(cutoutSchema.bindings.size()==schema.bindings.size()+11,
              "Fixed cutout Direct coverage interface is incomplete");
        activeSchema=&cutoutSchema;
      }
      if (owner.fixedMap && owner.fixedMap->mergedRigid &&
          (stageName == "path" || stageName == "spatial" || stageName == "temporal" ||
           stageName == "direct" || stageName == "emitter")) {
        mergedSchema = *activeSchema;
        mergedSchema.bindings.push_back({3,521,64,0,"ssbos","gUptSceneDynamicStages","","",true,false});
        activeSchema = &mergedSchema;
      }
      if (owner.fixedMap && (stageName=="direct" || stageName=="path" ||
          stageName=="temporal" || stageName=="spatial" || stageName=="primary")) {
        if (activeSchema!=&mergedSchema) mergedSchema=*activeSchema;
        // The fixed visibility shaders read the same per-bank receiver and
        // current material response as the primary pass. The frozen offline
        // interfaces predate these reads. Rebind supplies the live version.
        if (stageName=="direct") {
          mergedSchema.bindings.push_back({0,9,4,0,"ssbos","gUpt04StaticTriangleClasses","","",true,false});
          mergedSchema.bindings.push_back({0,91,0,96,"ubos","RcpNativeControls_natural","","",false,false});
          mergedSchema.bindings.push_back({3,512,0,144,"ubos","UptSceneCounts_natural","","",false,false});
          mergedSchema.bindings.push_back({3,513,64,0,"ssbos","gUptSceneInstances","","",true,false});
        }
        if (stageName!="primary") {
          mergedSchema.bindings.push_back({2,261,0,0,"separate_images","gUptReceiverIdentity","utexture2DArray","",false,false});
          if (stageName=="temporal")
            mergedSchema.bindings.push_back({2,262,0,0,"separate_images","gUptPreviousReceiverIdentity","utexture2DArray","",false,false});
          mergedSchema.bindings.push_back({3,518,112,0,"ssbos","gUptSceneResponses","","",true,false});
        }
        mergedSchema.bindings.push_back({3,gpu::CompiledDecalBinding,16,0,"ssbos","gUptDecalRows","","",true,false});
        mergedSchema.bindings.push_back({3,gpu::MaterialOverrideBinding,0,0,
            "ssbos","gUptMaterialOverrides","","",true,false});
        activeSchema=&mergedSchema;
      }
      auto shaderName = StageBinaryName(owner, stageName, cutoutDirect);
      auto makeStage = [&](const std::string &binary) {
        auto stage = std::make_unique<OfflineStage>(*resources, *activeSchema, shaders, false,
            measureCold ? &createUs : nullptr, binary.empty() ? nullptr : binary.c_str());
        if (measureCold) {
          (stage->rayPipeline ? coldSetup.rt : coldSetup.compute) += createUs;
          if (createUs > coldSetup.slowest) {
            coldSetup.slowest = createUs;
            coldSetup.slowestStage = schema.name;
          }
        }
        return stage;
      };
      // Only the compiled decal pipeline publishes wet films. Separate its
      // deterministic mirror work from the stochastic diffuse continuation.
      if (owner.fixedMap && owner.fixedMap->liquidPools &&
          shaderName == "path-merged-rigid-no-shadow-cutout-front-cutout-visible-sky") {
        primaryMirrors = makeStage(shaderName + "-mirrors");
        shaderName += "-residual";
      }
      stages.emplace(schema.name, makeStage(shaderName));
    }
  }

  Pipeline(const GpuFrameHandle &owner, nvrhi::IDevice *device,
           nvrhi::ICommandList *cmd, uint32_t w, uint32_t h,
           const std::string &shaders, uint64_t limit, uint32_t flights,
           uint32_t maxLights,uint32_t versions,uint64_t globalMetadataBytes,
           bool measureCold=false)
      : lightCapacity(maxLights),physicalVersions(versions), width(w), height(h) {
    auto start = measureCold ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    auto phaseStart = start;
    auto phase = [&](uint64_t &us) {
      if (measureCold) {
        const auto now = std::chrono::steady_clock::now();
        us = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now-phaseStart).count());
        phaseStart = now;
      }
    };
    const auto &root=owner.root;const auto frame=owner.Read();
    initialRoot=owner;
    Check(frame.preparedStatic && !frame.preparedStatic->geometries.empty(),
          "First-image GPU path requires a drawable complete static root");
    Check(uint64_t(w) * h <= UINT32_MAX && uint64_t(w) * h <= limit / 512,
          "Render-target/history extent exceeds explicit GPU scope before "
          "allocation");
    context.Borrow(device);
    Check(w <= context.properties.limits.maxImageDimension2D &&
              h <= context.properties.limits.maxImageDimension2D,
          "Native target exceeds device dimensions");
    Check(flights, "Explicit GPU publication capacity required");
    timeline = std::make_unique<SceneTimeline>(flights);
    plan = frame.preparedGpuInput ? frame.preparedGpuInput
                                  : std::make_shared<StaticGpuPlan>(
                                        *root, frame.preparedStatic, w, h);
    rgbaVersionCapacity=plan->rgbaMaterialVersions;rgbaMetadataLimit=plan->rgbaMaterialMetadataLimit;
    rgbaReceiptRequired=rgbaVersionCapacity && RgbaMaterialReceiptEligible(*root);
    if(rgbaReceiptRequired)rgbaSourceBase=plan->prepared;
    rgbaGlobalMetadataBytes=globalMetadataBytes;
    Check(!rgbaVersionCapacity || rgbaVersionCapacity>=3,"RGBA material versions must be zero or at least three");
    Check(owner.fixedMap || (plan->arena->width == w && plan->arena->height == h),
          "Worker-prepared extent differs from framebuffer");
    auto &input = *plan->arena;
    ReserveCommitVector(uploadedBatches,plan->sourceCapacity.sources,root->snapshot.stamp);
    ReserveCommitVector(sourceUploads,flights,root->snapshot.stamp);
    ReserveCommitVector(shadingVersions,std::max(flights,rgbaVersionCapacity),root->snapshot.stamp);
    ReserveCommitVector(shadingAllocations,size_t(plan->sourceCapacity.sources)*3+size_t(rgbaVersionCapacity)*3,root->snapshot.stamp);
    ReserveCommitVector(imageAllocations,2048,root->snapshot.stamp);
    if (root->lights.size() > maxLights)
      throw AdmissionError{
          AdmissionCode::CapacityExceeded,
          root->snapshot.stamp,
          {},
          root->lights.size(),
          maxLights,
          "Explicit native light capacity exceeded",
          "Supply complete current light capacity; no omission or stale reuse"};
    Check(
        uint64_t(maxLights) <=
                (UINT64_MAX / versions - sizeof(cg::SceneCounts)) / 228 &&
            (uint64_t(maxLights) * 228 + sizeof(cg::SceneCounts)) * versions <=
                limit,
        "Explicit light version capacity exceeds GPU scope before allocation");
    // Allocate shared light-indexed scratch for the explicit maximum; the
    // publication's logical count is supplied separately on every frame.
    emissionCapacity=root->emission.Enabled()?root->emission.triangles:0;
    if(emissionCapacity)Check(root->emission.Valid() && root->emission.combinedLights==maxLights,
                             "Explicit combined emitter capacity differs from current root");
    input.lightCount = maxLights;
    input.counts.emitterCount = 0;
    Check(input.TextureCount() <= 2048,
          "Prepared textures exceed retained bindless descriptor extent");
    for (const auto &pool : input.pools)
      Check(!pool.extent ||
                1u + (pool.extent - 1u) / 64u <=
                    context.properties.limits.maxComputeWorkGroupCount[0],
            "Prepared vertex expansion exceeds device dispatch extent");
    input.lights[0] = input.lights[1] = Words(4);
    input.remaps[0] = input.remaps[1] = Words(4);
    for (const auto &p : root->products)
      ordinary |= !p->opaqueSurfaces.empty();
    auto requireEncoding=[&](const Words &responses) {
      for(size_t m=0;m<responses.size()/28;++m)
        if(!(responses[m*28+14]&0x40000u))
        if(((responses[m*28+14]&2u)!=0)!=ordinary)
          throw AdmissionError{AdmissionCode::UnsupportedMaterial,root->snapshot.stamp,{},0,0,
            "Mixed packed-native/RGBA material controls are outside this pipeline",
            "Use one already supported encoding mode; do not change existing sampling or fake-PBR controls implicitly"};
    };
    if (!owner.fixedMap) {
      requireEncoding(plan->prepared->responses);
    }
    if(rgbaReceiptRequired)Check(frame.preparedStatic->RgbaMaterialReceipt() &&
        rgbaSourceBase && rgbaSourceBase->RgbaMaterialReceipt() &&
        RgbaMaterialSourcesMatch(*rgbaSourceBase,rgbaSourceBase.get(),uploadedBatches),
        "Enabled RGBA pipeline requires factory-sealed current and fixed-source material receipts");
    // No environment was supplied/admitted by this first-image path. Do not
    // carry the harness's synthetic constant sky into a native world.
    input.environmentRadiance = root->sky.Enabled()?1.f:0.f;
    phase(coldSetup.checks);
    const auto pixelInit = owner.fixedMap ? OfflineResources::PixelBufferInit::GpuClear
                                          : OfflineResources::PixelBufferInit::UploadZeros;
    resources = std::make_shared<OfflineResources>(context, input, false,
                                                   plan->sourceCapacity.vertices, pixelInit,
                                                   plan->rigidFactCapacity, w,h);
    if (plan->unifiedRigidArena) {
      unifiedRigidFactHighwater = uint32_t(plan->prepared->facts.size());
      unifiedRigidSlots.resize(plan->prepared->rigidCount);
      for (uint32_t i = 0; i < plan->prepared->rigidCount; ++i)
        unifiedRigidSlots[i].slotIndex = i;
    }
    phase(coldSetup.resources);
    resources->UploadAndBuild(cmd, false, false,
        owner.fixedMap ? OfflineResources::BufferUploadLifetime::ConsumeOnRecord
                       : OfflineResources::BufferUploadLifetime::Retain);
    phase(coldSetup.uploads);
    CreateRigidArena(*resources,*plan,cmd);
    std::vector<std::weak_ptr<StaticGpuBlas>> available(plan->spans.size());
    const bool compiledMover=owner.fixedMap && frame.preparedStatic->objectLocalRigid;
    const uint32_t animatedUvRows = owner.fixedMap ? uint32_t(owner.fixedMap->animatedAreaUvs.size()) : 0u;
    scene = std::make_shared<StaticGpuScene>(
        resources, *plan, root, 1, available, cmd,
        frame.preparedStatic->objectLocalRigid && !compiledMover,frame.preparedStatic,compiledMover,animatedUvRows);
    phase(coldSetup.geometry);
    CreateStages(owner, shaders, measureCold);
    phase(coldSetup.stageHost);
    coldSetup.stageHost -= coldSetup.rt + coldSetup.compute;
    if (owner.fixedMap) {
      PrepareMaterialOverrideProfile();
      materialOverrides = StaticSceneBuffer(context, "PT material editor overrides",
          gpu::MaterialMapPixelStart + gpu::MaterialMapPixelCapacity);
      resources->buffers.emplace("materialOverrides", materialOverrides);
      // One graphics-queue table shared by the pixel banks and all frame bundles.
      // Writes are ordered before the first consumer of the new state.
      const std::vector<uint32_t> zero(gpu::MaterialMapPixelStart / sizeof(uint32_t));
      cmd->writeBuffer(materialOverrides, zero.data(), zero.size() * sizeof(zero[0]));
      cmd->setBufferState(materialOverrides, nvrhi::ResourceStates::ShaderResource);
      cmd->commitBarriers();
    }
    if (owner.fixedMap && globalFramebuffers.ptWorldScreenAtlas &&
        resources->nativeTextures.size()<2048)
      Check(context.device->writeDescriptorTable(resources->bindless,nvrhi::BindingSetItem::Texture_SRV(
          gpu::WorldScreenAtlasTexture,globalFramebuffers.ptWorldScreenAtlas)),"World screen descriptor rejected");
    scene->Bind(*resources, stages);
    auto initialShading=std::make_shared<ShadingVersion>();
    initialShading->materials=initialShading->fixedMaterialCount=input.materialCount;
    initialShading->fixedImageCount=uint32_t(resources->nativeTextures.size());
    initialShading->response=resources->B("responses0");initialShading->coverage=resources->B("coverage0");
    initialShading->sky=resources->B("skyRecords");initialShading->table=resources->bindless;
    if(owner.fixedMap && owner.fixedMap->visibleSky) {
      initialShading->nativeSky=owner.fixedMap->visibleSky;
      initialShading->compiledSkyApertures=true;
      const auto &records=initialShading->nativeSky->records;
      Check(records.size()==input.materialCount,"Compiled primary sky material count");
      initialShading->sky=StaticSceneBuffer(context,"sealed sky aperture records",records.size()*128);
      cmd->writeBuffer(initialShading->sky,records.data(),records.size()*128);
    }
    for(auto &texture:resources->nativeTextures) {
      auto image=std::make_shared<ShadingImage>();image->image=texture;
      initialShading->images.push_back(std::move(image));
    }
    shading=std::move(initialShading);
    sourceMeshes=std::make_shared<const MeshCohort>(scene->meshes);
    if (plan->unifiedSkinnedArena) {
      unifiedSkin = std::make_unique<UnifiedSkinnedGpu>(
          context, plan->unifiedSkinnedLimits, versions, shaders);
    } else if (plan->skinCapacity.Enabled()) {
      skin = std::make_unique<Md5GpuOwner>(context, *root, *plan, versions, shaders);
    }
    phase(coldSetup.shadingAndSkin);
    // The retained continuation decoder uses HOT48, unlike the compact primary
    // decoder. Populate its complete native static sidecar once, not per frame.
    stages.at("hot48")->Dispatch(cmd, *resources, 0, 0, nullptr,
                                 &scene->bindings.at("hot48")[0]);
    lightFrames.reserve(versions);
    for (uint32_t i = 0; i < versions; ++i) {
      auto version = scene;
      if (i && frame.preparedStatic->objectLocalRigid) {
        version = std::make_shared<StaticGpuScene>(
            resources, *plan, root, 1, available, cmd, !compiledMover,frame.preparedStatic,compiledMover,animatedUvRows);
        version->Bind(*resources, stages);
      }
      if (unifiedSkin) {
        unifiedSkin->Attach(*version, i);
        version->Bind(*resources, stages);
      } else if (skin) {
        skin->Attach(*version, i);
        version->Bind(*resources, stages);
      }
      // Only ordinary bootstrap descriptors already name the initial shading.
      // The sealed aperture's records and cube must be bound before reuse can
      // treat this physical slot as holding the same shading.
      auto frame = std::make_shared<LightingFrame>(i, maxLights, *version,
          *resources, stages, emissionCapacity, shading->compiledSkyApertures ? shading : nullptr);
      frame->scene = version;
      if(!shading->compiledSkyApertures)frame->shading=shading;
      if(owner.fixedMap && root->emission.Enabled()) {
        const auto &fixed=owner.fixedMap->emission;
        auto write=[&](nvrhi::IBuffer *buffer,const auto &values) {
          if(!values.empty())cmd->writeBuffer(buffer,values.data(),values.size()*sizeof(values.front()));
        };
        // The map prefix is resident in both ranges. Its temporal remap is
        // used only when there is an accepted predecessor (previous count > 0).
        // The retained shader obtains history from the remap, not record.previousIndex.
        write(frame->current,fixed.packed.records);
        write(frame->previous,fixed.packed.records);
        write(frame->remap,fixed.packed.previousToCurrent);
        write(frame->emissionReplay,fixed.replay);
        write(frame->emissionGeometry,fixed.geometry);
        write(frame->emissionCdf,fixed.cdf);
        write(frame->emissionLookup,fixed.lookup);
      }
      lightFrames.push_back(std::move(frame));
    }
    phase(coldSetup.slots);
    uint64_t bytes = 0;
    auto add = [&](uint64_t n) {
      Check(n <= UINT64_MAX - bytes, "GPU scope byte overflow");
      bytes += n;
    };
    offlineBuffersGpuBytes += resources->pixels.bufferBytes;
    offlineTargetsGpuBytes += resources->pixels.textureBytes;
    add(resources->pixels.Bytes());
    for (const auto &b : resources->buffers) {
      const uint64_t sz = device->getBufferMemoryRequirements(b.second).size;
      add(sz);
      if (b.first == "rigidRaw" || b.first == "rigidIndices" || b.first == "hot2")
        rigidArenaGpuBytes += sz;
      else
        offlineBuffersGpuBytes += sz;
    }
    for (const auto &t : resources->textures) {
      const uint64_t sz = device->getTextureMemoryRequirements(t).size;
      add(sz);
      if (std::find(resources->nativeTextures.begin(), resources->nativeTextures.end(), t) != resources->nativeTextures.end())
        staticTexturesGpuBytes += sz;
      else
        offlineTargetsGpuBytes += sz;
    }
    if(owner.fixedMap && owner.fixedMap->visibleSky) {
      add(owner.fixedMap->visibleSkyGpuBytes);
      add(device->getBufferMemoryRequirements(shading->sky).size);
    }
    for (const auto &b : scene->buffers)
      if(b.first.rfind("md5",0)!=0) {
        const uint64_t sz = device->getBufferMemoryRequirements(b.second).size;
        add(sz);
        offlineBuffersGpuBytes += sz;
      }
    for (const auto &frame : lightFrames) {
      if (frame->scene != scene) {
        for (const auto &b : frame->scene->buffers)
          if(b.first.rfind("md5",0)!=0) {
            const uint64_t sz = device->getBufferMemoryRequirements(b.second).size;
            add(sz);
            offlineBuffersGpuBytes += sz;
          }
        const uint64_t tlasSz = device->getAccelStructMemoryRequirements(frame->scene->tlas->as).size;
        add(tlasSz);
        blasTlasGpuBytes += tlasSz;
      }
      for (const auto &buffer :
           {frame->current, frame->previous, frame->remap, frame->counts,
            frame->emissionReplay,frame->emissionGeometry,frame->emissionCdf,frame->emissionLookup})
        if(buffer) {
          const uint64_t sz = device->getBufferMemoryRequirements(buffer).size;
          add(sz);
          offlineBuffersGpuBytes += sz;
        }
    }
    {
      const uint64_t tlasSz = device->getAccelStructMemoryRequirements(scene->tlas->as).size;
      add(tlasSz);
      blasTlasGpuBytes += tlasSz;
    }
    for (const auto &m : scene->meshes)
      if (m) {
        const uint64_t blasSz = device->getAccelStructMemoryRequirements(m->as).size;
        add(blasSz);
        blasTlasGpuBytes += blasSz;
      }
    if (bytes > limit)
      throw AdmissionError{
          AdmissionCode::GpuBudgetExceeded,
          root->snapshot.stamp,
          {},
          bytes,
          limit,
          "Known prepared GPU requirements exceed the explicit scope after "
          "allocation; no render recorded",
          "Supply an explicit scope for these resources; this is not a "
          "whole-game budget or an OOM reservation"};
    knownGpuBytes = bytes;
    staticPositionCount = uint32_t(input.positions.size());
    staticIndexCount = uint32_t(input.indices.size());
    staticMaterialCount = uint32_t(input.materials.size());
    if (owner.fixedMap) {
      // All static textures and geometry buffers have been copied into Vulkan
      // staging memory by UploadAndBuild() and all flight StaticGpuScene layouts
      // have been built. Release CPU pixel buffers and duplicate SceneInput vectors
      // while keeping metadata/revision keys intact.
      auto &mutablePrepared = *const_cast<PreparedStaticWorld *>(plan->prepared.get());
      for (auto &tex : mutablePrepared.textures) {
        if (tex.source) {
          releasedStaticTexCpuBytes += tex.source->ReleasePixelStorage();
        }
        releasedStaticTexCpuBytes += uint64_t(tex.rgba32f.capacity()) * sizeof(float);
        std::vector<float>{}.swap(tex.rgba32f);
      }
      auto dropVec = [&](auto &v) {
        using T = typename std::decay_t<decltype(v)>::value_type;
        releasedArenaCpuBytes += uint64_t(v.capacity()) * sizeof(T);
        std::vector<T>{}.swap(v);
      };
      for (auto &nt : input.nativeTextures) {
        releasedArenaCpuBytes += uint64_t(nt.rgba.capacity()) * sizeof(float);
        std::vector<float>{}.swap(nt.rgba);
        nt.packedSource.reset();
      }
      dropVec(input.nativeTextures);
      dropVec(input.positions);
      dropVec(input.raw);
      dropVec(input.indices);
      dropVec(input.facts);
      dropVec(input.policies);
      dropVec(input.materials);
      dropVec(input.classes);
      dropVec(input.skyMaterialFlags);
      for (unsigned i = 0; i < 2; ++i) {
        dropVec(input.responses[i]);
        dropVec(input.coverage[i]);
      }
    }
    if (unifiedSkin) {
      if (unifiedSkin->bufferBytes > limit - knownGpuBytes)
        throw AdmissionError{AdmissionCode::GpuBudgetExceeded, root->snapshot.stamp, {},
                             knownGpuBytes + unifiedSkin->bufferBytes, limit,
                             "Unified MD5 plus existing GPU scope exceeds capacity",
                             "Supply explicit scoped capacity"};
      knownGpuBytes += unifiedSkin->bufferBytes;
    } else if (skin) {
      if (skin->bufferBytes > limit - knownGpuBytes)
        throw AdmissionError{AdmissionCode::GpuBudgetExceeded, root->snapshot.stamp, {},
                             knownGpuBytes + skin->bufferBytes, limit,
                             "MD5 plus existing GPU scope exceeds capacity",
                             "Supply explicit scoped capacity"};
      knownGpuBytes += skin->bufferBytes;
    }
    phase(coldSetup.budget);
    if (measureCold) {
      coldSetup.total = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(phaseStart-start).count());
      coldSetup.measured = true;
    }
  }
  std::shared_ptr<SourceAppend> PrepareAppend(const OwnedNativeRoot &root,const GpuFrameView &frame,
                                                    uint64_t budget) {
    const auto &catalogue=frame.preparedStatic->catalogue?frame.preparedStatic->catalogue:frame.preparedStatic;
    const auto &batches=catalogue->rigidBatches;
    for(size_t i=0;i<std::min(batches.size(),uploadedBatches.size());++i)
      Check(batches[i]==uploadedBatches[i],"Immutable GPU source receipt prefix changed; explicit reset required");
    if(batches.size()<=uploadedBatches.size())return {};
    for(size_t i=uploadedBatches.size();i<batches.size();++i) {
      Check(batches[i] && batches[i]->packed,"Incomplete rigid shading batch");
      const auto &responses=batches[i]->packed->responses;
      for(size_t m=0;m<responses.size()/28;++m)
        if(((responses[m*28+14]&2u)!=0)!=ordinary)
          throw AdmissionError{AdmissionCode::UnsupportedMaterial,root.snapshot.stamp,{},0,0,
            "New material requires a different global sampling/BRDF mode",
            "Keep the current supported encoding mode; mixed-mode support requires separate audited controls"};
    }
    Check(plan->sourceCapacity.Enabled(),"Explicit rigid GPU arena required for new sources");
    uint64_t sourceCount=0;
    for(const auto &batch:batches) {
      Check(batch && batch->packed,"Incomplete rigid source batch");
      sourceCount+=batch->packed->members.size();
    }
    auto error=CheckRigidArena(root.snapshot.stamp,plan->sourceCapacity,
                               catalogue->geometryCounts.pools[2].x,catalogue->geometryCounts.pools[2].y,sourceCount);
    if(error)throw error;
    auto append=std::make_shared<SourceAppend>();auto cohort=std::make_shared<MeshCohort>(*sourceMeshes);
    auto account=[&](uint64_t n) {
      if(n>budget-std::min(budget,knownGpuBytes) || append->addedGpuBytes>budget-knownGpuBytes-n)
        throw AdmissionError{AdmissionCode::GpuBudgetExceeded,root.snapshot.stamp,{},knownGpuBytes+append->addedGpuBytes+n,budget,
                             "Rigid append BLAS/metadata exceeds current GPU scope before recording",
                             "Supply explicit capacity; current scene/history remain uncommitted"};
      append->addedGpuBytes+=n;
    };
    uint32_t expectedV=plan->prepared->compact.extent,expectedI=uint32_t(plan->prepared->indices.size());
    for(size_t i=0;i<batches.size();++i) {
      const auto &batch=batches[i];
      Check(batch && batch->packed && batch->vertexBase==expectedV && batch->indexBase==expectedI,
            "Rigid append range is not an immutable contiguous prefix");
      expectedV+=batch->packed->compact.extent;expectedI+=uint32_t(batch->indices.size());
      if(i<uploadedBatches.size())continue;
      if(append->batches.empty())append->firstVertex=batch->vertexBase;
      append->batches.push_back(batch);
      for(const auto &draw:batch->packed->draws) if(draw.indexCount) {
        StaticGpuSpan span;span.rigid=true;span.indexBase=batch->indexBase+draw.firstIndex;
        span.preparedIndexCount=draw.indexCount;span.certificate=batch->packed->members.at(draw.parent).certificate;
        if(span.certificate->GeometryData().skinJointCount) {
          cohort->push_back({});
          continue; // Only versioned deformed output may become an MD5 BLAS.
        }
        auto mesh=std::make_shared<StaticGpuBlas>(resources,span,nullptr,true,true,expectedV);
        account(context.device->getAccelStructMemoryRequirements(mesh->as).size);
        cohort->push_back(mesh);append->builds.push_back(std::move(mesh));
      }
    }
    append->vertexCount=expectedV-append->firstVertex;append->meshes=cohort;
    Check(append->vertexCount && 1u+(append->vertexCount-1u)/64u<=context.properties.limits.maxComputeWorkGroupCount[0],
          "Appended HOT48 expansion exceeds device dispatch extent");
    auto pools=plan->arena->pools;for(auto &pool:pools)pool.extent=0;
    pools[2]=RigidArenaPool(plan->sourceCapacity,append->vertexCount);
    for(auto &stream:pools[2].streams)if(stream.offset!=cg::Absent)stream.offset+=append->firstVertex*stream.stride;
    append->metadataWords=Wire(pools);
    append->metadata=StaticSceneBuffer(context,"immutable appended source expansion metadata",append->metadataWords.size()*4);
    append->metadataBytes=context.device->getBufferMemoryRequirements(append->metadata).size;
    account(append->metadataBytes);
    auto &stage=*stages.at("hot48");append->hotBindings=OwnAppendBindings(scene->bindings.at("hot48")[0]);
    for(unsigned set=0;set<append->hotBindings.size();++set) {
      if(set!=0 && set!=3) {
        auto current=AppendBindingForLayout(context.device,append->hotBindings[set],stage.compute->getDesc().bindingLayouts[set]);
        append->hotBindings[set]=std::move(current);continue;
      }
      auto desc=*append->hotBindings[set]->getDesc();bool replaced=false;
      for(auto &binding:desc.bindings) {
        if(set==0 && binding.slot==2 && binding.type==nvrhi::ResourceType::RawBuffer_UAV) {
          binding=nvrhi::BindingSetItem::RawBuffer_UAV(2,resources->B("hot2"))
                      .setRange({uint64_t(append->firstVertex)*48,uint64_t(append->vertexCount)*48});
          replaced=true;
        }
        if(set==3 && binding.slot==567 && binding.type==nvrhi::ResourceType::RawBuffer_SRV) {
          binding=nvrhi::BindingSetItem::RawBuffer_SRV(567,append->metadata);replaced=true;
        }
      }
      Check(replaced,"Retained appended HOT48 binding contract mismatch");
      auto binding=context.device->createBindingSet(desc,stage.compute->getDesc().bindingLayouts[set]);
      Check(bool(binding),"Rigid append descriptor capacity exhausted");
      append->hotBindings[set]=binding;
      Check(append->hotBindings[set]->getLayout()==stage.compute->getDesc().bindingLayouts[set],
            "New HOT48 descriptor layout mismatch at allocation");
    }
    return append;
  }
  void PrepareCurrentShading(const OwnedNativeRoot &root,const GpuFrameView &frame,uint64_t budget,
                             std::shared_ptr<SourceAppend> &append) {
    const auto &catalogue=frame.preparedStatic->catalogue?frame.preparedStatic->catalogue:frame.preparedStatic;
    const auto tail=frame.preparedStatic->rgbaMaterials?frame.preparedStatic->rgbaMaterials->payload:nullptr;
    Check(plan->rgbaMaterialVersions==rgbaVersionCapacity && plan->rgbaMaterialMetadataLimit==rgbaMetadataLimit,
          "Current public plan changed the fixed RGBA material capacity policy");
    if(rgbaVersionCapacity && !rgbaReceiptRequired)
      Check(!tail && !frame.preparedStatic->RgbaMaterialReceipt(),"Resident-only pipeline cannot activate current material receipts or tails");
    if(rgbaReceiptRequired) {
      Check(plan->prepared==rgbaSourceBase && frame.preparedStatic->RgbaMaterialReceipt(),
            "Enabled RGBA current membership lacks its immutable-source material receipt");
      Check(RgbaMaterialSourcesMatch(*frame.preparedStatic,rgbaSourceBase.get(),uploadedBatches,append?&append->batches:nullptr),
            "Current RGBA material receipt names a different fixed source prefix");
    }
    if(!tail && !shading->rgbaManaged && (!append || append->batches.empty()))return;
    uint64_t oldFixed=plan->prepared->geometryCounts.responseCount,oldImages=plan->prepared->textures.size();
    for(const auto &b:uploadedBatches){oldFixed+=b->packed->responses.size()/28;oldImages+=b->packed->textures.size();}
    Check(oldFixed==shading->fixedMaterialCount && oldImages==shading->fixedImageCount &&
          oldFixed<=shading->materials && oldImages<=shading->images.size(),"GPU fixed shading receipt disagrees with uploaded source prefix");
    uint64_t fixed=oldFixed,images=oldImages;
    if(append)for(const auto &b:append->batches){fixed+=b->packed->responses.size()/28;images+=b->packed->textures.size();}
    Check(fixed==catalogue->geometryCounts.responseCount && fixed<=UINT32_MAX && images<=UINT32_MAX,
          "Current source materials are not the immutable uploaded fixed prefix");
    if(tail)Check(tail->catalogue==catalogue && tail->fixedMaterialCount==fixed && tail->fixedImageCount==images,
                  "Current RGBA tail belongs to another fixed source catalogue");
    const uint64_t total=fixed+(tail?tail->responses.size()/28:0),totalImages=images+(tail?tail->textures.size():0);
    Check(total==frame.preparedStatic->geometryCounts.responseCount && total<=UINT32_MAX,
          "Current material tail count is incoherent");
    if(fixed==oldFixed && images==oldImages && tail==shading->rgbaPayload && total==shading->materials)return;
    const bool managed=bool(tail)||shading->rgbaManaged;
    if(managed) {
      Check(rgbaVersionCapacity>=3,"Current RGBA material versions are disabled or below three");
      uint64_t live=0;for(const auto &w:shadingVersions)if(const auto v=w.lock())live+=v->rgbaManaged;
      if(live>=rgbaVersionCapacity)
        throw AdmissionError{AdmissionCode::CapacityExhausted,root.snapshot.stamp,{},live+1,rgbaVersionCapacity,
          "Live immutable RGBA GPU shading versions exhausted","Release actual old readers and retry within explicit version capacity"};
    }
    if(!append){append=std::make_shared<SourceAppend>();append->meshes=sourceMeshes;}
    if(totalImages>2048)
      throw AdmissionError{AdmissionCode::CapacityExceeded,root.snapshot.stamp,{},totalImages,2048,
        "Retained bindless image capacity is full","Provide explicit supported bounded material content"};
    auto account=[&](uint64_t n) {
      if(knownGpuBytes>budget || append->addedGpuBytes>budget-knownGpuBytes || n>budget-knownGpuBytes-append->addedGpuBytes)
        throw AdmissionError{AdmissionCode::GpuBudgetExceeded,root.snapshot.stamp,{},knownGpuBytes+append->addedGpuBytes+n,budget,
          "Current/retired material GPU resources exceed explicit scope","Supply capacity or release completed owners; no partial scene"};
      append->addedGpuBytes+=n;
    };
    auto material=std::make_shared<ShadingVersion>();material->version=root.snapshot.stamp.root;
    material->emissionSignature=shading->emissionSignature;material->materials=uint32_t(total);
    material->fixedMaterialCount=uint32_t(fixed);material->fixedImageCount=uint32_t(images);
    material->rgbaManaged=managed;material->rgbaPayload=tail;
    material->images.assign(shading->images.begin(),shading->images.begin()+size_t(oldImages));
    auto buffer=[&](const char *name,uint64_t stride) {
      auto b=StaticSceneBuffer(context,name,total*stride);const auto bytes=context.device->getBufferMemoryRequirements(b).size;
      account(bytes);append->newBuffers.push_back({b,bytes});return b;
    };
    material->response=buffer("immutable current material responses",112);
    material->coverage=buffer("immutable current material coverage",48);
    material->sky=buffer("immutable current native anchor certificates",128);
    auto texture=[&](const PreparedStaticTexture &t) {
      const auto &source=*t.source;
      Check(source.width<=context.properties.limits.maxImageDimension2D && source.height<=context.properties.limits.maxImageDimension2D,"Appended image dimensions exceed device limits");
      nvrhi::TextureDesc d;d.debugName="immutable current native image";d.width=source.width;d.height=source.height;
      d.mipLevels=source.packed.empty()?1u:uint32_t(source.mips.size());
      d.format=source.packed.empty()?nvrhi::Format::RGBA32_FLOAT:
          source.packedFormat==native_frontend::Image::PackedFormat::BC1?nvrhi::Format::BC1_UNORM:nvrhi::Format::BC3_UNORM;
      d.initialState=nvrhi::ResourceStates::ShaderResource;d.keepInitialState=true;
      if(source.encoding==native_frontend::Image::Encoding::GreenAlpha) {
        d.componentMapping.r=d.componentMapping.g=d.componentMapping.b=nvrhi::ComponentSwizzle::One;
        d.componentMapping.a=nvrhi::ComponentSwizzle::Green;
      }
      auto image=std::make_shared<ShadingImage>();image->image=context.device->createTexture(d);
      Check(bool(image->image),"Appended native image allocation exhausted");
      image->bytes=context.device->getTextureMemoryRequirements(image->image).size;account(image->bytes);
      material->images.push_back(image);append->newImages.push_back(std::move(image));
    };
    for(const auto &batch:append->batches)for(const auto &t:batch->packed->textures)texture(t);
    if(tail)for(const auto &t:tail->textures)texture(t);
    Check(material->images.size()==totalImages,"Current image version is incomplete");
    material->table=context.device->createDescriptorTable(resources->bindlessLayout);
    Check(bool(material->table),"Appended image descriptor table exhausted");
    context.device->resizeDescriptorTable(material->table,2048,false);
    Check(material->table->getCapacity()==2048,"Appended image table extent rejected");
    for(uint32_t i=0;i<2048;++i)
      Check(context.device->writeDescriptorTable(material->table,nvrhi::BindingSetItem::Texture_SRV(i,
          i<material->images.size() ? material->images[i]->image :
          i==gpu::WorldScreenAtlasTexture && globalFramebuffers.ptWorldScreenAtlas ?
            globalFramebuffers.ptWorldScreenAtlas : resources->white)),"Appended image descriptor write rejected");
    append->copyMaterialCount=uint32_t(oldFixed);append->rgbaTail=tail;
    append->previousShading=shading;append->newShading=std::move(material);
    if(root.timings.captureProfile.enabled){append->profileMaterialAppend=true;append->profileImageAppend=totalImages!=oldImages || bool(tail);}
  }
  void PrepareEmissionShading(const OwnedNativeRoot &root,const GpuFrameView &selected,uint64_t budget,
                              LightingFrame &frame,bool collectEvidence,
                              std::shared_ptr<SourceAppend> &append) {
    if(!root.emission.Enabled())return;
    // RecordGpu already checked this exact immutable root/certificate before
    // choosing any writable version. Do not hash the whole scene a second time.
    Check(bool(selected.preparedEmission),"Validated emission certificate required");
    const auto before=append && append->newShading?append->newShading:shading;
    // Emitter movement changes current light geometry, not material RGB.
    const bool changed=before->emissionSignature!=selected.preparedEmission->materialSignature;
    // Source append has already prepared a fresh, immutable table. Diagnostic
    // handles also remain immutable: they may be kept for a later read that is
    // not covered by the current frame's submission receipt.
    const bool pooled=!collectEvidence && !(append && append->newShading);
    const bool snapshot=collectEvidence && before->responseStorage && !(append && append->newShading);
    // An unchanged immutable table can be shared. A pooled table cannot be
    // shared into another bundle: that would pin both bundles as committed
    // and deadlock the explicitly supported two-bundle configuration.
    const bool copyForBundle=pooled && bool(before->responseStorage);
    if(!changed && !snapshot && !copyForBundle)return;
    if(!append){append=std::make_shared<SourceAppend>();append->meshes=sourceMeshes;}
    if(changed && root.timings.captureProfile.enabled)append->profileEmissionUpdate=true;
    if(!append->newShading) {
      auto next=std::make_shared<ShadingVersion>(*before);next->version=root.snapshot.stamp.root;
      const uint64_t size=uint64_t(next->materials)*112;
      if(pooled && frame.pooledResponse && frame.pooledResponse->getDesc().byteSize>=size)
        next->response=frame.pooledResponse;
      else {
        next->response=StaticSceneBuffer(context,pooled?"bundle material response":"immutable diagnostic material response",size);
        const auto bytes=context.device->getBufferMemoryRequirements(next->response).size;
        if(knownGpuBytes>budget || append->addedGpuBytes>budget-knownGpuBytes || bytes>budget-knownGpuBytes-append->addedGpuBytes)
          throw AdmissionError{AdmissionCode::GpuBudgetExceeded,root.snapshot.stamp,{},knownGpuBytes+append->addedGpuBytes+bytes,budget,
            "Current/retired material response exceeds explicit GPU scope","Supply explicit capacity; no recording or history promotion"};
        append->addedGpuBytes+=bytes;append->newBuffers.push_back({next->response,bytes});
        append->installPooledResponse=pooled;
      }
      Check(next->response!=before->response,"Writable response aliases committed material contents");
      next->responseStorage=pooled?frame.storage:nullptr;
      next->responseContentVersion=pooled?root.snapshot.stamp.root:0;
      append->previousShading=before;append->newShading=std::move(next);
    }
    append->newShading->emissionSignature=selected.preparedEmission->materialSignature;
    if(changed)append->emission=selected.preparedEmission;
  }
  void PrepareSkyShading(const OwnedNativeRoot &root,const GpuFrameView &frame,uint64_t budget,std::shared_ptr<SourceAppend> &append) {
    if(!root.sky.Enabled())return;
    Check(bool(frame.preparedSky),"Validated sky certificate required"); // Same RecordGpu validation as above.
    const auto &sky=*frame.preparedSky;
    const auto before=append && append->newShading?append->newShading:shading;
    if(before->nativeSky==frame.preparedSky)return; // Immutable unchanged publication, no copy/allocation.
    if(!append){append=std::make_shared<SourceAppend>();append->meshes=sourceMeshes;}
    if(!append->newShading) {
      append->previousShading=before;append->newShading=std::make_shared<ShadingVersion>(*before);
      append->newShading->version=root.snapshot.stamp.root;
    }
    auto &next=*append->newShading;
    const auto old=before->nativeSky;
    const bool payload=SkyPayloadChanged96(old.get(),sky);
    if(payload) {
      if(root.timings.captureProfile.enabled)append->profileSkyPayload=true;
      auto charge=[&](nvrhi::BufferHandle buffer) {
        const uint64_t bytes=context.device->getBufferMemoryRequirements(buffer).size;
        if(knownGpuBytes>budget || append->addedGpuBytes>budget-knownGpuBytes || bytes>budget-knownGpuBytes-append->addedGpuBytes)
          throw AdmissionError{AdmissionCode::GpuBudgetExceeded,root.snapshot.stamp,{},knownGpuBytes+append->addedGpuBytes+bytes,budget,
            "Current/retired native sky material allocation exceeds GPU scope","Supply explicit capacity; no recording or history promotion"};
        append->addedGpuBytes+=bytes;append->newBuffers.push_back({buffer,bytes});
      };
      if(next.response==shading->response){next.response=StaticSceneBuffer(context,"versioned sky terminal response",uint64_t(next.materials)*112);next.responseStorage.reset();next.responseContentVersion=0;charge(next.response);}
      next.sky=StaticSceneBuffer(context,"current evaluated native sky records",uint64_t(next.materials)*128);charge(next.sky);
      append->sky=frame.preparedSky;
    }
    next.nativeSky=frame.preparedSky;
    // Certificates are candidates until SubmitGpu promotes this shading owner.
    // Compare to the last successful publication, never a rejected capture.
    const auto &committed=*shading;
    const auto prior=committed.nativeSky;
    const bool selective=sky.settings.cached && sky.settings.sourceResponse && sky.settings.visibility && sky.settings.material && sky.staticGeometry;
    const bool visChanged=!committed.skyCacheEnabled || !prior || prior->visibilityGeometry!=sky.visibilityGeometry || prior->visibilityMaterial!=sky.visibilityMaterial;
    next.skyVisibilityEpoch=committed.skyVisibilityEpoch;
    bool wrap=false;
    if(visChanged){next.skyVisibilityEpoch=(next.skyVisibilityEpoch+1u)&65535u;wrap=next.skyVisibilityEpoch==0;}
    uint64_t deps=1469598103934665603ull;
    for(uint64_t n:{selective?sky.staticGeometry:sky.visibilityGeometry,selective?sky.staticMaterial:sky.visibilityMaterial,
        sky.radiance,uint64_t(sky.settings.sourceResponse),uint64_t(selective),uint64_t(selective?sky.settings.approximation:0),uint64_t(next.materials),uint64_t(next.images.size())})
      for(unsigned b=0;b<8;++b){deps^=uint8_t(n>>(b*8));deps*=1099511628211ull;}
    next.skyRadianceEpoch=committed.skyRadianceEpoch;
    if(sky.settings.cached && (!committed.skyCacheEnabled || wrap || deps!=committed.skyDependencies)) {
      if(next.skyRadianceEpoch==UINT32_MAX)throw AdmissionError{AdmissionCode::CapacityExhausted,root.snapshot.stamp,{},UINT32_MAX,UINT32_MAX,
        "Sky radiance epoch exhausted","Reset renderer history explicitly"};
      ++next.skyRadianceEpoch;
    }
    next.skyCacheEnabled=sky.settings.cached;next.skyDependencies=deps;
    next.skyPolicy=sky.settings.cached?(1u|(sky.settings.sourceResponse?2u:0u)|(selective?4u:0u)|
      ((selective?sky.settings.approximation:0u)<<3u)|(sky.settings.activity?32u:0u)|(next.skyVisibilityEpoch<<8u)):0;
  }
  void RecordAppend(SourceAppend &append,nvrhi::ICommandList *cmd) {
    auto write=[&](nvrhi::IBuffer *buffer,const void *data,uint64_t bytes,uint64_t offset=0) {
      const auto &d=buffer->getDesc();
      if(offset>d.byteSize || bytes>d.byteSize-offset)
        throw std::runtime_error(std::string("Appended upload exceeds ")+d.debugName+" bytes="+std::to_string(bytes)+" offset="+std::to_string(offset)+" capacity="+std::to_string(d.byteSize));
      cmd->writeBuffer(buffer,data,bytes,offset);
    };
    if(append.newShading) {
      const auto &old=*append.previousShading;const auto &next=*append.newShading;
      const uint32_t copyRows=append.copyMaterialCount==gpu::Absent?old.materials:append.copyMaterialCount;
      if(next.response!=old.response) {
        const uint64_t bytes=uint64_t(copyRows)*112;
        cmd->copyBuffer(next.response,0,old.response,0,bytes);
        append.responseCopyBytes+=bytes;
      }
      if(next.coverage!=old.coverage)cmd->copyBuffer(next.coverage,0,old.coverage,0,uint64_t(copyRows)*48);
      if(next.sky!=old.sky && !append.sky)cmd->copyBuffer(next.sky,0,old.sky,0,uint64_t(copyRows)*128);
      uint32_t material=copyRows,image=append.copyMaterialCount==gpu::Absent?uint32_t(old.images.size()):old.fixedImageCount;
      auto uploadPart=[&](const auto &part) {
        if(!part.responses.empty()) {
          write(next.response,part.responses.data(),part.responses.size()*4,uint64_t(material)*112);
          write(next.coverage,part.coverage.data(),part.coverage.size()*4,uint64_t(material)*48);
          // Same retained sky certificate encoding as the initial upload.
          Words sky(part.skyMaterialFlags.size()*32);
          for(uint32_t i=0;i<part.skyMaterialFlags.size();++i) {
            sky[i*32]=part.skyMaterialFlags[i];F4(sky,i*128+16,1,1,1,1);
            for(uint32_t row=0;row<3;++row){sky[i*32+8+row*4+row]=Word(1);sky[i*32+20+row*4+row]=Word(1);}
          }
          if(!append.sky)write(next.sky,sky.data(),sky.size()*4,uint64_t(material)*128);
          append.shadingUploadBytes+=part.responses.size()*4+part.coverage.size()*4+sky.size()*4;
          material+=uint32_t(part.responses.size()/28);
        }
        for(const auto &texture:part.textures) {
          auto handle=next.images.at(image++)->image;const auto &source=*texture.source;
          if(source.packed.empty()) {
            cmd->writeTexture(handle,0,0,texture.rgba32f.data(),source.width*16);
            append.shadingUploadBytes+=texture.rgba32f.size()*4;
          } else for(uint32_t level=0;level<source.mips.size();++level) {
            const auto &m=source.mips[level];cmd->writeTexture(handle,0,level,source.packed.data()+m.offset,m.rowPitch);
            append.shadingUploadBytes+=m.bytes;
          }
        }
      };
      for(const auto &batch:append.batches)uploadPart(*batch->packed);
      if(append.rgbaTail)uploadPart(*append.rgbaTail);
      Check(material==next.materials && image==next.images.size(),"Current material upload did not initialize its complete logical domain");
    }
    if(append.emission || append.sky) {
      // The full-table copy and RGB patch overlap. NVRHI elides a same-state
      // CopyDest transition, so explicitly finish that transfer epoch first.
      cmd->setBufferState(append.newShading->response,nvrhi::ResourceStates::ShaderResource);
      cmd->commitBarriers();
    }
    if(append.emission)for(const auto &update:append.emission->materials) {
      Check(update.material<append.newShading->materials,"Emissive material row outside coherent shading count");
      write(append.newShading->response,update.color.data(),16,uint64_t(update.material)*112+16);
      append.shadingUploadBytes+=16;
    }
    if(append.sky) {
      const auto &sky=*append.sky;
      write(append.newShading->sky,sky.records.data(),sky.records.size()*128);
      for(const auto &r:sky.responses)write(append.newShading->response,r.color.data(),16,uint64_t(r.material)*112+16);
      append.shadingUploadBytes+=sky.records.size()*128+sky.responses.size()*16;
    }
    if(!append.vertexCount)return;
    const auto &pool=plan->arena->pools[2];
    for(const auto &batch:append.batches) {
      const auto &packed=*batch->packed;
      for(uint32_t a=0;a<cg::AttributeCount;++a) {
        const auto &from=packed.compact.streams[a];if(from.offset==cg::Absent)continue;
        // Match CreateRigidArena: the immutable source arena keeps base UVs;
        // current per-surface primary/normal coordinates live in versioned UV
        // planes. A material-bearing preparation may carry a normal-UV stream,
        // but the arena's absent sentinel must never become an upload offset.
        if(a==cg::NormalUv && pool.streams[a].offset==cg::Absent)continue;
        Check(pool.streams[a].offset!=cg::Absent,"Appended source attribute is outside the immutable arena schema");
        const uint64_t bytes=uint64_t(from.count)*from.stride;
        write(resources->B("rigidRaw"),reinterpret_cast<const uint8_t*>(packed.raw.data())+from.offset,
                         bytes,uint64_t(pool.streams[a].offset)+uint64_t(batch->vertexBase)*from.stride);
        append.uploadBytes+=bytes;
      }
      write(resources->B("rigidIndices"),batch->indices.data(),batch->indices.size()*4,uint64_t(batch->indexBase)*4);
      append.uploadBytes+=batch->indices.size()*4;
    }
    write(append.metadata,append.metadataWords.data(),append.metadataWords.size()*4);
    nvrhi::ComputeState state;state.pipeline=stages.at("hot48")->compute;state.bindings=AppendBindingView(append.hotBindings);
    for(unsigned set=0;set<state.bindings.size();++set)
      if(state.bindings[set]->getLayout()!=state.pipeline->getDesc().bindingLayouts[set])
        throw std::runtime_error("Appended HOT48 binding layout differs at set "+std::to_string(set));
    cmd->setComputeState(state);cmd->dispatch(1u+(append.vertexCount-1u)/64u,1,1);
    cmd->setBufferState(resources->B("rigidRaw"),nvrhi::ResourceStates::AccelStructBuildInput);
    cmd->setBufferState(resources->B("rigidIndices"),nvrhi::ResourceStates::AccelStructBuildInput);
    cmd->commitBarriers();
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};b.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    VkCommandBuffer cb=cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,0,1,&b,0,nullptr,0,nullptr);
    struct Restore { nvrhi::ICommandList *cmd;~Restore(){cmd->setEnableAutomaticBarriers(true);} } restore{cmd};
    cmd->setEnableAutomaticBarriers(false);
    for(const auto &mesh:append.builds)mesh->Build(cmd);
    cmd->setEnableAutomaticBarriers(true);
    cmd->setBufferState(resources->B("rigidRaw"),nvrhi::ResourceStates::ShaderResource);
    cmd->setBufferState(resources->B("rigidIndices"),nvrhi::ResourceStates::ShaderResource);
  }
  std::shared_ptr<SourceAppend> PrepareUnifiedRigidAppend(
      const OwnedNativeRoot &root,
      const std::shared_ptr<const UnifiedRigidFrameUpdate> &update,
      const std::shared_ptr<const UnifiedShadingAppend> &shadingAppend,
      uint32_t nextTotalMaterials,
      uint32_t nextTotalImages,
      uint64_t budget) {
    const bool hasModels = update && !update->modelAppends.empty();
    const bool hasShading = shadingAppend && !shadingAppend->Empty();
    if (!hasModels && !hasShading) return {};

    Check(plan->unifiedRigidArena && plan->sourceCapacity.Enabled(),
          "Unified rigid arena not configured on GPU pipeline");
    auto append = std::make_shared<SourceAppend>();
    append->unifiedRigid = true;
    append->unifiedUpdate = update;
    append->unifiedShading = shadingAppend;
    append->unifiedTotalMaterials = nextTotalMaterials;
    append->unifiedTotalImages = nextTotalImages;
    append->meshes = sourceMeshes;

    auto account = [&](uint64_t n) {
      if (n > budget - std::min(budget, knownGpuBytes) ||
          append->addedGpuBytes > budget - knownGpuBytes - n)
        throw AdmissionError{AdmissionCode::GpuBudgetExceeded, root.snapshot.stamp, {},
                             knownGpuBytes + append->addedGpuBytes + n, budget,
                             "Unified rigid append exceeds explicit GPU scope",
                             "Supply explicit capacity; current scene/history remain uncommitted"};
      append->addedGpuBytes += n;
    };

    if (hasModels) {
      Check(update->arenaVertexHighwater <= plan->sourceCapacity.vertices &&
            update->arenaIndexHighwater <= plan->sourceCapacity.indices &&
            update->arenaFactHighwater <= plan->prepared->facts.size() + plan->rigidFactCapacity,
            "Unified rigid append exceeds reserved GPU arena capacities");
      uint32_t expectedV = unifiedRigidVertexHighwater;
      uint32_t expectedI = unifiedRigidIndexHighwater;
      uint32_t expectedF = unifiedRigidFactHighwater;
      uint32_t expectedModel = uint32_t(unifiedRigidBlases.size());
      append->firstVertex = expectedV;
      for (const auto &model : update->modelAppends) {
        const bool hasFacts = model.mergedMultiSurface;
        Check(model.modelId == expectedModel &&
              model.vertexBase == expectedV &&
              model.indexBase == expectedI &&
              (hasFacts ? (model.factBase == expectedF && model.facts.size() == model.primitiveCount && model.policies.size() == model.primitiveCount)
                        : (model.factBase == 0u && model.facts.empty() && model.policies.empty())) &&
              model.vertexCount > 0 && model.indexCount > 0 && (model.indexCount % 3u) == 0,
              "Unified rigid append range is not contiguous");
        expectedV += model.vertexCount;
        expectedI += model.indexCount;
        if (hasFacts) expectedF += model.primitiveCount;
        ++expectedModel;

        StaticGpuSpan span;
        span.rigid = true;
        span.indexBase = model.indexBase;
        span.preparedIndexCount = model.indexCount;
        auto mesh = std::make_shared<StaticGpuBlas>(
            resources, span,  nullptr, true, true, expectedV);
        account(context.device->getAccelStructMemoryRequirements(mesh->as).size);
        append->unifiedBlases.push_back(std::move(mesh));
        append->unifiedGeometries.push_back(model.geometry);
      }
      Check(expectedV == update->arenaVertexHighwater &&
            expectedI == update->arenaIndexHighwater &&
            expectedF == update->arenaFactHighwater,
            "Unified rigid highwater disagrees with appended models");
      append->vertexCount = expectedV - append->firstVertex;
      append->unifiedVertexHighwater = expectedV;
      append->unifiedIndexHighwater = expectedI;
      append->unifiedFactHighwater = expectedF;
      Check(append->vertexCount &&
            1u + (append->vertexCount - 1u) / 64u <= context.properties.limits.maxComputeWorkGroupCount[0],
            "Unified rigid HOT48 expansion exceeds device dispatch extent");

      auto pools = plan->arena->pools;
      for (auto &pool : pools) pool.extent = 0;
      pools[2] = RigidArenaPool(plan->sourceCapacity, append->vertexCount, true);
      for (auto &stream : pools[2].streams)
        if (stream.offset != cg::Absent)
          stream.offset += append->firstVertex * stream.stride;
      append->metadataWords = Wire(pools);
      append->metadata = StaticSceneBuffer(
          context, "unified rigid append expansion metadata", append->metadataWords.size() * 4);
      append->metadataBytes = context.device->getBufferMemoryRequirements(append->metadata).size;
      account(append->metadataBytes);

      auto &stage = *stages.at("hot48");
      append->hotBindings = OwnAppendBindings(scene->bindings.at("hot48")[0]);
      for (unsigned set = 0; set < append->hotBindings.size(); ++set) {
        if (set != 0 && set != 3) {
          append->hotBindings[set] = AppendBindingForLayout(
              context.device, append->hotBindings[set], stage.compute->getDesc().bindingLayouts[set]);
          continue;
        }
        auto desc = *append->hotBindings[set]->getDesc();
        bool replaced = false;
        for (auto &binding : desc.bindings) {
          if (set == 0 && binding.slot == 2 && binding.type == nvrhi::ResourceType::RawBuffer_UAV) {
            binding = nvrhi::BindingSetItem::RawBuffer_UAV(2, resources->B("hot2"))
                          .setRange({uint64_t(append->firstVertex) * 48, uint64_t(append->vertexCount) * 48});
            replaced = true;
          }
          if (set == 3 && binding.slot == 567 && binding.type == nvrhi::ResourceType::RawBuffer_SRV) {
            binding = nvrhi::BindingSetItem::RawBuffer_SRV(567, append->metadata);
            replaced = true;
          }
        }
        Check(replaced, "Unified rigid HOT48 binding contract mismatch");
        auto binding = context.device->createBindingSet(desc, stage.compute->getDesc().bindingLayouts[set]);
        Check(bool(binding), "Unified rigid append descriptor capacity exhausted");
        append->hotBindings[set] = binding;
      }
    } else {
      append->unifiedVertexHighwater = unifiedRigidVertexHighwater;
      append->unifiedIndexHighwater = unifiedRigidIndexHighwater;
      append->unifiedFactHighwater = unifiedRigidFactHighwater;
    }

    if (hasShading) {
      const auto &sa = *shadingAppend;
      Check(sa.materialBase == shading->materials && sa.imageBase == shading->images.size(),
            "Unified shading append base disagrees with current GPU shading version");
      const uint32_t addedMaterials = uint32_t(sa.responses.size() / 28);
      Check(sa.responses.size() == size_t(addedMaterials) * 28 &&
            sa.coverage.size() == size_t(addedMaterials) * 12 &&
            sa.skyMaterialFlags.size() == size_t(addedMaterials),
            "Unified shading append payload is misaligned");
      const uint64_t totalMaterials = uint64_t(shading->materials) + addedMaterials;
      const uint64_t totalImages = uint64_t(shading->images.size()) + sa.textures.size();
      Check((!nextTotalMaterials || totalMaterials == nextTotalMaterials) &&
            (!nextTotalImages || totalImages == nextTotalImages),
            "Unified shading total disagrees with update metadata");
      if (totalImages > 2048)
        throw AdmissionError{AdmissionCode::CapacityExceeded, root.snapshot.stamp, {},
                             totalImages, 2048,
                             "Retained bindless image capacity is full",
                             "Bounded bindless table reached 2048 textures"};

      auto material = std::make_shared<ShadingVersion>();
      material->version = shading->version + 1;
      material->emissionSignature = shading->emissionSignature;
      material->materials = uint32_t(totalMaterials);
      material->fixedMaterialCount = uint32_t(totalMaterials);
      material->fixedImageCount = uint32_t(totalImages);
      material->compiledSkyApertures = shading->compiledSkyApertures;
      material->nativeSky = shading->nativeSky;
      material->skyRadianceEpoch = shading->skyRadianceEpoch;
      material->skyVisibilityEpoch = shading->skyVisibilityEpoch;
      material->skyPolicy = shading->skyPolicy;
      material->skyDependencies = shading->skyDependencies;
      material->skyCacheEnabled = shading->skyCacheEnabled;
      material->images = shading->images;

      auto allocBuf = [&](const char *name, uint64_t stride) {
        auto b = StaticSceneBuffer(context, name, totalMaterials * stride);
        const auto bytes = context.device->getBufferMemoryRequirements(b).size;
        account(bytes);
        append->newBuffers.push_back({b, bytes});
        return b;
      };
      material->response = allocBuf("unified rigid material responses", 112);
      material->coverage = allocBuf("unified rigid material coverage", 48);
      material->sky = allocBuf("unified rigid sky material records", 128);

      for (const auto &t : sa.textures) {
        const auto &source = *t.source;
        Check(source.width <= context.properties.limits.maxImageDimension2D &&
              source.height <= context.properties.limits.maxImageDimension2D,
              "Unified rigid image dimensions exceed device limits");
        nvrhi::TextureDesc d;
        d.debugName = "unified rigid native image";
        d.width = source.width;
        d.height = source.height;
        d.mipLevels = source.packed.empty() ? 1u : uint32_t(source.mips.size());
        d.format = source.packed.empty()
            ? nvrhi::Format::RGBA32_FLOAT
            : source.packedFormat == native_frontend::Image::PackedFormat::Rgba8
                ? nvrhi::Format::RGBA8_UNORM
                : source.packedFormat == native_frontend::Image::PackedFormat::BC1
                    ? nvrhi::Format::BC1_UNORM : nvrhi::Format::BC3_UNORM;
        d.initialState = nvrhi::ResourceStates::ShaderResource;
        d.keepInitialState = true;
        if (source.encoding == native_frontend::Image::Encoding::GreenAlpha) {
          d.componentMapping.r = d.componentMapping.g = d.componentMapping.b = nvrhi::ComponentSwizzle::One;
          d.componentMapping.a = nvrhi::ComponentSwizzle::Green;
        }
        auto image = std::make_shared<ShadingImage>();
        image->image = context.device->createTexture(d);
        Check(bool(image->image), "Unified rigid image allocation exhausted");
        image->bytes = context.device->getTextureMemoryRequirements(image->image).size;
        account(image->bytes);
        dynamicTexturesGpuBytes += image->bytes;
        material->images.push_back(image);
        append->newImages.push_back(std::move(image));
      }

      material->table = context.device->createDescriptorTable(resources->bindlessLayout);
      Check(bool(material->table), "Unified rigid bindless descriptor table exhausted");
      context.device->resizeDescriptorTable(material->table, 2048, false);
      for (uint32_t i = 0; i < 2048; ++i)
        Check(context.device->writeDescriptorTable(material->table,
            nvrhi::BindingSetItem::Texture_SRV(i, i < material->images.size()
                ? material->images[i]->image :
                i==gpu::WorldScreenAtlasTexture && globalFramebuffers.ptWorldScreenAtlas ?
                    globalFramebuffers.ptWorldScreenAtlas : resources->white)),
            "Unified rigid bindless descriptor write rejected");

      append->copyMaterialCount = shading->materials;
      append->previousShading = shading;
      append->newShading = std::move(material);
    }

    return append;
  }

  void RecordUnifiedRigidAppend(SourceAppend &append, nvrhi::ICommandList *cmd) {
    auto write = [&](nvrhi::IBuffer *buffer, const void *data, uint64_t bytes, uint64_t offset = 0) {
      if (!bytes) return;
      const auto &d = buffer->getDesc();
      if (offset > d.byteSize || bytes > d.byteSize - offset)
        throw std::runtime_error(std::string("Unified rigid upload exceeds ") + d.debugName +
            " bytes=" + std::to_string(bytes) + " offset=" + std::to_string(offset) +
            " capacity=" + std::to_string(d.byteSize));
      cmd->writeBuffer(buffer, data, bytes, offset);
    };
    if (append.newShading && append.unifiedShading) {
      const auto &old = *append.previousShading;
      const auto &next = *append.newShading;
      const uint32_t copyRows = old.materials;
      if (copyRows) {
        const uint64_t respBytes = uint64_t(copyRows) * 112;
        cmd->copyBuffer(next.response, 0, old.response, 0, respBytes);
        cmd->copyBuffer(next.coverage, 0, old.coverage, 0, uint64_t(copyRows) * 48);
        cmd->copyBuffer(next.sky, 0, old.sky, 0, uint64_t(copyRows) * 128);
        append.responseCopyBytes += respBytes;
      }
      const auto &sa = *append.unifiedShading;
      if (!sa.responses.empty()) {
        write(next.response, sa.responses.data(), sa.responses.size() * 4, uint64_t(copyRows) * 112);
        write(next.coverage, sa.coverage.data(), sa.coverage.size() * 4, uint64_t(copyRows) * 48);
        Words sky(sa.skyMaterialFlags.size() * 32);
        for (uint32_t i = 0; i < sa.skyMaterialFlags.size(); ++i) {
          sky[i * 32] = sa.skyMaterialFlags[i];
          F4(sky, i * 128 + 16, 1, 1, 1, 1);
          for (uint32_t row = 0; row < 3; ++row) {
            sky[i * 32 + 8 + row * 4 + row] = Word(1);
            sky[i * 32 + 20 + row * 4 + row] = Word(1);
          }
        }
        write(next.sky, sky.data(), sky.size() * 4, uint64_t(copyRows) * 128);
        append.shadingUploadBytes += sa.responses.size() * 4 + sa.coverage.size() * 4 + sky.size() * 4;
      }
      uint32_t imageIdx = uint32_t(old.images.size());
      for (const auto &texture : sa.textures) {
        auto handle = next.images.at(imageIdx++)->image;
        const auto &source = *texture.source;
        if (source.packed.empty()) {
          cmd->writeTexture(handle, 0, 0, texture.rgba32f.data(), source.width * 16);
          append.shadingUploadBytes += texture.rgba32f.size() * 4;
        } else {
          for (uint32_t level = 0; level < source.mips.size(); ++level) {
            const auto &m = source.mips[level];
            cmd->writeTexture(handle, 0, level, source.packed.data() + m.offset, m.rowPitch);
            append.shadingUploadBytes += m.bytes;
          }
        }
      }
      // cmd->writeTexture() synchronously copies pixel bytes into Vulkan mapped
      // staging memory; release CPU pixel buffers immediately.
      releasedDynamicTexCpuBytes += UnifiedShadingCache::ReleaseTexturePixels(
          *const_cast<UnifiedShadingAppend *>(append.unifiedShading.get()));
    }
    if (!append.vertexCount || !append.unifiedUpdate) return;
    const auto &update = *append.unifiedUpdate;

    const auto &pool = plan->arena->pools[2];
    auto *rigidRaw = resources->B("rigidRaw");
    auto *rigidIndices = resources->B("rigidIndices");
    auto *facts1 = resources->B("facts1");
    auto *policies1 = resources->B("policies1");

    for (const auto &model : update.modelAppends) {
      const uint64_t vb = model.vertexBase;
      const auto uploadStream = [&](cg::Attribute attr, const void *ptr, uint64_t bytes) {
        const auto &stream = pool.streams[attr];
        Check(stream.offset != cg::Absent, "Unified rigid stream absent in rigid arena");
        write(rigidRaw, ptr, bytes, uint64_t(stream.offset) + vb * stream.stride);
        append.uploadBytes += bytes;
      };
      uploadStream(cg::Position, model.positions.data(), model.positions.size() * sizeof(float));
      uploadStream(cg::Uv, model.uvs.data(), model.uvs.size() * sizeof(float));
      uploadStream(cg::NormalUv, model.normalUvs.data(), model.normalUvs.size() * sizeof(float));
      uploadStream(cg::Normal, model.normals.data(), model.normals.size() * sizeof(uint32_t));
      uploadStream(cg::Tangent, model.tangents.data(), model.tangents.size() * sizeof(uint32_t));
      uploadStream(cg::Bitangent, model.bitangents.data(), model.bitangents.size() * sizeof(uint32_t));

      write(rigidIndices, model.indices.data(), model.indices.size() * sizeof(uint32_t),
            uint64_t(model.indexBase) * sizeof(uint32_t));
      append.uploadBytes += model.indices.size() * sizeof(uint32_t);

      write(facts1, model.facts.data(), model.facts.size() * sizeof(cg::TriangleFact),
            uint64_t(model.factBase) * sizeof(cg::TriangleFact));
      append.uploadBytes += model.facts.size() * sizeof(cg::TriangleFact);

      write(policies1, model.policies.data(), model.policies.size() * sizeof(cg::CandidatePolicy),
            uint64_t(model.factBase) * sizeof(cg::CandidatePolicy));
      append.uploadBytes += model.policies.size() * sizeof(cg::CandidatePolicy);
    }

    write(append.metadata, append.metadataWords.data(), append.metadataWords.size() * 4);
    nvrhi::ComputeState state;
    state.pipeline = stages.at("hot48")->compute;
    state.bindings = AppendBindingView(append.hotBindings);
    cmd->setComputeState(state);
    cmd->dispatch(1u + (append.vertexCount - 1u) / 64u, 1, 1);

    cmd->setBufferState(rigidRaw, nvrhi::ResourceStates::AccelStructBuildInput);
    cmd->setBufferState(rigidIndices, nvrhi::ResourceStates::AccelStructBuildInput);
    cmd->commitBarriers();
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkCommandBuffer cb = cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &b, 0, nullptr, 0, nullptr);
    struct Restore { nvrhi::ICommandList *cmd; ~Restore() { cmd->setEnableAutomaticBarriers(true); } } restore{cmd};
    cmd->setEnableAutomaticBarriers(false);
    for (const auto &mesh : append.unifiedBlases) mesh->Build(cmd);
    cmd->setEnableAutomaticBarriers(true);
    cmd->setBufferState(rigidRaw, nvrhi::ResourceStates::ShaderResource);
    cmd->setBufferState(rigidIndices, nvrhi::ResourceStates::ShaderResource);
  }
  bool ChangePixelExtent(const reconstruction::Configuration& target, uint64_t budget,
                         nvrhi::ICommandList* commands) {
    const uint64_t pixels = uint64_t(target.width)*target.height;
    const auto& limits = context.properties.limits;
    const auto skinBytes = unifiedSkin ? unifiedSkin->TotalBlasBytes() : (skin ? skin->BlasBytes() : 0);
    const uint64_t occupied = knownGpuBytes + skinBytes + MaterialUvBytes() + reconstructionTargets.Bytes() +
        glass.Bytes() + spectrum.Bytes();
    if (pixels > UINT32_MAX || target.width > limits.maxImageDimension2D ||
        target.height > limits.maxImageDimension2D || pixels > (budget-std::min(budget,occupied))/512)
      return false;
    // Extent changes are rare. Drain the existing submissions before freeing
    // the SDK viewport and replacing the pixel-dependent descriptors.
    Check(context.device->waitForIdle(), "Could not drain PT extent before replacement");
    context.device->runGarbageCollection();
    std::unique_ptr<OfflinePixelTargets> next;
    try {
      next = std::make_unique<OfflinePixelTargets>(context.device,target.width,target.height);
    } catch (const std::exception& e) {
      common->Warning("PT pixel extent unavailable: %s",e.what());
      return false;
    }
    if (next->Bytes() > budget-std::min(budget,occupied)) return false;
    reconstruction::ReleaseHistory();
    reconstructionTargets.ResetImages();
    auto& previous = resources->pixels;
    knownGpuBytes = knownGpuBytes - previous.Bytes() + next->Bytes();
    offlineBuffersGpuBytes = offlineBuffersGpuBytes - previous.bufferBytes + next->bufferBytes;
    offlineTargetsGpuBytes = offlineTargetsGpuBytes - previous.textureBytes + next->textureBytes;
    previous = std::move(*next);
    width = target.width;
    height = target.height;
    pixelHistoryValid = false;
    for (auto &flight : lightFrames) {
      flight->bindings.clear();
      flight->ownedBindings.clear();
      if (flight->scene != scene)
        flight->scene->Bind(*resources,stages);
    }
    scene->Bind(*resources,stages);
    resources->pixels.Clear(commands);
    return true;
  }
  bool Matches(const GpuFrameView &frame, uint32_t w, uint32_t h, bool liveExtent=false) const {
    if ((!liveExtent && (w != width || h != height)) ||
        (frame.preparedStatic != plan->prepared &&
         frame.preparedStatic->catalogue != plan->prepared &&
         (!frame.preparedStatic->catalogue || frame.preparedStatic->catalogue->baseStorage != plan->prepared)))
      return false;
    // Full current content validation precedes all recording in RecordGpu.
    // This only selects the already-validated immutable catalogue/extent.
    return true;
  }
  void CameraWords(Words &primary, Words &push, Words &native,
                   const NativeCameraSnapshot &camera, bool useHistory) {
    const auto &previous = useHistory ? previousCamera : camera;
    auto vec = [](const float *a) { return V3{a[0], a[1], a[2]}; };
    const float radians = 3.14159265358979323846f / 360;
    const float tx = std::tan(camera.fovX * radians),
                ty = std::tan(camera.fovY * radians),
                px = std::tan(previous.fovX * radians),
                py = std::tan(previous.fovY * radians);
    auto origin = vec(camera.origin), forward = vec(camera.axes[0]),
         left = vec(camera.axes[1]), up = vec(camera.axes[2]);
    F4(primary, 0, origin.x, origin.y, origin.z, 100000);
    F4(primary, 16, forward.x, forward.y, forward.z, tx);
    F4(primary, 32, left.x, left.y, left.z, ty);
    F4(primary, 48, up.x, up.y, up.z, 0);
    F4(primary, 1296, previous.origin[0], previous.origin[1],
       previous.origin[2], useHistory ? 1.f : 0.f);
    F4(primary, 1312, previous.axes[0][0], previous.axes[0][1],
       previous.axes[0][2], px);
    F4(primary, 1328, previous.axes[1][0], previous.axes[1][1],
       previous.axes[1][2], py);
    F4(primary, 1344, previous.axes[2][0], previous.axes[2][1],
       previous.axes[2][2], py);
    F4(primary, 1456, 0, 0, float(width), float(height));
    F4(native, 0, origin.x, origin.y, origin.z, 3);
    F4(native, 32, forward.x, forward.y, forward.z, tx);
    F4(native, 48, left.x, left.y, left.z, ty);
    F4(native, 64, up.x, up.y, up.z, 0);
    push[5] = Word(origin.x);
    push[12] = Word(origin.y);
    push[13] = Word(origin.z);
    push[32] = Word(previous.origin[0]);
    push[33] = Word(previous.origin[1]);
    push[34] = Word(previous.origin[2]);
    for (unsigned i = 0; i < 3; ++i) {
      push[36 + i] = Word(previous.axes[0][i]);
      push[40 + i] = Word(previous.axes[1][i]);
      push[44 + i] = Word(previous.axes[2][i]);
    }
    push[39] = Word(px);
    push[43] = Word(py);
  }
};
