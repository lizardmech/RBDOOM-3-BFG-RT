// SPDX-License-Identifier: GPL-3.0-or-later
bool NativeRetainedDependencies::PrepareCertifiedOccurrences127(NativeRetainedDependencySet &set,
    uint32_t slots,uint64_t currentBound,uint64_t limit) {
  auto &s=*set.impl_;
  uint64_t facts=s.capacity.skins,bytes=0;
  if(!Add(facts,s.capacity.materials) || facts>=UINT32_MAX ||
      !Charge(bytes,facts,sizeof(CertifiedOccurrences127::Bucket)+sizeof(uint32_t)) ||
      !Charge(bytes,slots,sizeof(CertifiedOccurrences127::Owner)) ||
      s.bytes>limit || bytes>limit-s.bytes)return false;

  // Leave room for future certification without resizing in the apply path.
  // Capacity is fully charged even when a later generation uses fewer nodes.
  const uint64_t available=(limit-s.bytes-bytes)/sizeof(CertifiedOccurrences127::Node);
  uint64_t target{currentBound};
  if(!Add(target,std::max(currentBound,uint64_t(256))))return false;
  const auto cap=std::min({target,available,uint64_t(UINT32_MAX-1)});
  if(cap<currentBound || !Charge(bytes,cap,sizeof(CertifiedOccurrences127::Node)))return false;
  CertifiedOccurrences127 draft;
  try {
    draft.nodes=std::make_unique<CertifiedOccurrences127::Node[]>(size_t(cap));
    draft.buckets=std::make_unique<CertifiedOccurrences127::Bucket[]>(size_t(facts));
    draft.owners=std::make_unique<CertifiedOccurrences127::Owner[]>(slots);
    draft.factBuckets=std::make_unique<uint32_t[]>(size_t(facts));
  }catch(const std::bad_alloc &) {return false;}
  draft.capacity=uint32_t(cap);draft.slots=slots;draft.bucketCount=uint32_t(facts);
  draft.chargedBytes=bytes;
  for(uint32_t i=0;i<draft.bucketCount;++i)draft.factBuckets[i]=i;
  s.occurrences127=std::move(draft);
  s.bytes+=bytes;
  return true;
}

bool NativeRetainedDependencies::CertifiedOccurrenceCapacity127(const NativeRetainedDependencySet &set,
    uint64_t additions,uint64_t removals,bool reset,RootStamp previous) noexcept {
  const auto &index=set.impl_->occurrences127;
  if(!index.owners || index.revision==UINT64_MAX ||
      ((!reset || previous.Valid()) && (!index.complete || !(index.applied==previous))) ||
      removals>index.used)return false;
  const auto remaining=reset?0:index.used-removals;
  return additions<=index.capacity-remaining;
}

uint32_t NativeRetainedDependencies::CertifiedOwnerOccurrenceCount127(
    const NativeRetainedDependencySet &set,uint32_t slot) noexcept {
  const auto &index=set.impl_->occurrences127;
  return index.complete && slot<index.slots?index.owners[slot].count:0;
}

// One serial attempt's sparse overlay. Fact IDs remain stable even when the
// dependency commit permutes the ordinal directory. Every edit is simulated
// here, including neighbor links and free-list reuse, before the writer fence.
struct NativeRetainedDependencies::CertifiedOccurrencePlan127::Draft {
  using Index=CertifiedOccurrences127;
  static constexpr auto End=Index::End;
  const NativeRetainedDependencySet::Impl &facts;
  const Index &index;
  const OmittedRemovalProjection *projection;
  bool reset;
  uint32_t used,nextUnused,recycled;
  std::unique_ptr<std::byte[]> scratch;
  std::pmr::monotonic_buffer_resource arena;
  std::pmr::map<uint32_t,Index::Node> nodes{&arena};
  std::pmr::map<uint32_t,Index::Bucket> buckets{&arena};
  std::pmr::map<uint32_t,Index::Owner> owners{&arena};

  Draft(const NativeRetainedDependencySet::Impl &set,const OmittedRemovalProjection *projected,
      bool rebuild,size_t bytes)
    : facts(set),index(set.occurrences127),projection(projected),reset(rebuild),used(rebuild?0:index.used),
      nextUnused(rebuild?0:index.nextUnused),recycled(rebuild?End:index.recycled),
      scratch(bytes?std::make_unique<std::byte[]>(bytes):nullptr),
      arena(scratch.get(),bytes,std::pmr::null_memory_resource()) {}

  const Index::Node &Node(uint32_t id) const {
    const auto it=nodes.find(id);
    return it==nodes.end()?index.nodes[id]:it->second;
  }
  bool ExistingNode(uint32_t id) const {return id<nextUnused;}

  template<class T>
  T &Edit(std::pmr::map<uint32_t,T> &edits,const T *applied,uint32_t id) {
    auto it=edits.lower_bound(id);
    if(it!=edits.end() && it->first==id)return it->second;
    return edits.emplace_hint(it,id,reset?T{}:applied[id])->second;
  }

  bool Insert(uint32_t fact,uint64_t rank,InstanceHandle h) {
    if(fact>=index.bucketCount || h.slot>=index.slots || used>=index.capacity)return false;
    const auto bucket=index.factBuckets[fact];
    if(bucket>=index.bucketCount)return false;
    auto &list=Edit(buckets,index.buckets.get(),bucket);
    auto prior=list.last;
    auto next=End;
    for(uint32_t visits=0;prior!=End;++visits) {
      if(visits>=used || !ExistingNode(prior))return false;
      const auto &node=Node(prior);
      if(node.bucket!=bucket || node.next!=next || node.rank==rank)return false;
      if(node.rank<rank)break;
      next=prior;prior=node.prev;
    }
    if(prior==End && next!=list.first)return false;
    const auto id=recycled==End?nextUnused:recycled;
    if(id>=index.capacity || (recycled!=End && !ExistingNode(id)))return false;
    if(recycled==End)++nextUnused;
    else recycled=Node(id).next;
    auto &owner=Edit(owners,index.owners.get(),h.slot);
    Edit(nodes,index.nodes.get(),id)={rank,h.generation,bucket,prior,next,owner.first};
    if(prior==End)list.first=id;else Edit(nodes,index.nodes.get(),prior).next=id;
    if(next==End)list.last=id;else Edit(nodes,index.nodes.get(),next).prev=id;
    owner.first=id;++owner.count;++used;
    return true;
  }

  bool Remove(InstanceHandle h) {
    if(h.world!=facts.stamp.world || !h.generation || h.slot>=index.slots)return false;
    const auto &applied=index.owners[h.slot];
    if(!applied.count)return applied.first==End;
    auto &owner=Edit(owners,index.owners.get(),h.slot);
    uint32_t visited=0;
    for(auto id=owner.first;id!=End;) {
      if(visited++>=owner.count || !used || !ExistingNode(id))return false;
      auto &node=Edit(nodes,index.nodes.get(),id);
      if(node.generation!=h.generation || uint32_t(node.rank>>32)!=h.slot || node.bucket>=index.bucketCount)
        return false;
      auto &list=Edit(buckets,index.buckets.get(),node.bucket);
      if(node.prev==End) {
        if(list.first!=id)return false;
        list.first=node.next;
      } else {
        if(!ExistingNode(node.prev) || Node(node.prev).next!=id)return false;
        Edit(nodes,index.nodes.get(),node.prev).next=node.next;
      }
      if(node.next==End) {
        if(list.last!=id)return false;
        list.last=node.prev;
      } else {
        if(!ExistingNode(node.next) || Node(node.next).prev!=id)return false;
        Edit(nodes,index.nodes.get(),node.next).prev=node.prev;
      }
      const auto next=node.nextOwner;
      node.next=recycled;recycled=id;--used;id=next;
    }
    if(visited!=owner.count)return false;
    owner={};
    return true;
  }

  void Commit(Index &target) const noexcept {
    if(reset) {
      std::fill_n(target.buckets.get(),target.bucketCount,Index::Bucket{});
      std::fill_n(target.owners.get(),target.slots,Index::Owner{});
    }
    for(const auto &[id,value]:nodes)target.nodes[id]=value;
    for(const auto &[id,value]:buckets)target.buckets[id]=value;
    for(const auto &[id,value]:owners)target.owners[id]=value;
    target.used=used;target.nextUnused=nextUnused;target.recycled=recycled;
  }
};

NativeRetainedDependencies::CertifiedOccurrencePlan127::CertifiedOccurrencePlan127()=default;
NativeRetainedDependencies::CertifiedOccurrencePlan127::~CertifiedOccurrencePlan127()=default;

uint64_t NativeRetainedDependencies::CertifiedOccurrenceScratch127(uint64_t edits,bool rebuild) noexcept {
  if(!edits && !rebuild)return 0;
  // Per edit at most three nodes, a bucket and an owner. A bounded arena
  // rejects any platform whose allocator metadata exceeds this allowance.
  constexpr uint64_t bytesPerEdit=512;
  // Some standard libraries allocate sentinel nodes even for empty maps.
  constexpr uint64_t fixedBytes=sizeof(CertifiedOccurrencePlan127::Draft)+512;
  return edits>(SIZE_MAX-fixedBytes)/bytesPerEdit?
      UINT64_MAX:fixedBytes+edits*bytesPerEdit;
}

void NativeRetainedDependencies::BeginCertifiedOccurrencePlan127(const NativeRetainedDependencySet &set,
    const OmittedRemovalProjection *projection,bool rebuild,uint64_t bytes,CertifiedOccurrencePlan127 &plan) {
  if(bytes)
    plan.draft=std::make_unique<CertifiedOccurrencePlan127::Draft>(*set.impl_,projection,rebuild,
        size_t(bytes)-sizeof(CertifiedOccurrencePlan127::Draft));
}

bool NativeRetainedDependencies::StageCertifiedRemoval127(CertifiedOccurrencePlan127 &plan,InstanceHandle h) {
  return plan.draft && plan.draft->Remove(h);
}

bool NativeRetainedDependencies::StageCertifiedInsertion127(CertifiedOccurrencePlan127 &plan,
    const NativeRetainedSelectionOwner &owner) {
  auto &draft=*plan.draft;
  const auto &s=draft.facts;
  const auto h=owner.identity123_;
  if(!owner.entity || !owner.inputs123_ || !h.generation || h.world!=s.stamp.world)return false;
  const auto &e=*owner.inputs123_;
  const auto *projection=draft.projection;
  if(e.customSkin) {
    uint32_t skin=0;
    while(skin<s.used.skins && s.skins[skin].native!=e.customSkin)++skin;
    if(skin==s.used.skins || (projection && !projection->Skins()[skin]) ||
        !draft.Insert(skin,ReferenceOrder123(h.slot),h))return false;
  }
  if(!owner.trackSource)return true;
  const SourceFact *source=nullptr;
  for(uint64_t i=0;i<s.used.sources;++i)if(MatchesSource123(s.sources[i],e.hModel,owner.source123_,owner.surfaces)) {
    if(projection && !projection->Sources()[i])return false;
    source=&s.sources[i];break;
  }
  if(!source || !ValidBaseBindings123(*source,s.used.bindings))return false;
  auto addMaterial=[&](const idMaterial *material,uint64_t rank) {
    if(!material)return true;
    const auto ordinal=retained_detail::RequiredMaterialMask85::FactOrdinal(s.materials,s.materialIndex,s.used.materials,material);
    return ordinal!=UINT64_MAX && (!projection || projection->Materials()[ordinal]) &&
        draft.Insert(uint32_t(s.capacity.skins+ordinal),rank,h);
  };
  for(uint32_t i=0;i<owner.surfaces;++i)
    if(!addMaterial(s.bindings[source->binding+i],ReferenceOrder123(h.slot,i)) ||
        !addMaterial(owner.Effective(i),ReferenceOrder123(h.slot,i,true)))return false;
  return true;
}

void NativeRetainedDependencies::CommitCertifiedOccurrences127(NativeRetainedDependencySet &set,
    const CertifiedOccurrencePlan127 &plan,RootStamp applied) noexcept {
  auto &s=*set.impl_;auto &index=s.occurrences127;
  if(plan.draft)plan.draft->Commit(index);
  index.applied=applied;index.useRevision=s.closedUseValid124?s.closedUseGeneration124:0;
  index.complete=true;++index.revision;
}


uint64_t NativeRetainedDependencies::CertifiedOccurrenceRevision127(const NativeRetainedDependencySet &set) noexcept {
  const auto &index=set.impl_->occurrences127;
  return index.complete?index.revision:0;
}

uint32_t NativeRetainedDependencies::FindCertifiedOccurrence127(const NativeRetainedDependencySet &set,
    const GenerationLocalProof123 &proof,const OwnerWitness123 &old,WitnessKind123 kind,
    uint64_t fact,uint64_t checkedRank,const char *&refusal) noexcept {
  const auto &s=*set.impl_;const auto &index=s.occurrences127;
  auto best=checkedRank;
  if(old.handle.generation && proof.currentOwner(proof.context,old.handle.slot)) {
    if(proof.candidateChecks)++*proof.candidateChecks;
    const auto &owner=proof.selection->owners[old.handle.slot];
    if(owner.identity123_==old.handle)
      best=std::min(best,OwnerReferenceOrder123(set,owner,kind,fact));
  }
  if(best!=UINT64_MAX && best<=old.order)return uint32_t(best>>32);

  // Membership work is an ascending native-slot list. The checked reduction
  // covers its current occupants, so an index node for any such slot is old.
  const auto actualUseRevision=s.closedUseValid124?s.closedUseGeneration124:0;
  if(!index.complete || !index.revision || !(index.applied==proof.appliedStamp127) ||
      index.useRevision!=actualUseRevision) {
    refusal="Certified occurrence index is incomplete for this projection";
    return UINT32_MAX;
  }
  const auto ordinal=kind==WitnessKind123::Skin?fact:s.capacity.skins+fact;
  const auto bucket=index.factBuckets[ordinal];
  if(bucket>=index.bucketCount) {
    refusal="Certified occurrence bucket is invalid";
    return UINT32_MAX;
  }
  for(auto n=index.buckets[bucket].first;n!=CertifiedOccurrences127::End;n=index.nodes[n].next) {
    const auto &entry=index.nodes[n];
    if(entry.rank>=best)break;
    const auto slot=uint32_t(entry.rank>>32);
    if(proof.workCount && std::binary_search(proof.work,proof.work+proof.workCount,slot))continue;
    if(proof.candidateChecks)++*proof.candidateChecks;
    if(!proof.currentOwner(proof.context,slot) ||
        !(proof.selection->owners[slot].identity123_==InstanceHandle{s.stamp.world,slot,entry.generation}) ||
        OwnerReferenceOrder123(set,proof.selection->owners[slot],kind,fact)!=entry.rank
        ) {
      refusal="Certified occurrence failed current-owner revalidation";
      return UINT32_MAX;
    }
    best=entry.rank;break;
  }
  if(best==UINT64_MAX)refusal="No current occurrence could be proved for a retained fact";
  return uint32_t(best>>32);
}
