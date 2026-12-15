// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

class idMaterial;
namespace renderer_clean {
// Value-only fixture observations: no declaration pointer, durable identity,
// readiness certificate or material-selection decision is stored in a row.
enum class NativeMaterialWriterKind : uint8_t { CommonInit, FreeData, Parse };
enum class NativeMaterialWriterPhase : uint8_t { Begin, Return, Abort };
struct NativeMaterialWriterEvent {
  uint64_t label;
  NativeMaterialWriterKind kind;
  NativeMaterialWriterPhase phase;
  uint32_t depth;
  bool returnValid,returnValue;
};
struct NativeMaterialWriterObserver {
  NativeMaterialWriterEvent *events=nullptr;
  size_t capacity=0,count=0;
  uint32_t depth=0;
  bool overflow=false,invalidScope=false,nestedScopeGapUnknown=false;
  // These three method hooks do not cover setters, declaration manager state,
  // other threads, direct raw writes or material/image/table dependencies.
  const bool preScopeUnknown=true,outsideScopeUnknown=true,crossThreadUnknown=true,
             rawWritesUnknown=true,managerSettersAndDependenciesUnknown=true;
  void Record(NativeMaterialWriterEvent event) noexcept {
    if(overflow)return;
    if(!events || count>=capacity){overflow=true;return;}
    events[count++]=event;
  }
};
class NativeMaterialWriterScope;
inline thread_local NativeMaterialWriterScope *activeNativeMaterialWriterScope=nullptr;
class NativeMaterialWriterScope {
  friend class NativeMaterialWriterOperation;
  NativeMaterialWriterScope *previous_;
  NativeMaterialWriterObserver *observer_;
  const idMaterial *target_; // Borrowed address only for this scope.
  uint64_t label_;
public:
  // Caller keeps observer and target storage alive through all operations.
  // The hook only compares addresses, including during native construction
  // before a decl base is assigned. Address reuse is not certified.
  NativeMaterialWriterScope(NativeMaterialWriterObserver &observer,const idMaterial *target,uint64_t label) noexcept
      :previous_(activeNativeMaterialWriterScope),observer_(&observer),target_(target),label_(label) {
    // A nested scope masks the previous target even when invalid or full.
    // Its overflow is local unless both scopes use the same observer.
    if(previous_)previous_->observer_->nestedScopeGapUnknown=true;
    if(!target || !label){observer.invalidScope=true;target_=nullptr;}
    activeNativeMaterialWriterScope=this;
  }
  ~NativeMaterialWriterScope(){activeNativeMaterialWriterScope=previous_;target_=nullptr;}
  NativeMaterialWriterScope(const NativeMaterialWriterScope&)=delete;
  NativeMaterialWriterScope &operator=(const NativeMaterialWriterScope&)=delete;
};
// A guard observes an existing method; it does not invoke a native producer.
// Parse's bool is reported verbatim, not interpreted as a readiness verdict.
class NativeMaterialWriterOperation {
  NativeMaterialWriterObserver *observer_=nullptr;
  uint64_t label_=0;
  NativeMaterialWriterKind kind_;
  uint32_t depth_=0;
  bool finished_=false;
  void Finish(NativeMaterialWriterPhase phase,bool returnValid,bool returnValue) noexcept {
    if(!observer_ || finished_)return;
    observer_->Record({label_,kind_,phase,depth_,returnValid,returnValue});
    if(observer_->depth)--observer_->depth;
    finished_=true;
  }
public:
  NativeMaterialWriterOperation(const idMaterial *target,NativeMaterialWriterKind kind) noexcept :kind_(kind) {
    auto *scope=activeNativeMaterialWriterScope;
    if(!scope || !scope->target_ || scope->target_!=target)return;
    observer_=scope->observer_;label_=scope->label_;
    if(observer_->depth==UINT32_MAX){observer_->overflow=true;observer_=nullptr;return;}
    depth_=observer_->depth++;
    observer_->Record({label_,kind_,NativeMaterialWriterPhase::Begin,depth_,false,false});
  }
  ~NativeMaterialWriterOperation(){Finish(NativeMaterialWriterPhase::Abort,false,false);}
  void ReturnVoid() noexcept {Finish(NativeMaterialWriterPhase::Return,false,false);}
  bool Return(bool value) noexcept {Finish(NativeMaterialWriterPhase::Return,true,value);return value;}
  NativeMaterialWriterOperation(const NativeMaterialWriterOperation&)=delete;
  NativeMaterialWriterOperation &operator=(const NativeMaterialWriterOperation&)=delete;
};
} // namespace renderer_clean
