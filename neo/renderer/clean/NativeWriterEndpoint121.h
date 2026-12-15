// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace renderer_clean {
class NativeWriterInbox121;
enum class NativeWriterInboxDomain121 : uint8_t;
enum class WriterCall121 : uint8_t {
  Unspecified, EntityAlias, LegacyMd5Pose, EntityChanged, EntityRemoved,
  ModelRevoked, ModelLoadCompleted, ImageInvalidated, MaterialChanged, SkinChanged
};
struct WriterEndpoint121 {
  uint64_t sequence = 0, incarnation = 0, thread = 0, writerCaptureRoot = 0;
  uint32_t slot = 0;
  int gameEntity = -1;
  NativeWriterInboxDomain121 domain{};
  WriterCall121 call = WriterCall121::Unspecified;
  bool cellPublished = false;
};
void RecordWriterEndpoint121(const NativeWriterInbox121 *, WriterEndpoint121) noexcept;
WriterEndpoint121 RefusedWriterEndpoint121(uint64_t root, uint64_t sequence) noexcept;
const char *WriterCallName121(WriterCall121) noexcept;

// Only this exact built-in callback parameter export carries a game identity.
extern thread_local int writerPoseGameEntity121;
}
