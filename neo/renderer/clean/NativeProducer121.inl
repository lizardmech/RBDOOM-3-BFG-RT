// Included after the existing retained Impl. All storage is in that Impl/Factory.
AdmissionError NativeRetainedScene::Impl::Collect121(idRenderWorldLocal &world,
    NativeWorldMembership &membership,const NativeFrontendConfig &config, capture_diagnostic127::Attempt &diagnostic) {
  if(!enabled121)return {};
  const auto inbox=membership.WriterInbox121();
  if(!inbox || !inbox->Valid()) {
    diagnostic.Outcome(CaptureReason127::InboxUnavailable);
    return {AdmissionCode::InvalidIdentity,{}, {},0,0,"Writer inbox unavailable","Retain the prior root"};
  }
  attemptSequence121=inbox->Sequence();attemptDecl121=NativeDeclEpoch121::Ready();
  if(!attemptSequence121 || !attemptDecl121) {
    diagnostic.Outcome(CaptureReason127::WriterPublicationInProgress);
    return {AdmissionCode::StaleCurrentRoot,{}, {},0,0,"Writer publication is in progress","Join writers before capture"};
  }
  if(auto e=membership.MirrorWriterEntities121()) {
    diagnostic.Outcome(CaptureReason127::MirrorFailed);
    return e;
  }
  inboxCount121=0;
  for(const auto domain:{NativeWriterInboxDomain121::Entity,NativeWriterInboxDomain121::Source}) {
    for(uint32_t slot=inbox->Next(domain,0);slot<inbox->Capacity(domain);slot=inbox->Next(domain,slot+1)) {
      auto &event=inboxEvents121[inboxCount121++];
      if(!inbox->Peek(domain,slot,event)) {
        diagnostic.Outcome(CaptureReason127::WriterEventChanged);
        return {AdmissionCode::StaleCurrentRoot,{}, {},0,0,"Writer event changed during collection","Join writers before capture"};
      }
      if(domain!=NativeWriterInboxDomain121::Source || inbox->Mirrored(event) || !factory)continue;
      const auto source=slot<maxSources?sourceMap121[slot]:UINT32_MAX;
      if(source<factory->sources.size() && factory->sources[source].key.asset==event.incarnation) {
        for(auto member=factory->sources[source].head121;member!=UINT32_MAX;member=rows[member].nextSource121) {
          const auto &row=rows[member];const auto current=membership.Identity(member);
          if(row.live && current==row.handle)membership.journal_->Record(current,true,false);
        }
      }
      inbox->MarkMirrored(event); // Work remains pending until CPU commit.
    }
  }
  if(inbox->Sequence()!=attemptSequence121 || NativeDeclEpoch121::Ready()!=attemptDecl121) {
    diagnostic.Outcome(CaptureReason127::WriterChangedDuringCollection);
    return {AdmissionCode::StaleCurrentRoot,{}, {},0,0,"Writer changed during dirty collection","Retain notifications and retry after joining writers"};
  }
  return {};
}

bool NativeRetainedScene::Impl::CopyRigidTransform121(idRenderWorldLocal &world,
    NativeWorldMembership &membership,const Row &row,const NativeChangeRecord &record,renderEntity_t &inputs) {
  constexpr auto transform=uint64_t(1)<<size_t(NativeEntityDomain::TransformBounds);
  if(!row.closed121 || !row.rigidSelectionScratch || !record.live || !(record.handle==row.handle) ||
      record.writerFields120!=transform)
    return false;
  const auto *definition=world.ReadCleanEntityDef(int(row.handle.slot));
  if(!definition || definition!=row.definition)return false;
  const auto publication=membership.CopyEntityPublication120(row.handle.slot,inputs);
  if(publication.route!=NativeWriterRoute120::Published || !(publication.handle==row.handle) ||
      publication.eventSerial!=record.eventSerial || publication.journalIdentity!=record.journalIdentity)
    return false;
  // The writer groups local bounds with the transform. Compare the native
  // bytes just as checked census does, to allow only origin and axis changes.
  const auto &current=definition->ReadCleanParms();
  if(!SameExceptCurrentInputs(current,row.Parms(),false))return false;
  std::memcpy(&inputs,&current,sizeof(inputs));
  return true;
}

void NativeRetainedScene::Impl::BuildWork121(idRenderWorldLocal &world,
    NativeWorldMembership &membership,const NativeFrontendConfig &config, capture_diagnostic127::Attempt &diagnostic) {
  workCount121=proofCount121=0;transformWorkBegin121=slots;fast121=false;
  work121.slots_=nullptr;work121.count_=0;work121.cachedSurfaces_=work121.cachedScratch_=0;
  work121.world_=&world;work121.membership_=&membership;
  work121.journalIdentity_=membership.Journal()?membership.Journal()->Identity():0;
  work121.known_=factory?factory->dependencies.get():nullptr;
  if(!diagnostic.Check(CaptureReason127::StateDisabled,enabled121) ||
     !diagnostic.Check(CaptureReason127::NoCurrentRoot,bool(current)) ||
     !diagnostic.Check(CaptureReason127::NoDependencyFactory,bool(factory)))return;
  const auto manager=ModelManagerMembershipSnapshot(renderModelManager);
  fast121=diagnostic.Check(CaptureReason127::DeclUnavailable,NativeDeclEpoch121::Ready()!=0) &&
      diagnostic.Check(CaptureReason127::DeclEpochMismatch,NativeDeclEpoch121::Ready()==declEpoch121) &&
      diagnostic.Check(CaptureReason127::ModelDirectoryInvalid,manager.valid) &&
      diagnostic.Check(CaptureReason127::ModelEpochMismatch,manager.revision==managerEpoch121) &&
      diagnostic.Check(CaptureReason127::AreaDirectoryUnowned,world.CleanAreaDirectoryOwned()) &&
      diagnostic.Check(CaptureReason127::SparseDirectoryUnavailable,membership.Journal()->SparseDirectoryAvailable(world)) &&
      diagnostic.Check(CaptureReason127::ImageManagerUnavailable,globalImages!=nullptr) &&
      diagnostic.Check(CaptureReason127::ImageDirectoryUnowned,globalImages->CleanImageDirectoryOwned121()) &&
      diagnostic.Check(CaptureReason127::PortalNotFullMap,
          config.portal.fullMap==1 || PortalCandidate127(config) || OwnedRigidPartition127(config)) &&
      diagnostic.Check(CaptureReason127::DependencyPolicyMismatch,
          NativeRetainedDependencies::PolicyMatches121(*factory->dependencies,world,membership,config));
  if(!fast121)return;
  diagnostic.Outcome(CaptureReason127::Eligible);
  const auto journal=membership.Journal();const auto words=(uint64_t(slots)+63)/64;
  work121.cachedSurfaces_=closedSurfaces121;
  work121.cachedScratch_=closedScratch121;
  const bool retainTransform=OwnedRigidPartition127(config);
  for(uint32_t word=0;word<words;++word) {
    auto bits=(journal->liveWords_[word]&~closedWords121[word]) | journal->pendingWords_[word];
    while(bits) {
      uint32_t bit=0;auto value=bits;while(!(value&1)){value>>=1;++bit;}
      const auto slot=word*64+bit;bits&=bits-1;
      if(slot>=slots)continue;
      const auto &cell=journal->cells_[slot];
      if(retainTransform && cell.touchedIndex!=UINT32_MAX && rows[slot].rigidSelectionScratch) {
        renderEntity_t current;
        if(CopyRigidTransform121(world,membership,rows[slot],cell.record,current)) {
          workSlots121[--transformWorkBegin121]=slot;
          continue; // Keep the published surface/scratch charge in both preflights.
        }
      }
      workSlots121[workCount121++]=slot;
      if(rows[slot].closed121) {
        work121.cachedSurfaces_-=rows[slot].surfaces121;
        work121.cachedScratch_-=rows[slot].rigidSelectionScratch;
      }
    }
  }
  work121.slots_=workSlots121.get();work121.count_=workCount121;
  for(const auto index:factory->proofSources121)proofWork121[proofCount121++]=index;
  for(uint32_t i=0;i<inboxCount121;++i) {
    const auto &event=inboxEvents121[i];
    if(event.domain!=NativeWriterInboxDomain121::Source || event.recordedVersion<=event.acknowledged)continue;
    const auto index=event.slot<maxSources?sourceMap121[event.slot]:UINT32_MAX;
    if(index<factory->sources.size() && factory->sources[index].geometryClosed121) {
      proofWork121[proofCount121++]=index;
      // Revocation expands this source's checked work before publication. This
      // derived work index is conservative on failure, never an applied root or
      // queue acknowledgment. An alias on one source cannot force a global walk.
      NativeRetainedDependencies::SourceClosed121(*factory->dependencies,factory->sources[index].model,false);
    }
  }
}

void NativeRetainedScene::Impl::CommitLinks121(bool cold,uint32_t count) {
  if(!enabled121 || !factory)return;
  if(cold) {
    std::fill_n(sourceMap121.get(),maxSources,UINT32_MAX);
    for(uint32_t i=0;i<factory->sources.size();++i) {
      auto &s=factory->sources[i];s.head121=UINT32_MAX;
      if(s.providerSlot121<maxSources)sourceMap121[s.providerSlot121]=i;
    }
    for(uint32_t slot=0;slot<slots;++slot) {
      auto &row=rows[slot];row.nextSource121=row.prevSource121=UINT32_MAX;
      row.factorySource121=UINT32_MAX;
      row.factorySource121=FactorySource121(row,*factory);
      if(row.factorySource121>=factory->sources.size())continue;
      auto &source=factory->sources[row.factorySource121];row.nextSource121=source.head121;
      if(source.head121!=UINT32_MAX)rows[source.head121].prevSource121=slot;
      source.head121=slot;
    }
    return;
  }
  for(uint32_t i=0;i<count;++i) {
    const auto slot=records[i].handle.slot;auto &row=rows[slot];const auto &old=staged[slot];
    const auto next=FactorySource121(row,*factory);
    if(next==old.factorySource121){row.factorySource121=next;continue;}
    const auto before=old.factorySource121;
    if(before<factory->sources.size()) {
      if(row.prevSource121!=UINT32_MAX)rows[row.prevSource121].nextSource121=row.nextSource121;
      else factory->sources[before].head121=row.nextSource121;
      if(row.nextSource121!=UINT32_MAX)rows[row.nextSource121].prevSource121=row.prevSource121;
    }
    row.factorySource121=next;row.prevSource121=row.nextSource121=UINT32_MAX;
    if(next<factory->sources.size()) {
      auto &source=factory->sources[next];row.nextSource121=source.head121;
      if(source.head121!=UINT32_MAX)rows[source.head121].prevSource121=slot;
      source.head121=slot;
    }
  }
}

// Called only after successful immutable CPU publication. No allocation, parser,
// callback or GPU work is performed here. Cold recipe classification is retained
// in the existing factory; warm certification touches only journal dirty rows.
void NativeRetainedScene::Impl::RecordEligibility127(eligibility::Root &sample,const Row &row,
    eligibility::Row outcome,uint8_t route) const noexcept {
  eligibility::Owner evidence;
  evidence.handle=row.handle;
  evidence.outcome=outcome;
  evidence.writerRoute=route;
  evidence.inputRevision=row.certifiedInputRevision127;
  evidence.instanceRoot=row.certifiedInstanceRoot127;
  evidence.sourceIndex=row.factorySource121;
  evidence.recipeIndex=row.recipe;
  evidence.local=bool(row.local122);
  if(row.factorySource121<factory->sources.size()) {
    const auto &source=factory->sources[row.factorySource121];
    evidence.source=source.key;
    evidence.mesh=source.meshEvidence127;
  }
  if(HasRecipe122(row,factory.get())) {
    const auto &recipe=Recipe122(row,factory.get());
    evidence.source=recipe.key;
    evidence.bindings=recipe.bindingEvidence127;
    evidence.ordinalCount=uint32_t(recipe.bindings.size());
  }
  sample.Observe(evidence);
}

uint32_t NativeRetainedScene::Impl::FactorySource121(const Row &row,const Factory &candidate) const noexcept {
  if(row.live && row.source<maxSources)
    for(uint32_t i=0;i<candidate.sources.size();++i)
      if(candidate.sources[i].model==models[row.source])return i;
  return UINT32_MAX;
}

NativeRetainedScene::Impl::SourceClosure121 NativeRetainedScene::Impl::CheckSourceClosure121(
    NativeWorldMembership &membership,const Factory &candidate,uint32_t index,uint64_t root,bool publishing) const {
  const auto &source=candidate.sources[index];
  const auto token=publishing?NativeMeshPublication120{}:membership.Sources()->MeshPublication120(source.model);
  const auto route=publishing?membership.Sources()->PreviewWriterGeometry120(
      source.model,source.product?source.product->geometryRevision:nullptr,source.key):token.route;
  auto origin=StaticLoadOrigin117::Unknown;
  auto classify=[&] {
    using Result=eligibility::Mesh;
    if(publishing?route!=NativeWriterRoute120::Published:!token.Current())return Result::TokenNotCurrent;
    if(!publishing && !(token.source==source.key))return Result::SourceMismatch;
    if(!source.product)return Result::NoProduct;
    if(typeid(*source.model)!=typeid(idRenderModelStatic))return Result::NotExactStatic;
    origin=source.model->LastSuccessfulStaticLoad117();
    if(origin!=StaticLoadOrigin117::FileBinary)return Result::NotFileBinary;
    return Result::Ready;
  };
  const auto result=classify();
  return {index,membership.Sources()->WriterSourceSlot121(source.model),
          {root,result,static_cast<uint8_t>(route),static_cast<uint8_t>(origin)}};
}

void NativeRetainedScene::Impl::ApplySourceClosure121(const SourceClosure121 &checked,
    bool recordFacts,eligibility::Root *sample,bool allowGeometry) {
  const auto index=checked.index;
  auto &source=factory->sources[index];
  const bool closed=allowGeometry && checked.evidence.result==eligibility::Mesh::Ready;
  if(recordFacts)source.meshEvidence127=checked.evidence;
  if(sample)++sample->meshEvaluations;
  source.providerSlot121=checked.providerSlot;
  source.geometryClosed121=closed;
  auto &position=source.proofPosition121;
  if(closed && position!=UINT32_MAX) {
    const auto moved=factory->proofSources121.back();factory->proofSources121.pop_back();
    if(position<factory->proofSources121.size()) {
      factory->proofSources121[position]=moved;factory->sources[moved].proofPosition121=position;
    }
    position=UINT32_MAX;
  } else if(!closed && position==UINT32_MAX) {
    position=uint32_t(factory->proofSources121.size());factory->proofSources121.push_back(index);
  }
  NativeRetainedDependencies::SourceClosed121(*factory->dependencies,source.model,closed);
}

eligibility::BindingEvidence NativeRetainedScene::Impl::CheckBindingClosure121(
    const Source &recipe,uint64_t root,bool recordFacts) {
  using Result=eligibility::Bindings;
  eligibility::BindingEvidence evidence;
  auto classify=[&] {
    if(recipe.dynamic || recipe.sky || !recipe.product || recipe.bindings.empty())
      return Result::UnsupportedRecipe;
    for(uint32_t i=0;i<recipe.bindings.size();++i) {
      const auto &binding=recipe.bindings[i];
      const auto *m=binding.material;
      const bool omitted=recipe.product->surfaceMaterials[i].diagnosticOmitted;
      if(recordFacts) {
        ++evidence.evaluated;
        evidence.witnessOrdinal=i;
        evidence.material=binding.materialIdentity;
        evidence.version=binding.materialVersion;
        evidence.witnessOmitted=omitted;
      }
      if(!m || !m->CleanMutationComplete() || m->GetState()!=DS_PARSED)return Result::Declaration;
      if(!(m->ConstantRegisters() || m->GetNumStages()==0) || m->Deform()!=DFRM_NONE)
        return Result::RegistersOrDeform;
      if(!omitted && m->Coverage()!=MC_OPAQUE)return Result::SelectedCoverage;
      for(int stage=0;stage<m->GetNumStages();++stage) {
        const auto *v=m->GetStage(stage);
        if(v->newStage || v->stencilStage || v->hasAlphaTest || v->ignoreAlphaTest ||
           v->texture.cinematic || v->texture.dynamic || v->texture.texgen!=TG_EXPLICIT)
          return Result::StagePolicy;
      }
    }
    return Result::Ready;
  };
  evidence.result=classify();
  evidence.root=root;
  return evidence;
}

void NativeRetainedScene::Impl::ApplyBindingClosure121(Source &recipe,
    const eligibility::BindingEvidence &evidence,bool recordFacts,eligibility::Root *sample) {
  recipe.bindingsClosed121=evidence.result==eligibility::Bindings::Ready;
  if(recordFacts)recipe.bindingEvidence127=evidence;
  if(sample) {
    ++sample->recipesEvaluated;
    sample->bindingOrdinalsEvaluated+=evidence.evaluated;
  }
}

NativeRetainedScene::Impl::RowClosure121 NativeRetainedScene::Impl::CheckRowClosure121(
    NativeWorldMembership &membership,Row &row,const Factory &f,uint32_t sourceIndex,
    bool sourceClosed,bool bindingsClosed,bool portalCandidate,uint64_t root,bool recordFacts) {
    const auto slot=row.handle.slot;
  using Result=eligibility::Row;
  NativeWriterRoute120 route=NativeWriterRoute120::Unavailable;
  auto classify=[&] {
    if(!row.live || !row.included || row.pose || row.sky)return Result::NotIncluded;
    if(!HasRecipe122(row,&f))return Result::MissingRecipe;
    if(portalCandidate && row.local122)return Result::LocalRecipe;
    if(sourceIndex>=f.sources.size())return Result::UnlinkedSource;
    const auto &source=f.sources[sourceIndex];
    if(!sourceClosed)return Result::Mesh;
    const auto &recipe=Recipe122(row,&f);
    if(!bindingsClosed)return Result::Bindings;
    // A recipe retains its own admitted ordinal mask and validation
    // receipt. Canonical bytes may be shared without transferring masks.
    if(portalCandidate && (!recipe.product || recipe.product->nativeStaticArea ||
        !recipe.product->geometryRevision || !(recipe.key==source.key) ||
        !(recipe.product->geometryRevision->Source()==source.key) ||
        &recipe.product->GeometryData()!=&source.product->GeometryData()))
      return Result::RecipeMesh;
    renderEntity_t inputs{};
    const auto publication=membership.CopyEntityPublication120(slot,inputs);
    route=publication.route;
    if(recordFacts) {
      row.certifiedInputRevision127=publication.inputRevision;
      row.certifiedInstanceRoot127=root;
    }
    if(route!=NativeWriterRoute120::Published)return Result::InstanceRoute;
    if(!(publication.handle==row.handle))return Result::Incarnation;
    if(inputs.suppressSurfaceInViewID || inputs.allowSurfaceInViewID ||
       inputs.suppressShadowInViewID || inputs.suppressShadowInLightID ||
       inputs.weaponDepthHack || inputs.modelDepthHack!=0 || inputs.noDynamicInteractions ||
       row.definition->needsPortalSky)return Result::ViewPolicy;
    return SameNativeParameters(inputs,row.Parms())?Result::Ready:Result::Inputs;
  };
  const auto result=classify();
  row.closed121=result==Result::Ready;
  return {result,route};
}

void NativeRetainedScene::Impl::ApplyRowClosure121(uint32_t slot,bool cold,const RowClosure121 &checked,
    eligibility::Root *sample) {
  const auto &row=rows[slot];
  if(!cold && staged[slot].closed121) {
    closedSurfaces121-=staged[slot].surfaces121;
    closedScratch121-=staged[slot].rigidSelectionScratch;
    --closedMembers121;
  }
  if(sample && row.live)RecordEligibility127(*sample,row,checked.result,static_cast<uint8_t>(checked.route));
  const auto bit=uint64_t(1)<<(slot%64);
  if(row.closed121) {
    closedWords121[slot/64]|=bit;
    closedSurfaces121+=row.surfaces121;
    closedScratch121+=row.rigidSelectionScratch;
    ++closedMembers121;
  } else closedWords121[slot/64]&=~bit;
}

void NativeRetainedScene::Impl::ResetClosedRows121() {
  closedMembers121=0;
  closedSurfaces121=closedScratch121=0;
  std::fill_n(closedWords121.get(),(uint64_t(slots)+63)/64,0);
}

void NativeRetainedScene::Impl::RebuildProviderSlots121() {
  std::fill_n(sourceMap121.get(),maxSources,UINT32_MAX);
  for(uint32_t i=0;i<factory->sources.size();++i)
    if(factory->sources[i].providerSlot121<maxSources)sourceMap121[factory->sources[i].providerSlot121]=i;
}

bool NativeRetainedScene::Impl::StageCertification127(NativeWorldMembership &membership,const Factory &candidate,
    bool cold,uint32_t pendingCount,uint64_t root,bool publishing,bool recordFacts,Certification127 &plan) {
  if(cold) {
    for(uint32_t i=0;i<candidate.sources.size();++i)
      plan.sources.push_back(CheckSourceClosure121(membership,candidate,i,root,publishing));
    for(const auto &recipe:candidate.recipes) {
      if(!recipe.dynamic && !recipe.sky && recipe.product &&
          recipe.product->surfaceMaterials.size()!=recipe.bindings.size())return false;
      plan.bindings.push_back(CheckBindingClosure121(recipe,root,recordFacts));
    }
  } else {
    for(uint32_t i=0;i<inboxCount121;++i)if(inboxEvents121[i].domain==NativeWriterInboxDomain121::Source) {
      const auto slot=inboxEvents121[i].slot;
      if(slot<maxSources && sourceMap121[slot]<candidate.sources.size())
        plan.sources.push_back(CheckSourceClosure121(membership,candidate,sourceMap121[slot],root,publishing));
    }
    std::sort(plan.sources.begin(),plan.sources.end(),
        [](const auto &a,const auto &b){return a.index<b.index;});
  }
  for(uint32_t i=0;i<(cold?slots:pendingCount);++i) {
    auto &row=staged[cold?i:records[i].handle.slot];
    if(row.live && row.included && (!row.definition || !row.parms))return false;
    const auto source=FactorySource121(row,candidate);
    const auto change=std::lower_bound(plan.sources.begin(),plan.sources.end(),source,
        [](const auto &entry,uint32_t index){return entry.index<index;});
    const bool sourceClosed=change!=plan.sources.end() && change->index==source?
        change->evidence.result==eligibility::Mesh::Ready:
        source<candidate.sources.size() && candidate.sources[source].geometryClosed121;
    const bool bindingsClosed=row.recipe<candidate.recipes.size() &&
        (cold?plan.bindings[row.recipe].result==eligibility::Bindings::Ready:
            candidate.recipes[row.recipe].bindingsClosed121);
    auto result=CheckRowClosure121(membership,row,candidate,source,sourceClosed,bindingsClosed,true,root,recordFacts);
    if(recordFacts)plan.rows.push_back(result);
  }
  return true;
}

void NativeRetainedScene::Impl::ApplyCertification127(bool cold,uint32_t pendingCount,bool recordFacts,
    const Certification127 &plan,eligibility::Root *sample) {
  for(const auto &checked:plan.sources)ApplySourceClosure121(checked,recordFacts,sample);
  if(cold) {
    RebuildProviderSlots121();
    ResetClosedRows121();
    for(size_t i=0;i<plan.bindings.size();++i)ApplyBindingClosure121(factory->recipes[i],plan.bindings[i],recordFacts,sample);
  }
  for(uint32_t i=0;i<(cold?slots:pendingCount);++i)
    ApplyRowClosure121(cold?i:records[i].handle.slot,cold,sample?plan.rows[i]:RowClosure121{},sample);
}

void NativeRetainedScene::Impl::Certify121(NativeWorldMembership &membership,bool cold,uint32_t pendingCount,
    bool portalCandidate,bool ownedRigid,bool recordFacts,eligibility::Root *sample) {
  const auto root=current->snapshot.stamp.root;
  auto closeSource=[&](uint32_t i) {
    ApplySourceClosure121(CheckSourceClosure121(membership,*factory,i,root),recordFacts,sample,!ownedRigid);
  };
  if(cold) {
    for(uint32_t i=0;i<factory->sources.size();++i)closeSource(i);
    RebuildProviderSlots121();
    ResetClosedRows121();
    for(auto &recipe:factory->recipes)
      ApplyBindingClosure121(recipe,CheckBindingClosure121(recipe,root,recordFacts),recordFacts,sample);
  } else {
    for(uint32_t i=0;i<inboxCount121;++i)if(inboxEvents121[i].domain==NativeWriterInboxDomain121::Source) {
      const auto providerSlot=inboxEvents121[i].slot;
      if(providerSlot<maxSources && sourceMap121[providerSlot]<factory->sources.size())closeSource(sourceMap121[providerSlot]);
    }
  }
  for(uint32_t i=0;i<(cold?slots:pendingCount);++i) {
    const auto slot=cold?i:records[i].handle.slot;
    auto &row=rows[slot];
    // A transform-only draft kept the exact published recipe and authority.
    // The worklist's final writer fence still covers this acknowledged record.
    if(!cold && row.transformOnly121)continue;
    const auto source=row.factorySource121;
    bool sourceClosed=source<factory->sources.size() && factory->sources[source].geometryClosed121;
    const bool bindingsClosed=HasRecipe122(row,factory.get()) && Recipe122(row,factory.get()).bindingsClosed121;
    row.rigidSelectionScratch=0;
    if(ownedRigid && row.live && row.included && !row.local122 && bindingsClosed &&
        source<factory->sources.size()) {
      const auto &recipe=Recipe122(row,factory.get());
      const auto &mesh=factory->sources[source];
      const auto &inputs=row.Parms();
      // Binding authority is independent of the optional loader mesh.
      // The source stays on the existing geometry proof list in this mode.
      sourceClosed=recipe.rigidSelectionScratch && recipe.remapDeclEpoch==NativeDeclEpoch121::Ready() &&
          inputs.customSkin==recipe.remapSkin && inputs.customShader==recipe.remapShader &&
          recipe.key==mesh.key &&
          recipe.bindings.size()==row.surfaces121 && recipe.rigidSelectionScratch<=UINT64_MAX-closedScratch121 &&
          membership.Sources()->FileBinaryBindingSource(mesh.model)==mesh.key;
      if(sourceClosed)row.rigidSelectionScratch=recipe.rigidSelectionScratch;
    }
    const auto checked=CheckRowClosure121(membership,row,*factory,source,sourceClosed,bindingsClosed,portalCandidate,root,recordFacts);
    if(!row.closed121)row.rigidSelectionScratch=0;
    ApplyRowClosure121(slot,cold,checked,sample);
  }
}
