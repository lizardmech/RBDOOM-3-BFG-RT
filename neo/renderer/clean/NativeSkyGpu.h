// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <nvrhi/nvrhi.h>
#include <cstdint>
#include <memory>
#include "NativeSky.h"
#include "SceneState.h"
class idImage;
namespace renderer_clean {
struct AdmissionError;
bool NativeSkyEnabled();
bool CompiledVisibleSkyEnabled();
bool NativeSkyUploadTrackingEnabled();
// Filled only by the native command owner's actual same-queue submission.
// Capture never hands an unsubmitted ticket to workers.
struct NativeSkyWriteReceipt {
  nvrhi::CommandListHandle recording;
  uint64_t nativeDevice=0;
  uint64_t serial=0;
};
struct NativeSkyGpuBinding {
  nvrhi::TextureHandle texture;
  std::shared_ptr<const NativeSkyWriteReceipt> write;
  uint64_t identity=0,revision=0;
  bool ownedAllocation=false;
};
std::shared_ptr<const NativeSkyWriteReceipt> NativeSkyRecorded(nvrhi::ICommandList *);
void NativeSkySubmitted(nvrhi::ICommandList *,uint64_t);
uint64_t NativeSkyExecute(nvrhi::IDevice *,nvrhi::ICommandList *);
// One graphics-queue receipt covers every ordered list in this batch.
uint64_t NativeSkyExecuteBatch(nvrhi::IDevice *,nvrhi::ICommandList *const *,uint32_t count);
void NativeSkyDiscardUploads(); // Joined teardown/reset; never submits commands.
// CPU-side observation of this pool's Snapshot calls only. Face calls that
// returned were recorded; neither they nor a submission serial prove GPU completion.
struct NativeSkySnapshotProfile {
  uint64_t attempts=0,succeeded=0,failed=0,unknownOutcomes=0,elapsedUs=0;
  uint64_t cacheHits=0,cacheMisses=0,batches=0,faceAttempts=0,faceReturned=0;
  uint64_t logicalBytesAttempted=0,logicalBytesReturned=0,logicalBytesUnknown=0;
  uint64_t executeAttempts=0,executeReceipts=0,executeNoReceipt=0,executeUncertain=0,lastSerial=0;
};
// Logical mip-zero bytes in one face, not physical GPU transfer size.
bool NativeSkyLogicalFaceBytes(nvrhi::Format,uint32_t,uint32_t,uint64_t &) noexcept;
class NativeSkyGpuImage {
public:
  nvrhi::TextureHandle texture;
};
class NativeSkyPool {
  struct State;
  std::unique_ptr<State> state_;
public:
  NativeSkyPool();
  ~NativeSkyPool();
  AdmissionError Snapshot(nvrhi::IDevice *,const std::vector<const idImage *> &,const SkySettings &,RootStamp,
                          std::vector<std::shared_ptr<const NativeSkyImage>> &);
  void Poll();
  uint64_t LiveBytes()const;
  uint32_t LiveVersions()const;
  NativeSkySnapshotProfile SnapshotProfile()const noexcept;
  void ResetSnapshotProfile() noexcept;
};
} // namespace renderer_clean
