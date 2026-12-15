// SPDX-License-Identifier: GPL-3.0-or-later
// Account for selected inputs before reserving dependency storage.
// Included by NativeRetainedDependencies.cpp in its private implementation context.

AdmissionError NativeRetainedDependencies::SelectionInputs(idRenderWorldLocal &world,
    NativeWorldMembership &membership,const NativeFrontendConfig &config,uint64_t &surfaces,uint64_t &scratch,
    const NativeRetainedDependencySet *known,const NativeRetainedWork121 *work,uint64_t *visits121) {
  return SelectionInputs(world,membership,config,surfaces,scratch,known,work,visits121,{});
}

AdmissionError NativeRetainedDependencies::SelectionInputs(idRenderWorldLocal &world,
    NativeWorldMembership &membership,const NativeFrontendConfig &config,uint64_t &surfaces,uint64_t &scratch,
    const NativeRetainedDependencySet *known,const NativeRetainedWork121 *work,uint64_t *visits121,
    const NativeRetainedBindingPass &bindings) {
  const bool filtered121=work && NativeRetainedWorkScope121::current_==work && work->slots_ &&
      work->world_==&world && work->membership_==&membership && membership.Journal() &&
      work->journalIdentity_==membership.Journal()->Identity();
  surfaces=filtered121?work->cachedSurfaces_:0;scratch=4*768;
  const auto stamp=membership.CurrentStamp(0);
  if(auto status=Lease(world,membership,config,stamp))return status;
  if(filtered121 && !Add(scratch,work->cachedScratch_))
    return Error(AdmissionCode::ByteOverflow,stamp,"Published rigid selection scratch overflows");
  // These ordinals are merely current-pointer witnesses. Require exact
  // attachment compatibility before consulting them; every hit is then
  // rechecked in the current manager before any candidate dereference.
  const NativeRetainedDependencySet::Impl *hints=nullptr;
  constexpr bool useSelectionOwnerIndexes=true;
  if(useSelectionOwnerIndexes && known && known->impl_) {
    const auto &s=*known->impl_;
    if(s.world==&world && s.membership==&membership && s.models==renderModelManager &&
        s.imageManager==globalImages && s.declarations==declManager &&
        s.stamp.world==stamp.world && s.stamp.config==stamp.config && s.stamp.history==stamp.history)hints=&s;
  }
  auto savedOrdinal=[](const auto &facts,const auto &index,uint64_t used,const void *pointer)->uint64_t {
    uint64_t first=0,last=used;const std::less<const void*> less;
    while(first<last) {
      const auto middle=first+(last-first)/2;
      if(less(facts[index[middle]].native,pointer))first=middle+1;else last=middle;
    }
    return first<used && facts[index[first]].native==pointer ? index[first] : UINT64_MAX;
  };
  auto materialHint=[&](const idMaterial *m) {
    if(!hints)return -1;
    const auto fact=savedOrdinal(hints->materials,hints->materialIndex,hints->used.materials,m);
    return fact==UINT64_MAX ? -1 : hints->materials[fact].index;
  };
  auto imageHint=[&](const idImage *image) {
    if(!hints)return -1;
    const auto fact=savedOrdinal(hints->images,hints->imageIndex,hints->used.images,image);
    return fact==UINT64_MAX ? -1 : hints->images[fact].managerIndex;
  };
  CaptureOwnerMemo ownership;
  // A nonzero native snapshot identifies the audited singleton implementation
  // only. Its revision grants no content authority; original ownership checks
  // below still run. Foreign manager virtual calls never enter this memo.
  const bool sourceMemoEnabled=NativeSelectionInputMemoEnabled();
  const auto *auditedManager=sourceMemoEnabled && ModelManagerMembershipSnapshot(renderModelManager).manager?renderModelManager:nullptr;
  struct MaterialInputMemo {const idMaterial *material=nullptr;uint64_t bytes=0;};
  std::array<MaterialInputMemo,32> materialMemo{};
  // Positive proof only within this invocation's uninterrupted native read
  // pass. Every owner still pays its original ownership/remap-ready/count
  // gates. Unknown readers flush the memo before any untrusted virtual call.
  // No geometry, selection decision, evaluated value or cross-root authority.
  struct SourceInputMemo {
    const idRenderModel *model=nullptr;
    const idDeclSkin *skin=nullptr;
    const idMaterial *shader=nullptr;
    uint64_t bytes=0;
    int surfaces=0;
  };
  std::array<SourceInputMemo,32> sourceMemo{};
  static_assert(sizeof(sourceMemo)<=1280,"Fixed automatic source/remap proof storage; no heap or retained charge");
  auto flushSourceMemo=[&] {if(sourceMemoEnabled)for(auto &entry:sourceMemo)entry.model=nullptr;};
  auto currentMaterialBytes=[&](const idMaterial *m,int hint,uint64_t &scratch,CaptureOwnerMemo &ownership)->AdmissionError {
    if(!m || CurrentMaterialIndex(m,hint)<0)
      return Error(AdmissionCode::InvalidIdentity,stamp,"Current candidate material is outside its native declaration manager");
    if(!m->CleanMutationComplete() || m->GetState()!=DS_PARSED ||
       m->GetNumStages()<0 || m->GetNumStages()>MAX_SHADER_STAGES)
      return Error(AdmissionCode::SourceRevisionUnready,stamp,"Current candidate declaration is incomplete, unparsed or unbounded");
    if(!Charge(scratch,uint64_t(m->GetNumStages()+3),256))
      return Error(AdmissionCode::ByteOverflow,stamp,"Native selection image fact extent overflows");
    const auto name=NameBytes(m->GetName());
    if(!name || !Add(scratch,name+768))return Error(AdmissionCode::ByteOverflow,stamp,"Native selection name scratch overflows");
    for(int image=0;image<m->GetNumStages()+3;++image)if(const auto *native=MaterialImage(*m,image)) {
      if(!ownership.Image(native,[&]{return OwnsImage(native,imageHint(native));}))return Error(AdmissionCode::InvalidIdentity,stamp,"Current candidate image is outside its native manager");
      const auto imageName=NameBytes(native->GetName());
      if(!imageName || !Add(scratch,imageName+256))return Error(AdmissionCode::ByteOverflow,stamp,"Native selection image memo scratch overflows");
    }
    return {};
  };
  auto materialInputs=[&](const idMaterial *m)->AdmissionError {
    if(m) {
      const auto &memo=materialMemo[(reinterpret_cast<std::uintptr_t>(m)>>4)&31u];
      if(memo.material==m) {
        if(!Add(scratch,memo.bytes))return Error(AdmissionCode::ByteOverflow,stamp,"Native selection memo scratch overflows");
        return {};
      }
    }
    const auto before=scratch;
    if(auto status=currentMaterialBytes(m,materialHint(m),scratch,ownership))return status;
    materialMemo[(reinterpret_cast<std::uintptr_t>(m)>>4)&31u]={m,scratch-before};
    return {};
  };
  // Complete current proof includes newly appended inputs and remap targets.
  // Only proven temporary callback/effect lifetime may reach the exact early
  // whole-owner omission; ordinary surface discovery/inclusion still follows.
  const auto journal=membership.Journal();bool sparseVisit=false;
  uint32_t workVisit121=0;
  auto nextSlot=[&](uint32_t first) {
    if(filtered121){while(workVisit121<work->count_ && work->slots_[workVisit121]<first)++workVisit121;
      sparseVisit=true;return workVisit121<work->count_?work->slots_[workVisit121++]:UINT32_MAX;}
    sparseVisit=NativeSparseTraversalEnabled() && journal && journal->SparseDirectoryAvailable(world);
    if(!sparseVisit)return first;
    const auto next=journal->NextCandidateSlot(first,false);
    return next<journal->SlotCapacity()?next:UINT32_MAX;
  };
  auto ownedOwner=[&](uint32_t slot) {
    uint64_t count=0,bytes=0;
    if(!bindings.lookup || !bindings.lookup(bindings.context,slot,count,bytes) ||
        count>UINT64_MAX-surfaces || bytes>UINT64_MAX-scratch)return false;
    surfaces+=count;scratch+=bytes;
    if(auto *diagnostic=activeNativeSceneTraversalDiagnostic) {
      ++diagnostic->selectionRangeHits;
      diagnostic->selectionRangeOrdinals+=count;
    }
    return true;
  };
  auto checkedOwner=[&](uint32_t slot,bool sparse)->AdmissionError {
    if(visits121)++*visits121;
    const auto *entity=world.ReadCleanEntityDef(int(slot));
    ObserveSelectionVisit(sparse);CountNativeDependencyEntityVisit();if(!entity)return {};
    const auto &e=entity->ReadCleanParms();const auto *model=e.hModel;
    if(!Charge(scratch,1,sizeof(NativeRetainedSelectionOwner)+768))
      return Error(AdmissionCode::ByteOverflow,stamp,"Complete diagnostic owner scratch overflows");
    if(!model || !ownership.Model(model,[&]{return renderModelManager->OwnsModel(model);})) {
      flushSourceMemo();
      if(OmittedTemporaryOwner(*entity,membership,config))return {};
      return Error(AdmissionCode::SourceRevisionUnready,stamp,
          "Current candidate model is outside registered ownership and has no live temporary omission proof",
          0,0,membership.Identity(uint32_t(slot)));
    }
    // Exact static and MD5 bind readers are pure within this pass. Exact
    // GLTF inherits the base Surface accessor: positive hits must still call
    // it at EVERY original ordinal to preserve its ownership revocation.
    // Unknown subclasses retain the complete original surface/remap proof.
    bool gltfModel=false;
#if !defined(DMAP)
    gltfModel=sourceMemoEnabled && typeid(*model)==typeid(idRenderModelGLTF);
#endif
    const bool auditedModel=auditedManager && renderModelManager==auditedManager &&
        (typeid(*model)==typeid(idRenderModelStatic) || NativeMd5Model(model) || gltfModel);
    if(!auditedModel)flushSourceMemo();
    if(e.customShader)if(auto status=materialInputs(e.customShader))return status;
    if(e.customSkin && (!DeclManagerOwnsRetainedSkin(e.customSkin,true) || !e.customSkin->CleanRemapReady()))
      return Error(AdmissionCode::SourceRevisionUnready,stamp,"Current candidate skin is outside parsed native membership");
    // Ordinary effect models are omitted at the first native entity gate and
    // have no reusable source authority. Their dynamic surfaces are not read.
    if(!NativeMd5Model(model) && model->IsDynamicModel()!=DM_STATIC)return {};
    const int count=NativeSurfaceCount(model);
    if(count<0 || !Add(surfaces,uint64_t(count)) || !Charge(scratch,uint64_t(count),1+768))
      return Error(AdmissionCode::ByteOverflow,stamp,"Complete diagnostic surface scratch overflows");
    const bool memoizable=auditedModel && count>0 && sourceMemoEnabled;
    const auto memoIndex=((reinterpret_cast<std::uintptr_t>(model)>>4) ^
        (reinterpret_cast<std::uintptr_t>(e.customSkin)>>4) ^ (reinterpret_cast<std::uintptr_t>(e.customShader)>>4))&31u;
    auto &memo=sourceMemo[memoIndex];
    if(memoizable && memo.model==model && memo.skin==e.customSkin && memo.shader==e.customShader && memo.surfaces==count &&
        memo.bytes<=UINT64_MAX-scratch) {
      // GLTF has no Surface/NumSurfaces override and IsDynamicModel returns
      // model_state only. Preserve every inherited Surface revocation in the
      // original ordinal order; reuse only the successful material/remap/name
      // proof and scratch arithmetic, never source/geometry/lifetime authority.
      if(gltfModel)for(int ordinal=0;ordinal<count;++ordinal)(void)NativeSurface(model,ordinal);
      // If the aggregate could overflow, replay the original ordered terms so
      // its exact first arithmetic failure/reason remains authoritative.
      scratch+=memo.bytes;
      if(auto *diagnostic=activeNativeSceneTraversalDiagnostic) {
        ++diagnostic->selectionMemoHits;diagnostic->selectionMemoSurfaces+=uint64_t(count);
      }
      return {};
    }
    const auto before=scratch;
    for(int ordinal=0;ordinal<count;++ordinal) {
      const auto surface=NativeSurface(model,ordinal);const auto *m=surface?surface.Shader():nullptr;
      if(auto status=materialInputs(m))return status;
      const auto *effective=NativeEffectiveMaterial(e,m);
      if(effective && effective!=m)if(auto status=materialInputs(effective))return status;
    }
    if(memoizable)memo={model,e.customSkin,e.customShader,scratch-before,count};
    return {};
  };
  if(!filtered121 && NativeAreaMaterialInputsEnabled() && ModelManagerMembershipSnapshot(renderModelManager).manager &&
      world.CleanAreaDirectoryOwned()) {
    std::array<uint64_t,NativeAreaMaterialInputs::MaxMaterials> footprints;
    bool resetFootprints = true;
    CaptureOwnerMemo areaModels, areaImages;
    const NativeAreaMaterialInputs *assignments = nullptr;
    size_t first = 0, end = 0;
    bool rangeSparse = false;
    auto RecordSelectionVisits=[&](bool sparse,size_t count) {
      if(visits121)*visits121+=count;
      ObserveSelectionVisit(sparse,count);
      if(activeNativeCaptureProfile)activeNativeCaptureProfile->dependencyEntityVisits+=count;
      if(activeNativeDependencyEntityVisits)*activeNativeDependencyEntityVisits+=count;
    };
    const auto *manager = renderModelManager;

    auto flush=[&]()->AdmissionError {
      if(first==end)return {};
      auto bytes = scratch;
      auto count = surfaces;
      auto &stats = NativeAreaInputStatistics();
      uint64_t checkedMaterials = 0;
      auto apply=[&](const NativeAreaMaterialInputs::Use *begin,const NativeAreaMaterialInputs::Use *last) {
        for(;begin!=last;++begin) {
          auto &footprint = footprints[begin->material];
          if(!footprint) {
            const auto &material = assignments->materials[begin->material];
            if(currentMaterialBytes(material.pointer,material.index,footprint,areaImages) ||
                material.pointer->CleanLifetimeIdentity()!=material.identity)
              return false;
            ++checkedMaterials;
          }
          if(!Charge(bytes,begin->count,footprint))return false;
        }
        return true;
      };
      uint64_t rangeSurfaces = 0;
      const bool complete = assignments->contiguous && !first && end==assignments->areas.size();
      if(complete)rangeSurfaces = assignments->surfaces;
      else for(size_t i=first;i<end;++i)rangeSurfaces += assignments->areas[i].surfaces;
      bool valid = Add(count,rangeSurfaces) && Charge(bytes,end-first,sizeof(NativeRetainedSelectionOwner)+768) &&
          Charge(bytes,rangeSurfaces,1+768);
      if(valid && complete && !assignments->totalUses.empty()) {
        valid = apply(assignments->totalUses.data(),assignments->totalUses.data()+assignments->totalUses.size());
      } else if(valid && !assignments->areaUses.empty()) {
        for(size_t i=first;i<end && valid;++i) {
          const auto &area = assignments->areas[i];
          valid = apply(assignments->areaUses.data()+area.begin,assignments->areaUses.data()+area.end);
        }
      }
      if(!valid) {
        // Current leaf failures and aggregate arithmetic are speculative.
        // Only the original owner/surface sequence may report a refusal.
        ++stats.replayedRanges;
        resetFootprints = true;
        const auto *record = assignments->areas.data()+first;
        const auto replayEnd = end;
        for(size_t i=first;i<replayEnd;++i,++record)
          if(auto status=checkedOwner(record->slot,rangeSparse))return status;
      } else {
        scratch = bytes;
        surfaces = count;
        stats.owners += end-first;
        stats.ordinals += rangeSurfaces;
        stats.materials += checkedMaterials;
        RecordSelectionVisits(rangeSparse,end-first);
      }
      first=end=0;
      return {};
    };

    for(uint32_t slot=nextSlot(0);slot<uint32_t(world.CleanEntityDefCount());slot=nextSlot(slot+1)) {
      if(bindings.lookup) {
        // Commit earlier ordered ranges before a possible cached owner.
        uint64_t count=0,bytes=0;
        if(bindings.lookup(bindings.context,slot,count,bytes)) {
          if(auto status=flush())return status;
          resetFootprints=true;
          areaModels={};
          if(ownedOwner(slot))continue;
          if(auto status=checkedOwner(slot,sparseVisit))return status;
          continue;
        }
      }
      const auto *table = world.CleanAreaMaterialInputs();
      const bool areaRange = table && !table->areas.empty() &&
          slot>=table->areas.front().slot && slot<=table->areas.back().slot;
      const auto *area = areaRange ? std::lower_bound(table->areas.data(),table->areas.data()+table->areas.size(),slot,
          [](const NativeAreaMaterialInputs::Area &item,uint32_t value) { return item.slot<value; }) : nullptr;
      if(area && (area==table->areas.data()+table->areas.size() || area->slot!=slot))area=nullptr;
      const auto *entity = area ? world.ReadCleanEntityDef(int(slot)) : nullptr;
      const bool owned = area && entity && entity==area->entity && world.CleanAreaDirectoryOwned() &&
          area->handle.generation && area->handle==membership.Identity(slot) && (entity->CleanOwnedAreaInputs() || !area->surfaces) &&
          entity->ReadCleanParms().hModel==area->model && !entity->ReadCleanParms().customSkin &&
          !entity->ReadCleanParms().customShader && manager==renderModelManager &&
          areaModels.Model(area->model,[&]{ return renderModelManager->OwnsModel(area->model); }) &&
          typeid(*area->model)==typeid(idRenderModelStatic) &&
          (area->model->IsCleanOwnedProcArea() || (!area->surfaces && area->model->IsCompletedCleanEmptyStaticArea())) &&
          area->source==area->model->CompletedCleanSourceKey();
      if(owned) {
        const auto offset = size_t(area-table->areas.data());
        if(first!=end && (offset!=end || table!=assignments || slot!=assignments->areas[end-1].slot+1 ||
            sparseVisit!=rangeSparse))
          if(auto status=flush())return status;
        if(resetFootprints) {
          footprints.fill(0);
          areaImages = {};
          resetFootprints = false;
        }
        if(first==end) {
          first = end = offset;
          assignments = table;
          rangeSparse = sparseVisit;
        }
        ++end;
        continue;
      }
      if(auto status=flush())return status;
      if(area)++NativeAreaInputStatistics().fallbackOwners;
      resetFootprints = true;
      areaModels = {};
      if(auto status=checkedOwner(slot,sparseVisit))return status;
    }
    if(auto status=flush())return status;
  } else {
    for(uint32_t slot=nextSlot(0);slot<uint32_t(world.CleanEntityDefCount());slot=nextSlot(slot+1))
      if(!ownedOwner(slot))
      if(auto status=checkedOwner(slot,sparseVisit))return status;
  }
  if(!Charge(scratch,config.nativeSlots,sizeof(NativeRetainedSelectionOwner)))
    return Error(AdmissionCode::ByteOverflow,stamp,"Diagnostic selection slot scratch overflows");
  if(activeNativeCaptureProfile || nativeAreaInputSite==NativeAreaInputSite::Direct) {
    auto &counts = NativeAreaInputStatistics();
    ++counts.calls;
    counts.lastSurfaces = surfaces;
    counts.lastScratch = scratch;
  }
  return {};
}
