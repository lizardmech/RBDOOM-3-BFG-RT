// SPDX-License-Identifier: GPL-3.0-or-later
#include "GpuContract.h"

namespace renderer_clean::gpu {

bool CompactAddress(const CompactStream& s, uint32_t index, uint32_t stride, uint32_t bytes, uint32_t& address) {
    address = 0;
    if ((stride != 4 && stride != 8 && stride != 12) || s.stride != stride ||
        (s.offset & 3) || s.offset > bytes || index >= s.count || index >= (bytes - s.offset) / stride)
        return false;
    address = s.offset + index * stride;
    return true;
}

bool ValidateCompactPool(const CompactPool& p, uint32_t pool) {
    if (pool >= PoolCount || (p.flags & ~15u) || (p.flags & 8u && pool != 3) ||
        (p.previousExtent != 0) != ((p.flags & 4u) != 0)) return false;
    std::array<uint64_t, AttributeCount + 1> begin{}, end{};
    for (uint32_t a = 0; a < AttributeCount; ++a) {
        const auto& s = p.streams[a];
        const bool optional = a == PreviousPosition || a == Color || a == NormalUv;
        const uint32_t expected = a == PreviousPosition ? p.previousExtent : p.extent;
        const bool enabled = a == PreviousPosition ? (p.flags & 4u) != 0 :
            a == Color ? (p.flags & 1u) != 0 : a == NormalUv ? (p.flags & 2u) != 0 : true;
        if (!expected || (optional && !enabled)) {
            if (s.count || s.offset != Absent) return false;
            continue;
        }
        if (s.count != expected || s.stride != Strides[a] || s.offset == Absent || (s.offset & 15u)) return false;
        begin[a] = s.offset;
        end[a] = begin[a] + uint64_t(s.count) * s.stride;
        if (end[a] > p.bytes) return false;
    }
    if (p.flags & 8u) {
        // Skin's exceptional N/T/B/color sidecar is a separate 64-byte stream.
        if (!(p.flags & 2u) || p.reserved1 != 64 || (p.reserved0 & 15u)) return false;
        begin[AttributeCount] = p.reserved0;
        end[AttributeCount] = uint64_t(p.reserved0) + uint64_t(p.extent) * 64;
        if (end[AttributeCount] > p.bytes) return false;
    } else if (p.reserved0 || p.reserved1) return false;
    for (size_t a = 0; a < end.size(); ++a)
        for (size_t b = 0; b < a; ++b)
            if (end[a] > begin[a] && end[b] > begin[b] && begin[a] < end[b] && begin[b] < end[a]) return false;
    return true;
}

bool CustomId(uint32_t pool, uint32_t ordinal, uint32_t rigidCount, uint32_t skinCount, uint32_t& id) {
    id = Absent;
    if (uint64_t(rigidCount) + skinCount + 2 > CustomIdLimit || pool >= PoolCount) return false;
    if (pool <= 1) {
        if (ordinal) return false;
        id = pool;
    } else {
        if (ordinal >= (pool == 2 ? rigidCount : skinCount)) return false;
        id = 2 + ordinal + (pool == 3 ? rigidCount : 0);
    }
    return true;
}

bool ResolveLocalTriangle(const SceneGeometry& g, uint32_t primitive, Uint4 counts,
    const std::vector<uint32_t>& indices, std::array<uint32_t, 3>& localVertices) {
    localVertices = {};
    if (g.attributePool >= PoolCount || primitive >= g.primitiveCount || primitive > UINT32_MAX / 3 ||
        counts.y > indices.size() || !RangeValid(g.indexBase, g.indexCount, counts.y) ||
        !RangeValid(primitive * 3, 3, g.indexCount)) return false;
    for (uint32_t base : { g.positionBase, g.normalBase, g.tangentBase, g.bitangentBase, g.uvBase, g.colorBase, g.colorAddBase })
        if (!RangeValid(base, g.vertexCount, counts.x)) return false;
    const uint32_t first = g.indexBase + primitive * 3;
    std::array<uint32_t, 3> result = { indices[first], indices[first + 1], indices[first + 2] };
    for (uint32_t vertex : result) if (vertex >= g.vertexCount) return false;
    localVertices = result;
    return true;
}

} // namespace renderer_clean::gpu
