// Serial numerical use ledger for the EXISTING closed rows only. No mesh,
// material payload, native ownership, second row table or unchecked reuse.
bool NativeRetainedDependencies::PrepareClosedUseStorage124(NativeRetainedDependencySet &set,uint64_t limit) {
  struct PreserveErrno124 {int saved=errno;~PreserveErrno124(){errno=saved;}} preserve;
  if(!set.impl_)return false;auto &s=*set.impl_;uint64_t count=0,bytes=0;
  if(!Add(count,s.used.sources)||!Add(count,s.used.skins)||!Add(count,s.used.materials)||
      !Charge(bytes,count,sizeof(uint64_t))||s.bytes>limit||bytes>limit-s.bytes)return false;
  try {s.closedUse124=std::make_unique<uint64_t[]>(size_t(count));}catch(const std::bad_alloc&){return false;}
  s.bytes+=bytes;s.closedUseValid124=false;return true;
}
uint64_t NativeRetainedDependencies::CurrentUseBytes124(const NativeRetainedDependencySet &set) noexcept {
  if(!set.impl_ || !set.impl_->closedUseValid124)return 0;const auto &s=*set.impl_;
  uint64_t count=0,bytes=0;
  return Add(count,s.used.sources)&&Add(count,s.used.skins)&&Add(count,s.used.materials)&&
      Charge(bytes,count,sizeof(uint64_t))?bytes:0;
}
bool NativeRetainedDependencies::PrepareCurrentUse124(const NativeRetainedDependencySet &set,CurrentUse124 &out) noexcept {
  out={};const auto bytes=CurrentUseBytes124(set);if(!bytes)return false;const auto &s=*set.impl_;
  CurrentUse124 p;
  try {p.values=std::make_unique<uint64_t[]>(size_t(bytes/sizeof(uint64_t)));}catch(const std::bad_alloc&){return false;}
  std::memcpy(p.values.get(),s.closedUse124.get(),size_t(bytes));
  p.owner=&set;p.sources=s.used.sources;p.skins=s.used.skins;p.materials=s.used.materials;p.generation=s.closedUseGeneration124;
  out=std::move(p);return true;
}
bool NativeRetainedDependencies::AdjustUse124(const NativeRetainedDependencySet &set,uint64_t *values,
    const NativeRetainedSelectionOwner &owner,bool subtract,bool allowUnknown) noexcept {
  if(!set.impl_ || !values)return false;if(!owner.entity)return true;
  const auto &s=*set.impl_;
  if(!owner.inputs123_ || !owner.identity123_.generation || owner.identity123_.world!=s.stamp.world)return false;
  const auto &e=*owner.inputs123_;
  auto adjust=[&](uint64_t at) {
    if(subtract){if(!values[at])return false;--values[at];}
    else {if(values[at]==UINT64_MAX)return false;++values[at];}
    return true;
  };
  if(e.customSkin) {
    uint64_t i=0;while(i<s.used.skins && s.skins[i].native!=e.customSkin)++i;
    if(i<s.used.skins){if(!adjust(s.used.sources+i))return false;}else if(!allowUnknown)return false;
  }
  if(!owner.trackSource)return true;
  uint64_t source=0;
  while(source<s.used.sources && (s.sources[source].native!=e.hModel || !(s.sources[source].key==owner.source123_)))++source;
  if(source==s.used.sources)return false;
  const auto &fact=s.sources[source];
  if(fact.surfaces<0 || uint64_t(fact.surfaces)!=owner.surfaces || fact.binding>s.used.bindings ||
      uint64_t(fact.surfaces)>s.used.bindings-fact.binding || !adjust(source))return false;
  auto material=[&](const idMaterial *m,bool unknown) {
    if(!m)return true;
    const auto i=retained_detail::RequiredMaterialMask85::FactOrdinal(s.materials,s.materialIndex,s.used.materials,m);
    return i==UINT64_MAX?unknown:adjust(s.used.sources+s.used.skins+i);
  };
  // Per-owner base occurrences are deliberate. They cancel exactly on dirty
  // subtraction and retain a base-only material even when every remap omits it.
  for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)
    if(!material(s.bindings[fact.binding+ordinal],false)||!material(owner.Effective(ordinal),allowUnknown))return false;
  return true;
}
bool NativeRetainedDependencies::AdjustCurrentUse124(const NativeRetainedDependencySet &set,CurrentUse124 &p,
    const NativeRetainedSelectionOwner &owner,bool subtract) noexcept {
  if(p.owner!=&set || p.complete)return false;
  return AdjustUse124(set,p.values.get(),owner,subtract,!subtract);
}
bool NativeRetainedDependencies::FinishCurrentUse124(const NativeRetainedDependencySet &set,CurrentUse124 &p,RootStamp stamp) noexcept {
  if(!set.impl_ || p.owner!=&set)return false;const auto &s=*set.impl_;
  if(!s.closedUseValid124 || p.generation!=s.closedUseGeneration124 ||
      p.sources!=s.used.sources || p.skins!=s.used.skins || p.materials!=s.used.materials ||
      stamp.world!=s.stamp.world || stamp.config!=s.stamp.config || stamp.history!=s.stamp.history)return false;
  p.stamp=stamp;p.complete=true;return true;
}
bool NativeRetainedDependencies::ZeroCurrentUse124(const NativeRetainedDependencySet &set,const CurrentUse124 *p,
    WitnessKind123 kind,uint64_t index,RootStamp stamp) noexcept {
  if(!p || !set.impl_ || p->owner!=&set || !p->complete || !p->values)return false;const auto &s=*set.impl_;
  if(!s.closedUseValid124 || p->generation!=s.closedUseGeneration124 || !(p->stamp==stamp) ||
      p->sources!=s.used.sources || p->skins!=s.used.skins || p->materials!=s.used.materials)return false;
  const auto count=kind==WitnessKind123::Source?p->sources:kind==WitnessKind123::Skin?p->skins:p->materials;
  const auto offset=kind==WitnessKind123::Source?0:kind==WitnessKind123::Skin?p->sources:p->sources+p->skins;
  return index<count && p->values[offset+index]==0;
}
uint64_t NativeRetainedDependencies::ClosedUseRevision124(const NativeRetainedDependencySet &set) noexcept {
  return set.impl_ && set.impl_->closedUseValid124?set.impl_->closedUseGeneration124:0;
}
bool NativeRetainedDependencies::ResetClosedUse124(NativeRetainedDependencySet &set) noexcept {
  if(!set.impl_ || !set.impl_->closedUse124)return false;auto &s=*set.impl_;
  std::fill_n(s.closedUse124.get(),size_t(s.used.sources+s.used.skins+s.used.materials),uint64_t(0));
  s.closedUseValid124=false;return true;
}
bool NativeRetainedDependencies::AdjustClosedUse124(NativeRetainedDependencySet &set,
    const NativeRetainedSelectionOwner &owner,bool subtract) noexcept {
  return set.impl_ && set.impl_->closedUse124 && AdjustUse124(set,set.impl_->closedUse124.get(),owner,subtract,false);
}
void NativeRetainedDependencies::FinishClosedUse124(NativeRetainedDependencySet &set,bool valid) noexcept {
  if(!set.impl_)return;auto &s=*set.impl_;
  s.closedUseValid124=valid && s.closedUse124 && s.closedUseGeneration124!=UINT64_MAX;
  if(s.closedUseValid124)++s.closedUseGeneration124;
}
