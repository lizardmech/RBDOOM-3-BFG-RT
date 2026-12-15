// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace renderer_clean {
// Fixed scoped observations/control. Control only disables optional native
// input/binding reuse; it cannot grant producer or publication authority.
struct NativeOwnedInstanceDiagnostic {
  bool forceLegacyReconciliation=false;
  uint64_t closedRows=0,guardHits=0,currentHits=0,compares=0,comparedBytes=0,
      copies=0,copiedBytes=0,baseBindingHits=0,dependencyBindingHits=0,finalRawRechecks=0;
};
inline thread_local NativeOwnedInstanceDiagnostic *activeNativeOwnedInstanceDiagnostic=nullptr;
class NativeOwnedInstanceDiagnosticScope {
  NativeOwnedInstanceDiagnostic *previous_;
public:
  explicit NativeOwnedInstanceDiagnosticScope(NativeOwnedInstanceDiagnostic &value) noexcept
    :previous_(activeNativeOwnedInstanceDiagnostic){activeNativeOwnedInstanceDiagnostic=&value;}
  ~NativeOwnedInstanceDiagnosticScope(){activeNativeOwnedInstanceDiagnostic=previous_;}
  NativeOwnedInstanceDiagnosticScope(const NativeOwnedInstanceDiagnosticScope&)=delete;
  NativeOwnedInstanceDiagnosticScope& operator=(const NativeOwnedInstanceDiagnosticScope&)=delete;
};
inline bool NativeOwnedInstanceReuseEnabled() noexcept {
  return !activeNativeOwnedInstanceDiagnostic || !activeNativeOwnedInstanceDiagnostic->forceLegacyReconciliation;
}
}
