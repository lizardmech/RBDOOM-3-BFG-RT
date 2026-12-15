// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
namespace renderer_clean {
// Real declaration writer scope, independent of diagnostic observers. Nested
// edits remain unavailable until the outer scope completes. Zero never wraps.
struct NativeDeclEpoch121 {
  inline static std::atomic<uint64_t> version{1};
  inline static std::atomic<uint64_t> bulk{1};
  inline static std::atomic<uint32_t> writers{0};
  static void Advance() noexcept {
    auto v=version.load(std::memory_order_relaxed);
    while(v && !version.compare_exchange_weak(v,v==UINT64_MAX?0:v+1,std::memory_order_release,std::memory_order_relaxed)){}
  }
  static void AdvanceBulk() noexcept {
    auto v=bulk.load(std::memory_order_relaxed);
    while(v && !bulk.compare_exchange_weak(v,v==UINT64_MAX?0:v+1,std::memory_order_release,std::memory_order_relaxed)){}
  }
  static uint64_t Ready() noexcept {
    const auto v=version.load(std::memory_order_acquire);
    return v && !writers.load(std::memory_order_acquire) && version.load(std::memory_order_acquire)==v?v:0;
  }
  class Scope {
  public:
    Scope() noexcept {if(writers.fetch_add(1,std::memory_order_acq_rel)==UINT32_MAX)version.store(0,std::memory_order_release);Advance();}
    ~Scope(){Advance();writers.fetch_sub(1,std::memory_order_release);}
    Scope(const Scope&)=delete;Scope &operator=(const Scope&)=delete;
  };
};
} // namespace renderer_clean
