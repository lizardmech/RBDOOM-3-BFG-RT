// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
class idRenderEntityLocal;
class idRenderLightLocal;
class idMaterial;
namespace renderer_clean {
class NativeMaterialCaptureSelections;
struct CensusMaterialCounts127 {
    uint64_t classified = 0;
    uint64_t reused = 0;
    bool measured = false;
    bool reuseRequested = false;
};
class CensusMaterialProfile127 {
public:
    CensusMaterialProfile127(bool measure, bool reuseRequested) noexcept;
    ~CensusMaterialProfile127() { Finish(); }
    void Finish() noexcept;
};
CensusMaterialCounts127 LastCensusMaterialCounts127() noexcept;
// One current owner on the serial census. An effective null is a real result.
struct NativeResolvedRemaps {
  const void *recipe;
  const idMaterial *(*effective)(const void *,int) noexcept;
};
// Attempt-local result for the checked census's uninterrupted native visit.
struct CensusDiagnosticSelection {
  enum class Scan { NotTested, Empty, AllOmitted, FirstSupported };
  const char *reason = nullptr;
  Scan scan = Scan::NotTested;
  int firstSupported = -1;
};
// Only registration callers that already own a positively selected ordinal.
bool StaticDiagnosticRegisteredOwner(const idRenderEntityLocal &,bool);
CensusDiagnosticSelection StaticDiagnosticCensus(const idRenderEntityLocal &, bool,
    NativeMaterialCaptureSelections &, const NativeResolvedRemaps *);
const char *StaticDiagnosticCensusSurface(const idRenderEntityLocal &, int, bool,
    NativeMaterialCaptureSelections &, const NativeResolvedRemaps *);
const char *StaticDiagnosticExcludeResolved(const idRenderEntityLocal &, bool,
    NativeMaterialCaptureSelections *,const NativeResolvedRemaps &);
const char *StaticDiagnosticSurfaceExcludeResolved(const idRenderEntityLocal &,int,bool,
    NativeMaterialCaptureSelections *,const NativeResolvedRemaps &);
// Explicit selected-subset policy. Core preview keeps missing/defaulted/unready
// otherwise-required inputs for normal admission to reject, never omission.
// The default preserves the separately approved finite diagnostic policy.
const char *StaticDiagnosticExclude(const idRenderEntityLocal &, bool corePreview = false,NativeMaterialCaptureSelections *selections=nullptr);
const char *StaticDiagnosticSurfaceExclude(const idRenderEntityLocal &,
                                           int ordinal, bool corePreview = false,NativeMaterialCaptureSelections *selections=nullptr);
// Actual idLight enumeration must still validate its certificate even when an
// external replacement occupies the same native slot. Never omit that error.
const char *StaticDiagnosticExclude(const idRenderLightLocal &, bool corePreview = false,
                                    bool actualGameLight = false);
} // namespace renderer_clean
