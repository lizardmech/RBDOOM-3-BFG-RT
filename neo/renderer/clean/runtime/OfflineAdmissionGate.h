// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../NativeAdmission.h"
// Only the isolated renderer fixture uses this carrier. No production budget
// value is selected by it. Measured requirements exclude command/upload/scratch,
// pipeline/driver allocations and every resource owned by the rest of the game.
struct OfflineAdmissionGate {
    renderer_clean::RootStamp prepared,current;
    renderer_clean::ScopedGpuCapacity capacity;
    renderer_clean::AdmissionError error;
    uint64_t measuredOwnedScopeBytes=0;
};
