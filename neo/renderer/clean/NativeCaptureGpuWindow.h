// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <atomic>
#include <cfenv>
#include <cerrno>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#endif

namespace renderer_clean {
class NativeFrontendViewBorrow96;
void AcquireNativeCaptureGpuWindow();

// One issued View attempt, owned by its private native-role borrow. This is a
// queue-access rendezvous, not native ownership or a GPU completion receipt.
class NativeCaptureGpuWindow final {
public:
  struct Trace {
    uint64_t requests=0,waits=0,waitBeginNs=0,waitEndNs=0,waitedNs=0,grantNs=0,fpRestoreFailures=0;
  };
private:
  friend class NativeFrontendViewBorrow96;
  friend void AcquireNativeCaptureGpuWindow();
  inline static thread_local NativeCaptureGpuWindow *active_=nullptr;
  mutable std::mutex mutex_;
  std::condition_variable grantedSignal_;
  bool granted_=false;
  Trace trace_;
  std::atomic<uint64_t> fpRestoreFailures_{0};
  static uint64_t Now() noexcept {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
  }
  NativeCaptureGpuWindow()=default;
  ~NativeCaptureGpuWindow()=default;
  NativeCaptureGpuWindow(const NativeCaptureGpuWindow&)=delete;
  NativeCaptureGpuWindow &operator=(const NativeCaptureGpuWindow&)=delete;
  // Only the issued borrow can bind a worker. It must reject a nested scope
  // before invoking View; a nested invocation never replaces an active gate.
  class WorkerScope final {
    bool entered_=false;
  public:
    explicit WorkerScope(NativeCaptureGpuWindow &window) noexcept {
      if(!active_){active_=&window;entered_=true;}
    }
    ~WorkerScope(){if(entered_)active_=nullptr;}
    bool Entered() const noexcept {return entered_;}
    WorkerScope(const WorkerScope&)=delete;
    WorkerScope &operator=(const WorkerScope&)=delete;
  };
  void Acquire() {
    // Restore this exact native call boundary, including effects already made
    // earlier in View. Restoring the frame-entry seed would lose those effects.
    bool restored=false;
    {
      struct Boundary {
        NativeCaptureGpuWindow &owner;bool &restored;int error=errno;
        std::fenv_t environment{};bool valid=false;unsigned csr=0;
        uint16_t control=0,status=0;uint8_t tag=0;
        Boundary(NativeCaptureGpuWindow &o,bool &r):owner(o),restored(r) {
          valid=std::fegetenv(&environment)==0;
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64)
          csr=_mm_getcsr();
          alignas(16) unsigned char raw[512];_fxsave64(raw);
          std::memcpy(&control,raw,2);std::memcpy(&status,raw+2,2);tag=raw[4];
#endif
          errno=error;
        }
        ~Boundary() noexcept {
          restored=valid && std::fesetenv(&environment)==0;
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64)
          _mm_setcsr(csr);
#endif
          errno=error;
          std::fenv_t check{};restored=restored && std::fegetenv(&check)==0 &&
              !std::memcmp(&check,&environment,sizeof(check));
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64)
          alignas(16) unsigned char raw[512];_fxsave64(raw);uint16_t cw=0,sw=0;
          std::memcpy(&cw,raw,2);std::memcpy(&sw,raw+2,2);
          restored=restored && _mm_getcsr()==csr && cw==control && sw==status && raw[4]==tag;
#endif
          errno=error;
          if(!restored)owner.fpRestoreFailures_.fetch_add(1,std::memory_order_relaxed);
        }
      } boundary(*this,restored);
      std::unique_lock<std::mutex> lock(mutex_);++trace_.requests;
      if(!granted_) {
        const auto begin=Now();++trace_.waits;trace_.waitBeginNs=begin;
        grantedSignal_.wait(lock,[&]{return granted_;});
        trace_.waitEndNs=Now();trace_.waitedNs+=trace_.waitEndNs-begin;
      }
    }
    if(!restored)throw std::runtime_error("Native GPU rendezvous FP restoration failed");
  }
  // Main calls this on every exit before joining the issued producer. Grant
  // stays open for this attempt; repeated sky calls need no second rendezvous.
  void Grant() {
    {std::lock_guard<std::mutex> lock(mutex_);
      if(granted_)return;trace_.grantNs=Now();granted_=true;}
    grantedSignal_.notify_one();
  }
  Trace ReadTrace() const {
    std::lock_guard<std::mutex> lock(mutex_);auto trace=trace_;
    trace.fpRestoreFailures=fpRestoreFailures_.load(std::memory_order_relaxed);return trace;
  }
};
inline void AcquireNativeCaptureGpuWindow() {
  if(NativeCaptureGpuWindow::active_)NativeCaptureGpuWindow::active_->Acquire();
}
} // namespace renderer_clean
