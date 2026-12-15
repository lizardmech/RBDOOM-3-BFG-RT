// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
namespace renderer_clean {
// Last successful loader observation ONLY. It neither attests current bytes nor
// grants any authority to bypass reconciliation. In particular, legacy aliases
// can change content without changing this observation.
enum class StaticLoadOrigin117 : uint8_t { Unknown, MapText, MapBinary, FileText, FileBinary, Count };
class StaticLoadObservation117 {
  StaticLoadOrigin117 origin_=StaticLoadOrigin117::Unknown;
public:
  void Invalidate() noexcept {origin_=StaticLoadOrigin117::Unknown;}
  void Completed(StaticLoadOrigin117 origin,bool complete) noexcept {
    origin_=complete && size_t(origin)<size_t(StaticLoadOrigin117::Count)?origin:StaticLoadOrigin117::Unknown;
  }
  StaticLoadOrigin117 LastSuccessfulLoad() const noexcept {return origin_;}
};
enum CoverageBlock117 : uint32_t {
  OriginUnknown117=1u<<0,NonExactStatic117=1u<<1,CallbackPose117=1u<<2,
  Auxiliary117=1u<<3,RemapView117=1u<<4,Nonconstant117=1u<<5,NoSelectedBinding117=1u<<6
};
struct RegistrationMemberFacts117 {
  StaticLoadOrigin117 origin=StaticLoadOrigin117::Unknown;
  bool exactStatic=false,area=false,empty=false,pose=false;
  uint32_t blockers=0;
  uint64_t selectedBindings=0,constantBindings=0;
};
struct RegistrationSourceKey117 {
  uint64_t asset=0,reload=0,topology=0;
  bool Valid() const noexcept {return asset && reload && topology;}
  bool operator==(const RegistrationSourceKey117 &b) const noexcept {
    return asset==b.asset && reload==b.reload && topology==b.topology;
  }
};
// Diagnostic IDs/counters only: no native pointers, source payload, binding,
// lifetime pins, discovery or scene authority. Exhaustion invalidates the join,
// never admission. The existing source limit is not changed by this table.
struct RegistrationSourceObservation117 {
  RegistrationSourceKey117 key;
  std::array<uint64_t,2> bytes{},vertices{};
  uint64_t potentialMembers=0,excludedMembers=0;
  uint8_t seen=0;
  StaticLoadOrigin117 origin=StaticLoadOrigin117::Unknown;
};
struct RegistrationJoinedStats117 {
  uint64_t models=0,vertices=0,bytes=0;
};
struct RegistrationMemberStats117 {
  uint64_t members=0,areas=0,rigids=0,empty=0,pose=0,other=0,
      potentialMembers=0,potentialAreas=0,potentialRigids=0,selectedBindings=0,constantBindings=0;
  // First-reason buckets partition excluded nonempty static/rigid members.
  // OR buckets overlap and must never be summed to derive a denominator.
  std::array<uint64_t,7> firstReason{},orReasons{};
};
struct RegistrationProofStats117 {
  uint64_t models=0,canonicalVertices=0,requestedBytes=0,directVertices=0,reusedModels=0;
};
struct NativeRegistrationCoverage117 {
  std::array<RegistrationMemberStats117,5> members{};
  std::array<std::array<RegistrationProofStats117,5>,2> proofs{};
  uint64_t censusVisited=0,selectionBindingsVisited=0;
  bool censusComplete=false,membersComplete=false,joinComplete=true,auxComplete=true;
  // Written only at successful portal-selective apply, before dropping the
  // completeness flags. A zero count still represents a valid observation.
  uint32_t portalSelectiveCachedRows=UINT32_MAX;
  uint64_t joinProbes=0,joinRefusals=0;
  std::array<RegistrationSourceObservation117,512> sources{};
  // One View's already-observed auxiliary booleans, no entity pointers or
  // cross-root cache. Missing/out-of-range data invalidates diagnostics only.
  std::array<uint8_t,1024> auxiliaryBits{},auxiliarySeen{};
  static constexpr size_t Origin(StaticLoadOrigin117 o) noexcept {
    return size_t(o)<5?size_t(o):0;
  }
  void ObserveAuxiliary(uint32_t slot,bool auxiliary) noexcept {
    if(slot>=8192){auxComplete=false;return;}
    const auto mask=uint8_t(1u<<(slot&7u));
    if(auxiliarySeen[slot/8]&mask)auxComplete=false;
    auxiliarySeen[slot/8]|=mask;
    if(auxiliary)auxiliaryBits[slot/8]|=mask;
  }
  bool ObservedAuxiliary(uint32_t slot) noexcept {
    if(slot>=8192 || !(auxiliarySeen[slot/8]&(1u<<(slot&7u)))){auxComplete=false;return true;}
    return (auxiliaryBits[slot/8]&(1u<<(slot&7u)))!=0;
  }
  RegistrationSourceObservation117 *Join(RegistrationSourceKey117 key,StaticLoadOrigin117 origin) noexcept {
    origin=static_cast<StaticLoadOrigin117>(Origin(origin));
    if(!key.Valid()){joinComplete=false;++joinRefusals;return nullptr;}
    const auto hash=(key.asset*0x9e3779b97f4a7c15ull)^(key.reload*0xbf58476d1ce4e5b9ull)^(key.topology*0x94d049bb133111ebull);
    for(size_t n=0;n<sources.size();++n) {
      ++joinProbes;auto &r=sources[(hash+n)&(sources.size()-1)];
      if(!r.key.Valid()){r.key=key;r.origin=origin;return &r;}
      if(r.key==key){if(r.origin!=origin)joinComplete=false;return &r;}
    }
    joinComplete=false;++joinRefusals;return nullptr;
  }
  void Member(const RegistrationMemberFacts117 &f,RegistrationSourceKey117 key={}) noexcept {
    auto &s=members[Origin(f.origin)];++s.members;
    if(f.empty){++s.empty;return;}
    if(f.pose){++s.pose;return;}
    if(f.area)++s.areas;else ++s.rigids;
    s.selectedBindings+=f.selectedBindings;s.constantBindings+=f.constantBindings;
    uint32_t flags=f.blockers;
    if(!f.exactStatic){++s.other;flags|=NonExactStatic117;}
    if(Origin(f.origin)==0)flags|=OriginUnknown117;
    if(!f.selectedBindings)flags|=NoSelectedBinding117;
    if(f.constantBindings!=f.selectedBindings)flags|=Nonconstant117;
    if(f.exactStatic)if(auto *r=Join(key,f.origin)) {
      if(flags)++r->excludedMembers;else ++r->potentialMembers;
    }
    if(!flags){++s.potentialMembers;if(f.area)++s.potentialAreas;else ++s.potentialRigids;return;}
    bool first=true;
    for(size_t i=0;i<7;++i)if(flags&(1u<<i)) {
      ++s.orReasons[i];if(first){++s.firstReason[i];first=false;}
    }
  }
  void Source(size_t site,StaticLoadOrigin117 origin,uint64_t vertices,RegistrationSourceKey117 key={}) noexcept {
    if(site>=2)return;auto &s=proofs[site][Origin(origin)];++s.models;s.canonicalVertices+=vertices;
    if(auto *r=Join(key,origin)) {
      if(r->seen&(1u<<site))joinComplete=false;
      r->seen|=uint8_t(1u<<site);r->vertices[site]=vertices;
    }
  }
  void Work(size_t site,StaticLoadOrigin117 origin,uint64_t requested,uint64_t direct,bool reused=false,RegistrationSourceKey117 key={}) noexcept {
    if(site>=2)return;auto &s=proofs[site][Origin(origin)];s.requestedBytes+=requested;s.directVertices+=direct;
    if(reused)++s.reusedModels;
    if(auto *r=Join(key,origin))r->bytes[site]+=requested;
  }
  // Once after View, over fixed scalar diagnostics only. Classes are disjoint:
  // fully potential / mixed potential+excluded / excluded / no current member.
  bool PortalSelectivePartial() const noexcept {
    return portalSelectiveCachedRows != UINT32_MAX &&
        !censusComplete && !membersComplete && !joinComplete && auxComplete && !joinRefusals;
  }
  std::array<std::array<RegistrationJoinedStats117,4>,2> Joined() const noexcept {
    std::array<std::array<RegistrationJoinedStats117,4>,2> result{};
    for(const auto &r:sources)if(r.key.Valid()) {
      const size_t category=r.potentialMembers?(r.excludedMembers?1:0):(r.excludedMembers?2:3);
      for(size_t site=0;site<2;++site)if(r.seen&(1u<<site)) {
        auto &s=result[site][category];++s.models;s.vertices+=r.vertices[site];s.bytes+=r.bytes[site];
      }
    }
    return result;
  }
};
static_assert(offsetof(NativeRegistrationCoverage117, joinProbes) ==
    offsetof(NativeRegistrationCoverage117, censusComplete) + 8,
    "Keep the existing linked frontend coverage layout");
static_assert(sizeof(NativeRegistrationCoverage117)<=65536,"Fixed diagnostic extent, no scene-sized storage");
inline thread_local NativeRegistrationCoverage117 *activeRegistrationCoverage117=nullptr;
class NativeRegistrationCoverageScope117 {
  NativeRegistrationCoverage117 *previous_;
public:
  explicit NativeRegistrationCoverageScope117(NativeRegistrationCoverage117 *p) noexcept
    :previous_(activeRegistrationCoverage117){activeRegistrationCoverage117=p;}
  ~NativeRegistrationCoverageScope117(){activeRegistrationCoverage117=previous_;}
  NativeRegistrationCoverageScope117(const NativeRegistrationCoverageScope117&)=delete;
  NativeRegistrationCoverageScope117& operator=(const NativeRegistrationCoverageScope117&)=delete;
};
} // namespace renderer_clean
