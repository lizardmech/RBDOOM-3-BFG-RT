uint64_t NativeRetainedDependencies::WitnessBound123(const NativeRetainedDependencySet &set,WitnessKind123 kind,uint64_t index) noexcept {
  if(!set.impl_ || !set.impl_->witnessesValid123 || !set.impl_->witnesses123)return 0;
  const auto &s=*set.impl_;
  const auto offset=kind==WitnessKind123::Source?index:kind==WitnessKind123::Skin?s.capacity.sources+index:s.capacity.sources+s.capacity.skins+index;
  return s.witnesses123[offset].order;
}
uint64_t NativeRetainedDependencies::WitnessRefreshBytes123(const NativeRetainedDependencySet &set) noexcept {
  if(!set.impl_ || !set.impl_->witnessesValid123)return 0;const auto &s=*set.impl_;uint64_t n=0,bytes=0;
  if(!Add(n,s.used.sources)||!Add(n,s.used.skins)||!Add(n,s.used.materials)||!Charge(bytes,n,sizeof(OwnerWitness123)))return 0;
  return bytes;
}
bool NativeRetainedDependencies::PrepareWitnessRefresh123(const NativeRetainedDependencySet &set,const NativeRetainedSelection &selection,
    const uint32_t *work,uint32_t count,WitnessRefresh123 &out) noexcept {
  out={};if(!set.impl_ || !set.impl_->witnessesValid123 || (count && !work))return false;
  const auto &s=*set.impl_;WitnessRefresh123 draft;draft.sources=s.used.sources;draft.skins=s.used.skins;draft.materials=s.used.materials;
  const auto n=draft.sources+draft.skins+draft.materials;
  try {draft.values=std::make_unique<OwnerWitness123[]>(size_t(n));}catch(const std::bad_alloc&){return false;}
  uint64_t written=0;
  auto refresh=[&](WitnessKind123 kind,uint64_t index,uint64_t offset) {
    const auto &old=s.witnesses123[offset];auto value=old;
    uint32_t best=UINT32_MAX;uint64_t order=UINT64_MAX;
    auto inspect=[&](uint32_t slot) {
      if(slot>=selection.slots)return;const auto &owner=selection.owners[slot];
      const auto rank=OwnerReferenceOrder123(set,owner,kind,index);
      if(rank<order){best=slot;order=rank;}
    };
    inspect(old.handle.slot);
    if(work)for(uint32_t i=0;i<count;++i)inspect(work[i]);
    else for(uint32_t i=0;i<selection.VisitCount();++i)inspect(selection.VisitSlot(i));
    // Unchanged owners cannot be earlier than the last certified lower bound.
    // If the known first occurrence disappears, retain that bound and mark
    // the witness unresolved; a later projection recovers only its source.
    if(best!=UINT32_MAX && order<=old.order)
      value={selection.owners[best].identity123_,selection.owners[best].inputs123_->hModel,order};
    else value.handle.generation=0;
    draft.values[written++]=value;
  };
  for(uint64_t i=0;i<s.used.sources;++i)refresh(WitnessKind123::Source,i,i);
  for(uint64_t i=0;i<s.used.skins;++i)refresh(WitnessKind123::Skin,i,s.capacity.sources+i);
  for(uint64_t i=0;i<s.used.materials;++i)refresh(WitnessKind123::Material,i,s.capacity.sources+s.capacity.skins+i);
  draft.owner=&set;out=std::move(draft);return true;
}
bool NativeRetainedDependencies::CommitWitnessRefresh123(NativeRetainedDependencySet &set,WitnessRefresh123 &draft) noexcept {
  if(!set.impl_ || draft.owner!=&set || !draft.values)return false;auto &s=*set.impl_;
  if(!s.witnessesValid123 || s.used.sources!=draft.sources || s.used.skins!=draft.skins || s.used.materials!=draft.materials)return false;
  uint64_t offset=0;
  for(uint64_t i=0;i<s.used.sources;++i)s.witnesses123[i]=draft.values[offset++];
  for(uint64_t i=0;i<s.used.skins;++i)s.witnesses123[s.capacity.sources+i]=draft.values[offset++];
  for(uint64_t i=0;i<s.used.materials;++i)s.witnesses123[s.capacity.sources+s.capacity.skins+i]=draft.values[offset++];
  return true;
}
// Private extension of the existing projection guard. No membership flag or
// keep-all check is suppressed. Native row snapshots are producer-issued.
uint64_t NativeRetainedDependencies::ProjectionExtraBytes123(const NativeRetainedDependencySet &set,uint32_t work) noexcept {
  if(!set.impl_)return 0;const auto &s=*set.impl_;uint64_t count=0,bytes=0;
  if(!Add(count,s.used.sources)||!Add(count,s.used.skins)||!Add(count,s.used.materials)||
      !Charge(bytes,count,sizeof(OwnerWitness123))||!Charge(bytes,work,sizeof(uint32_t)))return 0;
  return bytes;
}
uint64_t NativeRetainedDependencies::OwnerReferenceOrder123(const NativeRetainedDependencySet &set,
    const NativeRetainedSelectionOwner &owner,WitnessKind123 kind,uint64_t index) noexcept {
  if(!set.impl_ || !owner.entity || !owner.inputs123_ || !owner.identity123_.generation ||
      owner.identity123_.world!=set.impl_->stamp.world)return UINT64_MAX;
  const auto &s=*set.impl_;const auto &e=*owner.inputs123_;const uint64_t slot=uint64_t(owner.identity123_.slot)<<32;
  if(kind==WitnessKind123::Skin)
    return index<s.used.skins && e.customSkin==s.skins[index].native?slot:UINT64_MAX;
  if(!owner.trackSource)return UINT64_MAX;
  if(kind==WitnessKind123::Source) {
    if(index>=s.used.sources)return UINT64_MAX;const auto &fact=s.sources[index];
    return e.hModel==fact.native && owner.source123_==fact.key && owner.surfaces==uint32_t(fact.surfaces)?slot:UINT64_MAX;
  }
  if(index>=s.used.materials)return UINT64_MAX;const auto *material=s.materials[index].native;
  uint64_t order=UINT64_MAX;
  for(uint64_t source=0;source<s.used.sources;++source) {
    const auto &fact=s.sources[source];
    if(e.hModel!=fact.native || !(owner.source123_==fact.key) || fact.surfaces<0 ||
        uint64_t(fact.surfaces)!=owner.surfaces || fact.binding>s.used.bindings ||
        uint64_t(fact.surfaces)>s.used.bindings-fact.binding)continue;
    for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)
      if(s.bindings[fact.binding+ordinal]==material)order=std::min(order,slot|ordinal);
    break;
  }
  for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)
    if(owner.Effective(ordinal)==material)order=std::min(order,slot|uint64_t(0x80000000u)|ordinal);
  return order;
}
bool NativeRetainedDependencies::OwnerReferences123(const NativeRetainedDependencySet &set,
    const NativeRetainedSelectionOwner &owner,WitnessKind123 kind,uint64_t index) noexcept {
  return OwnerReferenceOrder123(set,owner,kind,index)!=UINT64_MAX;
}
bool NativeRetainedDependencies::SupplementCovers123(const NativeRetainedDependencySet &set,
    const NativeRetainedSelectionOwner &owner) noexcept {
  if(!set.impl_ || !owner.inputs123_ || !owner.entity || !owner.identity123_.generation)return false;
  const auto &s=*set.impl_;const auto &e=*owner.inputs123_;
  if(owner.identity123_.world!=s.stamp.world)return false;
  bool source=false;for(uint64_t i=0;i<s.used.sources;++i)
    source|=s.sources[i].native==e.hModel && s.sources[i].key==owner.source123_ && s.sources[i].surfaces==int(owner.surfaces);
  if(!source)return false;
  if(e.customSkin) {
    bool skin=false;for(uint64_t i=0;i<s.used.skins;++i)skin|=s.skins[i].native==e.customSkin;
    if(!skin)return false;
  }
  for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)if(const auto *m=owner.Effective(ordinal)) {
    if(retained_detail::RequiredMaterialMask85::FactOrdinal(s.materials,s.materialIndex,s.used.materials,m)==UINT64_MAX)return false;
  }
  return true;
}
bool NativeRetainedDependencies::ValidateLocalObligation123(const NativeRetainedDependencySet &set,
    const NativeRetainedSelectionOwner &owner,const native_frontend::Products &product) noexcept {
  if(!SupplementCovers123(set,owner) || !(product.instance.handle==owner.identity123_) ||
      !(product.instance.source==owner.source123_) || product.surfaceMaterials.size()!=owner.surfaces ||
      !product.geometryRevision || !(product.geometryRevision->Source()==owner.source123_))return false;
  for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)
    if(product.surfaceMaterials[ordinal].ordinal!=ordinal ||
        product.surfaceMaterials[ordinal].diagnosticOmitted!=owner.Omitted(ordinal))return false;
  return true;
}
bool NativeRetainedDependencies::PrepareGenerationProjection123(const NativeRetainedDependencySet &set,
    const NativeRetainedSelection &selection,OmittedRemovalProjection &out,const GenerationLocalProof123 &proof) noexcept {
  out={};
  if(!set.impl_ || !set.impl_->witnessesValid123 || !set.impl_->witnesses123 || proof.base!=&set ||
      proof.selection!=&selection || !proof.find || !proof.context ||
      proof.stamp.world!=set.impl_->stamp.world || proof.stamp.config!=set.impl_->stamp.config ||
      proof.stamp.history!=set.impl_->stamp.history || (proof.workCount && !proof.work))return false;
  const auto &s=*set.impl_;const auto bytes=OmittedRemovalProjectionBytes(set);if(!bytes)return false;
  OmittedRemovalProjection p;const uint64_t all=s.used.sources+s.used.skins+s.used.materials+s.used.images;
  const uint64_t witnesses=s.used.sources+s.used.skins+s.used.materials;
  try {
    p.keep=std::make_unique<uint8_t[]>(size_t(all));p.order=std::make_unique<uint64_t[]>(size_t(all));
    p.witnesses123=std::make_unique<OwnerWitness123[]>(size_t(witnesses));
    if(proof.workCount)p.obligations123=std::make_unique<uint32_t[]>(proof.workCount);
  }catch(const std::bad_alloc&){return false;}
  p.sources=s.used.sources;p.skins=s.used.skins;p.materials=s.used.materials;p.images=s.used.images;
  p.generational123=true;p.selection123=&selection;
  uint64_t saved=0;
  auto witness=[&](WitnessKind123 kind,uint64_t index,uint64_t oldOffset) {
    if(proof.witnessChecks)++*proof.witnessChecks;
    const auto &old=s.witnesses123[oldOffset];
    // The complete use proof already discharges absence. Do not search a
    // source cohort to rediscover that zero; positive/uncertified use still
    // requires the original current occurrence witness below.
    if(ZeroCurrentUse124(set,proof.currentUse124,kind,index,proof.stamp)) {
      auto absent=old;absent.handle.generation=0;absent.order=UINT64_MAX;
      p.witnesses123[saved++]=absent;if(proof.absent124)++*proof.absent124;return true;
    }
    const auto slot=proof.find(proof.context,old.anchor,old.handle.slot,kind,index);
    if(slot>=selection.slots)return false;
    const auto &owner=selection.owners[slot];
    const auto order=OwnerReferenceOrder123(set,owner,kind,index);if(order==UINT64_MAX)return false;
    p.witnesses123[saved++]={owner.identity123_,owner.inputs123_->hModel,order};return true;
  };
  for(uint64_t i=0;i<s.used.sources;++i)if(!witness(WitnessKind123::Source,i,i))return false;
  for(uint64_t i=0;i<s.used.skins;++i)if(!witness(WitnessKind123::Skin,i,s.capacity.sources+i))return false;
  for(uint64_t i=0;i<s.used.materials;++i)
    if(!witness(WitnessKind123::Material,i,s.capacity.sources+s.capacity.skins+i))return false;
  p.useGeneration124=proof.currentUse124 && proof.currentUse124->complete?proof.currentUse124->generation:0;
  // Every old fact has a current witness OR a complete exact-zero use proof.
  // No header, payload, charge or original native check is removed.
  // Every newly introduced dependency needs an exact local admission obligation.
  for(uint32_t visit=0;visit<proof.workCount;++visit) {
    const auto slot=proof.work[visit];if(slot>=selection.slots)return false;
    const auto &owner=selection.owners[slot];if(!owner.entity)continue;
    if(!owner.inputs123_ || !owner.identity123_.generation)return false;
    bool unknown=false;
    if(owner.inputs123_->customSkin) {
      bool known=false;for(uint64_t i=0;i<s.used.skins;++i)known|=s.skins[i].native==owner.inputs123_->customSkin;
      unknown|=!known;
    }
    if(owner.trackSource)for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)if(const auto *m=owner.Effective(ordinal))
      unknown|=retained_detail::RequiredMaterialMask85::FactOrdinal(s.materials,s.materialIndex,s.used.materials,m)==UINT64_MAX;
    if(!unknown)continue;
    if(!owner.included || !owner.trackSource || !owner.source123_.Valid() ||
        (!owner.pending123_ && (!owner.supplement123_ || !SupplementCovers123(*owner.supplement123_,owner))))return false;
    p.obligations123[p.obligationCount123++]=slot;
    if(proof.obligations)++*proof.obligations;
  }
  auto *sources=p.keep.get(),*skins=sources+p.sources,*materials=skins+p.skins,*images=materials+p.materials;
  auto markImage=[&](const idImage *image) {
    if(!image)return true;
    const auto i=retained_detail::RequiredMaterialMask85::FactOrdinal(s.images,s.imageIndex,s.used.images,image);
    if(i==UINT64_MAX)return false;if(!images[i]){images[i]=1;p.ImageOrder()[p.keptImages++]=i;}return true;
  };
  for(uint64_t i=0;i<s.used.sources;++i){sources[i]=1;p.SourceOrder()[p.keptSources++]=i;}
  for(uint64_t i=0;i<s.used.skins;++i){skins[i]=1;p.SkinOrder()[p.keptSkins++]=i;}
  for(uint64_t i=0;i<s.used.materials;++i) {
    const auto &m=s.materials[i];const int stages=m.eligibility.values[1];
    if(stages<0 || m.stage>s.used.stages || uint64_t(stages)>s.used.stages-m.stage)return false;
    materials[i]=1;p.MaterialOrder()[p.keptMaterials++]=i;
    for(int ordinal=0;ordinal<stages;++ordinal)
      if(!markImage(s.stages[m.stage+uint64_t(ordinal)].texture.image))return false;
    for(const auto *image:m.eligibility.fast)if(!markImage(image))return false;
  }
  // This is the same explicit keep-all completeness gate required by callers.
  if(p.keptSources!=p.sources || p.keptSkins!=p.skins || p.keptMaterials!=p.materials || p.keptImages!=p.images)return false;
  auto sort=[&](uint64_t *order,uint64_t n,uint64_t offset) {
    if(n>1)std::sort(order,order+size_t(n),[&](uint64_t a,uint64_t b){
      const auto x=p.witnesses123[offset+a].order,y=p.witnesses123[offset+b].order;return x==y?a<b:x<y;});
  };
  sort(p.SourceOrder(),p.sources,0);sort(p.SkinOrder(),p.skins,p.sources);sort(p.MaterialOrder(),p.materials,p.sources+p.skins);
  for(uint64_t i=0;i<p.sources;++i)p.activeSources124+=p.witnesses123[i].handle.generation!=0;
  for(uint64_t i=0;i<p.skins;++i)p.activeSkins124+=p.witnesses123[p.sources+i].handle.generation!=0;
  for(uint64_t i=0;i<p.materials;++i)p.activeMaterials124+=p.witnesses123[p.sources+p.skins+i].handle.generation!=0;
  // Image order is derived in original material occurrence order.
  std::fill_n(images,size_t(p.images),uint8_t(0));p.keptImages=0;
  for(uint64_t i=0;i<p.materials;++i) {
    if(i==p.activeMaterials124)p.activeImages124=p.keptImages;
    const auto &m=s.materials[p.MaterialOrder()[i]];const int stages=m.eligibility.values[1];
    for(int ordinal=0;ordinal<stages;++ordinal)if(!markImage(s.stages[m.stage+uint64_t(ordinal)].texture.image))return false;
    for(const auto *image:m.eligibility.fast)if(!markImage(image))return false;
  }
  if(p.activeMaterials124==p.materials)p.activeImages124=p.keptImages;
  if(p.keptImages!=p.images)return false;
  auto cycles=[&](const uint64_t *order,uint64_t n,uint8_t *seen) {
    std::fill_n(seen,size_t(n),uint8_t(0));uint64_t maximum=0;
    for(uint64_t first=0;first<n;++first)if(!seen[first]) {
      uint64_t at=first,length=0;
      do {if(at>=n || ++length>n)return uint64_t(0);seen[at]=1;at=order[at];}while(at!=first);
      maximum=std::max(maximum,length);
    }
    std::fill_n(seen,size_t(n),uint8_t(1));return maximum;
  };
  uint64_t maxCycle=0;
  maxCycle=std::max(maxCycle,cycles(p.SourceOrder(),p.sources,sources));
  maxCycle=std::max(maxCycle,cycles(p.SkinOrder(),p.skins,skins));
  maxCycle=std::max(maxCycle,cycles(p.MaterialOrder(),p.materials,materials));
  maxCycle=std::max(maxCycle,cycles(p.ImageOrder(),p.images,images));
  if(proof.permutationCycle)*proof.permutationCycle=std::max(*proof.permutationCycle,maxCycle);
  p.owner=&set;
  if(proof.audit) {
    auto oracleProof=proof;oracleProof.auditOracle123=true;OmittedRemovalProjection oracle;
    const bool ready=PrepareOmittedRemovalProjection(set,selection,oracle,&oracleProof);
    auto same=[](const uint64_t *a,const uint64_t *b,uint64_t n){for(uint64_t i=0;i<n;++i)if(a[i]!=b[i])return false;return true;};
    if(!ready || oracle.keptSources!=p.activeSources124 || oracle.keptSkins!=p.activeSkins124 ||
        oracle.keptMaterials!=p.activeMaterials124 || oracle.keptImages!=p.activeImages124 ||
        !same(oracle.SourceOrder(),p.SourceOrder(),p.activeSources124) || !same(oracle.SkinOrder(),p.SkinOrder(),p.activeSkins124) ||
        !same(oracle.MaterialOrder(),p.MaterialOrder(),p.activeMaterials124) || !same(oracle.ImageOrder(),p.ImageOrder(),p.activeImages124)) {
      out.auditMismatch123=true;return false;
    }
  }
  out=std::move(p);return true;
}
