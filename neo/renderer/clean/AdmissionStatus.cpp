// SPDX-License-Identifier: GPL-3.0-or-later
#include "NativeAdmission.h"
#include <cstdio>
#include <limits>
namespace renderer_clean {
const char *AdmissionCodeName(AdmissionCode c) {
#define RC_CODE(x)                                                             \
  case AdmissionCode::x:                                                       \
    return #x
  switch (c) {
    RC_CODE(Ok);
    RC_CODE(IncompleteScene);
    RC_CODE(InvalidRoot);
    RC_CODE(MissingGeometry);
    RC_CODE(MissingMaterial);
    RC_CODE(MissingImage);
    RC_CODE(UnsupportedEntity);
    RC_CODE(UnsupportedGeometry);
    RC_CODE(UnsupportedMaterial);
    RC_CODE(UnsupportedImage);
    RC_CODE(InvalidEvaluation);
    RC_CODE(InvalidIdentity);
    RC_CODE(CapacityUnconfigured);
    RC_CODE(CapacityExceeded);
    RC_CODE(CapacityExhausted);
    RC_CODE(ByteOverflow);
    RC_CODE(AllocationExhausted);
    RC_CODE(StaleCurrentRoot);
    RC_CODE(GpuBudgetExceeded);
    RC_CODE(SourceRevisionUnready);
  }
#undef RC_CODE
  return "UnknownAdmissionCode";
}
void FormatAdmissionError(const AdmissionError &e, char *out, size_t size) {
  if (!size)
    return;
  std::snprintf(out, size,
                "%s: root=%llu entity=%u generation=%llu observed=%llu "
                "limit=%llu: %s. %s",
                AdmissionCodeName(e.code),
                static_cast<unsigned long long>(e.root.root), e.entity.slot,
                static_cast<unsigned long long>(e.entity.generation),
                static_cast<unsigned long long>(e.observed),
                static_cast<unsigned long long>(e.limit), e.reason, e.action);
  if (e.countCapacity) {
    const size_t length = std::char_traits<char>::length(out);
    if (length < size)
      std::snprintf(out + length, size - length,
                    " [used=%llu additional=%llu required=%llu allowed=%llu]",
                    static_cast<unsigned long long>(e.used),
                    static_cast<unsigned long long>(e.additional),
                    static_cast<unsigned long long>(e.observed),
                    static_cast<unsigned long long>(e.limit));
  }
  if(e.context) {
    const size_t length=std::char_traits<char>::length(out);
    if(length<size)std::snprintf(out+length,size-length," [%s]",e.context->c_str());
  }
}
AdmissionError CheckCurrentRenderCapacity(RootStamp prepared, RootStamp current,
                                          const ScopedGpuCapacity &c) {
  auto fail = [&](AdmissionCode code, uint64_t observed, uint64_t limit,
                  const char *reason, const char *action) {
    return AdmissionError{code, current, {}, observed, limit, reason, action};
  };
  if (!current.Valid() || !prepared.Valid() || !(prepared == current))
    return fail(AdmissionCode::StaleCurrentRoot, prepared.root, current.root,
                "Prepared data does not represent the required current root",
                "Capture and prepare the current complete root; do not render "
                "the previous root");
  if (!c.limitBytes)
    return fail(AdmissionCode::CapacityUnconfigured, 0, 0,
                "No explicit scoped GPU limit was supplied",
                "Supply the prepared allocation scope and its limit; no "
                "whole-game VRAM default exists");
  if (!c.allocatorAvailable || !c.availableVersionSlots)
    return fail(AdmissionCode::CapacityExhausted, c.availableVersionSlots, 1,
                "Prepared GPU allocation/version capacity is unavailable",
                "Release completed retired resources or provide capacity; "
                "reject this attempt");
  if (c.requiredBytes >
      std::numeric_limits<uint64_t>::max() - c.liveAndRetiredBytes)
    return fail(AdmissionCode::ByteOverflow, c.requiredBytes,
                c.liveAndRetiredBytes, "Scoped GPU byte sum overflows",
                "Correct the scoped reservation accounting");
  const auto total = c.requiredBytes + c.liveAndRetiredBytes;
  if (total > c.limitBytes)
    return fail(AdmissionCode::GpuBudgetExceeded, total, c.limitBytes,
                "Scoped GPU reservation exceeds the supplied limit",
                "Provide capacity or reduce the complete scene; no retry or "
                "omission is performed");
  return {};
}
} // namespace renderer_clean
