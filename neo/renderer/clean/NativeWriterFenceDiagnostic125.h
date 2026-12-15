// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace renderer_clean {
enum class NativeWriterFenceReason125 : uint8_t {
  None, InboxMissing, InboxInvalid, SequenceUnavailable, SequenceChanged,
  AttemptDeclUnavailable, DeclUnavailable, DeclChanged
};
inline const char *NativeWriterFenceReasonName125(NativeWriterFenceReason125 reason) noexcept {
  switch(reason) {
    case NativeWriterFenceReason125::None:return "None";
    case NativeWriterFenceReason125::InboxMissing:return "InboxMissing";
    case NativeWriterFenceReason125::InboxInvalid:return "InboxInvalid";
    case NativeWriterFenceReason125::SequenceUnavailable:return "SequenceUnavailable";
    case NativeWriterFenceReason125::SequenceChanged:return "SequenceChanged";
    case NativeWriterFenceReason125::AttemptDeclUnavailable:return "AttemptDeclUnavailable";
    case NativeWriterFenceReason125::DeclUnavailable:return "DeclUnavailable";
    case NativeWriterFenceReason125::DeclChanged:return "DeclChanged";
  }
  return "Unknown";
}
// Copied failure scalars only; no native address, ownership or acceptance
// authority. Mask1=Valid,2=Sequence,4=Ready actually evaluated by the guard.
// Raw/post fields are later observations, NOT the values that caused failure.
struct NativeWriterFenceDiagnostic125 {
  NativeWriterFenceReason125 reason=NativeWriterFenceReason125::None;
  bool failed=false,inboxPresent=false,guardValid=false,postValid=false,pendingFound=false;
  uint8_t evaluatedMask=0;
  uint64_t expectedSequence=0,guardSequence=0,expectedDecl=0,guardDecl=0;
  uint64_t postRawSequence=0,postInboxWriters=0,postDeclVersion=0;
  uint32_t postDeclWriters=0,pendingDomain=UINT32_MAX;
  uint64_t pendingVersion=0,pendingAcknowledged=0;
};
} // namespace renderer_clean
