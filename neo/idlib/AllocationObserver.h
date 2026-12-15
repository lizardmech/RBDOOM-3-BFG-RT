// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Optional observer callbacks only. idlib has no link dependency on their owner.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>
namespace id_allocation_observer {
enum class Family : uint8_t { Native16,Crt };
enum class Unproved : uint32_t { CrtStdio=1,CodecThreads=2,StringPool=4,ZeroRealloc=8,Arithmetic=16 };
struct Callbacks;
struct Ticket {const Callbacks *callbacks=nullptr;void *owner=nullptr;uint64_t generation=0;uint32_t slot=0;};
struct Callbacks {
  Ticket (*beforeAllocation)(Family,size_t,size_t) noexcept;
  void (*afterAllocation)(Ticket,void *) noexcept;
  Ticket (*beforeFree)(Family,void *) noexcept;
  void (*afterFree)(Ticket) noexcept;
  void (*restoreFree)(Ticket) noexcept;
  Ticket (*beforeReallocation)(Ticket,size_t) noexcept;
  void (*unproved)(Unproved) noexcept;
  // Opaque allocation attribution only. Capture returns one retained owner;
  // enter/leave change the backend's thread-local transaction, never a native
  // service lease. No callback retains the caller's observer scope.
  void *(*captureContext)() noexcept=nullptr;
  void (*retainContext)(void *) noexcept=nullptr;
  void (*releaseContext)(void *) noexcept=nullptr;
  void *(*enterContext)(void *) noexcept=nullptr;
  void (*leaveContext)(void *) noexcept=nullptr;
};
inline thread_local const Callbacks *activeCallbacks=nullptr,*noticeCallbacks=nullptr;
inline thread_local uint32_t pauseDepth=0;
inline std::atomic<const Callbacks*> releaseCallbacks{nullptr};
// Construction provenance only. An observer receiving writable backing can
// retain it after uninstalling itself. Never infer privacy from the current
// callback pointer alone. Saturation permanently declines this optional proof;
// this counter neither pauses callbacks nor grants allocation/lifetime credit.
namespace pointer_exposure_detail {
class Counter {
  inline static std::atomic<uint64_t> epoch_{0};
public:
  static uint64_t Read() noexcept {return epoch_.load(std::memory_order_relaxed);}
  static void Observe() noexcept {
    auto value=Read();
    while(value!=(std::numeric_limits<uint64_t>::max)() &&
          !epoch_.compare_exchange_weak(value,value+1,std::memory_order_relaxed,std::memory_order_relaxed)) {}
  }
};
}
inline uint64_t PointerExposureEpoch() noexcept {
  return pointer_exposure_detail::Counter::Read();
}
inline bool SamePointerExposureEpoch(uint64_t before) noexcept {
  return before!=(std::numeric_limits<uint64_t>::max)() && before==PointerExposureEpoch();
}
// Only allocation attribution is suspended. Existing tracked frees still retire.
class Pause {
  uint32_t previous_;
public:
  Pause() noexcept:previous_(pauseDepth){if(pauseDepth!=UINT32_MAX)++pauseDepth;}
  ~Pause(){pauseDepth=previous_;}
  Pause(const Pause &)=delete;Pause &operator=(const Pause &)=delete;
};
inline bool Active() noexcept {return activeCallbacks && !pauseDepth;}
inline void NoteUnproved(Unproved reason) noexcept {if(noticeCallbacks)noticeCallbacks->unproved(reason);}
inline Ticket BeforeAllocation(Family family,size_t requested,size_t actual) noexcept {
  if(!Active())return {};
  const auto *callbacks=activeCallbacks;auto result=callbacks->beforeAllocation(family,requested,actual);
  if(result.owner)result.callbacks=callbacks;return result;
}
inline void AfterAllocation(Ticket ticket,void *pointer) noexcept {
  if(ticket.owner) {
    if(pointer)pointer_exposure_detail::Counter::Observe();
    ticket.callbacks->afterAllocation(ticket,pointer);
  }
}
inline Ticket BeforeFree(Family family,void *pointer) noexcept {
  if(!pointer)return {};
  const auto *callbacks=releaseCallbacks.load(std::memory_order_acquire);if(!callbacks)return {};
  pointer_exposure_detail::Counter::Observe();
  auto result=callbacks->beforeFree(family,pointer);if(result.owner)result.callbacks=callbacks;return result;
}
inline void AfterFree(Ticket ticket) noexcept {if(ticket.owner)ticket.callbacks->afterFree(ticket);}
inline void RestoreFree(Ticket ticket) noexcept {if(ticket.owner)ticket.callbacks->restoreFree(ticket);}
class ContextScope;
class Context {
  const Callbacks *callbacks_=nullptr;void *owner_=nullptr;
  Context(const Callbacks *callbacks,void *owner) noexcept:callbacks_(callbacks),owner_(owner){}
  friend Context CaptureContext() noexcept;friend class ContextScope;
public:
  Context() noexcept=default;
  Context(const Context &other) noexcept:callbacks_(other.callbacks_),owner_(other.owner_) {
    if(owner_)callbacks_->retainContext(owner_);
  }
  Context(Context &&other) noexcept:callbacks_(other.callbacks_),owner_(other.owner_) {other.callbacks_=nullptr;other.owner_=nullptr;}
  Context &operator=(const Context &other) noexcept {Context copy(other);std::swap(callbacks_,copy.callbacks_);std::swap(owner_,copy.owner_);return *this;}
  Context &operator=(Context &&other) noexcept {Context copy(std::move(other));std::swap(callbacks_,copy.callbacks_);std::swap(owner_,copy.owner_);return *this;}
  ~Context(){if(owner_)callbacks_->releaseContext(owner_);}
  explicit operator bool() const noexcept {return owner_!=nullptr;}
};
inline Context CaptureContext() noexcept {
  if(!Active())return {};
  const auto *callbacks=activeCallbacks;
  if(!callbacks->captureContext || !callbacks->retainContext || !callbacks->releaseContext ||
      !callbacks->enterContext || !callbacks->leaveContext)return {};
  void *owner=callbacks->captureContext();return owner?Context(callbacks,owner):Context{};
}
// Same-thread LIFO attachment. Empty/paused captures export no owner and
// suppress attribution while attached, restoring any preceding worker context.
// Existing tracked frees remain independent of this allocation-only context.
class ContextScope {
  Context context_;void *previousOwner_=nullptr;
  const Callbacks *previousCallbacks_=nullptr,*previousNotice_=nullptr;
public:
  explicit ContextScope(const Context &context) noexcept:context_(context),previousCallbacks_(activeCallbacks),previousNotice_(noticeCallbacks) {
    if(context_)previousOwner_=context_.callbacks_->enterContext(context_.owner_);
    activeCallbacks=context_?context_.callbacks_:nullptr;noticeCallbacks=activeCallbacks;
  }
  ~ContextScope(){
    if(context_)context_.callbacks_->leaveContext(previousOwner_);
    activeCallbacks=previousCallbacks_;noticeCallbacks=previousNotice_;
  }
  ContextScope(const ContextScope &)=delete;ContextScope &operator=(const ContextScope &)=delete;
};
// Preserve the original C allocation/null-result semantics. Audit refusal never
// prevents the actual call. Positive-size realloc failure retains the old block.
inline void *Malloc(size_t bytes) noexcept {
  const auto ticket=BeforeAllocation(Family::Crt,bytes,bytes);void *p=std::malloc(bytes);AfterAllocation(ticket,p);return p;
}
inline void *Calloc(size_t count,size_t width) noexcept {
  const bool known=!width || count<=(std::numeric_limits<size_t>::max)()/width;
  if(!known)NoteUnproved(Unproved::Arithmetic);
  const auto ticket=known?BeforeAllocation(Family::Crt,count*width,count*width):Ticket{};
  void *p=std::calloc(count,width);AfterAllocation(ticket,p);return p;
}
inline char *Strdup(const char *text) noexcept {
  if(!Active()) {
#ifdef _WIN32
    return ::_strdup(text);
#else
    return ::strdup(text);
#endif
  }
  const auto length=std::strlen(text);const bool known=length!=(std::numeric_limits<size_t>::max)();
  if(!known)NoteUnproved(Unproved::Arithmetic);
  const auto ticket=known?BeforeAllocation(Family::Crt,length+1,length+1):Ticket{};
#ifdef _WIN32
  char *p=::_strdup(text);
#else
  char *p=::strdup(text);
#endif
  AfterAllocation(ticket,p);return p;
}
inline void Free(void *pointer) noexcept {
  const auto ticket=BeforeFree(Family::Crt,pointer);std::free(pointer);AfterFree(ticket);
}
inline void *Realloc(void *pointer,size_t bytes) noexcept {
  const auto old=BeforeFree(Family::Crt,pointer);
  auto next=old.owner?old.callbacks->beforeReallocation(old,bytes):BeforeAllocation(Family::Crt,bytes,bytes);
  if(next.owner && !next.callbacks)next.callbacks=old.callbacks;
  void *p=std::realloc(pointer,bytes);
  if(!p && pointer && bytes) {AfterAllocation(next,nullptr);RestoreFree(old);}
  else if(!p && pointer && !bytes) {
    AfterAllocation(next,nullptr);
#ifdef _WIN32
    // The pinned Windows CRT releases p for realloc(p,0), returning nullptr.
    AfterFree(old);
#else
    // Do not guess an implementation's zero-size realloc ownership result.
    NoteUnproved(Unproved::ZeroRealloc);RestoreFree(old);
#endif
  } else {AfterAllocation(next,p);AfterFree(old);}
  return p;
}
} // namespace id_allocation_observer
