// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeOwnedProducts.h"
#include "NativeSourceLifecycleObserver.h"
#include "NativeWriterInbox121.h"
#include <atomic>
class idRenderModelGLTF;
class idRenderModelMD5;
class idRenderModelStatic;
class idImage;
namespace renderer_clean {
class NativeSourceProvider;
struct NativeOwnedGeometryValidation;
inline uint64_t NewNativeSourceIdentity() {
  static std::atomic<uint64_t> next{1};
  auto n = next.load();
  while (n != UINT64_MAX && !next.compare_exchange_weak(n, n + 1)) {
  }
  return n == UINT64_MAX ? 0 : n;
}
// Optional state owned by the actual native object. Mutation methods are only
// callable from native lifecycle entry points or the native CPU-image loader.
class NativeModelSourceLife {
  friend class NativeImageSourceLife;
  friend class ::idRenderModelGLTF;
  friend class ::idRenderModelMD5;
  friend class ::idRenderModelStatic;
  friend class NativeSourceProvider;
  friend struct NativeMeshPublication120;
  friend struct NativeOwnedGeometryValidation;
  uint64_t identity_ = NewNativeSourceIdentity(), revision_ = 0;
  bool loading_ = false, complete_ = false, alive_ = true;
  // Authority for this exact installed immutable owner only; never an owner.
  std::atomic<bool> ownedAreaCanonicalValidated_{false};
  // Clean-capture trust only. Native load completion and lifecycle observer
  // events continue to describe the actual native object independently.
  // Zero means no quarantine; revisions never wrap to a usable value.
  uint64_t quarantinedRevision_ = 0;
  // Native decoder publication; no extra mesh owner and no Stage112 authority.
  std::atomic<bool> writerGeometryPublished120_{false};
  std::atomic<uint64_t> writerEpoch120_{1};
  NativeWriterSignal121 writerSignal121_;
  std::weak_ptr<const native_frontend::GeometryRevision> writerGeometry120_;
  void RevokeWriter120(bool nativeWriter=true) noexcept {
    writerGeometryPublished120_.store(false,std::memory_order_release);
    auto epoch=writerEpoch120_.load(std::memory_order_relaxed);
    while(epoch && !writerEpoch120_.compare_exchange_weak(epoch,epoch==UINT64_MAX?0:epoch+1,
        std::memory_order_release,std::memory_order_relaxed)) {}
    if(nativeWriter)writerSignal121_.Notify(true,WriterCall121::ModelRevoked);
  }
  NativeSourceProvider *owner_ = nullptr;
  std::shared_ptr<const native_frontend::SourceRevision> published_;
  std::shared_ptr<const native_frontend::GeometryRevision> geometry_;
  void Observe(NativeSourceObservationKind kind,bool force=false) const noexcept {
    if(auto *observer=activeNativeSourceLifecycleObserver;observer && (owner_ || force))
      observer->Record({NativeSourceObservationDomain::Model,kind,identity_,revision_,alive_,complete_,loading_});
  }
  void BeginLoad() {
    Invalidate();
    loading_ = true;
    Observe(NativeSourceObservationKind::BeginLoad);
  }
  void EndLoad(bool success) {
    loading_ = false;
    complete_ = success && identity_ && revision_;
    writerSignal121_.Notify(true,WriterCall121::ModelLoadCompleted);
    Observe(alive_ && complete_ ? NativeSourceObservationKind::Ready : NativeSourceObservationKind::Unready);
  }
  void Invalidate() {
    Observe(NativeSourceObservationKind::InvalidateBefore);
    ownedAreaCanonicalValidated_.store(false,std::memory_order_relaxed);
    published_.reset();
    geometry_.reset();
    writerGeometry120_.reset();
    RevokeWriter120();
    complete_ = false;
    if (!loading_) {
      if (revision_ == UINT64_MAX)
        identity_ = 0;
      else
        ++revision_;
    }
    Observe(NativeSourceObservationKind::InvalidateAfter);
    Observe(NativeSourceObservationKind::Unready);
  }
  void Destroy() {
    Invalidate();
    alive_ = false;
    Observe(NativeSourceObservationKind::Destroy);
  }

public:
  SourceKey Key() const { return {identity_, revision_, 1}; }
  bool Complete() const { return alive_ && complete_; }
  bool CaptureUsable() const {
    return Complete() && identity_ && revision_ &&
        (!quarantinedRevision_ || revision_ > quarantinedRevision_);
  }
};
class NativeImageSourceLife {
  friend class ::idImage;
  friend class NativeSourceProvider;
  uint64_t identity_ = NewNativeSourceIdentity(), revision_ = 0;
  bool complete_ = false, alive_ = true;
  NativeSourceProvider *owner_ = nullptr;
  std::shared_ptr<const native_frontend::Image> pixels_;
  // Bounded explicitly when tracking this image. These are dependencies, not
  // current-source owners; object destruction/replacement cannot alias them.
  std::vector<std::weak_ptr<NativeModelSourceLife>> consumers_;
  void Observe(NativeSourceObservationKind kind,bool force=false) const noexcept {
    if(auto *observer=activeNativeSourceLifecycleObserver;observer && (owner_ || force))
      observer->Record({NativeSourceObservationDomain::Image,kind,identity_,revision_,alive_,complete_,false});
  }
  void Invalidate() {
    Observe(NativeSourceObservationKind::InvalidateBefore);
    complete_ = false;
    pixels_.reset();
    for (auto &consumer : consumers_)
      if (auto m = consumer.lock()) {
        m->writerSignal121_.Notify(false,WriterCall121::ImageInvalidated);
        if (m->published_ && m->published_->ImageKey().identity == identity_)
          m->published_.reset();
      }
    if (revision_ == UINT64_MAX)
      identity_ = 0;
    else
      ++revision_;
    Observe(NativeSourceObservationKind::InvalidateAfter);
    Observe(NativeSourceObservationKind::Unready);
  }
  void Destroy() {
    Invalidate();
    alive_ = false;
    Observe(NativeSourceObservationKind::Destroy);
  }

public:
  native_frontend::ImageRevision Key() const { return {identity_, revision_}; }
  bool Complete() const { return alive_ && complete_; }
};
} // namespace renderer_clean
