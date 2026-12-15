// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace renderer_clean {
// Scoped observations and traversal disable control; never mint native ownership.
// Selection memo remains an explicit diagnostic experiment, default off.
struct NativeSceneTraversalDiagnostic {
  bool forceLegacySlotScans=false,enableSelectionInputMemo=false;
  // postCensusRowVisits records requested span extents; completed warm loops
  // reach exactly that extent. It is not a hardware memory-traffic counter.
  uint64_t guardSparseSlots=0,guardLegacySlots=0,captureSparseSlots=0,captureLegacySlots=0,
      postCensusRowVisits=0,activeRows=0,slotCapacity=0,selectionSparseRows=0,selectionLegacyRows=0,
      selectionMemoHits=0,selectionMemoSurfaces=0;
  uint64_t selectionRangeHits=0,selectionRangeOrdinals=0,censusRangeHits=0,censusRangeOrdinals=0;
  uint64_t bindingRangesBuilt=0;
  uint64_t registeredCensusRecipes=0,registeredCensusOwners=0,registeredCensusOrdinals=0,
      registeredCensusExceptions=0,registeredRecipeComparisonsSkipped=0;
};
inline thread_local NativeSceneTraversalDiagnostic *activeNativeSceneTraversalDiagnostic=nullptr;
class NativeSceneTraversalDiagnosticScope {
  NativeSceneTraversalDiagnostic *previous_;
public:
  explicit NativeSceneTraversalDiagnosticScope(NativeSceneTraversalDiagnostic &value) noexcept
    :previous_(activeNativeSceneTraversalDiagnostic){activeNativeSceneTraversalDiagnostic=&value;}
  ~NativeSceneTraversalDiagnosticScope(){activeNativeSceneTraversalDiagnostic=previous_;}
};
inline bool NativeSparseTraversalEnabled() noexcept {
  return !activeNativeSceneTraversalDiagnostic || !activeNativeSceneTraversalDiagnostic->forceLegacySlotScans;
}
inline bool NativeSelectionInputMemoEnabled() noexcept {
  return activeNativeSceneTraversalDiagnostic && activeNativeSceneTraversalDiagnostic->enableSelectionInputMemo;
}
} // namespace renderer_clean
