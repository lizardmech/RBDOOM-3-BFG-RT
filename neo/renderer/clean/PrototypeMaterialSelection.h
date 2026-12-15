// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstddef>
#include <unordered_map>
class idMaterial;
class idImage;
namespace renderer_clean {
// Borrowed native results: consume only inside the serial native capture lease.
// Images/registers become owned through the existing admission/provider boundary.
struct PrototypeMaterialSelection {
  const idImage *diffuse=nullptr,*normal=nullptr,*specular=nullptr,*coverage=nullptr,*emission=nullptr,*sky=nullptr;
  int diffuseStage=-1,normalStage=-1,specularStage=-1,coverageStage=-1,alphaTestStage=-1,emissionStage=-1,skyStage=-1;
  int normalMatrixStage=-1; // First matrix-bearing bump, independent of normal-image selection.
  bool hasAlphaTest=false,emissive=false,lightCandidate=false,hasFallbackAlbedo=false;
  bool detailDecal=false,additiveDecal=false,forceFallback=false,absorbingBlack=false;
  uint32_t emissionChoices=0;
  float alphaCutoff=0,emissionColor[4]{0,0,0,1},skyColor[4]{1,1,1,1},fallbackAlbedo[4]{};
  uint32_t SelectedSurfaceStageCount() const;
  bool SurfaceStage(int i) const {return i==diffuseStage || i==normalStage || i==specularStage || i==coverageStage;}
};
PrototypeMaterialSelection SelectPrototypeMaterial(const idMaterial *);
// Same reference selector, accelerated by the native declaration's own
// invalidated memo. Consume under the joined native serial read lease only.
PrototypeMaterialSelection CapturePrototypeMaterialSelection(const idMaterial *);
// Optional bounded accelerator for one uninterrupted serial native capture.
// No loading, callbacks, native mutation, cross-frame reuse or worker handoff.
class NativeMaterialCaptureSelections {
public:
  struct MaterialDiagnostic {
    const char *reason = nullptr;
    int policy = -1; // A computed null reason is a successful classification.
  };

private:
  struct Entry {
    PrototypeMaterialSelection selection;
    MaterialDiagnostic diagnostic;
  };
  struct DiagnosticKey {
    const void *entity;
    int surface;
    bool preview;
    bool operator==(const DiagnosticKey &b)const{return entity==b.entity && surface==b.surface && preview==b.preview;}
  };
  struct DiagnosticHash {
    size_t operator()(const DiagnosticKey &k)const {
      return (std::hash<const void*>{}(k.entity)>>3)^(size_t(uint32_t(k.surface))*16777619u)^size_t(k.preview);
    }
  };
  static_assert(sizeof(DiagnosticKey)<=32,"Covered by per-root 768-byte capture scratch allowance");
  std::size_t limit_;
  static_assert(sizeof(Entry) < 768, "Material entry fits the existing scratch allowance");
  std::unordered_map<const idMaterial *,Entry> values_;
  bool reuseMaterialDiagnostics_ = false;
  Entry *FindOrInsertEntry(const idMaterial *);
  std::unordered_map<DiagnosticKey,const char*,DiagnosticHash> diagnostics_;
  friend class NativeMaterialCaptureSelectionScope;
public:
  explicit NativeMaterialCaptureSelections(std::size_t limit):limit_(limit){}
  // Advisory direct-container requests for the pinned STL only; children and
  // native declaration-owned memos remain independently owned.
  static uint64_t AuditScratchBytes(uint64_t limit) noexcept;
  NativeMaterialCaptureSelections(const NativeMaterialCaptureSelections &)=delete;
  const PrototypeMaterialSelection *FindOrInsert(const idMaterial *);
  PrototypeMaterialSelection Select(const idMaterial *);
  PrototypeMaterialSelection SelectForDiagnostic(const idMaterial *, MaterialDiagnostic *&);
  // Called only around the checked census, before any value producers run.
  void EnableMaterialDiagnosticReuse(bool enabled) { reuseMaterialDiagnostics_ = enabled; }
  bool MaterialDiagnosticReuseEnabled() const { return reuseMaterialDiagnostics_; }
  // Optional preview decisions only, inside the active joined serial scope.
  // Reasons are static literals; neither keys nor outcomes survive that scope.
  bool FindDiagnostic(const void *entity,int surface,bool preview,const char *&reason);
  void RememberDiagnostic(const void *entity,int surface,bool preview,const char *reason);
};
// Join the existing capture-layer memos for one uninterrupted serial root.
// Construct only after any source preparation/loading. No native mutation may
// occur in this scope; nested scopes restore the previous owner on all exits.
// Exhaustion remains optional: each consumer can fall back to its local memo.
class NativeMaterialCaptureSelectionScope {
  NativeMaterialCaptureSelections *previous_;
public:
  explicit NativeMaterialCaptureSelectionScope(NativeMaterialCaptureSelections &);
  ~NativeMaterialCaptureSelectionScope();
  NativeMaterialCaptureSelectionScope(const NativeMaterialCaptureSelectionScope &)=delete;
  NativeMaterialCaptureSelectionScope &operator=(const NativeMaterialCaptureSelectionScope &)=delete;
};
}
