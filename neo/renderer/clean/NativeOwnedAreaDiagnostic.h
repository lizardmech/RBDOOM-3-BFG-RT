// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include "NativeGeometryWitnessDiagnostic.h"
namespace renderer_clean {
// Fixed optional observations; no retained owners or freshness authority.
struct NativeOwnedAreaDiagnostic {
  struct Site {uint64_t reusedModels=0,reusedVertices=0,reusedIndices=0,firstMatches=0;};
  std::array<Site,2> sites{};
  bool forceLegacyReconciliation=false; // Only disables optional authority for matched controls.
};
inline thread_local NativeOwnedAreaDiagnostic *activeNativeOwnedAreaDiagnostic=nullptr;
class NativeOwnedAreaDiagnosticScope {
  NativeOwnedAreaDiagnostic *previous_;
public:
  explicit NativeOwnedAreaDiagnosticScope(NativeOwnedAreaDiagnostic &value) noexcept
    :previous_(activeNativeOwnedAreaDiagnostic){activeNativeOwnedAreaDiagnostic=&value;}
  ~NativeOwnedAreaDiagnosticScope(){activeNativeOwnedAreaDiagnostic=previous_;}
  NativeOwnedAreaDiagnosticScope(const NativeOwnedAreaDiagnosticScope&)=delete;
  NativeOwnedAreaDiagnosticScope& operator=(const NativeOwnedAreaDiagnosticScope&)=delete;
};
}
