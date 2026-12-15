// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeOwnedProducts.h"
struct renderEntity_s;
namespace renderer_clean {
// Coherence of one writer domain, NOT eligibility of a complete RT instance.
// Material/decl/image epochs, view policy and GPU receipts remain independent.
enum class NativeWriterRoute120 : uint8_t {
  Unavailable, Published, CheckedAlias, Unsupported
};
class NativeModelSourceLife;
class NativeSourceProvider;
struct NativeMeshPublication120 {
private:
  friend class NativeSourceProvider;
  std::weak_ptr<const NativeModelSourceLife> writer_;
  uint64_t writerEpoch_ = 0;
  SourceKey issuedSource_;
  std::weak_ptr<const native_frontend::GeometryRevision> issuedGeometry_;
public:
  SourceKey source;
  std::shared_ptr<const native_frontend::GeometryRevision> geometry;
  NativeWriterRoute120 route = NativeWriterRoute120::Unavailable;
  bool Current() const noexcept; // Owner lease plus revocable writer token.
  // Historical geometry stays immutable after a writer/alias invalidates current
  // authority. This pin is CPU geometry only, never a BLAS or submission receipt.
};
struct NativeEntityPublication120 {
  InstanceHandle handle;
  uint64_t journalIdentity = 0, eventSerial = 0, inputRevision = 0;
  NativeWriterRoute120 route = NativeWriterRoute120::Unavailable;
};
// Exhaustive byte classification at the native writer, before assignment.
// Bits address NativeEntityDomain. Unknown bytes conservatively dirty all domains.
uint64_t NativeWriterFields120(const renderEntity_s &,const renderEntity_s &) noexcept;
} // namespace renderer_clean
