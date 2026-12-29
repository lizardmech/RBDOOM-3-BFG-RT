// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GpuContract.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace renderer_clean {

struct SkinnedTriangleData {
  std::vector<gpu::TriangleFact> primaryFacts;
  std::vector<gpu::CandidatePolicy> candidatePolicies;
  std::vector<uint32_t> routeTriangles; // nine words per primitive
  static constexpr size_t BytesPerTriangle =
      sizeof(gpu::TriangleFact) + sizeof(gpu::CandidatePolicy) + 9 * sizeof(uint32_t);
};

// Local primitive numbers depend on the immutable, ordered material variant.
// A shared index slice alone does not imply shared materials or shadow policy.
struct SkinnedTriangleLayout {
  struct Range {
    std::shared_ptr<const SkinnedTriangleData> variant;
    uint32_t base, count;

    template<class Buffer, class Write>
    bool Upload(uint32_t extent, const Buffer &facts, const Buffer &routes, const Buffer &policies,
                Write write) const {
      if (!variant || base > extent || count > extent - base ||
          variant->primaryFacts.size() != count || variant->candidatePolicies.size() != count ||
          variant->routeTriangles.size() != size_t(count) * 9u)
        return false;
      auto emit = [&](const Buffer &dst, const void *src, size_t stride) {
        write(dst, src, size_t(count) * stride, size_t(base) * stride);
      };
      emit(facts, variant->primaryFacts.data(), sizeof(gpu::TriangleFact));
      emit(routes, variant->routeTriangles.data(), 9u * sizeof(uint32_t));
      emit(policies, variant->candidatePolicies.data(), sizeof(gpu::CandidatePolicy));
      return true;
    }
  };
  std::vector<Range> ranges;
  uint32_t extent = 0;
  uint32_t instanceTriangles = 0;

  // Admission can still fail during pose or output allocation. Do not charge
  // this range until the instance is actually included in the packet.
  bool Plan(const SkinnedTriangleData *variant, uint32_t count,
            uint32_t maxActive, uint32_t maxMetadata, uint32_t &base) const {
    if (!variant || instanceTriangles > maxActive || count > maxActive - instanceTriangles)
      return false;
    for (const auto &r : ranges) {
      if (r.variant.get() == variant) {
        base = r.base;
        return count == r.count;
      }
    }
    base = extent;
    return extent <= maxMetadata && count <= maxMetadata - extent;
  }

  void Include(const std::shared_ptr<const SkinnedTriangleData> &variant, uint32_t base, uint32_t count) {
    if (base == extent && count) {
      ranges.push_back({variant, base, count});
      extent += count;
    }
    instanceTriangles += count;
  }
};

// Only a retired flight can be recorded. Never trust a partially written or
// rejected command list. Weak ownership also rules out address reuse on reload.
class SkinnedTriangleResidency {
  struct Resident {
    std::weak_ptr<const SkinnedTriangleData> variant;
    uint32_t base = 0, count = 0;
  };
  std::vector<Resident> entries;
  bool accepted = false;
public:
  template<class Write>
  void Record(const SkinnedTriangleLayout &layout, Write write) {
    const bool reuse = accepted;
    accepted = false;
    entries.resize(layout.ranges.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
      const auto &r = layout.ranges[i];
      auto &old = entries[i];
      if (reuse && old.base == r.base && old.count == r.count && old.variant.lock() == r.variant)
        continue;
      write(r);
      old = {r.variant, r.base, r.count};
    }
  }

  void Submitted() noexcept { accepted = true; }
};

} // namespace renderer_clean
