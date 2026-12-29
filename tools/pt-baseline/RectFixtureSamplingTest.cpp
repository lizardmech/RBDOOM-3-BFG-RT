// SPDX-License-Identifier: GPL-3.0-or-later
// Build the included module from RectFixtureSampling.slang via slangc -target cpp.
// Slang's CPU prelude lacks this opaque slot from the imported scene bindings.
// The fixture sampling control does not trace rays.
using RaytracingAccelerationStructure = void*;
#include "RectFixtureSampling.generated.h"
#include <cstdio>

int main() {
    uint32_t failures = UINT32_MAX;
    GlobalParams_0 params{};
    auto& result = params.failureCount_0;
    result.data = &failures;
    result.count = 1;
    ComputeVaryingInput group{};
    testSampling_Group(&group, nullptr, &params);
    std::printf("PT fixture shader control failures = %u\n", failures);
    return failures ? 1 : 0;
}
