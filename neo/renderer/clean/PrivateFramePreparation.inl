// SPDX-License-Identifier: GPL-3.0-or-later
// Included once, inside renderer_clean::connected. This route is opt-in only.
namespace {
struct PrivateGraph {
  struct Node {std::shared_ptr<const void> owner;uint64_t bytes=0;};
  std::array<Node,PrivateOwnerLedger::MaxOwners> nodes{};
  uint32_t count=0;
  bool valid=true;
  static void AddBytes(uint64_t &n,uint64_t add) {
    if(add>UINT64_MAX-n)throw std::bad_alloc();n+=add;
  }
  template<class V> static uint64_t Bytes(const V &v) {
    if(v.capacity()>UINT64_MAX/sizeof(typename V::value_type))throw std::bad_alloc();
    return uint64_t(v.capacity())*sizeof(typename V::value_type);
  }
  template<class T> bool Add(const std::shared_ptr<T> &owner,uint64_t bytes) {
    if(owner.use_count()==0)return false;
    std::shared_ptr<const void> key(owner);
    for(uint32_t i=0;i<count;++i)if(!nodes[i].owner.owner_before(key) && !key.owner_before(nodes[i].owner)) {
      if(nodes[i].bytes!=bytes)valid=false;
      return false;
    }
    if(count==nodes.size()){valid=false;return false;}
    nodes[count++]={std::move(key),bytes};return true;
  }
  static uint64_t GeometryBytes(const native_frontend::Geometry &g) {
    uint64_t bytes=Bytes(g.vertices);AddBytes(bytes,Bytes(g.indices));AddBytes(bytes,Bytes(g.surfaces));
    AddBytes(bytes,Bytes(g.skinInfluences));AddBytes(bytes,Bytes(g.completedDrawVertexBytes));return bytes;
  }
  static uint64_t ImageBytes(const native_frontend::Image &i) {
    uint64_t bytes=Bytes(i.rgba);AddBytes(bytes,Bytes(i.packed));AddBytes(bytes,Bytes(i.mips));
    // Conservatively include inline string capacity as well; this is logical
    // retained capacity, not a claim about physical heap allocation size.
    AddBytes(bytes,i.program.capacity());AddBytes(bytes,1);
    AddBytes(bytes,i.binaryName.capacity());AddBytes(bytes,1);
    AddBytes(bytes,i.resolvedBinaryPath.capacity());AddBytes(bytes,1);return bytes;
  }
  uint64_t Material(const native_frontend::Material &m) {
    uint64_t local=0;
    auto values=m.registers.FrozenWitness().lock();
    if(values)Add(values,sizeof(*values)+Bytes(*values));else local=uint64_t(m.registers.capacity())*sizeof(float);
    auto declaration=m.declaration.AllocationIdentity().lock();
    if(declaration.use_count()) {
      uint64_t bytes=sizeof(std::string);AddBytes(bytes,m.declaration.Value().capacity());AddBytes(bytes,1);Add(declaration,bytes);
    }
    return local;
  }
  void Image(const std::shared_ptr<const native_frontend::Image> &i) {if(i)Add(i,sizeof(*i)+ImageBytes(*i));}
  void Geometry(const std::shared_ptr<const native_frontend::GeometryRevision> &g) {
    if(g) {if(g->HasNativeValidation()){valid=false;return;}Add(g,sizeof(*g)+GeometryBytes(g->Data()));}
  }
  void Product(const std::shared_ptr<const native_frontend::Products> &p) {
    if(!p){valid=false;return;}
    // The ExactFrame producer's strict cohort never has these domains. Keep
    // explicit rejection here so future producer widening cannot miss charges.
    if(p->sourceRevision || p->skinPose){valid=false;return;}
    uint64_t bytes=sizeof(*p);AddBytes(bytes,GeometryBytes(p->geometry));AddBytes(bytes,ImageBytes(p->image));
    AddBytes(bytes,Bytes(p->surfaceMaterials));AddBytes(bytes,Bytes(p->opaqueSurfaces));AddBytes(bytes,Material(p->material));
    for(const auto &s:p->surfaceMaterials)AddBytes(bytes,Material(s.material));
    if(!Add(p,bytes))return;
    Geometry(p->geometryRevision);
    for(const auto &s:p->surfaceMaterials){if(s.sky){valid=false;return;}Image(s.image);}
    for(const auto &s:p->opaqueSurfaces){if(s.emission || s.emissionEnabled){valid=false;return;}Image(s.normal);Image(s.specular);Image(s.coverage);}
  }
  static uint64_t RootBytes(const OwnedNativeRoot &r) {
    return sizeof(r)+Bytes(r.snapshot.instances)+Bytes(r.products)+Bytes(r.lights);
  }
  void Root(const std::shared_ptr<const OwnedNativeRoot> &r) {
    if(!r || r->casingDiagnostic || r->emission.Enabled() || r->sky.Enabled() || !r->lights.empty() ||
        r->snapshot.requiredLightCount || r->currentEligibleLightCount) {valid=false;return;}
    if(!Add(r,RootBytes(*r)))return;
    for(const auto &p:r->products)Product(p);
    if(r->portalDomain)Add(r->portalDomain,sizeof(NativePortalDomain)+Bytes(r->portalDomain->seeds)+Bytes(r->portalDomain->depthByArea));
    Prepared(r->preparedStatic);Plan(r->preparedGpuInput);
    if(r->preparedLights)Add(r->preparedLights,sizeof(SphereLightTable)+Bytes(r->preparedLights->records)+
        Bytes(r->preparedLights->previousToCurrent)+Bytes(r->preparedLights->currentToPrevious));
    if(r->preparedEmission || r->preparedSky)valid=false;
  }
  void Prepared(const std::shared_ptr<const PreparedStaticWorld> &p) {
    if(!p)return;
    if(p->rgbaMaterials || p->RgbaMaterialReceipt()){valid=false;return;}
    // Hidden witness references must name exactly the public catalogue and
    // source nodes walked below before this graph can receive ledger credit.
    if(!p->CurrentUvWitnessBindingValid()){valid=false;return;}
    uint64_t bytes=sizeof(*p);
    AddBytes(bytes,p->CurrentUvWitnessBytes());
#define PRIVATE_COUNT(v) AddBytes(bytes,Bytes(p->v))
    PRIVATE_COUNT(skinSources);PRIVATE_COUNT(rigidBatches);PRIVATE_COUNT(sourceDraws);PRIVATE_COUNT(draws);
    PRIVATE_COUNT(raw);PRIVATE_COUNT(indices);PRIVATE_COUNT(responses);PRIVATE_COUNT(coverage);PRIVATE_COUNT(skyMaterialFlags);
    PRIVATE_COUNT(facts);PRIVATE_COUNT(policies);PRIVATE_COUNT(instances);PRIVATE_COUNT(geometries);PRIVATE_COUNT(routes);
    PRIVATE_COUNT(alpha);PRIVATE_COUNT(members);PRIVATE_COUNT(textures);
#undef PRIVATE_COUNT
    for(const auto &t:p->textures)AddBytes(bytes,Bytes(t.rgba32f));
    if(!Add(p,bytes))return;
    if(!p->skinSources.empty()){valid=false;return;}
    for(const auto &m:p->members)Product(m.certificate);
    for(const auto &t:p->textures)Image(t.source);
    Prepared(p->baseStorage);Prepared(p->catalogue);
    for(const auto &b:p->rigidBatches)if(b && Add(b,sizeof(*b)+Bytes(b->indices)))Prepared(b->packed);
    if(p->materialUvs) {
      auto &u=*p->materialUvs;
      if(Add(p->materialUvs,sizeof(u)+Bytes(u.members)+Bytes(u.draws)+Bytes(u.indices)))
        for(const auto &m:u.members)if(m.planes)Add(m.planes,sizeof(*m.planes)+Bytes(m.planes->primary)+Bytes(m.planes->normal));
    }
  }
  void Plan(const std::shared_ptr<StaticGpuPlan> &p) {
    if(!p)return;
    const auto spans=Bytes(p->spans);
    if(!Add(p,sizeof(*p)+spans))return;
    if(p->ownedPayloadBytes<spans || !p->arena){valid=false;return;}
    Add(p->arena,sizeof(*p->arena)+p->ownedPayloadBytes-spans);
    Prepared(p->prepared);
    for(const auto &s:p->spans){if(s.source)valid=false;Product(s.certificate);}
  }
  void Cache(const SourceOwner &s) {Prepared(s.prepared);Prepared(s.catalogue);Prepared(s.membership);Plan(s.plan);if(s.emission || s.sky)valid=false;}
  bool Reserve(PrivateOwnerLedger &ledger,PrivateOwnerLedger::Reservation &r) const {
    uint64_t bytes=0;uint32_t owners=0;
    for(uint32_t i=0;i<count;++i)if(!ledger.IsTracked(nodes[i].owner,nodes[i].bytes)) {
      AddBytes(bytes,nodes[i].bytes);++owners;
    }
    return valid && ledger.Reserve(bytes,owners,r);
  }
  bool Commit(PrivateOwnerLedger::Reservation &r) const {
    if(!valid)return false;
    for(uint32_t i=0;i<count;++i)if(!r.CommitOwner(nodes[i].owner,nodes[i].bytes))return false;
    return true;
  }
};
// This experimental admission bound is intentionally tied to the inspected
// MSVC STL. Its vector growth keeps old+new storage below 3*N elements; tree
// node sizes below include the sentinel. Allocator headers, shared control
// blocks and OS thread stacks are excluded from this logical-payload budget.
// A different STL must provide its own audited bound before enabling this path.
bool PrivateSourceBound(const OwnedNativeRoot &root,uint64_t &bound) {
  if(root.preparedStatic && (root.preparedStatic->rgbaMaterials || root.preparedStatic->RgbaMaterialReceipt()))return false;
#if defined(_MSVC_STL_VERSION) && _MSVC_STL_VERSION == 143 && defined(_MSVC_STL_UPDATE) && _MSVC_STL_UPDATE == 202503L
  uint64_t members=root.products.size(),vertices=0,indices=0,surfaces=0,rigidSurfaces=0,staticTriangles=0,rgba=0;
  uint64_t staticMembers=0;
  auto add=[](uint64_t &a,uint64_t b){PrivateGraph::AddBytes(a,b);};
  auto mul=[](uint64_t a,uint64_t b){if(b && a>UINT64_MAX/b)throw std::bad_alloc();return a*b;};
  for(const auto &p:root.products) {
    if(!p || p->skinPose || p->sourceRevision || p->completedEmptyStaticArea || p->material.sky)return false;
    const auto &g=p->GeometryData();
    if(g.skinJointCount || g.vertices.empty() || g.indices.empty() || g.indices.size()%3 || g.surfaces.empty() ||
        g.surfaces.size()!=p->surfaceMaterials.size())return false;
    add(vertices,g.vertices.size());add(indices,g.indices.size());add(surfaces,g.surfaces.size());
    if(p->nativeStaticArea){++staticMembers;add(staticTriangles,g.indices.size()/3);}else add(rigidSurfaces,g.surfaces.size());
    auto image=[&](const std::shared_ptr<const native_frontend::Image> &im){if(im)add(rgba,mul(im->rgba.size(),sizeof(float)));};
    for(const auto &m:p->surfaceMaterials){if(m.sky || m.material.sky)return false;image(m.image);}
    for(const auto &o:p->opaqueSurfaces) {
      if(o.emission || o.emissionEnabled)return false;
      image(o.normal);image(o.specular);image(o.coverage);
    }
  }
  if(staticMembers!=1 || members>16 || surfaces>256)return false;
  uint64_t roundedTriangles=staticTriangles;add(roundedTriangles,255);
  const uint64_t triangles=indices/3,draws=1+rigidSurfaces,geometries=roundedTriangles/256+rigidSurfaces,textures=mul(surfaces,4);
  uint64_t compact=mul(vertices,40);add(compact,96); // include optional normal UV and all alignment gaps
  uint64_t vectors=compact;
  add(vectors,mul(indices,4));add(vectors,mul(triangles,sizeof(gpu::TriangleFact)+sizeof(gpu::CandidatePolicy)));
  add(vectors,mul(members,sizeof(PreparedStaticMember)));
  add(vectors,mul(draws,sizeof(PreparedStaticDraw)+sizeof(gpu::SceneInstance)+sizeof(gpu::CandidateRoute)+sizeof(gpu::AlphaRoute)));
  add(vectors,mul(geometries,sizeof(gpu::SceneGeometry)));add(vectors,mul(surfaces,164));
  add(vectors,mul(textures,sizeof(PreparedStaticTexture)));add(vectors,rgba);
  // StaticGpuPlan and its separately owned SceneInput upload vectors.
  add(vectors,compact);add(vectors,mul(indices,4));
  add(vectors,mul(triangles,sizeof(gpu::TriangleFact)+sizeof(gpu::CandidatePolicy)+8));
  add(vectors,mul(vertices,12));add(vectors,mul(surfaces,164));add(vectors,mul(draws,sizeof(StaticGpuSpan)));
  add(vectors,mul(textures,sizeof(SceneInput::NativeTexture)));add(vectors,rgba);
  // A warm membership version plus its bounded indexing/resolution scratch.
  add(vectors,mul(members,sizeof(PreparedStaticMember)));
  add(vectors,mul(draws,sizeof(PreparedStaticDraw)+4+sizeof(gpu::SceneInstance)+sizeof(gpu::CandidateRoute)+sizeof(gpu::AlphaRoute)));
  add(vectors,mul(geometries,sizeof(gpu::SceneGeometry)));
  uint64_t currentUvSurfaces=0,currentRemapSurfaces=0;for(const auto &p:root.products){add(currentUvSurfaces,p->opaqueSurfaces.size());add(currentRemapSurfaces,p->surfaceMaterials.size());}
  add(vectors,PreparedStaticWorld::CurrentUvWitnessBound(members,currentUvSurfaces,currentRemapSurfaces));
  add(vectors,mul(members+2,2*sizeof(size_t)));add(vectors,mul(members,sizeof(size_t)+2));
  add(vectors,mul(draws,sizeof(size_t)));add(vectors,mul(surfaces,8));
  add(vectors,sizeof(InstanceSnapshot)+sizeof(std::shared_ptr<const native_frontend::Products>)+sizeof(PreparedStaticMember));
  // materialIndices owns two copied key vectors per material, and the current
  // response/coverage plus copied insertion key remain live during insertion.
  add(vectors,mul(surfaces,160));add(vectors,640);add(vectors,rgba);
  // Cold and warm UV owners can coexist; current primary and normal planes
  // each have two floats per vertex, with per-member and rigid draw/index rows.
  uint64_t uvVectors=mul(members,sizeof(PreparedStaticWorld::UvMember));
  add(uvVectors,mul(draws,sizeof(PreparedStaticWorld::UvDraw)));add(uvVectors,mul(indices,4));add(uvVectors,mul(vertices,16));
  add(vectors,mul(2,uvVectors));
  bound=mul(vectors,3);
  using TextureKey=std::tuple<uint64_t,uint64_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t>;
  using MaterialKey=std::pair<std::vector<uint32_t>,std::vector<uint32_t>>;
  using StableValue=std::tuple<SourceKey,uint32_t,native_frontend::MaterialDeclaration>;
  using TextureNode=std::_Tree_node<std::pair<const TextureKey,uint32_t>,void*>;
  using MaterialNode=std::_Tree_node<std::pair<const MaterialKey,uint32_t>,void*>;
  using StableNode=std::_Tree_node<std::pair<const uint32_t,StableValue>,void*>;
  using ChildNode=std::_Tree_node<std::pair<uint32_t,uint32_t>,void*>;
  using HandleNode=std::_Tree_node<std::tuple<uint64_t,uint32_t,uint64_t>,void*>;
  add(bound,mul(textures+1,sizeof(TextureNode)));add(bound,mul(surfaces+1,sizeof(MaterialNode)+2*sizeof(StableNode)));
  add(bound,mul(draws+1,sizeof(ChildNode)));add(bound,mul(members+1,sizeof(HandleNode)));
  add(bound,2*sizeof(PreparedStaticWorld)+sizeof(StaticGpuPlan)+sizeof(SceneInput)+sizeof(std::string)+768);
  add(bound,2*sizeof(PreparedStaticWorld::MaterialUvs));add(bound,mul(2*members,sizeof(PreparedStaticWorld::UvPlanes)));
  return true;
#else
  (void)root;(void)bound;return false;
#endif
}
// Fixed per-slot drafts. Workers read the exact native owner and write only
// their own result fields; the caller seals these fields after both joins.
// In particular there is no mutable OwnedNativeRoot or duplicate native vector.
struct PrivateWork {
  uint64_t frame=0;
  std::shared_ptr<const OwnedNativeRoot> input;
  SourceOwner *sources=nullptr;
  StaticPrepareLimits limits;
  uint32_t width=0,height=0;
  std::shared_ptr<const PreparedStaticWorld> preparedStatic;
  std::shared_ptr<StaticGpuPlan> plan;
  std::shared_ptr<const SphereLightTable> lights;
  PrivateWorkerTimings timings;
  uint64_t ownedPayloadBytes=0;
  AdmissionError sourceError,lightError;
  void ReleaseOwners() noexcept {
    input.reset();preparedStatic.reset();plan.reset();lights.reset();
  }
};
struct PrivateWorkerTimer {
  PrivateWork &work;Clock::time_point start;bool source;
  ~PrivateWorkerTimer() {
    if(source){work.timings.sourcePrepareUs=Micros(start);work.timings.sourceWorker=!idLib::IsMainThread();}
    else {work.timings.lightPrepareUs=Micros(start);work.timings.lightWorker=!idLib::IsMainThread();}
  }
};
void PrivateSourceWork(PrivateWork &w,SourceOwner &candidate) {
  PrivateWorkerTimer timer{w,Clock::now(),true};
  try {
    if(w.limits.rgbaMaterialVersions) {w.sourceError=JobError(w.input.get(),AdmissionCode::UnsupportedMaterial,"Private strict preparation does not support current RGBA tails");return;}
    const auto &old=*w.sources;
    const bool reuse=old.prepared && old.width==w.width && old.height==w.height &&
        StaticPreparationUvVariantMatches(*w.input,*old.prepared);
    if(reuse) {
      candidate.prepared=old.prepared;candidate.catalogue=old.prepared;candidate.plan=old.plan;
      candidate.membership=old.membership;
      if(!StaticPreparationMatches(*w.input,*candidate.membership)) {
        w.sourceError=PrepareStaticUvVariant(*w.input,old.membership,w.limits,candidate.membership);
        if(w.sourceError)return;
      }
    } else {
      w.sourceError=PrepareStaticWorld(*w.input,w.limits,candidate.prepared,true);
      if(w.sourceError)return;
      candidate.catalogue=candidate.membership=candidate.prepared;
      candidate.plan=std::make_shared<StaticGpuPlan>(*w.input,candidate.prepared,w.width,w.height,&w.limits);
    }
    candidate.width=w.width;candidate.height=w.height;
    w.preparedStatic=candidate.membership;w.plan=candidate.plan;
    w.timings.sourceReused=reuse;
    PrivateGraph::AddBytes(w.ownedPayloadBytes,candidate.membership->ownedPayloadBytes);
    PrivateGraph::AddBytes(w.ownedPayloadBytes,candidate.plan->ownedPayloadBytes);
  } catch(const AdmissionError &e){w.sourceError=e;}
  catch(...){w.sourceError=JobError(w.input.get(),AdmissionCode::AllocationExhausted,"Private source preparation failed");}
}
} // namespace

struct PrivateFramePreparation::State {
  struct Slot {
    PrivateWork work;
    std::shared_ptr<PrivatePreparedFrame> result;
    PrivateOwnerLedger::Reservation sourceReservation,lightReservation;
    uint64_t sequence=0,sourceWorkBound=0;
    PrivatePreparationFault fault=PrivatePreparationFault::None;
    bool active=false,sourceDone=false,lightDone=false;
  };
  std::shared_ptr<PrivateOwnerLedger> ledger;
  std::mutex mutex;
  std::condition_variable changed;
  std::thread sourceThread,lightThread;
  SourceOwner sources;
  std::array<Slot,2> slots;
  uint64_t sourceBytes=0,lastFrame=0,sequence=0;
  uint32_t ownerSlots=0;
  bool stopping=false,cancelled=false,poisoned=false,started=false;
  PrivatePreparationProfile profile;
  State(uint64_t limit,uint64_t reservation,uint32_t owners):ledger(std::make_shared<PrivateOwnerLedger>(limit)),
      sourceBytes(reservation),ownerSlots(owners) {}
  Slot *Next(bool source) {
    Slot *result=nullptr;
    for(auto &s:slots)if(s.active && !(source?s.sourceDone:s.lightDone) &&
        (!result || s.sequence<result->sequence))result=&s;
    return result;
  }
  void Run(bool source) noexcept {
    for(;;) {
      Slot *slot=nullptr;
      {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock,[&]{return stopping || Next(source)!=nullptr;});
        slot=Next(source);if(!slot){if(stopping)return;continue;}
      }
      auto &w=slot->work;
      uint64_t finalizedNewBytes=0,finalizedNewOwners=0;
      try {
        if(source) {
          SourceOwner candidate;
          if(slot->fault==PrivatePreparationFault::SourceFailure)
            w.sourceError=JobError(w.input.get(),AdmissionCode::AllocationExhausted,"Injected private source preparation failure");
          else PrivateSourceWork(w,candidate);
          PrivateGraph graph;graph.Cache(candidate);graph.Prepared(w.preparedStatic);graph.Plan(w.plan);
          const auto beforeBytes=slot->sourceReservation.RemainingBytes();
          const auto beforeOwners=slot->sourceReservation.RemainingOwnerSlots();
          const bool committed=graph.Commit(slot->sourceReservation);
          finalizedNewBytes=beforeBytes-slot->sourceReservation.RemainingBytes();
          finalizedNewOwners=beforeOwners-slot->sourceReservation.RemainingOwnerSlots();
          if(!committed || finalizedNewBytes>slot->sourceWorkBound) {
            w.sourceError=JobError(w.input.get(),AdmissionCode::CapacityExceeded,"Private source ownership graph exceeds reserved capacity");
            std::lock_guard<std::mutex> lock(mutex);poisoned=true;
          } else {
            if(!w.sourceError) {
              sources.prepared=std::move(candidate.prepared);sources.catalogue=std::move(candidate.catalogue);
              sources.membership=std::move(candidate.membership);sources.plan=std::move(candidate.plan);
              sources.width=candidate.width;sources.height=candidate.height;
            }
            slot->sourceReservation.Reset();
          }
        } else {
          PrivateWorkerTimer timer{w,Clock::now(),false};
          if(slot->fault==PrivatePreparationFault::LightFailure)
            w.lightError=JobError(w.input.get(),AdmissionCode::AllocationExhausted,"Injected private light preparation failure");
          else {
            // Admission proves the complete light set is empty. This is the
            // exact empty PackSphereLights result, without allocating that
            // routine's unused map/set sentinels or recharging captured input
            // against this independent empty-output reservation.
            w.lights=std::make_shared<SphereLightTable>();
          }
          if(w.lights && !slot->lightReservation.CommitOwner(w.lights,sizeof(SphereLightTable))) {
            w.lightError=JobError(w.input.get(),AdmissionCode::CapacityExceeded,"Private light ownership exceeds reserved capacity");
            std::lock_guard<std::mutex> lock(mutex);poisoned=true;
          } else slot->lightReservation.Reset();
        }
      } catch(...) {
        if(source)w.sourceError=JobError(w.input.get(),AdmissionCode::AllocationExhausted,"Private source owner failed before sealing");
        else w.lightError=JobError(w.input.get(),AdmissionCode::AllocationExhausted,"Private light owner failed before sealing");
        std::lock_guard<std::mutex> lock(mutex);poisoned=true;
      }
      {
        std::lock_guard<std::mutex> lock(mutex);
        if(source) {
          slot->sourceDone=true;profile.sourceUs+=w.timings.sourcePrepareUs;
          profile.maxFinalizedNewOwnerBytes=std::max(profile.maxFinalizedNewOwnerBytes,finalizedNewBytes);
          profile.maxFinalizedNewOwners=std::max(profile.maxFinalizedNewOwners,finalizedNewOwners);
          if(w.timings.sourceReused)++profile.sourceCacheHits;else ++profile.sourceCacheMisses;
        } else {slot->lightDone=true;profile.lightUs+=w.timings.lightPrepareUs;}
      }
      changed.notify_all();
    }
  }
};

PrivateFramePreparation::PrivateFramePreparation(uint64_t limit,uint64_t sourceBytes,uint32_t owners) {
  // Fixed State/ledger metadata is checked before allocating either object.
  if(limit<sizeof(State)+PrivateOwnerLedger::MetadataBytes() || !sourceBytes || !owners || owners>PrivateOwnerLedger::MaxOwners)return;
  state_=std::make_unique<State>(limit-sizeof(State),sourceBytes,owners);
  try {
    state_->sourceThread=std::thread([s=state_.get()]{s->Run(true);});
    state_->lightThread=std::thread([s=state_.get()]{s->Run(false);});
    state_->started=true;
  } catch(...) {
    {std::lock_guard<std::mutex> lock(state_->mutex);state_->stopping=true;}
    state_->changed.notify_all();
    if(state_->sourceThread.joinable())state_->sourceThread.join();
    if(state_->lightThread.joinable())state_->lightThread.join();
    state_->cancelled=true;
  }
}
PrivateFramePreparation::~PrivateFramePreparation(){Cancel();}
bool PrivateFramePreparation::Ready() const noexcept {return state_ && state_->started && !state_->cancelled;}
bool PrivateFramePreparation::SameExactInput(const NativeCohortShadow::ExactFrame &token,
    const PrivatePreparedFrame &frame) noexcept {
  return token.root_ && frame.nativeRoot_ && token.root_.get()==frame.nativeRoot_.get() &&
      !token.root_.owner_before(frame.nativeRoot_) && !frame.nativeRoot_.owner_before(token.root_);
}

PrivateQueueResult PrivateFramePreparation::Queue(uint64_t frame,const NativeCohortShadow::ExactFrame &token,
    StaticPrepareLimits limits,uint32_t width,uint32_t height,uint32_t gpuSlots,PrivatePreparationFault fault) {
  (void)gpuSlots; // Kept for matched caller configuration; this strict route has no MD5 arena.
  auto fail=[&](AdmissionCode code,const char *why){return PrivateQueueResult{JobError(token.root_.get(),code,why),PrivateDispatch::NeverAccepted};};
  if(!state_)return fail(AdmissionCode::CapacityUnconfigured,"Private worker metadata capacity is not configured");
  auto &s=*state_;std::lock_guard<std::mutex> lock(s.mutex);
  if(!s.started || s.stopping || s.cancelled || s.poisoned)return fail(AdmissionCode::SourceRevisionUnready,"Private worker requires joined teardown after shutdown or ownership failure");
  if(!token.root_ || !frame || frame!=token.frame_ || !token.camera_.valid || !(token.stamp_==token.root_->snapshot.stamp))
    return fail(AdmissionCode::StaleCurrentRoot,"Private queue requires the exact native historical frame");
  auto &slot=s.slots[frame%2];
  if(slot.active || frame<=s.lastFrame || s.sequence==UINT64_MAX)return fail(AdmissionCode::CapacityExhausted,"Private exact frame slot is occupied or sequence is not increasing");
  if(fault==PrivatePreparationFault::RejectBeforeAccept){++s.profile.rejected;return fail(AdmissionCode::AllocationExhausted,"Injected never-accepted private dispatch");}
  try {
    uint64_t bound=0;
    if(!PrivateSourceBound(*token.root_,bound))return fail(AdmissionCode::UnsupportedEntity,"Private source budget supports only the pinned-STL constant rigid cohort");
    s.profile.lastSourceWorkBound=bound;s.profile.maxSourceWorkBound=std::max(s.profile.maxSourceWorkBound,bound);
    if(bound>s.sourceBytes)return fail(AdmissionCode::CapacityExceeded,"Private source scratch/output bound exceeds its prospective reservation");
    PrivateGraph input;input.Root(token.root_);
    if(!input.valid || token.root_->preparedStatic || token.root_->preparedGpuInput || token.root_->preparedLights)
      return fail(AdmissionCode::UnsupportedEntity,"Private worker accepts only the unprepared strict native cohort");
    PrivateOwnerLedger::Reservation imported,envelopes;
    if(!input.Reserve(*s.ledger,imported))return fail(AdmissionCode::CapacityExceeded,"Private input graph cannot be admitted into bounded ownership");
    if(!s.ledger->Reserve(sizeof(PrivatePreparedFrame),1,envelopes) ||
       !s.ledger->Reserve(s.sourceBytes,s.ownerSlots,slot.sourceReservation) ||
       !s.ledger->Reserve(sizeof(SphereLightTable),1,slot.lightReservation)) {
      slot.sourceReservation.Reset();slot.lightReservation.Reset();
      return fail(AdmissionCode::CapacityExceeded,"Private frame/source/light prospective ownership exceeds bounded capacity");
    }
    auto result=std::shared_ptr<PrivatePreparedFrame>(new PrivatePreparedFrame());
    ++s.profile.preparationEnvelopeAllocations;s.profile.preparationEnvelopeBytes+=sizeof(PrivatePreparedFrame);
    result->ledger_=s.ledger;result->frame_=frame;result->nativeRoot_=token.root_;result->camera_=token.camera_;
    if(!input.Commit(imported) || !envelopes.CommitOwner(result,sizeof(*result))) {
      result.reset();slot.sourceReservation.Reset();slot.lightReservation.Reset();
      return fail(AdmissionCode::CapacityExceeded,"Private result envelope exceeded its preallocation reservation");
    }
    auto &w=slot.work;w.frame=frame;w.input=token.root_;w.sources=&s.sources;
    w.limits=limits;w.width=width;w.height=height;w.ownedPayloadBytes=token.root_->ownedPayloadBytes;
    w.timings={};w.sourceError={};w.lightError={};
    slot.result=std::move(result);slot.sequence=++s.sequence;slot.sourceWorkBound=bound;slot.fault=fault;slot.sourceDone=slot.lightDone=false;
    slot.active=true;s.lastFrame=frame;++s.profile.accepted;
    s.changed.notify_all();
    if(fault==PrivatePreparationFault::AcceptedUncertain) {
      ++s.profile.uncertain;
      return {JobError(token.root_.get(),AdmissionCode::SourceRevisionUnready,"Injected uncertain private dispatch; accepted work remains owned until drain"),PrivateDispatch::Uncertain};
    }
    return {{},PrivateDispatch::Accepted};
  } catch(...) {
    slot.work.ReleaseOwners();slot.result.reset();
    slot.sourceReservation.Reset();slot.lightReservation.Reset();++s.profile.rejected;
    return fail(AdmissionCode::AllocationExhausted,"Private queue allocation failed before atomic acceptance");
  }
}
AdmissionError PrivateFramePreparation::Take(uint64_t frame,bool cold,std::shared_ptr<const PrivatePreparedFrame> &out) {
  out.reset();if(!state_)return JobError(nullptr,AdmissionCode::StaleCurrentRoot,"Private worker is unavailable");
  auto &s=*state_;std::unique_lock<std::mutex> lock(s.mutex);auto &slot=s.slots[frame%2];
  if(s.cancelled || !slot.active || slot.work.frame!=frame)return JobError(nullptr,AdmissionCode::StaleCurrentRoot,"Exact private prepared frame is missing");
  const auto started=cold?Clock::now():Clock::time_point{};
  if(cold)s.changed.wait(lock,[&]{return slot.sourceDone && slot.lightDone;});
  else if(!slot.sourceDone || !slot.lightDone)return JobError(slot.work.input.get(),AdmissionCode::SourceRevisionUnready,FramePreparation::NotReadyReason);
  auto &w=slot.work;auto error=w.sourceError?w.sourceError:w.lightError;
  if(s.poisoned)error=JobError(w.input.get(),AdmissionCode::CapacityExceeded,"Private ownership failure requires joined teardown");
  if(slot.fault==PrivatePreparationFault::AcceptedUncertain)error=JobError(w.input.get(),AdmissionCode::SourceRevisionUnready,"Uncertain private dispatch is drain-only and cannot publish a frame");
  if(!error && (!w.preparedStatic || !w.plan || !w.lights))
    error=JobError(w.input.get(),AdmissionCode::IncompleteScene,"Private preparation did not complete every required domain");
  if(!error){
    w.timings.coldJoinUs=cold?Micros(started):0;
    slot.result->preparedStatic_=std::move(w.preparedStatic);slot.result->plan_=std::move(w.plan);
    slot.result->lights_=std::move(w.lights);slot.result->workerTimings_=w.timings;
    slot.result->ownedPayloadBytes_=w.ownedPayloadBytes;
    out=std::move(slot.result);++s.profile.completed;
  }
  else ++s.profile.rejected;
  // Failed ownership commit is cancel-only: retain its reservation and graph
  // until the actual joined teardown, including any surviving cache owners.
  if(!s.poisoned){w.ReleaseOwners();slot.result.reset();slot.sourceReservation.Reset();slot.lightReservation.Reset();slot.active=false;}
  return error;
}
void PrivateFramePreparation::Cancel() {
  if(!state_)return;auto &s=*state_;
  {std::lock_guard<std::mutex> lock(s.mutex);if(s.cancelled)return;s.stopping=true;}
  s.changed.notify_all();
  if(s.sourceThread.joinable())s.sourceThread.join();
  if(s.lightThread.joinable())s.lightThread.join();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.sources.prepared.reset();s.sources.catalogue.reset();s.sources.membership.reset();s.sources.plan.reset();s.sources.emission.reset();s.sources.sky.reset();
  for(auto &slot:s.slots){slot.work.ReleaseOwners();slot.result.reset();slot.sourceReservation.Reset();slot.lightReservation.Reset();slot.active=false;}
  s.cancelled=true;s.ledger->Inspect();
}
PrivateOwnerLedger::Snapshot PrivateFramePreparation::LedgerSnapshot() const noexcept {
  if(!state_)return {};auto snapshot=state_->ledger->Inspect();
  if(snapshot.configured){snapshot.capacityBytes+=sizeof(State);snapshot.metadataBytes+=sizeof(State);snapshot.totalBytes+=sizeof(State);snapshot.peakBytes+=sizeof(State);}
  return snapshot;
}
PrivatePreparationProfile PrivateFramePreparation::Profile() const {
  if(!state_)return {};std::lock_guard<std::mutex> lock(state_->mutex);return state_->profile;
}
