// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeSourceLifecycle.h"
#include "NativeWriterPublication120.h"
#include "NativeWorldAdmission.h"
class idRenderModel;
namespace renderer_clean {
struct NativeSourceQuarantineTestAccess;
class NativeImageSelectorDependency;
class NativeDeclBindingLink;
struct NativeImageSelectorFacts;
// One fixed preloaded set. World membership owns this provider; actual native
// objects own lifecycle states. No name cache, eviction, loads on Bind or
// retry.
class NativeSourceProvider {
  friend class NativeWorldMembership;
  friend class NativeRetainedScene;
  // Optional post-commit enrollment of the already charged retained receipt.
  // Weak only: it cannot extend a retired factory or bypass root rollback.
  void PublishWriterGeometry120(const idRenderModel *,
      const std::shared_ptr<const native_frontend::GeometryRevision> &) noexcept;
  struct WriterGeometryPlan120 {
    std::shared_ptr<NativeModelSourceLife> life;
    bool complete=false,sameEpoch=false;
  };
  WriterGeometryPlan120 PlanWriterGeometry120(const idRenderModel *,
      const std::shared_ptr<const native_frontend::GeometryRevision> &) const noexcept;
  NativeWriterRoute120 PreviewWriterGeometry120(const idRenderModel *,
      const std::shared_ptr<const native_frontend::GeometryRevision> &,SourceKey) const noexcept;
  friend struct NativeSourceQuarantineTestAccess;
  struct Model {
    idRenderModelStatic *native = nullptr;
    std::weak_ptr<NativeModelSourceLife> life;
  };
  struct Image {
    idImage *native = nullptr;
    std::weak_ptr<NativeImageSourceLife> life;
  };
  void EnableWriterPublications120();
  void AttachWriterInbox121(const std::shared_ptr<NativeWriterInbox121> &);
  std::weak_ptr<NativeWriterInbox121> writerInbox121_;
  bool TrackConsumer121(const std::shared_ptr<NativeImageSourceLife> &,const std::shared_ptr<NativeModelSourceLife> &);
  bool writerPublications120_ = false; // No current game path enables this boundary.
  std::vector<Model> models_;
  std::vector<Image> images_;
  // Search keys only. Every result still locks the registered native lifecycle
  // state and checks current ownership/aliveness; no revision/product is
  // cached.
  struct Index {
    const void *native;
    uint32_t slot;
  };
  std::vector<Index> modelIndex_, imageIndex_;
  static void SetIndex(std::vector<Index> &, const void *, uint32_t);
  static uint32_t FindIndex(const std::vector<Index> &, const void *, size_t *);
  std::shared_ptr<NativeModelSourceLife> LookupModel(const idRenderModel *,
                                                     size_t * = nullptr) const;
  std::shared_ptr<NativeImageSourceLife> LookupImage(const idImage *,
                                                     size_t * = nullptr) const;
  // Internal mismatch response only. The caller must hold the real joined
  // native lease and provide this provider's exact live source incarnation.
  AdmissionError QuarantineModel(const idRenderModel *, SourceKey) noexcept;
  SourceKey FileBinaryBindingSource(const idRenderModel *) const noexcept;

public:
  NativeSourceProvider(uint32_t models, uint32_t images,
      const std::shared_ptr<NativeWriterInbox121> &inbox={})
      : writerInbox121_(inbox),models_(models),images_(images) {
    modelIndex_.reserve(models);
    imageIndex_.reserve(images);
  }
  static uint64_t LookupIndexPayloadBytes(uint32_t models, uint32_t images) {
    return (uint64_t(models) + images) * sizeof(Index);
  }
  ~NativeSourceProvider();
  AdmissionError Track(idRenderModelStatic &);
  AdmissionError Track(idImage &);
  AdmissionError LoadImageCpu(idImage &, uint64_t maxPixels, uint64_t maxBytes,
                              bool packaged = false, bool allowProjectedZeroBorder = false);
  AdmissionError Bind(InstanceHandle, RootStamp, const idRenderModel *,
                      const idImage *, NativeWorldSource &,
                      bool completedPreparation = false);
  AdmissionError
  Publish(const std::shared_ptr<const native_frontend::Products> &,
          const idImage *);
  std::shared_ptr<const native_frontend::SourceRevision>
  Published(const idRenderModel *) const;
  SourceKey ModelKey(const idRenderModel *) const;
  AdmissionError ObserveImageConsumer121(const idRenderModel *,const idImage *);
  // Explicit opt-in, with caller-owned storage. A successful observation
  // leaves the native pixel registration, image key and readiness alone.
  bool TryObserveImageSelector(const idRenderModel *,SourceKey,const idImage *,int defaultAnisotropy,
      NativeImageSelectorDependency &);
  bool TryObserveImageSelector(const idRenderModel *,SourceKey,const idImage *,int defaultAnisotropy,
      NativeImageSelectorDependency &,void *,void (*)(void *) noexcept);
  bool ReadImageSelector(const NativeImageSelectorDependency &,int defaultAnisotropy,
      NativeImageSelectorFacts &) const;
  bool TryObserveMaterialBinding(const idRenderModel *,SourceKey,const idMaterial *,NativeDeclBindingLink &);
  bool TryObserveMaterialBinding(const idRenderModel *,SourceKey,const idMaterial *,NativeDeclBindingLink &,
      void *,void (*)(void *) noexcept);
  bool TryObserveSkinBinding(const idRenderModel *,SourceKey,const idDeclSkin *,NativeDeclBindingLink &);
  bool TryObserveSkinBinding(const idRenderModel *,SourceKey,const idDeclSkin *,NativeDeclBindingLink &,
      void *,void (*)(void *) noexcept);
  uint32_t WriterSourceSlot121(const idRenderModel *model) const {return FindIndex(modelIndex_,model,nullptr);}
  NativeMeshPublication120 MeshPublication120(const idRenderModel *) const;

  bool ModelReady(const idRenderModel *) const;
  bool ImageReady(const idImage *) const;
  // The caller holds the joined owner during lookup. The completed payload
  // thereafter has its own lifetime, independent of the native image slot.
  std::shared_ptr<const native_frontend::Image> OwnReadyImage(const idImage *) const;
  AdmissionError
  BindSurfaces(InstanceHandle, RootStamp, const idRenderModel *,
               const std::vector<const idImage *> &, NativeWorldSource &,
               const std::vector<const idImage *> *normals = nullptr,
               const std::vector<const idImage *> *specular = nullptr,
               bool diagnosticSurfaceSelection = false,
               const std::vector<const idImage *> *coverage = nullptr,
      const std::vector<const idImage *> *emission = nullptr,
      const std::vector<const idImage *> *sky = nullptr);
  AdmissionError PublishGeometry(
      const std::shared_ptr<const native_frontend::GeometryRevision> &);
  native_frontend::ImageRevision ImageKey(const idImage *) const;
  static native_frontend::ImageRevision PeekImageRevision(const idImage *) noexcept;
  // Export reads use the packaged source without touching tracked image owners.
  static std::shared_ptr<const native_frontend::Image> ReadMaterialMapSource(const idImage &, uint32_t maxSide = 1024,
      bool allowZeroBorder = false, uint64_t pixelLimit = UINT64_MAX);
};
} // namespace renderer_clean
