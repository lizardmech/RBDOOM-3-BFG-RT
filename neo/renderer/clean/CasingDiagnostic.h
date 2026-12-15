// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Passive, bounded diagnostics. Native/game and GPU owners must be joined
// (com_smp=0). No loading, gameplay mutation, GPU work or per-frame logging.
#include "SceneState.h"
#include <array>
#include <chrono>
#include <memory>
#include <string>
#include <vector>
namespace renderer_clean::casing_diag {
constexpr unsigned EntityCapacity=4096,MemberCapacity=1024,PhaseCapacity=16;
enum class TimerKind { Game,Physics,BrassSpawn };
struct Snapshot {
  uint64_t epoch=0,phase=0,gameSequence=0;
  int gameFrame=0,gameTime=0,window=0;
  uint32_t live=0,resting=0,selected=0;
  bool complete=true,brassEnabled=false,fromMapStart=false;
  RootStamp root;
  std::vector<InstanceHandle> members;
  std::vector<SourceKey> sources;
  bool Contains(InstanceHandle)const;
};
struct GpuSample {
  uint64_t serial=0;
  bool bridgeProfile=false;
  bool complete=true;
  std::array<uint64_t,16> phases{}; // capture, source worker, record, publication,
  // binding, admission validation/copy, submission, UV worker, setup, skin, TLAS
  // source registration, native resolution/preflight, declaration selection.
  uint64_t materialAllocations=0,materialEvaluations=0,materialBytes=0,registeredSources=0,loadedImages=0;
  uint64_t geometryUpload=0,skinSourceUpload=0,UVcpu=0,UVupload=0,UVcopy=0;
  uint32_t newSources=0,sourceBlasBuilds=0,skinBlasBuilds=0,skinBlasUpdates=0,
    tlasInstances=0,activeTlasInstances=0,casingInstances=0,casingUniqueBlas=0,
    casingUvMembers=0,casingUvVertices=0,casingUniqueUvPlanes=0,
    descriptorSets=0,descriptorReuse=0;
  float origin[3]{},axes[9]{},fov[2]{};
  int viewTime=0;
};
bool Active() noexcept;
void Configure(bool requested,bool serial) noexcept;
void BeginMap(const char *,int frame,int time,bool brassEnabled) noexcept;
void EndMap() noexcept;
bool Phase(const char *) noexcept;
void Shot(const char *weapon,int frame,int time,int requestedProjectiles) noexcept;
void Brass(int entity,int spawn,const char *weapon,const char *definition,
           const char *requestedModel,const char *loadedModel,float fuse,int frame,int time) noexcept;
void Launched(int entity,int spawn,float effectiveFuse) noexcept;
void Update(int entity,int spawn,int renderHandle,bool resting) noexcept;
void Unpresent(int entity,int spawn) noexcept;
void Remove(int entity,int spawn) noexcept;
void GameBegin() noexcept;
void GameEnd(int frame,int time,bool brassEnabled,uint64_t ns) noexcept;
void AddTime(TimerKind,int entity,int spawn,uint64_t ns) noexcept;
std::shared_ptr<Snapshot> Capture(RootStamp) noexcept;
void Member(Snapshot &,InstanceHandle,SourceKey) noexcept;
void Submitted(const Snapshot &,const GpuSample &) noexcept;
void Incomplete() noexcept;
std::string Report();
class Timer {
  bool active_;TimerKind kind_;int entity_,spawn_;
  std::chrono::steady_clock::time_point start_;
public:
  Timer(TimerKind kind,int entity=-1,int spawn=0):active_(Active()),kind_(kind),entity_(entity),spawn_(spawn) {
    if(active_)start_=std::chrono::steady_clock::now();
  }
  uint64_t Stop() noexcept {
    if(!active_)return 0;
    active_=false;
    auto ns=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start_).count());
    AddTime(kind_,entity_,spawn_,ns);return ns;
  }
  ~Timer(){Stop();}
};
}
