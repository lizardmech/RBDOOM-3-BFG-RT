// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

// Precondition: source is a previously validated immutable indexed triangle
// range. Optional facing is per triangle. Optional cull bits are per vertex.
// Output is a separate caller-owned allocation, never borrowed source storage.
inline bool CopyAreaLightIndices(const uint16_t* source, size_t count,
    const uint8_t* facing, const uint8_t* cullBits,
    uint16_t* output, size_t capacity, size_t& written) {
    written = 0;
    if (!count) return true;
    if (!source || !output || capacity < count || count % 3) return false;
    if (!facing && !cullBits) {
        std::copy_n(source, count, output);
        written = count;
        return true;
    }
    for (size_t first = 0; first < count; first += 3) {
        if (facing && !facing[first / 3]) continue;
        const auto a = source[first];
        const auto b = source[first + 1];
        const auto c = source[first + 2];
        if (cullBits && (cullBits[a] & cullBits[b] & cullBits[c])) continue;
        output[written++] = a;
        output[written++] = b;
        output[written++] = c;
    }
    return true;
}
