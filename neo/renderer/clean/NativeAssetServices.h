// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeWorldAdmission.h"
class idRenderModelManager;
class idImageManager;
class idRenderModelStatic;
class idRenderModel;
namespace renderer_clean {
class NativeSkyPool;
class NativeMaterialCaptureSelections;
class CaptureOwnerMemo;
class NativeRetainedScene;
struct SupportedNativeSource {
  idRenderModelStatic *model = nullptr;
  idImage *image = nullptr;
  std::string admittedModelName;
  std::vector<idImage *> materialImages; // Explicit admitted image owners; no
                                         // discovery/load in Capture.
  std::vector<idImage *> packagedImages; // Explicit subset, no source fallback.
  std::vector<idImage *> skyImages; // Native GPU owners, never disk-derived CPU substitutes.
};
struct NativeAssetBudgets {
  uint32_t maxSources = 0, imageSlots = 0;
  uint64_t metadataBytes = 0, modelFileBytes = 0, imagePixels = 0,
           imageBytes = 0, captureScratchBytes = 0;
  NativeAdmissionLimits admission;
  std::shared_ptr<NativeSkyPool> sky;
};
struct NativeAssetCaptureCapacity {
  uint64_t retainedOwnedPayloadBytes = 0;
  uint32_t availableRootSlots = 0;
  bool rootView = false; // Joined root-view caller, not inferred from a view ID.
};
// Opt-in adapter over already-running native registry/import/CPU-image service
// ownership. No global init/shutdown, asset destruction, discovery or retries.
class NativeAssetServices {
  friend class NativeFrontendViewBorrow96;
  friend class NativeRetainedScene;
  // Joined serial owner helper, not a partial complete-root capture API.
  AdmissionError BindEntity122(RootStamp,const idRenderEntityLocal &,
      NativeMaterialCaptureSelections &,NativeWorldSource &,CaptureOwnerMemo &,
      uint64_t &,uint64_t &);
  AdmissionError PrepareNewRigidOwners(const uint32_t *work,uint32_t count);
  NativeWorldMembership &world_;
  idRenderModelManager &models_;
  idImageManager &images_;
  NativeAssetBudgets budgets_;
  std::vector<SupportedNativeSource> supported_;
  std::vector<uint64_t> sourceIdentities_; // Native lifecycle identity, not address/name.
  struct SourceSearch { const idRenderModel *model; size_t index; };
  std::vector<SourceSearch> sourceIndex_;
  void IndexSource(const idRenderModel *, size_t);
  uint64_t metadataBytes_ = 0;
  size_t SourceIndex(const idRenderModel *) const;
  bool ownsProvider_ = false;

public:
  NativeAssetServices(NativeWorldMembership &world,
                      idRenderModelManager &models, idImageManager &images)
      : world_(world), models_(models), images_(images) {}
  ~NativeAssetServices();
  AdmissionError Attach(const SupportedNativeSource *, uint64_t count,
                        const NativeAssetBudgets &);
  AdmissionError Preload(uint32_t source);
  AdmissionError PreloadImage(uint32_t source, uint32_t image);
  // Serial preparation before capture: completed new rigid/opt-in MD5 owners.
  // No model loads, callbacks, retries or whole-set reattach.
  AdmissionError PrepareNewRigidOwners();
  // Immutable authority copied at attachment, never a per-capture override.
  uint64_t NativeTableSampleCapacity() const noexcept { return budgets_.admission.maxNativeTableSamples; }
  bool SkyAttachmentMatches(const NativeAssetBudgets &) const noexcept;
  AdmissionError ValidateSkyBinding(const idRenderModel *,const idImage *,RootStamp,InstanceHandle) const;
  // Same attached pool/device/control phase used by reference capture. Inputs
  // must retain their individual model authorization; this is not a union grant.
  AdmissionError SnapshotCurrentSky(RootStamp,const std::vector<const idImage *> &,
      SkySettings &,std::vector<std::shared_ptr<const NativeSkyImage>> &);
  AdmissionError Capture(uint64_t root, const renderView_s &,
                         NativeAssetCaptureCapacity,
                         std::shared_ptr<const OwnedNativeRoot> &,
                         const NativeGameLightSet * = nullptr,
                         const NativePortalRequest * = nullptr);
};
} // namespace renderer_clean
