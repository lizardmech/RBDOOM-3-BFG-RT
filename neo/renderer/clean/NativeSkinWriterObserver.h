// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

class idDeclSkin;
namespace renderer_clean {
// Diagnostic rows contain only a caller-chosen fixture label and values, not
// declaration pointers or a durable declaration identity/revision.
enum class NativeSkinWriterKind : uint8_t { FreeData, Parse };
enum class NativeSkinWriterPhase : uint8_t { Begin, Return, Abort };
struct NativeSkinWriterEvent {
  uint64_t label;
  NativeSkinWriterKind kind;
  NativeSkinWriterPhase phase;
  uint32_t depth;
  bool returnValid,returnValue;
};
struct NativeSkinWriterObserver {
  NativeSkinWriterEvent *events=nullptr;
  size_t capacity=0,count=0;
  uint32_t depth=0;
  bool overflow=false,invalidScope=false,nestedScopeGapUnknown=false;
  // No claim covers writers before/after the scope, other threads, direct raw
  // storage changes, manager state/identity, or material/table dependencies.
  const bool preScopeUnknown=true,outsideScopeUnknown=true,crossThreadUnknown=true,
             rawWritesUnknown=true,managerAndDependenciesUnknown=true;
  void Record(NativeSkinWriterEvent event) noexcept {
    if(overflow)return;
    if(!events || count>=capacity){overflow=true;return;}
    events[count++]=event;
  }
};
class NativeSkinWriterScope;
inline thread_local NativeSkinWriterScope *activeNativeSkinWriterScope=nullptr;
class NativeSkinWriterScope {
  friend class NativeSkinWriterOperation;
  NativeSkinWriterScope *previous_;
  NativeSkinWriterObserver *observer_;
  const idDeclSkin *target_; // Borrowed only for this caller-owned scope.
  uint64_t label_;
public:
  // The caller keeps observer and target alive until this scope and every
  // observed operation have returned. Same-address reuse is not certified.
  NativeSkinWriterScope(NativeSkinWriterObserver &observer,const idDeclSkin *target,uint64_t label) noexcept
      :previous_(activeNativeSkinWriterScope),observer_(&observer),target_(target),label_(label) {
    // An inner scope masks the previous one, even if its own tape overflows
    // or its target is invalid. Overflow belongs to the inner observer; when
    // both scopes share an observer, it naturally marks that same tape.
    if(previous_)previous_->observer_->nestedScopeGapUnknown=true;
    if(!target || !label){observer.invalidScope=true;target_=nullptr;}
    activeNativeSkinWriterScope=this;
  }
  ~NativeSkinWriterScope(){activeNativeSkinWriterScope=previous_;target_=nullptr;}
  NativeSkinWriterScope(const NativeSkinWriterScope&)=delete;
  NativeSkinWriterScope &operator=(const NativeSkinWriterScope&)=delete;
};
// Lives wholly inside one native method. Nested native default/reparse calls
// are observed in order; a raw false Parse return is not a failure verdict.
class NativeSkinWriterOperation {
  NativeSkinWriterObserver *observer_=nullptr;
  uint64_t label_=0;
  NativeSkinWriterKind kind_;
  uint32_t depth_=0;
  bool finished_=false;
  void Finish(NativeSkinWriterPhase phase,bool returnValid,bool returnValue) noexcept {
    if(!observer_ || finished_)return;
    observer_->Record({label_,kind_,phase,depth_,returnValid,returnValue});
    if(observer_->depth) --observer_->depth;
    finished_=true;
  }
public:
  NativeSkinWriterOperation(const idDeclSkin *target,NativeSkinWriterKind kind) noexcept :kind_(kind) {
    auto *scope=activeNativeSkinWriterScope;
    if(!scope || !scope->target_ || scope->target_!=target)return;
    observer_=scope->observer_;label_=scope->label_;
    if(observer_->depth==UINT32_MAX){observer_->overflow=true;observer_=nullptr;return;}
    depth_=observer_->depth++;
    observer_->Record({label_,kind_,NativeSkinWriterPhase::Begin,depth_,false,false});
  }
  ~NativeSkinWriterOperation(){Finish(NativeSkinWriterPhase::Abort,false,false);}
  void ReturnVoid() noexcept {Finish(NativeSkinWriterPhase::Return,false,false);}
  bool Return(bool value) noexcept {Finish(NativeSkinWriterPhase::Return,true,value);return value;}
  NativeSkinWriterOperation(const NativeSkinWriterOperation&)=delete;
  NativeSkinWriterOperation &operator=(const NativeSkinWriterOperation&)=delete;
};
} // namespace renderer_clean
