// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone C++17 control for the renderer's packet layout and flight residency.
// Use CPU destinations for the actual triangle stream writes, without a Vulkan device.
#include "../../neo/renderer/clean/SkinnedTriangleTables.h"
#include <cstring>
#include <array>
#include <iostream>
#include <stdexcept>

using namespace renderer_clean;

#define REQUIRE(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
using Variant = std::shared_ptr<const SkinnedTriangleData>;
static Variant NewVariant(uint32_t count, uint32_t material) {
  struct Owner { SkinnedTriangleData tables; };
  auto owner = std::make_shared<Owner>();
  auto &v = owner->tables;
  for (uint32_t i = 0; i < count; ++i) {
    v.primaryFacts.push_back({material, material + 1, 2u, i});
    v.routeTriangles.insert(v.routeTriangles.end(), {i, UINT32_MAX, material + 1, material, 2u, 0, 0, 0, 0});
    v.candidatePolicies.push_back({material, 2u, i % 2, i});
  }
  return {owner, &v};
}

static uint32_t Add(SkinnedTriangleLayout &packet, const Variant &v, uint32_t count) {
  uint32_t base;
  REQUIRE(packet.Plan(v.get(), count, 1572864, 524288, base));
  packet.Include(v, base, count);
  return base;
}

static uint64_t Record(SkinnedTriangleResidency &flight, const SkinnedTriangleLayout &packet) {
  uint64_t bytes = 0;
  flight.Record(packet, [&](const SkinnedTriangleLayout::Range &r) {
    REQUIRE(r.variant && r.base + r.count <= packet.extent);
    const size_t strides[] = {16, 36, 16};
    int writes = 0;
    REQUIRE(r.Upload(packet.extent, 0, 1, 2, [&](int dst, const void *data, size_t size, size_t offset) {
      REQUIRE(data && dst == writes++ && offset == strides[dst] * r.base && size == strides[dst] * r.count);
      bytes += size;
    }));
    REQUIRE(writes == 3);
  });
  return bytes;
}

int main() {
  SkinnedTriangleLayout crowd;
  constexpr uint32_t bodyTris = 97215, helmetTris = 26058;
  auto body = NewVariant(bodyTris, 11), helmet = NewVariant(helmetTris, 22), custom = NewVariant(bodyTris, 33);
  for (int i = 0; i < 10; ++i) {
    REQUIRE(Add(crowd, body, bodyTris) == 0);
    REQUIRE(Add(crowd, helmet, helmetTris) == bodyTris);
  }
  REQUIRE(crowd.ranges.size() == 2 && crowd.extent == 123273 && crowd.instanceTriangles == 1232730);
  std::array<SkinnedTriangleResidency, 4> flights;
  const uint64_t payload = 68ull * crowd.extent;
  for (auto &flight : flights) {
    REQUIRE(Record(flight, crowd) == payload);
    flight.Submitted();
  }
  for (auto &flight : flights) {
    REQUIRE(Record(flight, crowd) == 0);
    flight.Submitted();
  }

  // Same geometry, different material owner. A failed attempt cannot seed a hit.
  SkinnedTriangleLayout mixed = crowd;
  REQUIRE(Add(mixed, custom, bodyTris) == crowd.extent);
  REQUIRE(Record(flights[0], mixed) == 68ull * bodyTris);
  REQUIRE(Record(flights[0], mixed) == 68ull * mixed.extent);
  flights[0].Submitted();
  REQUIRE(Record(flights[1], crowd) == 0);
  flights[1].Submitted();
  REQUIRE(Record(flights[0], mixed) == 0);
  flights[0].Submitted();

  // Resolve first/last primitives through the same three buffers used by the GPU.
  std::vector<unsigned char> dst[3];
  const size_t stride[] = {16, 36, 16};
  for (int i = 0; i < 3; ++i) dst[i].resize(mixed.extent * stride[i]);
  for (auto &r : mixed.ranges) {
    REQUIRE(r.Upload(mixed.extent, 0, 1, 2, [&](int i, const void *data, size_t size, size_t offset) {
      REQUIRE(size + offset <= dst[i].size());
      std::memcpy(dst[i].data() + offset, data, size);
    }));
  }
  auto word = [&](int stream, size_t row, size_t index) {
    uint32_t x;
    std::memcpy(&x, dst[stream].data() + stride[stream] * row + index * 4, 4);
    return x;
  };
  for (size_t i = 0; i < 3; ++i) {
    const auto &r = mixed.ranges[i];
    for (uint32_t prim : {0u, r.count - 1u}) {
      const size_t row = r.base + prim;
      REQUIRE(word(0,row,3) == prim && word(1,row,0) == prim && word(2,row,3) == prim);
      REQUIRE(word(0,row,0) == 11 * (i+1) && word(1,row,3) == word(0,row,0) && word(2,row,0) == word(0,row,0));
    }
  }
  const auto noWrites = [](int, const void*, size_t, size_t) { throw std::runtime_error("invalid write"); };
  REQUIRE(!mixed.ranges.back().Upload(mixed.extent - 1, 0, 1, 2, noWrites));
  auto malformed = mixed.ranges.back();
  malformed.count--;
  REQUIRE(!malformed.Upload(mixed.extent, 0, 1, 2, noWrites));

  // Dense reordering changes offsets even with identical primitive totals.
  SkinnedTriangleLayout swapped;
  REQUIRE(Add(swapped, helmet, helmetTris) == 0);
  REQUIRE(Add(swapped, body, bodyTris) == helmetTris);
  REQUIRE(Record(flights[0], swapped) == payload);
  flights[0].Submitted();
  auto reload = NewVariant(bodyTris, 44);
  SkinnedTriangleLayout replaced;
  Add(replaced, helmet, helmetTris);
  Add(replaced, reload, bodyTris);
  REQUIRE(Record(flights[0], replaced) == 68ull * bodyTris);
  flights[0].Submitted();
  // A partial write exception invalidates the whole in-progress proof.
  bool failed = false;
  try {
    flights[0].Record(crowd, [](const auto &) { throw std::runtime_error("injected"); });
  } catch (const std::runtime_error &) { failed = true; }
  REQUIRE(failed && Record(flights[0], replaced) == payload);
  flights[0].Submitted();
  REQUIRE(Record(flights[0], {}) == 0);
  flights[0].Submitted();
  REQUIRE(Record(flights[0], crowd) == payload);

  uint32_t base;
  REQUIRE(!crowd.Plan(body.get(), bodyTris, crowd.instanceTriangles, crowd.extent, base));
  REQUIRE(!crowd.Plan(custom.get(), 1, UINT32_MAX, crowd.extent, base));
  REQUIRE(!crowd.Plan(body.get(), bodyTris - 1, UINT32_MAX, UINT32_MAX, base));
  REQUIRE(crowd.Plan(body.get(), bodyTris, crowd.instanceTriangles + bodyTris, crowd.extent, base));
  REQUIRE(base == 0);
  REQUIRE(crowd.Plan(custom.get(), 1, UINT32_MAX, crowd.extent + 1, base));
  REQUIRE(base == crowd.extent && crowd.ranges.size() == 2); // failed pose allocation before Include
  REQUIRE(!crowd.Plan(custom.get(), UINT32_MAX, UINT32_MAX, UINT32_MAX, base));
  std::cout << "PASS 10 body/helmet pairs: " << crowd.instanceTriangles << " active, "
            << crowd.extent << " stored, " << payload << " bytes per cold flight, 0 on warm reuse\n";
}
