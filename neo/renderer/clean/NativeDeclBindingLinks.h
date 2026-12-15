// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeWriterInbox121.h"
#include <mutex>

namespace renderer_clean {
class NativeDeclBindingLinks;
class NativeDeclBindingLink {
  friend class NativeDeclBindingLinks;
  NativeDeclBindingLink **previous_=nullptr,*next_=nullptr;
  NativeWriterSignal121 signal_;
  void *withdrawContext_=nullptr;
  void (*withdraw_)(void *) noexcept=nullptr;
  void Unlink() noexcept {
    if(!previous_)return;
    *previous_=next_;
    if(next_)next_->previous_=previous_;
    previous_=nullptr;
    next_=nullptr;
  }
  static std::mutex &Mutex() noexcept {
    static std::mutex mutex;
    return mutex;
  }
public:
  NativeDeclBindingLink()=default;
  NativeDeclBindingLink(const NativeDeclBindingLink &)=delete;
  NativeDeclBindingLink &operator=(const NativeDeclBindingLink &)=delete;
  ~NativeDeclBindingLink() {const std::lock_guard guard(Mutex());Unlink();}
};

// Stable link storage belongs to the factory. Writers unlink before mutation
// and notify only the factory's subscribed source incarnations.
class NativeDeclBindingLinks {
  mutable NativeDeclBindingLink *head_=nullptr;
public:
  NativeDeclBindingLinks()=default;
  NativeDeclBindingLinks(const NativeDeclBindingLinks &)=delete;
  NativeDeclBindingLinks &operator=(const NativeDeclBindingLinks &)=delete;
  void Withdraw(WriterCall121 call) const noexcept {
    const std::lock_guard guard(NativeDeclBindingLink::Mutex());
    while(head_) {
      if(head_->withdraw_)head_->withdraw_(head_->withdrawContext_);
      head_->signal_.Notify(false,call);
      head_->Unlink();
    }
  }
  bool Observe(const NativeWriterSignal121 &signal,NativeDeclBindingLink &link,
      void *context=nullptr,void (*withdraw)(void *) noexcept=nullptr) const noexcept {
    const std::lock_guard guard(NativeDeclBindingLink::Mutex());
    if(link.previous_)return false;
    link.signal_=signal;
    link.withdrawContext_=context;link.withdraw_=withdraw;
    link.previous_=&head_;
    link.next_=head_;
    if(head_)head_->previous_=&link.next_;
    head_=&link;
    return true;
  }
};
}
