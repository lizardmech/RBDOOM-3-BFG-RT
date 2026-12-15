// SPDX-License-Identifier: GPL-3.0-or-later
#include "CasingDiagnostic.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
namespace renderer_clean::casing_diag {
namespace {
struct Case {bool live=false,rest=false;int spawn=0,render=-1,type=-1;};
struct Type {char weapon[96]{},definition[96]{},requested[160]{},loaded[160]{};float fuse=0,effective=0;uint64_t spawned=0,removed=0;};
struct Bucket {
  uint64_t brassOnCalls=0,brassOffCalls=0,gameCalls=0,gameNs=0,physicsNs=0,casingPhysicsNs=0,physicsCalls=0,casingPhysicsCalls=0,spawnNs=0,
    roots=0,liveSum=0,restSum=0,selectedSum=0,uniqueSourceSum=0,sourceUploads=0,skinUploads=0,
    newSources=0,sourceBuilds=0,skinBuilds=0,skinUpdates=0,tlasSum=0,activeTlasSum=0,
    caseInstances=0,caseUniqueBlas=0,caseUvMembers=0,caseUvVertices=0,caseUniquePlanes=0,
    uvCpu=0,uvUpload=0,uvCopy=0,descriptors=0,descriptorReuse=0;
  std::array<uint64_t,16> cpu{};
  uint64_t materialAllocations=0,materialEvaluations=0,materialBytes=0,registeredSources=0,loadedImages=0;
};
struct PhaseData {
  char label[32]{},weapon[96]{};uint64_t epoch=0,shots=0,projectilesRequested=0,brassSpawned=0;
  int firstShot=-1,lastShot=-1;bool camera=false;float origin[3]{},axes[9]{},fov[2]{};
  double maxCameraDistance=0,maxAxisDelta=0,maxFovDelta=0;std::array<Bucket,5> buckets{};
  std::array<SourceKey,64> keys{};unsigned keyCount=0;
  uint32_t peakLive=0,peakResting=0;uint64_t profiledRoots=0,incompleteRoots=0,lastRoot=0,lastSerial=0;
};
struct State {
  bool requested=false,serial=true,mapActive=false,fromMapStart=false,brass=false;
  uint64_t epoch=0,phase=0,gameSequence=0,dropped=0,unmatchedLifecycle=0,late=0;
  int frame=0,time=0;uint32_t live=0,resting=0,typeCount=0,phaseCount=0;
  uint64_t gamePhysicsNs=0,gameCasePhysicsNs=0,gamePhysicsCalls=0,gameCasePhysicsCalls=0,spawnNs=0;
  char map[160]{};std::array<Case,EntityCapacity> cases{};std::array<Type,32> types{};
  std::array<PhaseData,PhaseCapacity> phases{};
};
State state;std::atomic<bool> active{false};
// Changes only on initial render registration/removal, not every root/member.
std::map<uint32_t,unsigned> renderEntities;
template<size_t N> void Text(char (&out)[N],const char *s){if(!s)s="";const auto n=std::strlen(s);const auto copied=std::min(n,N-1);std::memcpy(out,s,copied);out[copied]=0;if(n>=N)++state.dropped;}
PhaseData *Current(){return state.phase && state.phase<=state.phaseCount?&state.phases[state.phase-1]:nullptr;}
Case *Find(int e,int spawn){return e>=0 && unsigned(e)<EntityCapacity && state.cases[e].live && state.cases[e].spawn==spawn?&state.cases[e]:nullptr;}
int Window(int time){auto *p=Current();if(!p)return 0;
  const bool allResting=state.live && state.resting==state.live;
  if(p->firstShot<0)return allResting?4:0;if(time-p->firstShot<=250)return 1;
  if(time-p->lastShot<=250)return 2;return allResting?4:3;}
void Quoted(std::ostream &o,const char *s){o<<'"';for(const unsigned char *p=reinterpret_cast<const unsigned char*>(s);*p;++p){
  if(*p=='"' || *p=='\\')o<<'\\'<<char(*p);else if(*p<32)o<<"\\u00"<<std::hex<<std::setw(2)<<std::setfill('0')<<int(*p)<<std::dec;else o<<char(*p);}o<<'"';}
void Number(std::ostream &o,float f){if(std::isfinite(f))o<<f;else o<<"null";}
}
bool Active() noexcept{return active.load(std::memory_order_relaxed);}
void Incomplete() noexcept{if(Active())++state.dropped;}
void Configure(bool requested,bool serial) noexcept {
  state.requested=requested;state.serial=serial;
  if(!requested || !serial){active.store(false,std::memory_order_relaxed);return;}
  if(!Active()){state.fromMapStart=false;state.cases={};state.live=state.resting=0;renderEntities.clear();active.store(true,std::memory_order_relaxed);}
}
bool Phase(const char *label) noexcept {
  if(!Active() || !label)return false;
  if(std::strcmp(label,"idle") && std::strcmp(label,"plasma") && std::strcmp(label,"machinegun") &&
     std::strcmp(label,"brassoff") && std::strcmp(label,"rest") && std::strcmp(label,"startup"))return false;
  if(state.phaseCount==PhaseCapacity){++state.dropped;return false;}
  auto &p=state.phases[state.phaseCount++];p={};p.epoch=state.epoch;
  p.peakLive=state.live;p.peakResting=state.resting;
  Text(p.label,label);state.phase=state.phaseCount;return true;
}
void BeginMap(const char *map,int frame,int time,bool brass) noexcept {
  if(!Active())return;
  if(state.epoch==UINT64_MAX){++state.dropped;active.store(false,std::memory_order_relaxed);return;}
  ++state.epoch;state.mapActive=state.fromMapStart=true;state.live=state.resting=0;
  state.cases={};renderEntities.clear();state.phase=0;state.frame=frame;state.time=time;state.brass=brass;Text(state.map,map);Phase("startup");
}
void EndMap() noexcept {if(Active()){state.mapActive=false;renderEntities.clear();state.cases={};state.live=state.resting=0;}}
void Shot(const char *weapon,int frame,int time,int requested) noexcept {
  if(!Active() || !state.mapActive)return;if(!Current())Phase("startup");auto *p=Current();if(!p)return;
  state.frame=frame;state.time=time;Text(p->weapon,weapon);++p->shots;p->projectilesRequested+=uint64_t(std::max(requested,0));
  if(p->firstShot<0)p->firstShot=time;p->lastShot=time;
}
void Brass(int e,int spawn,const char *weapon,const char *definition,const char *requested,const char *loaded,float fuse,int frame,int time) noexcept {
  if(!Active() || !state.mapActive)return;if(e<0 || unsigned(e)>=EntityCapacity){++state.dropped;return;}
  auto &c=state.cases[e];if(c.live){++state.unmatchedLifecycle;Remove(e,c.spawn);}
  unsigned type=0;for(;type<state.typeCount;++type){const auto &t=state.types[type];if(!std::strcmp(t.weapon,weapon) && !std::strcmp(t.definition,definition) && !std::strcmp(t.requested,requested) && !std::strcmp(t.loaded,loaded) && t.fuse==fuse)break;}
  if(type==state.typeCount){if(type==state.types.size()){++state.dropped;return;}auto &t=state.types[state.typeCount++];Text(t.weapon,weapon);Text(t.definition,definition);Text(t.requested,requested);Text(t.loaded,loaded);t.fuse=t.effective=fuse;}
  c={true,false,spawn,-1,int(type)};++state.live;++state.types[type].spawned;state.frame=frame;state.time=time;
  if(auto *p=Current()){++p->brassSpawned;p->peakLive=std::max(p->peakLive,state.live);}
}
void Launched(int e,int spawn,float fuse) noexcept {if(Active())if(auto *c=Find(e,spawn))state.types[c->type].effective=fuse;}
void Update(int e,int spawn,int render,bool rest) noexcept {if(Active())if(auto *c=Find(e,spawn)){
  if(c->rest!=rest){if(rest)++state.resting;else --state.resting;}c->rest=rest;
  if(c->render!=render){if(c->render>=0)renderEntities.erase(uint32_t(c->render));c->render=render;
    if(render>=0)try{auto inserted=renderEntities.emplace(uint32_t(render),unsigned(e));if(!inserted.second)++state.dropped;}catch(...){++state.dropped;}}
  if(auto *p=Current())p->peakResting=std::max(p->peakResting,state.resting);
}}
void Remove(int e,int spawn) noexcept {if(Active())if(auto *c=Find(e,spawn)){if(c->render>=0)renderEntities.erase(uint32_t(c->render));--state.live;if(c->rest)--state.resting;++state.types[c->type].removed;*c={};}}
void Unpresent(int e,int spawn) noexcept {if(Active())if(auto *c=Find(e,spawn)){
  if(c->render>=0)renderEntities.erase(uint32_t(c->render));c->render=-1;
}}
void GameBegin() noexcept {if(Active())state.gamePhysicsNs=state.gameCasePhysicsNs=state.gamePhysicsCalls=state.gameCasePhysicsCalls=state.spawnNs=0;}
void GameEnd(int frame,int time,bool brass,uint64_t ns) noexcept {
  if(!Active() || !state.mapActive)return;state.frame=frame;state.time=time;state.brass=brass;++state.gameSequence;
  if(auto *p=Current()){auto &b=p->buckets[Window(time)];++b.gameCalls;if(brass)++b.brassOnCalls;else ++b.brassOffCalls;b.gameNs+=ns;b.physicsNs+=state.gamePhysicsNs;b.casingPhysicsNs+=state.gameCasePhysicsNs;
    b.physicsCalls+=state.gamePhysicsCalls;b.casingPhysicsCalls+=state.gameCasePhysicsCalls;b.spawnNs+=state.spawnNs;}
}
void AddTime(TimerKind kind,int e,int spawn,uint64_t ns) noexcept {
  if(!Active())return;if(kind==TimerKind::Physics){state.gamePhysicsNs+=ns;++state.gamePhysicsCalls;if(Find(e,spawn)){state.gameCasePhysicsNs+=ns;++state.gameCasePhysicsCalls;}}
  else if(kind==TimerKind::BrassSpawn)state.spawnNs+=ns;
}
bool Snapshot::Contains(InstanceHandle h)const{
  auto i=std::lower_bound(members.begin(),members.end(),h.slot,[](const auto &x,uint32_t slot){return x.slot<slot;});
  return i!=members.end() && *i==h;
}
std::shared_ptr<Snapshot> Capture(RootStamp root) noexcept {
  if(!Active() || !state.mapActive || !Current())return {};
  try{auto s=std::make_shared<Snapshot>();s->epoch=state.epoch;s->phase=state.phase;s->root=root;s->gameSequence=state.gameSequence;
    s->gameFrame=state.frame;s->gameTime=state.time;s->window=Window(state.time);s->live=state.live;s->resting=state.resting;s->brassEnabled=state.brass;s->fromMapStart=state.fromMapStart;s->complete=state.dropped==0;return s;
  }catch(...){++state.dropped;return {};}
}
void Member(Snapshot &s,InstanceHandle h,SourceKey key) noexcept {
  if(!Active())return;
  const auto found=renderEntities.find(h.slot);if(found==renderEntities.end())return;
  ++s.selected;if(s.members.size()==MemberCapacity){s.complete=false;++state.dropped;return;}
  try{auto where=std::lower_bound(s.members.begin(),s.members.end(),h.slot,[](const auto &x,uint32_t slot){return x.slot<slot;});
    s.members.insert(where,h);if(std::none_of(s.sources.begin(),s.sources.end(),[&](const auto &x){return x==key;}))s.sources.push_back(key);}
  catch(...){s.complete=false;++state.dropped;}
}
void Submitted(const Snapshot &s,const GpuSample &g) noexcept {
  if(!Active())return;if(s.epoch!=state.epoch || !s.phase || s.phase>state.phaseCount){++state.late;return;}
  auto &p=state.phases[s.phase-1];auto &b=p.buckets[unsigned(s.window)];++b.roots;b.liveSum+=s.live;b.restSum+=s.resting;b.selectedSum+=s.selected;b.uniqueSourceSum+=s.sources.size();
  p.profiledRoots+=g.bridgeProfile;p.lastRoot=s.root.root;p.lastSerial=g.serial;
  p.incompleteRoots+=!s.complete || !g.complete;
  for(const auto &key:s.sources)if(std::none_of(p.keys.begin(),p.keys.begin()+p.keyCount,[&](const auto &x){return x==key;})){
    if(p.keyCount<p.keys.size())p.keys[p.keyCount++]=key;else ++state.dropped;}
  for(size_t i=0;i<b.cpu.size();++i)b.cpu[i]+=g.phases[i];
  b.materialAllocations+=g.materialAllocations;b.materialEvaluations+=g.materialEvaluations;b.materialBytes+=g.materialBytes;
  b.registeredSources+=g.registeredSources;b.loadedImages+=g.loadedImages;
  b.sourceUploads+=g.geometryUpload;b.skinUploads+=g.skinSourceUpload;b.newSources+=g.newSources;b.sourceBuilds+=g.sourceBlasBuilds;b.skinBuilds+=g.skinBlasBuilds;b.skinUpdates+=g.skinBlasUpdates;
  b.tlasSum+=g.tlasInstances;b.activeTlasSum+=g.activeTlasInstances;b.caseInstances+=g.casingInstances;b.caseUniqueBlas+=g.casingUniqueBlas;
  b.caseUvMembers+=g.casingUvMembers;b.caseUvVertices+=g.casingUvVertices;b.caseUniquePlanes+=g.casingUniqueUvPlanes;
  b.uvCpu+=g.UVcpu;b.uvUpload+=g.UVupload;b.uvCopy+=g.UVcopy;b.descriptors+=g.descriptorSets;b.descriptorReuse+=g.descriptorReuse;
  if(!p.camera){p.camera=true;std::copy(g.origin,g.origin+3,p.origin);std::copy(g.axes,g.axes+9,p.axes);std::copy(g.fov,g.fov+2,p.fov);}
  double d=0;for(unsigned i=0;i<3;++i)d+=double(g.origin[i]-p.origin[i])*(g.origin[i]-p.origin[i]);p.maxCameraDistance=std::max(p.maxCameraDistance,std::sqrt(d));
  for(unsigned i=0;i<9;++i)p.maxAxisDelta=std::max(p.maxAxisDelta,double(std::abs(g.axes[i]-p.axes[i])));
  for(unsigned i=0;i<2;++i)p.maxFovDelta=std::max(p.maxFovDelta,double(std::abs(g.fov[i]-p.fov[i])));
}
std::string Report() {
  std::ostringstream o;o.imbue(std::locale::classic());o<<std::setprecision(9);
  o<<"{\"diagnostic\":\"clean_casings\",\"active\":"<<Active()<<",\"map_active\":"<<state.mapActive<<",\"serial\":"<<state.serial<<",\"from_map_start\":"<<state.fromMapStart<<",\"map\":";Quoted(o,state.map);
  o<<",\"live\":"<<state.live<<",\"resting\":"<<state.resting<<",\"g_showBrass\":"<<state.brass<<",\"dropped_or_truncated\":"<<state.dropped<<",\"unmatched_lifecycle\":"<<state.unmatchedLifecycle<<",\"late_epoch_roots\":"<<state.late<<",\"CPU_phase_names\":[\"capture\",\"source_worker\",\"record\",\"publication\",\"asset_binding\",\"admission_validation\",\"admission_copy\",\"submission\",\"UV_worker\",\"record_setup\",\"skin\",\"TLAS_hot\",\"source_registration\",\"native_resolve\",\"native_preflight\",\"declaration_selection\"],\"types\":[";
  for(unsigned i=0;i<state.typeCount;++i){if(i)o<<',';const auto &t=state.types[i];o<<"{\"weapon\":";Quoted(o,t.weapon);o<<",\"definition\":";Quoted(o,t.definition);o<<",\"requested_model\":";Quoted(o,t.requested);o<<",\"loaded_model\":";Quoted(o,t.loaded);o<<",\"loaded_fuse\":";Number(o,t.fuse);o<<",\"launch_fuse\":";Number(o,t.effective);o<<",\"spawned\":"<<t.spawned<<",\"removed\":"<<t.removed<<'}';}
  o<<"],\"phases\":[";
  const char *windows[]={"pre_shot","first_250ms","sustained_250ms","cooldown","resting_after_250ms"};
  for(unsigned i=0;i<state.phaseCount;++i){if(i)o<<',';const auto &p=state.phases[i];o<<"{\"label\":";Quoted(o,p.label);o<<",\"weapon\":";Quoted(o,p.weapon);
    o<<",\"epoch\":"<<p.epoch<<",\"launch_events\":"<<p.shots<<",\"projectiles_requested\":"<<p.projectilesRequested<<",\"brass_spawned\":"<<p.brassSpawned<<",\"peak_live\":"<<p.peakLive<<",\"peak_resting\":"<<p.peakResting<<",\"profiled_roots\":"<<p.profiledRoots<<",\"incomplete_roots\":"<<p.incompleteRoots<<",\"last_root\":"<<p.lastRoot<<",\"last_serial\":"<<p.lastSerial<<",\"source_keys\":[";
    for(unsigned k=0;k<p.keyCount;++k){if(k)o<<',';const auto &v=p.keys[k];o<<'['<<v.asset<<','<<v.reload<<','<<v.topology<<']';}
    o<<"],\"camera_origin\":[";
    for(unsigned k=0;k<3;++k){if(k)o<<',';Number(o,p.origin[k]);}o<<"],\"camera_axes\":[";for(unsigned k=0;k<9;++k){if(k)o<<',';Number(o,p.axes[k]);}
    o<<"],\"fov\":[";Number(o,p.fov[0]);o<<',';Number(o,p.fov[1]);o<<"],\"max_camera_distance\":"<<p.maxCameraDistance<<",\"max_axis_delta\":"<<p.maxAxisDelta<<",\"max_fov_delta\":"<<p.maxFovDelta<<",\"windows\":[";
    for(unsigned j=0;j<5;++j){if(j)o<<',';const auto &b=p.buckets[j];o<<"{\"name\":";Quoted(o,windows[j]);
      o<<",\"game_calls\":"<<b.gameCalls<<",\"brass_on_calls\":"<<b.brassOnCalls<<",\"brass_off_calls\":"<<b.brassOffCalls<<",\"game_ns\":"<<b.gameNs<<",\"physics_ns\":"<<b.physicsNs<<",\"casing_physics_ns\":"<<b.casingPhysicsNs<<",\"physics_calls\":"<<b.physicsCalls<<",\"casing_physics_calls\":"<<b.casingPhysicsCalls<<",\"brass_spawn_ns\":"<<b.spawnNs<<",\"submitted_roots\":"<<b.roots;
      o<<",\"live_sum\":"<<b.liveSum<<",\"rest_sum\":"<<b.restSum<<",\"selected_sum\":"<<b.selectedSum<<",\"unique_source_sum\":"<<b.uniqueSourceSum<<",\"CPU_phase_us_sums\":[";
      for(unsigned k=0;k<b.cpu.size();++k){if(k)o<<',';o<<b.cpu[k];}o<<"],\"geometry_upload_bytes\":"<<b.sourceUploads<<",\"skin_source_upload_bytes\":"<<b.skinUploads<<",\"new_source_batches\":"<<b.newSources<<",\"source_BLAS_builds\":"<<b.sourceBuilds<<",\"skin_BLAS_builds\":"<<b.skinBuilds<<",\"skin_BLAS_updates\":"<<b.skinUpdates;
      o<<",\"TLAS_instances_sum\":"<<b.tlasSum<<",\"active_TLAS_instances_sum\":"<<b.activeTlasSum<<",\"casing_instances_sum\":"<<b.caseInstances<<",\"casing_unique_BLAS_sum\":"<<b.caseUniqueBlas<<",\"casing_UV_members_sum\":"<<b.caseUvMembers<<",\"casing_UV_vertices_sum\":"<<b.caseUvVertices<<",\"casing_unique_UV_planes_sum\":"<<b.caseUniquePlanes;
      o<<",\"UV_CPU_bytes\":"<<b.uvCpu<<",\"UV_upload_bytes\":"<<b.uvUpload<<",\"UV_GPU_copy_bytes\":"<<b.uvCopy<<",\"descriptor_sets_created\":"<<b.descriptors<<",\"descriptor_versions_reused\":"<<b.descriptorReuse;
      o<<",\"material_payload_allocations\":"<<b.materialAllocations<<",\"material_evaluations\":"<<b.materialEvaluations<<",\"material_payload_bytes\":"<<b.materialBytes<<",\"registered_sources\":"<<b.registeredSources<<",\"loaded_source_images\":"<<b.loadedImages<<'}';}
    o<<"]}";
  }o<<"],\"limits\":[\"Passive diagnostic: no gameplay/fuse/selection changes\",\"Requires com_smp=0 and fresh-map activation for complete weapon-brass provenance\",\"Game/physics and bridge CPU timings overlap and use different sample counts; not additive\",\"GPU counts are command/publication metadata, no new timing queries or readback\"]}\n";return o.str();
}
}
