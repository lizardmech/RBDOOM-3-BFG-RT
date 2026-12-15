// SPDX-License-Identifier: GPL-3.0-or-later
// Included by StaticWorldPrepare.cpp to share its texture-key/addressing rules.
AdmissionError MeasureSceneDemand(const OwnedNativeRoot &root,
    const StaticPrepareLimits &limits,uint32_t gpuSlots,SceneDemand &out) {
  out={};out.stamp=root.snapshot.stamp;out.gpuSlots=gpuSlots;
  Builder b{root,limits};
  try {
    auto add=[&](uint64_t &to,uint64_t n) {
      b.Need(n<=UINT64_MAX-to,AdmissionCode::ByteOverflow,"Scene demand addition overflow");to+=n;
    };
    auto bytes=[&](uint64_t n,uint64_t size) {
      b.Need(!size || n<=UINT64_MAX/size,AdmissionCode::ByteOverflow,"Scene demand byte extent overflow");return n*size;
    };
    auto row=[&](const char *name,uint64_t n,uint64_t allowed,bool upper=false) {
      out.limits.push_back({name,n,allowed,upper});
    };
    b.Need(root.snapshot.stamp.Valid() && root.products.size()==root.snapshot.instances.size(),
      AdmissionCode::IncompleteScene,"Incomplete root for scene demand measurement");
    std::set<std::tuple<uint64_t,uint64_t,uint64_t>> sources;
    std::set<uint32_t> slots;
    std::map<TextureKey,std::pair<uint32_t,uint32_t>> textures;
    std::set<std::pair<uint64_t,uint64_t>> nativeImages;
    std::map<std::pair<uint64_t,uint64_t>,std::pair<uint32_t,uint64_t>> skies;
    uint64_t maxVertices=0,maxIndices=0,maxRegisters=0,maxJoints=0;
    bool normalUv=false;
    auto image=[&](const std::shared_ptr<const native_frontend::Image> &im,const float *color,bool packed) {
      b.Need(im && im->revision.Valid() && im->width && im->height,
        AdmissionCode::SourceRevisionUnready,"Required image missing for scene demand measurement");
      if(packed)b.Need(native_frontend::Image::ValidMipCount(im->width,im->height,im->mips.size()),
        AdmissionCode::UnsupportedImage,"Invalid image mip extent for scene demand measurement");
      TextureKey key{im->revision.identity,im->revision.revision,packed?1u:0u,
        Word(color[0]),Word(color[1]),Word(color[2]),Word(color[3])};
      auto found=textures.emplace(key,std::make_pair(im->width,im->height));
      b.Need(found.second || found.first->second==std::make_pair(im->width,im->height),
        AdmissionCode::InvalidIdentity,"One image revision has conflicting dimensions");
      const uint64_t pixels=bytes(im->width,im->height);
      out.maxImagePixels=std::max(out.maxImagePixels,pixels);
      out.maxSourceImagePayloadBytes=std::max(out.maxSourceImagePayloadBytes,im->DynamicPayloadBytes());
      if(nativeImages.emplace(im->revision.identity,im->revision.revision).second) {
        add(out.nativeImageRevisions,1);add(out.sourceImagePayloadBytes,im->DynamicPayloadBytes());
      }
      if(!found.second)return;
      add(out.textures,1);add(out.imagePixels,pixels);
      const auto payload=packed?uint64_t(im->packed.size()):bytes(pixels,16);
      add(out.imageBytes,payload);
      if(!packed)add(out.rgbaConversionBytes,payload);
    };
    for(size_t i=0;i<root.products.size();++i) {
      b.entity=root.snapshot.instances[i].handle;
      b.Need(bool(root.products[i]),AdmissionCode::MissingGeometry,"Missing product for scene demand measurement");
      const auto &p=*root.products[i];const auto &g=p.GeometryData();
      b.Need(p.instance.handle==b.entity && p.instance.source==root.snapshot.instances[i].source &&
        p.completedEmptyStaticArea==root.snapshot.instances[i].completedEmptyStaticArea &&
        slots.insert(b.entity.slot).second,AdmissionCode::InvalidIdentity,"Scene demand membership identity mismatch");
      add(out.members,1);
      if(p.completedEmptyStaticArea) {
        b.Need(g.vertices.empty() && g.indices.empty() && g.surfaces.empty() && p.surfaceMaterials.empty(),
          AdmissionCode::UnsupportedGeometry,"Completed empty demand member carries geometry");
        add(out.emptyMembers,1);add(out.instances,1);continue;
      }
      b.Need(!g.vertices.empty() && !g.indices.empty() && g.surfaces.size()==p.surfaceMaterials.size(),
        AdmissionCode::IncompleteScene,"Incomplete surfaces for scene demand measurement");
      sources.emplace(p.instance.source.asset,p.instance.source.reload,p.instance.source.topology);
      if(g.skinJointCount) {
        b.Need(bool(p.skinPose),AdmissionCode::InvalidEvaluation,"Missing current pose for scene demand measurement");
        add(out.md5Owners,1);maxJoints=std::max(maxJoints,uint64_t(g.skinJointCount));
      } else if(p.nativeStaticArea)add(out.staticMembers,1);
      else add(out.rigidMembers,1);
      add(out.vertices,g.vertices.size());add(out.nativeIndices,g.indices.size());
      add(out.nativeSurfaces,g.surfaces.size());
      maxVertices=std::max(maxVertices,uint64_t(g.vertices.size()));
      maxIndices=std::max(maxIndices,uint64_t(g.indices.size()));
      uint64_t memberIndices=0,memberSurfaces=0,localVertex=0,localIndex=0;
      for(size_t s=0;s<g.surfaces.size();++s) {
        const auto &r=g.surfaces[s];const auto &binding=p.surfaceMaterials[s];
        const auto &m=binding.material;
        b.Need(r.ordinal==s && binding.ordinal==s && r.firstVertex==localVertex && r.firstIndex==localIndex &&
          r.vertexCount<=g.vertices.size()-localVertex && r.indexCount<=g.indices.size()-localIndex && r.indexCount%3==0,
          AdmissionCode::UnsupportedGeometry,"Invalid native ranges for scene demand measurement");
        add(localVertex,r.vertexCount);add(localIndex,r.indexCount);
        maxRegisters=std::max(maxRegisters,uint64_t(m.registers.size()));
        if(binding.diagnosticOmitted){add(out.omittedSurfaces,1);continue;}
        add(memberIndices,r.indexCount);add(memberSurfaces,1);add(out.materialsUpper,1);
        if(m.sky) {
          b.Need(binding.sky && binding.sky->image,AdmissionCode::SourceRevisionUnready,"Missing sky revision for scene demand measurement");
          const auto &sky=*binding.sky->image;
          auto found=skies.emplace(std::make_pair(sky.identity,sky.revision),std::make_pair(sky.size,sky.bytes));
          b.Need(found.second || found.first->second==std::make_pair(sky.size,sky.bytes),
            AdmissionCode::InvalidIdentity,"One sky revision has conflicting extents");
          if(found.second){add(out.skySources,1);add(out.skyBytes,sky.bytes);}continue;
        }
        const native_frontend::OpaqueSurface *ordinary=nullptr;
        for(const auto &o:p.opaqueSurfaces)if(o.ordinal==s) {
          b.Need(!ordinary,AdmissionCode::InvalidIdentity,"Duplicate ordinary binding in scene demand");ordinary=&o;
        }
        float color[4]{1,1,1,1};
        if(!ordinary)for(unsigned c=0;c<4;++c) {
          b.Need(m.colorRegisters[c]<m.registers.size(),AdmissionCode::InvalidEvaluation,"Missing tint register for scene demand");
          color[c]=m.registers[m.colorRegisters[c]];
        }
        image(binding.image,color,ordinary!=nullptr);
        if(ordinary) {
          normalUv=normalUv || ordinary->hasNormalUv;
          for(const auto &im:{ordinary->normal,ordinary->specular,ordinary->coverage,ordinary->emission})if(im)image(im,color,true);
          if(ordinary->emission) {
            add(out.emissiveMaterials,1);
            // Exact source triangle upper bound, before energy/degenerate-area
            // tests. It never permits an unsupported rigid/MD5 emissive route.
            add(out.emissiveTrianglesUpper,r.indexCount/3);
          }
        }
      }
      b.Need(localVertex==g.vertices.size() && localIndex==g.indices.size(),
        AdmissionCode::IncompleteScene,"Native ranges omit data in scene demand");
      add(out.indices,memberIndices);add(out.selectedSurfaces,memberSurfaces);
      if(p.nativeStaticArea){add(out.instances,1);add(out.geometries,(memberIndices/3+255)/256);}
      else {add(out.instances,memberSurfaces);add(out.geometries,memberSurfaces);}
    }
    out.sourceRevisions=sources.size();out.nativeLights=root.lights.size();
    if(root.portalDomain) {
      out.portalAreas=root.portalDomain->nativeAreaCount;
      out.portalAdjacencies=root.portalDomain->nativeAdjacencyCount;
    }
    for(const auto &l:root.lights) {
      if(SphereActive(l))add(out.activeAnalyticLights,1);
      if(SphereCurrentEligible(l))add(out.eligibleAnalyticLights,1);
    }
    row("prepared_members",out.members,limits.members);
    row("prepared_vertices",out.vertices,limits.vertices);row("prepared_indices",out.indices,limits.indices);
    row("prepared_surfaces",out.nativeSurfaces,limits.surfaces);
    row("prepared_materials",out.materialsUpper,limits.materials,true);
    row("prepared_textures",out.textures,limits.textures);
    row("retained_texture_descriptors",out.textures,2048);
    // This limit is per image in the packer, not a sum of pixels.
    row("prepared_image_pixels_per_image",out.maxImagePixels,limits.imagePixels);
    row("wire_instances",out.instances,gpu::CustomIdLimit-1);
    row("wire_triangles",out.indices/3,0x7fffffu);
    if(limits.rigidArena.Enabled()) {
      row("gpu_rigid_vertices",out.vertices,limits.rigidArena.vertices);
      row("gpu_rigid_indices",out.indices,limits.rigidArena.indices);
      b.Need(out.vertices<=UINT32_MAX && out.indices<=UINT32_MAX,
        AdmissionCode::ByteOverflow,"Scene demand exceeds uint32 geometry addressing");
      const auto reserved=RigidArenaPool(limits.rigidArena,0);
      auto minimum=limits.rigidArena;minimum.vertices=uint32_t(out.vertices);minimum.indices=uint32_t(out.indices);
      const auto active=RigidArenaPool(minimum,minimum.vertices);
      b.Need((!minimum.vertices || active.bytes) && (!limits.rigidArena.vertices || reserved.bytes),
        AdmissionCode::ByteOverflow,"Scene demand compact byte addressing overflow");
      out.rigidReservedBytes=reserved.bytes;add(out.rigidReservedBytes,bytes(limits.rigidArena.vertices,48));
      add(out.rigidReservedBytes,bytes(limits.rigidArena.indices,4));
      out.rigidMinimumBytes=active.bytes;add(out.rigidMinimumBytes,bytes(out.vertices,48));add(out.rigidMinimumBytes,bytes(out.indices,4));
      row("gpu_rigid_bytes",out.rigidReservedBytes,limits.rigidArena.bytes);
    }
    b.Need(out.vertices<=UINT32_MAX,AdmissionCode::ByteOverflow,"Scene demand compact vertex count exceeds uint32");
    RigidArenaLimits cold{uint32_t(out.vertices),0,0,0};
    out.geometryUploadBytes=RigidArenaPool(cold,cold.vertices).bytes;
    if(normalUv) {
      const auto streamBytes=bytes(out.vertices,8);
      b.Need(streamBytes<=UINT64_MAX-15,AdmissionCode::ByteOverflow,"Normal-UV demand alignment overflow");
      add(out.geometryUploadBytes,(streamBytes+15)&~15ull);
    }
    add(out.geometryUploadBytes,bytes(out.indices,4));
    add(out.geometryUploadBytes,bytes(out.indices/3,sizeof(gpu::TriangleFact)+sizeof(gpu::CandidatePolicy)));
    if(root.emission.Enabled()) {
      row("emissive_triangles",out.emissiveTrianglesUpper,root.emission.triangles,true);
      uint64_t combined=out.activeAnalyticLights;add(combined,out.emissiveTrianglesUpper);
      row("combined_lights",combined,root.emission.combinedLights,true);
      uint64_t lookup=1;while(lookup<bytes(root.emission.triangles,16))lookup*=2;
      out.emissionReservedBytes=bytes(root.emission.triangles,144+64+16);
      add(out.emissionReservedBytes,bytes(lookup,20));out.emissionReservedBytes=bytes(out.emissionReservedBytes,gpuSlots);
    }
    const uint64_t lightCapacity=root.emission.Enabled()?root.emission.combinedLights:root.snapshot.requiredLightCount;
    out.lightMinimumBytes=bytes(lightCapacity,228);add(out.lightMinimumBytes,sizeof(gpu::SceneCounts));
    out.lightMinimumBytes=bytes(out.lightMinimumBytes,gpuSlots);
    uint64_t instanceCapacity=limits.members;add(instanceCapacity,limits.surfaces);
    uint64_t geometryCapacity=out.geometries;add(geometryCapacity,limits.surfaces);
    row("scene_instance_capacity_wire",instanceCapacity,UINT32_MAX);
    row("scene_geometry_capacity_wire",geometryCapacity,UINT32_MAX);
    auto bufferBytes=[&](uint64_t n,uint64_t stride){return std::max<uint64_t>(16,bytes(n,stride));};
    // StaticGpuScene: instance/route/alpha/hardware, current/previous/rigid,
    // geometry, counts/candidate/pools. Excludes TLAS and BLAS allocations.
    out.sceneVersionBytes=bufferBytes(instanceCapacity,64);
    add(out.sceneVersionBytes,bytes(bufferBytes(instanceCapacity,32),2));
    add(out.sceneVersionBytes,bufferBytes(instanceCapacity,64));
    add(out.sceneVersionBytes,bytes(bufferBytes(limits.surfaces,48),2));
    add(out.sceneVersionBytes,bufferBytes(limits.surfaces,144));
    add(out.sceneVersionBytes,bufferBytes(geometryCapacity,sizeof(gpu::SceneGeometry)));
    add(out.sceneVersionBytes,sizeof(gpu::SceneCounts)+sizeof(gpu::CandidateCounts)+sizeof(gpu::CompactPool)*gpu::PoolCount);
    out.sceneVersionBytes=bytes(out.sceneVersionBytes,gpuSlots);
    if(root.sky.Enabled()) {
      row("sky_sources",out.skySources,root.sky.sources);
      // Current bytes only; pending snapshots are an actual-lifetime charge.
      row("sky_current_bytes",out.skyBytes,root.sky.gpuBytes);
    }
    // These maxima are informational: native per-entity budgets are supplied
    // before capture and are intentionally not replaced by preparation limits.
    row("captured_max_entity_vertices",maxVertices,UINT64_MAX);
    row("captured_max_entity_indices",maxIndices,UINT64_MAX);
    row("captured_max_registers",maxRegisters,UINT64_MAX);
    row("captured_max_skin_joints",maxJoints,UINT64_MAX);
    out.complete=true;return {};
  } catch(const Failure &f){return f.error;}
  catch(const std::overflow_error &){return {AdmissionCode::ByteOverflow,out.stamp,{},0,0,
    "Scene demand compact layout overflow","Supply addressable GPU capacities"};}
  catch(const std::bad_alloc &){return {AdmissionCode::AllocationExhausted,out.stamp,{},0,0,
    "Scene demand metadata allocation failed","Provide CPU metadata capacity; no root published"};}
}
