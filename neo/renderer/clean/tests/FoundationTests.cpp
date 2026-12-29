// SPDX-License-Identifier: GPL-3.0-or-later
#include "SceneState.h"
#include "StaticWorldPrepare.h"
#include "CasingDiagnostic.h"
#include "CompiledDecalRows.h"
#include "CompiledDecalGeometry.h"
#include "AreaInputAccess.h"
#include "DescriptorDiagnostics.h"
#include "EmissionDiagnostics.h"
#include "UnifiedRigidScene.h"
#include "SkinnedFan.h"
#include "WorldScreenBacking.h"
#include "WorldScreenPriority.h"
#include "WorldScreenLightSlots.h"
#include "PlacedEffectLights.h"
#include "TransientCardViewPolicy.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

using namespace renderer_clean;
namespace g = renderer_clean::gpu;

// Deliberately active in Release too. No assert/NDEBUG-dependent test results.
static void Check(bool condition, const char* function, int line, const char* expression) {
    if (!condition) throw std::runtime_error(std::string(function) + ":" + std::to_string(line) + " " + expression);
}
#define CHECK(condition) Check((condition), __func__, __LINE__, #condition)

static RootStamp Stamp(uint64_t root, uint64_t world = 1, uint64_t history = 1) { return { world, 1, history, root, root }; }
static SourceKey Mesh(uint64_t topology = 1) { return { 7, 1, topology }; }
static g::Affine Transform(float x) { return { {1, 0, 0, x}, {0, 1, 0, 0}, {0, 0, 1, 0} }; }
static std::shared_ptr<const void> Owner() { return std::make_shared<const int>(42); }
static std::vector<PreparedMesh> Products(SourceKey key = Mesh()) { return { { key, Owner() } }; }
static SceneResources Resources(RootStamp stamp, uint32_t count) {
    SceneResources resources{};
    for (auto& r : resources) r = { stamp, stamp.root, 0, Owner(), {} };
    resources[GeometryTable].logicalCount = count;
    resources[Tlas].logicalCount = count;
    return resources;
}
static std::shared_ptr<const ScenePublication> Prepare(SceneTimeline& timeline, RootSnapshot root,
    const SceneResources* resources = nullptr) {
    auto ownResources = Resources(root.stamp, static_cast<uint32_t>(root.instances.size()));
    std::shared_ptr<const ScenePublication> result;
    CHECK(timeline.Prepare(root, Products(), resources ? *resources : ownResources, result) == SceneResult::Ok);
    return result;
}
static void Commit(SceneTimeline& timeline, std::shared_ptr<const ScenePublication> publication, uint64_t serial) {
    CHECK(timeline.Record(std::move(publication)) == SceneResult::Ok);
    CHECK(timeline.Submit(serial, true) == SceneResult::Ok);
}
static uint32_t Word(const void* object, size_t offset) {
    uint32_t value;
    std::memcpy(&value, static_cast<const unsigned char*>(object) + offset, 4);
    return value;
}

static void WireSentinels() {
    const g::SceneInstance instance{ 101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116 };
    CHECK(Word(&instance, 24) == 107); CHECK(Word(&instance, 32) == 109); CHECK(Word(&instance, 60) == 116);
    const g::SceneGeometry geometry{ 201,202,203,204,205,206,207,208,209,210,211,212,213,214,215,216,217,218,219,220 };
    for (uint32_t i = 0; i < 20; ++i) CHECK(Word(&geometry, i * 4) == 201 + i);
    g::SceneCounts counts{};
    counts.abiVersion = 2; counts.instanceCount = 31; counts.geometryCount = 47;
    counts.pools[0] = { 59,61,67,71 }; counts.pools[3] = { 73,79,83,89 };
    counts.previousStaticMaterialIndexCount = 97;
    CHECK(Word(&counts, 0) == 2); CHECK(Word(&counts, 4) == 31); CHECK(Word(&counts, 8) == 47);
    CHECK(Word(&counts, 64) == 59); CHECK(Word(&counts, 112) == 73); CHECK(Word(&counts, 124) == 89); CHECK(Word(&counts, 140) == 97);
    g::CompactPool pool{};
    pool.streams[g::NormalUv] = { 112, 8, 23 }; pool.extent = 41; pool.previousExtent = 43;
    pool.bytes = 4096; pool.flags = 15; pool.generationLo = 0x12345678; pool.generationHi = 0x9abcdef0;
    pool.reserved0 = 512; pool.reserved1 = 64;
    CHECK(Word(&pool, 84) == 112); CHECK(Word(&pool, 88) == 8); CHECK(Word(&pool, 92) == 23);
    CHECK(Word(&pool, 96) == 41); CHECK(Word(&pool, 100) == 43); CHECK(Word(&pool, 104) == 4096);
    CHECK(Word(&pool, 108) == 15); CHECK(Word(&pool, 112) == 0x12345678); CHECK(Word(&pool, 116) == 0x9abcdef0);
    CHECK(Word(&pool, 120) == 512); CHECK(Word(&pool, 124) == 64);
    const g::AlphaRoute route{ 3, 5, 7, 11, 13, 2, 0, 0 };
    CHECK(Word(&route, 0) == 3); CHECK(Word(&route, 8) == 7); CHECK(Word(&route, 16) == 13); CHECK(Word(&route, 20) == 2);
    g::HotVertex48 hot{ {1,2,3}, {4,5,6}, {7,8}, {9,10,11,12} };
    CHECK(Word(&hot, 0) == 0x3f800000); CHECK(Word(&hot, 12) == 0x40800000);
    CHECK(Word(&hot, 24) == 0x40e00000); CHECK(Word(&hot, 32) == 0x41100000);
    CHECK(g::SceneSet == 3 && g::SceneCountsBinding == 512 && g::CompactPublicationBinding == 566 && g::CompactPoolsBinding == 567 && g::CompactRawBinding == 568);
    CHECK(g::CandidateSet == 4 && g::CandidateCountsBinding == 576 && g::CandidateRoutesBinding == 577 && g::CandidatePoliciesBinding == 578 && g::CandidateAlphaBinding == 582);
    for (uint32_t i = 0; i < 4; ++i) { CHECK(g::IndexBinding(i) == 535 + 9 * i); CHECK(g::FactBinding(i) == 536 + 9 * i); }
    CHECK(g::OrdinarySbtOffset == 0 && g::SkinSbtOffset == 2);
}

static g::CompactPool Pool(uint32_t extent, uint32_t flags = 0) {
    g::CompactPool p{}; p.extent = extent; p.flags = flags;
    p.previousExtent = flags & 4 ? extent : 0;
    uint32_t bytes = 0;
    for (uint32_t a = 0; a < g::AttributeCount; ++a) {
        bool active = a == g::PreviousPosition ? (flags & 4) != 0 : a == g::Color ? (flags & 1) != 0 : a == g::NormalUv ? (flags & 2) != 0 : true;
        if (!extent || !active) continue;
        bytes = (bytes + 15) & ~15u;
        p.streams[a] = { bytes, g::Strides[a], extent };
        bytes += extent * g::Strides[a];
    }
    if (flags & 8) { bytes = (bytes + 15) & ~15u; p.reserved0 = bytes; p.reserved1 = 64; bytes += extent * 64; }
    p.bytes = bytes;
    return p;
}

static void AddressingAndEmptyPools() {
    CHECK(g::RangeValid(0, 0, 0)); CHECK(g::RangeValid(UINT32_MAX, 0, UINT32_MAX));
    CHECK(!g::RangeValid(UINT32_MAX, 1, UINT32_MAX)); CHECK(!g::RangeValid(17, UINT32_MAX, 16));
    CHECK(g::SelectedCount(UINT32_MAX, 13, 17) == 4); CHECK(g::SelectedCount(9, 18, 17) == 0);
    CHECK(g::SelectedCount(9, UINT32_MAX, 17) == 0); CHECK(g::SelectedCount(0, 0, 0) == 0);
    for (uint32_t i = 0; i < 4; ++i) CHECK(g::ValidateCompactPool(Pool(0), i));
    uint32_t address = 123;
    CHECK(!g::CompactAddress({}, 0, 12, 0, address) && address == 0);
    auto p = Pool(11, 7);
    CHECK(g::ValidateCompactPool(p, 1));
    // A sparse owned span starts at vertex 8; the initialized pool extent is 11.
    // Logical owner bounds reject the hole even though its bytes are addressable.
    CHECK(g::CompactAddress(p.streams[g::Position], 8, 12, p.bytes, address) && address == 96);
    CHECK(g::RangeValid(8, 3, 11)); CHECK(!g::RangeValid(9, 3, 11));
    CHECK(!g::CompactAddress(p.streams[g::Position], 11, 12, p.bytes, address));
    CHECK(!g::CompactAddress({ UINT32_MAX - 3, 12, 2 }, 1, 12, UINT32_MAX, address));
    CHECK(!g::CompactAddress({ 0, 4, UINT32_MAX }, UINT32_MAX - 1, 4, UINT32_MAX, address));
    CHECK(!g::CompactAddress({ 0, 16, 1 }, 0, 16, 16, address));
    auto bad = p; bad.streams[g::Normal].offset = bad.streams[g::Position].offset; CHECK(!g::ValidateCompactPool(bad, 1));
    bad = p; --bad.bytes; CHECK(!g::ValidateCompactPool(bad, 1));
    bad = p; bad.streams[g::Uv].offset += 4; CHECK(!g::ValidateCompactPool(bad, 1));
    bad = p; bad.streams[g::Color].count = 0; CHECK(!g::ValidateCompactPool(bad, 1));
    bad = p; bad.streams[g::Position].count = UINT32_MAX; CHECK(!g::ValidateCompactPool(bad, 1));
    auto skin = Pool(3, 15); CHECK(g::ValidateCompactPool(skin, 3)); CHECK(!g::ValidateCompactPool(skin, 2));
    skin.reserved1 = 48; CHECK(!g::ValidateCompactPool(skin, 3));
}

static void IdentityAndDenseRoutes() {
    InstanceRegistry registry(4); CHECK(registry.BeginWorld(1));
    auto a = registry.Add(0), b = registry.Add(1), skin = registry.Add(2);
    CHECK(!registry.Add(0).generation); CHECK(!registry.Add(4).generation);
    uint32_t id;
    CHECK(g::CustomId(3, 0, 2, 1, id) && id == 4);
    CHECK(registry.Remove(a)); CHECK(!registry.Contains(a));
    auto replacement = registry.Add(0); CHECK(replacement.generation == a.generation + 1);
    CHECK(g::CustomId(3, 0, 1, 1, id) && id == 3);
    CHECK(registry.Contains(skin) && registry.Contains(b)); // IDs moved, identities did not.
    CHECK(!g::CustomId(3, 0, 1, 0, id) && id == g::Absent);
    CHECK(!g::CustomId(2, 0, UINT32_MAX, 1, id));
    CHECK(g::CustomId(3, 0, g::CustomIdLimit - 3, 1, id) && id == g::CustomIdLimit - 1);
    CHECK(!g::CustomId(3, 0, g::CustomIdLimit - 2, 1, id));
    CHECK(registry.BeginWorld(2)); CHECK(!registry.Contains(replacement)); CHECK(!registry.Remove(a));
    auto newWorld = registry.Add(0); CHECK(newWorld.world != replacement.world);
    CHECK(!registry.BeginWorld(2)); uint64_t next;
    CHECK(NextGeneration(UINT64_MAX - 1, next) && next == UINT64_MAX);
    CHECK(!NextGeneration(UINT64_MAX, next) && next == 0);
}

static void SparsePreparedTriangle() {
    // Two source-local triangles at index base 5 and vertex base 8. Prefix words
    // are poison, so treating either base as zero fails the sentinel assertions.
    g::SceneGeometry geometry{};
    geometry.attributePool = 1; geometry.indexBase = 5; geometry.indexCount = 6;
    geometry.positionBase = geometry.normalBase = geometry.tangentBase = geometry.bitangentBase = 8;
    geometry.uvBase = geometry.colorBase = geometry.colorAddBase = 8;
    geometry.vertexCount = 4; geometry.primitiveCount = 2;
    std::vector<uint32_t> indices{99,99,99,99,99, 2,0,1, 1,3,2};
    std::array<uint32_t, 3> local;
    CHECK(g::ResolveLocalTriangle(geometry, 1, {12,11,0,1}, indices, local));
    CHECK(local[0] == 1 && local[1] == 3 && local[2] == 2);
    auto pool = Pool(12);
    std::vector<unsigned char> bytes(pool.bytes, 0xcd);
    const float expected[3] = { 11, 23, 37 };
    // Independent literal byte addresses: position stream is offset 0/stride12.
    std::memcpy(bytes.data() + 108, &expected[0], 4); // base8 + local1
    std::memcpy(bytes.data() + 132, &expected[1], 4); // base8 + local3
    std::memcpy(bytes.data() + 120, &expected[2], 4); // base8 + local2
    for (size_t i = 0; i < 3; ++i) {
        uint32_t address; CHECK(g::CompactAddress(pool.streams[g::Position], geometry.positionBase + local[i], 12, pool.bytes, address));
        float decoded; std::memcpy(&decoded, bytes.data() + address, 4); CHECK(decoded == expected[i]);
    }
    CHECK(!g::ResolveLocalTriangle(geometry, 2, {12,11,0,1}, indices, local));
    CHECK(!g::ResolveLocalTriangle(geometry, UINT32_MAX, {12,11,0,1}, indices, local));
    CHECK(!g::ResolveLocalTriangle(geometry, 0, {12,10,0,1}, indices, local));
    CHECK(!g::ResolveLocalTriangle(geometry, 0, {12,12,0,1}, indices, local)); // logical count exceeds backing
    CHECK(!g::ResolveLocalTriangle(geometry, 0, {11,11,0,1}, indices, local));
    indices[5] = 4; CHECK(!g::ResolveLocalTriangle(geometry, 0, {12,11,0,1}, indices, local));
    indices[5] = 2; geometry.indexBase = UINT32_MAX;
    CHECK(!g::ResolveLocalTriangle(geometry, 0, {12,11,0,1}, indices, local));
}

static void CoherentCommitAndRejectedPredecessor() {
    SceneTimeline timeline(8); InstanceHandle h{ 1, 0, 1 };
    CHECK(timeline.Capture(Stamp(1)) == SceneResult::Ok);
    auto a = Prepare(timeline, { Stamp(1), {{ h, Mesh(), Transform(1) }} });
    CHECK(!a->Instances()[0].continuous); CHECK(a->WorkBank() == 0); Commit(timeline, a, 1);
    CHECK(timeline.Capture(Stamp(2)) == SceneResult::Ok);
    auto b = Prepare(timeline, { Stamp(2), {{ h, Mesh(), Transform(2) }} });
    CHECK(b->Instances()[0].previous.row0[3] == 1 && b->WorkBank() == 1);
    CHECK(timeline.Record(b) == SceneResult::Ok); timeline.Reject(); CHECK(timeline.Submit(2, true) == SceneResult::SubmittedWithoutCommit);
    CHECK(timeline.Committed() == a && timeline.CommittedSerial() == 1);
    auto mixed = Resources(Stamp(2), 1); mixed[Lights].stamp = Stamp(1);
    std::shared_ptr<const ScenePublication> failed;
    CHECK(timeline.Prepare({Stamp(2), {{h, Mesh(), Transform(2)}}}, Products(), mixed, failed) == SceneResult::IncoherentResources && !failed);
    mixed = Resources(Stamp(2), 1); mixed[Tlas].logicalCount = 2;
    CHECK(timeline.Prepare({Stamp(2), {{h, Mesh(), Transform(2)}}}, Products(), mixed, failed) == SceneResult::IncoherentResources);
    mixed = Resources(Stamp(2), 1); mixed[Materials].version = 0;
    CHECK(timeline.Prepare({Stamp(2), {{h, Mesh(), Transform(2)}}}, Products(), mixed, failed) == SceneResult::IncoherentResources);
    CHECK(timeline.Committed() == a);
    CHECK(timeline.Capture(Stamp(3)) == SceneResult::Ok);
    auto c = Prepare(timeline, { Stamp(3), {{ h, Mesh(), Transform(3) }} });
    CHECK(c->Instances()[0].continuous && c->Instances()[0].previous.row0[3] == 1);
    CHECK(c->WorkBank() == 1); Commit(timeline, c, 3);
    CHECK(timeline.CommittedSerial() == 3 && timeline.InFlight() == 3);
    CHECK(timeline.Retire(0, 8) == 0); // No completion needed for exact two-bank scheduling.
    CHECK(timeline.Record(b) == SceneResult::StaleRoot);
}

static void DeletionReuseAndDelayedProducts() {
    InstanceRegistry registry(1); CHECK(registry.BeginWorld(1)); auto old = registry.Add(0);
    SceneTimeline timeline(8); CHECK(timeline.Capture(Stamp(1)) == SceneResult::Ok);
    Commit(timeline, Prepare(timeline, {Stamp(1), {{old, Mesh(), Transform(1)}}}), 1);
    CHECK(registry.Remove(old)); CHECK(timeline.Capture(Stamp(2)) == SceneResult::Ok);
    auto empty = Prepare(timeline, {Stamp(2), {}}); CHECK(empty->Instances().empty()); Commit(timeline, empty, 2);
    CHECK(timeline.Committed()->Instances().empty() && timeline.InFlight() == 2);
    auto fresh = registry.Add(0); CHECK(!(fresh == old)); CHECK(timeline.Capture(Stamp(3)) == SceneResult::Ok);
    auto c = Prepare(timeline, {Stamp(3), {{fresh, Mesh(), Transform(3)}}}); CHECK(!c->Instances()[0].continuous); Commit(timeline, c, 3);
    std::shared_ptr<const ScenePublication> failed;
    CHECK(timeline.Prepare({Stamp(2), {{old, Mesh(), Transform(1)}}}, Products(), Resources(Stamp(2), 1), failed) == SceneResult::StaleRoot);
    CHECK(timeline.Capture(Stamp(4)) == SceneResult::Ok);
    CHECK(timeline.Prepare({Stamp(4), {{fresh, Mesh(2), Transform(4)}}}, Products(), Resources(Stamp(4), 1), failed) == SceneResult::MissingProduct);
    CHECK(timeline.Committed() == c);
    CHECK(timeline.Capture(Stamp(5, 2)) == SceneResult::Ok); CHECK(!timeline.Committed());
    CHECK(timeline.Prepare({Stamp(4), {{fresh, Mesh(), Transform(4)}}}, Products(), Resources(Stamp(4), 1), failed) == SceneResult::StaleRoot);
    CHECK(timeline.Prepare({Stamp(5, 2), {{fresh, Mesh(), Transform(5)}}}, Products(), Resources(Stamp(5, 2), 1), failed) == SceneResult::InvalidSnapshot);
}

static void PhysicalReceiptsAndAuxiliarySubmission() {
    SceneTimeline timeline(4); auto version = std::make_shared<CpuWritableVersion>(7);
    CHECK(timeline.Capture(Stamp(1)) == SceneResult::Ok);
    auto resources = Resources(Stamp(1), 0); resources[GeometryTable].storage = resources[Materials].storage = version;
    CHECK(version->BeginWrite(0)); auto a = Prepare(timeline, {Stamp(1), {}}, &resources);
    CHECK(timeline.Record(a, {version}) == SceneResult::Ok); CHECK(!version->CanWrite(UINT64_MAX));
    timeline.Reject(); timeline.Discard(); CHECK(version->CanWrite(0)); CHECK(!version->ValidFor(Stamp(1)));
    CHECK(timeline.Record(a, {version}) == SceneResult::Ok); timeline.Reject();
    CHECK(timeline.Submit(1, false) == SceneResult::SubmittedWithoutCommit); CHECK(!timeline.Committed());
    CHECK(!version->CanWrite(0) && !version->ValidFor(Stamp(1)));
    CHECK(timeline.Retire(1, 4) == 1); CHECK(version->BeginWrite(1));
    CHECK(timeline.Capture(Stamp(2)) == SceneResult::Ok);
    resources = Resources(Stamp(2), 0); resources[GeometryTable].storage = resources[Materials].storage = version;
    auto b = Prepare(timeline, {Stamp(2), {}}, &resources);
    CHECK(timeline.Record(b, {version}) == SceneResult::Ok);
    CHECK(timeline.Submit(1, true) == SceneResult::InvalidSubmission); CHECK(!version->CanWrite(1));
    CHECK(timeline.Submit(2, true) == SceneResult::Ok); CHECK(version->ValidFor(Stamp(2)));
    CHECK(timeline.Capture(Stamp(3)) == SceneResult::Ok);
    auto c = Prepare(timeline, {Stamp(3), {}}); CHECK(timeline.Record(c) == SceneResult::Ok);
    CHECK(timeline.Submit(3, true) == SceneResult::Ok);
    CHECK(timeline.Retire(2, 4) == 1); CHECK(!version->CanWrite(2)); // Previous read in serial 3 extends last-use.
    CHECK(timeline.Retire(3, 4) == 1); CHECK(version->CanWrite(3));
    CHECK(version->Matches(2));
    // A valid physical version cannot be relabeled with a different content ID.
    CHECK(timeline.Capture(Stamp(4)) == SceneResult::Ok);
    resources = Resources(Stamp(4), 0); resources[GeometryTable].storage = version;
    auto d = Prepare(timeline, {Stamp(4), {}}, &resources);
    CHECK(timeline.Record(d) == SceneResult::IncoherentResources);
    resources[GeometryTable].version = 2;
    d = Prepare(timeline, {Stamp(4), {}}, &resources); CHECK(timeline.Record(d) == SceneResult::Ok); timeline.Discard();
    // Late reads keep the original accepted root; they cannot masquerade as a
    // newer complete scene or allow CPU overwrite before their actual reader.
    SceneTimeline historical(8); auto held = std::make_shared<CpuWritableVersion>(9);
    CHECK(historical.Capture(Stamp(1)) == SceneResult::Ok);
    auto heldResources = Resources(Stamp(1), 0);
    heldResources[GeometryTable].storage = heldResources[Materials].storage = held;
    CHECK(held->BeginWrite(0)); auto original = Prepare(historical, {Stamp(1), {}}, &heldResources);
    CHECK(historical.RecordSubmittedRead(original) == SceneResult::StaleRoot);
    CHECK(historical.Record(original, {held}) == SceneResult::Ok); CHECK(historical.Submit(1, true) == SceneResult::Ok);
    CHECK(historical.Capture(Stamp(2)) == SceneResult::Ok);
    auto current = Prepare(historical, {Stamp(2), {}}); Commit(historical, current, 2);
    CHECK(historical.Capture(Stamp(3)) == SceneResult::Ok);
    auto unsubmitted = Prepare(historical, {Stamp(3), {}});
    CHECK(historical.RecordSubmittedRead(unsubmitted) == SceneResult::StaleRoot);
    CHECK(historical.RecordSubmittedRead(original) == SceneResult::Ok);
    CHECK(original->Stamp() == Stamp(1));
    CHECK(historical.Submit(3, true) == SceneResult::SubmittedWithoutCommit);
    CHECK(historical.Committed() == current && historical.CommittedSerial() == 2);
    CHECK(historical.Retire(2, 8) == 2 && !held->CanWrite(2));
    CHECK(historical.Retire(3, 8) == 1 && held->CanWrite(3));
    CHECK(historical.RecordSubmittedRead(original) == SceneResult::StaleRoot);
    CHECK(historical.Capture(Stamp(4)) == SceneResult::Ok);
    CHECK(Prepare(historical, {Stamp(4), {}})->WorkBank() == 0);
}

static void CapacityAndSupersession() {
    SceneTimeline timeline(1); CHECK(timeline.Capture(Stamp(1)) == SceneResult::Ok);
    auto a = Prepare(timeline, {Stamp(1), {}}); CHECK(timeline.Record(a) == SceneResult::Ok);
    CHECK(timeline.Capture(Stamp(2)) == SceneResult::Ok); CHECK(timeline.Submit(1, true) == SceneResult::SubmittedWithoutCommit);
    CHECK(!timeline.Committed()); // Submitted old commands retain owners but cannot publish stale membership.
    auto b = Prepare(timeline, {Stamp(2), {}}); CHECK(timeline.Record(b) == SceneResult::Capacity);
    CHECK(!timeline.Committed() && timeline.InFlight() == 1);
    CHECK(timeline.Retire(0, 1) == 0); CHECK(timeline.Record(b) == SceneResult::Capacity);
    CHECK(timeline.Retire(1, 0) == 0); CHECK(timeline.Record(b) == SceneResult::Capacity); // Bounded release backlog.
    CHECK(timeline.Retire(1, 1) == 1); Commit(timeline, b, 2);
    SceneTimeline zero(0); CHECK(zero.Capture(Stamp(1)) == SceneResult::Ok);
    CHECK(zero.Record(Prepare(zero, {Stamp(1), {}})) == SceneResult::Capacity);
}

static void CommittedContentProtection() {
    SceneTimeline timeline(4);
    auto v = std::make_shared<CpuWritableVersion>(1), spare = std::make_shared<CpuWritableVersion>(2);
    CHECK(timeline.Capture(Stamp(1)) == SceneResult::Ok);
    auto resources = Resources(Stamp(1), 0);
    resources[GeometryTable].storage = resources[Lights].storage = resources[Materials].storage = v; // Shared parts must balance pins.
    CHECK(v->BeginWrite(0));
    auto a = Prepare(timeline, {Stamp(1), {}}, &resources);
    CHECK(timeline.Record(a, {v}) == SceneResult::Ok); CHECK(timeline.Submit(1, true) == SceneResult::Ok);
    CHECK(timeline.Retire(1, 4) == 1 && timeline.InFlight() == 0);
    // Regression: completion alone must not invalidate the still-required A
    // predecessor. Using a spare for B must leave A intact and recordable.
    CHECK(!v->CanWrite(1)); CHECK(!v->BeginWrite(1)); CHECK(v->ValidFor(Stamp(1)));
    CHECK(timeline.Capture(Stamp(2)) == SceneResult::Ok);
    resources = Resources(Stamp(2), 0); resources[GeometryTable].storage = resources[Materials].storage = spare;
    CHECK(spare->BeginWrite(1));
    auto b = Prepare(timeline, {Stamp(2), {}}, &resources);
    CHECK(timeline.Record(b, {spare}) == SceneResult::Ok); timeline.Reject();
    CHECK(timeline.Submit(2, true) == SceneResult::SubmittedWithoutCommit);
    CHECK(timeline.Retire(2, 4) == 1); CHECK(!v->BeginWrite(2)); CHECK(timeline.Committed() == a);
    CHECK(spare->CanWrite(2));
    CHECK(timeline.Capture(Stamp(3)) == SceneResult::Ok);
    resources = Resources(Stamp(3), 0); resources[GeometryTable].storage = resources[Materials].storage = spare;
    CHECK(spare->BeginWrite(2));
    auto c = Prepare(timeline, {Stamp(3), {}}, &resources);
    CHECK(timeline.Record(c, {spare}) == SceneResult::Ok); CHECK(timeline.Submit(3, true) == SceneResult::Ok);
    CHECK(!v->CanWrite(2)); // A is no longer committed, but C still reads it.
    CHECK(timeline.Retire(3, 4) == 1); CHECK(v->CanWrite(3)); CHECK(v->BeginWrite(3));
    CHECK(!spare->CanWrite(3));
    // Retaining old sealed publications does not retain a CPU content pin chain.
    CHECK(a && b && c);
    CHECK(timeline.Capture(Stamp(4)) == SceneResult::Ok);
    resources = Resources(Stamp(4), 0); resources[GeometryTable].storage = spare;
    resources[GeometryTable].version = 3; // Reuse the same current content read-only.
    Commit(timeline, Prepare(timeline, {Stamp(4), {}}, &resources), 4);
    CHECK(timeline.Retire(4, 4) == 1); CHECK(!spare->CanWrite(4));
    CHECK(timeline.Capture(Stamp(5, 1, 2)) == SceneResult::Ok);
    CHECK(!timeline.Committed()); CHECK(spare->CanWrite(4)); // Explicit continuity reset releases the pin.

    auto shutdownVersion = std::make_shared<CpuWritableVersion>(3);
    {
        SceneTimeline drained(1); CHECK(drained.Capture(Stamp(1)) == SceneResult::Ok);
        resources = Resources(Stamp(1), 0); resources[GeometryTable].storage = shutdownVersion;
        CHECK(shutdownVersion->BeginWrite(0));
        CHECK(drained.Record(Prepare(drained, {Stamp(1), {}}, &resources), {shutdownVersion}) == SceneResult::Ok);
        CHECK(drained.Submit(1, true) == SceneResult::Ok); CHECK(drained.Retire(1, 1) == 1);
        CHECK(!shutdownVersion->CanWrite(1));
    }
    CHECK(shutdownVersion->CanWrite(1)); // Quiescent owner destruction balances its current pins.
}

static void WarmCheckpointAbortRestoresOriginalState() {
    SceneTimeline timeline(8), foreign(4);
    const InstanceHandle h{1, 0, 1};
    auto target = std::make_shared<CpuWritableVersion>(21);
    CHECK(timeline.Capture(Stamp(1)) == SceneResult::Ok);
    auto firstResources = Resources(Stamp(1), 1);
    firstResources[GeometryTable].storage = firstResources[Materials].storage = target;
    CHECK(target->BeginWrite(0));
    auto first = Prepare(timeline, {Stamp(1), {{h, Mesh(), Transform(1)}}}, &firstResources);
    CHECK(timeline.Record(first, {target}) == SceneResult::Ok);
    CHECK(timeline.Submit(1, true) == SceneResult::Ok);
    CHECK(timeline.Capture(Stamp(2)) == SceneResult::Ok);
    auto original = Prepare(timeline, {Stamp(2), {{h, Mesh(), Transform(2)}}});
    Commit(timeline, original, 2);
    CHECK(target->ValidFor(Stamp(1)) && target->Matches(1) && target->CanWrite(2));

    SceneTimeline::WarmCheckpoint checkpoint, nested, foreignCheckpoint;
    auto foreignStorage = std::make_shared<CpuWritableVersion>(22);
    CHECK(foreign.Capture(Stamp(1)) == SceneResult::Ok);
    CHECK(foreign.BeginWarmRecording(foreignStorage, 0, foreignCheckpoint));
    CHECK(timeline.BeginWarmRecording(target, 2, checkpoint));
    CHECK(!timeline.BeginWarmRecording(target, 2, nested));
    CHECK(!timeline.AbortWarmRecording(foreignCheckpoint));
    CHECK(!timeline.AcceptWarmRecording(foreignCheckpoint));
    CHECK(!timeline.AllowWarmRetirement(foreignCheckpoint));
    CHECK(!foreign.AbortWarmRecording(checkpoint));
    CHECK(foreign.AbortWarmRecording(foreignCheckpoint));
    CHECK(!timeline.AllowWarmRetirement(checkpoint)); // No protected target yet.
    CHECK(timeline.Retire(UINT64_MAX, 8) == 0 && timeline.InFlight() == 2);

    CHECK(target->BeginWrite(2));
    CHECK(!target->ValidFor(Stamp(1)) && !target->Matches(1));
    CHECK(timeline.Capture(Stamp(3)) == SceneResult::Ok);
    auto prospectiveResources = Resources(Stamp(3), 1);
    prospectiveResources[GeometryTable].storage = target;
    auto prospective = Prepare(timeline, {Stamp(3), {{h, Mesh(), Transform(3)}}}, &prospectiveResources);
    CHECK(prospective->PredecessorSerial() == 2 && prospective->Instances()[0].continuous);
    CHECK(prospective->Instances()[0].previous.row0[3] == 2);
    CHECK(timeline.Record(prospective, {target}) == SceneResult::Ok);
    CHECK(!target->CanWrite(UINT64_MAX));
    timeline.Reject();
    CHECK(timeline.Submit(3, true) == SceneResult::InvalidSubmission);
    CHECK(timeline.Submit(3, false) == SceneResult::InvalidSubmission);
    CHECK(timeline.Committed() == original && timeline.CommittedSerial() == 2);
    CHECK(timeline.Capture(Stamp(4, 2)) == SceneResult::IncoherentResources);
    CHECK(timeline.AbortWarmRecording(checkpoint));
    CHECK(!timeline.AbortWarmRecording(checkpoint));
    CHECK(timeline.Committed() == original && timeline.CommittedSerial() == 2);
    CHECK(target->ValidFor(Stamp(1)) && target->Matches(1) && !target->Matches(3));
    CHECK(target->CanWrite(2) && timeline.InFlight() == 2);

    // Current stamp and the pre-checkpoint completion watermark both return.
    CHECK(timeline.Capture(Stamp(3)) == SceneResult::Ok);
    CHECK(target->BeginWrite(2));
    auto retry = Prepare(timeline, {Stamp(3), {{h, Mesh(), Transform(3)}}}, &prospectiveResources);
    CHECK(retry->PredecessorSerial() == 2 && retry->Instances()[0].previous.row0[3] == 2);
    CHECK(timeline.Record(retry, {target}) == SceneResult::Busy);
    CHECK(timeline.Retire(2, 8) == 2);
    CHECK(timeline.Record(retry, {target}) == SceneResult::Ok);
    CHECK(timeline.Submit(3, true) == SceneResult::Ok); // Retry uses the original accepted predecessor.
    CHECK(timeline.Committed() == retry && target->ValidFor(Stamp(3)) && target->Matches(3));
}

static void WarmCheckpointLateRetirementAndAcceptance() {
    SceneTimeline timeline(8);
    auto oldStorage = std::make_shared<CpuWritableVersion>(31);
    auto target = std::make_shared<CpuWritableVersion>(32);
    std::weak_ptr<const void> retiredPayload;
    CHECK(timeline.Capture(Stamp(1)) == SceneResult::Ok);
    {
        auto resources = Resources(Stamp(1), 0);
        retiredPayload = resources[Tlas].owner;
        resources[GeometryTable].storage = oldStorage;
        CHECK(oldStorage->BeginWrite(0));
        CHECK(timeline.Record(Prepare(timeline, {Stamp(1), {}}, &resources), {oldStorage}) == SceneResult::Ok);
        CHECK(timeline.Submit(1, true) == SceneResult::Ok);
    }
    CHECK(timeline.Capture(Stamp(2)) == SceneResult::Ok);
    Commit(timeline, Prepare(timeline, {Stamp(2), {}}), 2);
    CHECK(timeline.Capture(Stamp(3)) == SceneResult::Ok);
    auto original = Prepare(timeline, {Stamp(3), {}});
    Commit(timeline, original, 3);
    CHECK(!retiredPayload.expired() && timeline.InFlight() == 3);

    SceneTimeline::WarmCheckpoint checkpoint;
    CHECK(timeline.BeginWarmRecording(target, 0, checkpoint));
    CHECK(target->BeginWrite(0));
    CHECK(timeline.Capture(Stamp(4)) == SceneResult::Ok);
    auto resources = Resources(Stamp(4), 0); resources[GeometryTable].storage = target;
    CHECK(timeline.Record(Prepare(timeline, {Stamp(4), {}}, &resources), {target}) == SceneResult::Ok);
    CHECK(timeline.Retire(3, 8) == 0 && !retiredPayload.expired());
    CHECK(timeline.AllowWarmRetirement(checkpoint));
    CHECK(timeline.Retire(3, 1) == 1 && !retiredPayload.expired());
    CHECK(timeline.Retire(3, 8) == 2 && retiredPayload.expired());
    CHECK(timeline.InFlight() == 0 && !target->CanWrite(UINT64_MAX));
    CHECK(timeline.AbortWarmRecording(checkpoint));
    CHECK(timeline.Committed() == original && timeline.CommittedSerial() == 3);
    CHECK(target->CanWrite(3) && !target->ValidFor(Stamp(4)));

    // This ordinary Record needs completion >=2. Starting another checkpoint
    // first would hide a bug that rewound legitimate late retirement on abort.
    CHECK(timeline.Capture(Stamp(4)) == SceneResult::Ok);
    CHECK(oldStorage->BeginWrite(3));
    resources = Resources(Stamp(4), 0); resources[GeometryTable].storage = oldStorage;
    auto retry = Prepare(timeline, {Stamp(4), {}}, &resources);
    CHECK(retry->PredecessorSerial() == 3);
    CHECK(timeline.Record(retry, {oldStorage}) == SceneResult::Ok);
    CHECK(timeline.Submit(4, true) == SceneResult::Ok);

    SceneTimeline::WarmCheckpoint accepted;
    CHECK(timeline.BeginWarmRecording(target, 3, accepted));
    CHECK(target->BeginWrite(3));
    CHECK(timeline.Capture(Stamp(5)) == SceneResult::Ok);
    resources = Resources(Stamp(5), 0); resources[GeometryTable].storage = target;
    auto next = Prepare(timeline, {Stamp(5), {}}, &resources);
    CHECK(next->PredecessorSerial() == 4);
    CHECK(timeline.Record(next, {target}) == SceneResult::Ok);
    CHECK(timeline.AcceptWarmRecording(accepted));
    CHECK(!timeline.AbortWarmRecording(accepted));
    CHECK(!target->CanWrite(UINT64_MAX) && !target->ValidFor(Stamp(5)));
    CHECK(timeline.Committed() == retry && timeline.CommittedSerial() == 4);
    CHECK(timeline.Submit(5, true) == SceneResult::Ok);
    CHECK(target->ValidFor(Stamp(5)) && target->Matches(5) && !target->CanWrite(4));
    CHECK(timeline.Capture(Stamp(6)) == SceneResult::Ok);
    Commit(timeline, Prepare(timeline, {Stamp(6), {}}), 6);
    CHECK(timeline.Retire(5, 8) == 2 && !target->CanWrite(5));
    CHECK(timeline.Retire(6, 8) == 1 && target->CanWrite(6));
}

static void MaterialContentVersionSurvivesMetadataChange() {
    SceneTimeline timeline(4);
    auto first=std::make_shared<CpuWritableVersion>(1);
    auto next=std::make_shared<CpuWritableVersion>(2);
    CHECK(timeline.Capture(Stamp(1))==SceneResult::Ok);
    auto a=Resources(Stamp(1),0);
    a[GeometryTable].storage=a[Lights].storage=a[Materials].storage=first;
    CHECK(first->BeginWrite(0));auto pa=Prepare(timeline,{Stamp(1),{}},&a);
    CHECK(timeline.Record(pa,{first})==SceneResult::Ok);
    CHECK(timeline.Submit(1,true)==SceneResult::Ok);CHECK(timeline.Retire(1,4)==1);
    CHECK(timeline.Capture(Stamp(2))==SceneResult::Ok);
    auto b=Resources(Stamp(2),0);
    b[GeometryTable].storage=b[Lights].storage=next;
    // A new logical shading owner may retain the exact prior response bytes.
    b[Materials].storage=first;b[Materials].version=1;
    CHECK(next->BeginWrite(1));auto pb=Prepare(timeline,{Stamp(2),{}},&b);
    CHECK(timeline.Record(pb,{next})==SceneResult::Ok);
    CHECK(timeline.Submit(2,true)==SceneResult::Ok);CHECK(timeline.Retire(2,4)==1);
    CHECK(!first->CanWrite(2)); // The current material response still owns it.
}

static void IndexedPreparationJoins() {
    SceneTimeline timeline(2);
    std::vector<PreparedMesh> products;
    for (uint64_t asset = 256; asset > 0; --asset) products.push_back({ {asset, 11, 13}, Owner() });
    products.insert(products.begin(), {{1, 11, 13}, {}}); // An unusable duplicate cannot mask a valid product.
    RootSnapshot first{Stamp(1), {}};
    for (uint32_t slot = 0; slot < 2048; ++slot)
        first.instances.push_back({{1, slot, 1}, {slot % 256 + 1u, 11, 13}, Transform(static_cast<float>(slot))});
    CHECK(timeline.Capture(first.stamp) == SceneResult::Ok);
    std::shared_ptr<const ScenePublication> a, b;
    CHECK(timeline.Prepare(first, products, Resources(first.stamp, 2048), a) == SceneResult::Ok); Commit(timeline, a, 1);
    auto second = first; second.stamp = Stamp(2);
    for (auto& instance : second.instances) instance.transform.row0[3] += 0.5f;
    ++second.instances[17].source.topology;
    products.push_back({second.instances[17].source, Owner()});
    ++second.instances[49].handle.generation;
    std::reverse(second.instances.begin(), second.instances.end());
    CHECK(timeline.Capture(second.stamp) == SceneResult::Ok);
    CHECK(timeline.Prepare(second, products, Resources(second.stamp, 2048), b) == SceneResult::Ok);
    CHECK(b->Instances().size() == 2048);
    for (const auto& row : b->Instances()) {
        const auto slot = row.current.handle.slot;
        CHECK(row.current.transform.row0[3] == static_cast<float>(slot) + 0.5f);
        CHECK(row.continuous == (slot != 17 && slot != 49));
        CHECK(row.previous.row0[3] == static_cast<float>(slot) + (row.continuous ? 0.0f : 0.5f));
    }
    Commit(timeline, b, 2);
    // Exact source key equality still governs reuse after indexing.
    auto bad = second; bad.instances[0].source.reload = 99;
    CHECK(timeline.Prepare(bad, products, Resources(bad.stamp, 2048), b) == SceneResult::MissingProduct);
    bad = second; bad.instances.push_back(second.instances.front()); ++bad.instances.back().handle.generation;
    CHECK(timeline.Prepare(bad, products, Resources(bad.stamp, 2049), b) == SceneResult::InvalidSnapshot);
    CHECK(timeline.Retire(2, 2) == 2);
}

static void LastReaderOwnershipAndNoChain() {
    SceneTimeline timeline(8); std::weak_ptr<const void> oldChild;
    CHECK(timeline.Capture(Stamp(1)) == SceneResult::Ok);
    {
        auto resources = Resources(Stamp(1), 0); oldChild = resources[Tlas].owner;
        Commit(timeline, Prepare(timeline, {Stamp(1), {}}, &resources), 1);
    }
    CHECK(timeline.Capture(Stamp(2)) == SceneResult::Ok);
    Commit(timeline, Prepare(timeline, {Stamp(2), {}}), 2);
    CHECK(timeline.Retire(1, 8) == 1 && !oldChild.expired());
    CHECK(timeline.Capture(Stamp(3)) == SceneResult::Ok);
    Commit(timeline, Prepare(timeline, {Stamp(3), {}}), 3);
    CHECK(!oldChild.expired()); CHECK(timeline.Retire(2, 8) == 1); CHECK(oldChild.expired());
    // No recursive predecessor retention after many publications.
    std::vector<std::weak_ptr<const ScenePublication>> publications;
    for (uint64_t i = 4; i < 68; ++i) {
        CHECK(timeline.Capture(Stamp(i)) == SceneResult::Ok);
        auto p = Prepare(timeline, {Stamp(i), {}}); publications.push_back(p); Commit(timeline, p, i);
        timeline.Retire(i, 8);
    }
    for (size_t i = 0; i + 1 < publications.size(); ++i) CHECK(publications[i].expired());
}

static void ContinuityBoundariesAndOwnedCapture() {
    SceneTimeline timeline(8); InstanceHandle h{1, 0, 1}; CHECK(timeline.Capture(Stamp(1)) == SceneResult::Ok);
    RootSnapshot root{Stamp(1), {{h, Mesh(), Transform(1)}}}; auto a = Prepare(timeline, root);
    root.instances[0].transform = Transform(99); root.instances.clear(); CHECK(a->Instances()[0].current.transform.row0[3] == 1);
    Commit(timeline, a, 1); CHECK(timeline.Capture(Stamp(2)) == SceneResult::Ok);
    std::shared_ptr<const ScenePublication> b;
    CHECK(timeline.Prepare({Stamp(2), {{h, Mesh(2), Transform(2)}}}, Products(Mesh(2)), Resources(Stamp(2), 1), b) == SceneResult::Ok);
    CHECK(!b->Instances()[0].continuous); CHECK(b->Instances()[0].previous.row0[3] == 2);
    auto teleport = Prepare(timeline, {Stamp(2), {{h, Mesh(), Transform(2), true}}}); CHECK(!teleport->Instances()[0].continuous);
    CHECK(timeline.Capture(Stamp(3, 1, 2)) == SceneResult::Ok); CHECK(!timeline.Committed());
    auto c = Prepare(timeline, {Stamp(3, 1, 2), {{h, Mesh(), Transform(3)}}}); CHECK(!c->Instances()[0].continuous && c->WorkBank() == 0);
    auto badRoot = RootSnapshot{Stamp(3, 1, 2), {{h, Mesh(), Transform(3)}, {h, Mesh(), Transform(4)}}};
    CHECK(timeline.Prepare(badRoot, Products(), Resources(badRoot.stamp, 2), b) == SceneResult::InvalidSnapshot);
    badRoot.instances.resize(1); badRoot.instances[0].transform.row0[0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(timeline.Prepare(badRoot, Products(), Resources(badRoot.stamp, 1), b) == SceneResult::InvalidSnapshot);
}

static void BorrowedSnapshotPackedLights() {
    SceneTimeline copied(8), borrowed(8);
    const InstanceHandle a{1, 0, 1}, b{1, 1, 1};
    const auto products = Products();
    auto capture = [&](RootStamp stamp) {
        CHECK(copied.Capture(stamp) == SceneResult::Ok);
        CHECK(borrowed.Capture(stamp) == SceneResult::Ok);
    };
    auto resourcesFor = [](const RootSnapshot& root, uint32_t count, uint64_t version) {
        auto resources = Resources(root.stamp, uint32_t(std::count_if(root.instances.begin(), root.instances.end(),
            [](const InstanceSnapshot& i) { return !i.completedEmptyStaticArea; })));
        resources[Lights].logicalCount = count; resources[Lights].version = version;
        return resources;
    };
    auto sameTransform = [](const g::Affine& x, const g::Affine& y) {
        for (size_t i = 0; i < 4; ++i)
            if (x.row0[i] != y.row0[i] || x.row1[i] != y.row1[i] || x.row2[i] != y.row2[i]) return false;
        return true;
    };
    // The oracle is the previous GPU technique: copy, override only the two
    // light fields, then call the unchanged public preparation entry.
    auto compare = [&](const RootSnapshot& root, uint32_t count, uint64_t version,
        const std::vector<PreparedMesh>& meshes, const SceneResources& resources, SceneResult expected) {
        auto previousTechnique = root;
        previousTechnique.requiredLightCount = count; previousTechnique.requiredLightVersion = version;
        std::array<std::shared_ptr<const ScenePublication>, 2> out;
        CHECK(copied.Prepare(previousTechnique, meshes, resources, out[0]) == expected);
        CHECK(borrowed.PrepareBorrowedWithPackedLights(root, count, version, meshes, resources, out[1]) == expected);
        if (expected != SceneResult::Ok) { CHECK(!out[0] && !out[1]); return out; }
        CHECK(out[0]->Stamp() == out[1]->Stamp());
        CHECK(out[0]->PredecessorSerial() == out[1]->PredecessorSerial());
        CHECK(out[0]->WorkBank() == out[1]->WorkBank() && out[0]->HistoryBank() == out[1]->HistoryBank());
        CHECK(out[0]->Instances().size() == out[1]->Instances().size());
        for (size_t i = 0; i < out[0]->Instances().size(); ++i) {
            const auto &x = out[0]->Instances()[i], &y = out[1]->Instances()[i];
            CHECK(x.current.handle == y.current.handle && x.current.source == y.current.source);
            CHECK(x.current.discontinuity == y.current.discontinuity &&
                x.current.completedEmptyStaticArea == y.current.completedEmptyStaticArea && x.continuous == y.continuous);
            CHECK(sameTransform(x.current.transform, y.current.transform));
            CHECK(sameTransform(x.previous, y.previous));
        }
        return out;
    };
    auto source = std::make_shared<RootSnapshot>(RootSnapshot{Stamp(1),
        {{a, Mesh(), Transform(1)}, {b, Mesh(), Transform(2)}}, 41, 99});
    std::weak_ptr<RootSnapshot> sourceLifetime = source;
    capture(source->stamp);
    auto firstResources = resourcesFor(*source, 2, 700);
    auto first = compare(*source, 2, 700, products, firstResources, SceneResult::Ok);
    CHECK(source->requiredLightCount == 99 && source->requiredLightVersion == 41);
    std::shared_ptr<const ScenePublication> failed = first[1];
    CHECK(borrowed.Prepare(*source, products, firstResources, failed) == SceneResult::IncoherentResources && !failed);
    source->instances[0].transform = Transform(99); source->instances.clear(); source.reset();
    CHECK(sourceLifetime.expired()); // Neither preparation/publication retained the borrowed input owner.
    CHECK(first[1]->Instances().size() == 2 && first[1]->Instances()[0].current.transform.row0[3] == 1);
    Commit(copied, first[0], 1); Commit(borrowed, first[1], 1);

    RootSnapshot second{Stamp(2), {{a, Mesh(), Transform(4)}, {b, Mesh(), Transform(5), true}}, 19, 88};
    capture(second.stamp);
    auto secondResources = resourcesFor(second, 0, 702); // Explicit complete empty packed-light set.
    auto next = compare(second, 0, 702, products, secondResources, SceneResult::Ok);
    CHECK(next[1]->PredecessorSerial() == 1 && next[1]->Instances()[0].continuous);
    CHECK(next[1]->Instances()[0].previous.row0[3] == 1 && !next[1]->Instances()[1].continuous);
    CHECK(next[1]->Instances()[1].previous.row0[3] == 5);
    auto badResources = secondResources;
    badResources[Lights].logicalCount = 1;
    compare(second, 0, 702, products, badResources, SceneResult::IncoherentResources);
    badResources = secondResources; ++badResources[Lights].version;
    compare(second, 0, 702, products, badResources, SceneResult::IncoherentResources);
    badResources = secondResources; badResources[Materials].stamp = Stamp(1);
    compare(second, 0, 702, products, badResources, SceneResult::IncoherentResources);
    badResources = secondResources; badResources[Tlas].owner.reset();
    compare(second, 0, 702, products, badResources, SceneResult::IncoherentResources);
    badResources = secondResources; ++badResources[GeometryTable].logicalCount;
    compare(second, 0, 702, products, badResources, SceneResult::IncoherentResources);
    compare(second, 0, 702, {}, secondResources, SceneResult::MissingProduct);
    auto badProducts = products; badProducts[0].owner.reset();
    compare(second, 0, 702, badProducts, secondResources, SceneResult::MissingProduct);
    auto invalid = second; invalid.stamp = Stamp(1);
    compare(invalid, 0, 702, products, resourcesFor(invalid, 0, 702), SceneResult::StaleRoot);
    invalid = second; invalid.stamp.membership = 0;
    compare(invalid, 0, 702, products, resourcesFor(invalid, 0, 702), SceneResult::StaleRoot);
    invalid = second; invalid.instances[1].handle.slot = a.slot;
    compare(invalid, 0, 702, products, secondResources, SceneResult::InvalidSnapshot);
    invalid = second; invalid.instances[0].handle.generation = 0;
    compare(invalid, 0, 702, products, secondResources, SceneResult::InvalidSnapshot);
    invalid = second; invalid.instances[0].handle.world = 2;
    compare(invalid, 0, 702, products, secondResources, SceneResult::InvalidSnapshot);
    invalid = second; invalid.instances[0].transform.row1[2] = std::numeric_limits<float>::quiet_NaN();
    compare(invalid, 0, 702, products, secondResources, SceneResult::InvalidSnapshot);
    auto emptyMember = second; emptyMember.instances[1].completedEmptyStaticArea = true;
    compare(emptyMember, 0, 702, products, resourcesFor(emptyMember, 0, 702), SceneResult::Ok);

    failed = next[1];
    CHECK(borrowed.PrepareBorrowedWithPackedLights(second, 0, 0, products, secondResources, failed) ==
        SceneResult::IncoherentResources && !failed);
    // Only the existing public entry retains its historical optional-version contract.
    auto optional = second; optional.requiredLightVersion = 0;
    CHECK(copied.Prepare(optional, products, secondResources, failed) == SceneResult::Ok);
    CHECK(copied.CommittedSerial() == 1 && borrowed.CommittedSerial() == 1);
    CHECK(copied.Record(next[0]) == SceneResult::Ok && borrowed.Record(next[1]) == SceneResult::Ok);
    copied.Reject(); borrowed.Reject();
    CHECK(copied.Submit(2, true) == SceneResult::SubmittedWithoutCommit);
    CHECK(borrowed.Submit(2, true) == SceneResult::SubmittedWithoutCommit);
    RootSnapshot third{Stamp(3), {{a, Mesh(), Transform(8)}}}; capture(third.stamp);
    auto final = compare(third, 1, 703, products, resourcesFor(third, 1, 703), SceneResult::Ok);
    CHECK(final[1]->PredecessorSerial() == 1 && final[1]->Instances()[0].continuous &&
        final[1]->Instances()[0].previous.row0[3] == 1);
    Commit(copied, final[0], 3); Commit(borrowed, final[1], 3);
    third.stamp = Stamp(4, 1, 2); capture(third.stamp);
    auto cut = compare(third, 0, 704, products, resourcesFor(third, 0, 704), SceneResult::Ok);
    CHECK(!cut[1]->PredecessorSerial() && !cut[1]->Instances()[0].continuous && !cut[1]->WorkBank());
}

static void DelayedCompletionTwoBanks() {
    for (uint64_t delay : {0u, 1u, 2u, 8u, 16u}) {
        SceneTimeline timeline(18);
        for (uint64_t serial = 1; serial <= 64; ++serial) {
            CHECK(timeline.Capture(Stamp(serial)) == SceneResult::Ok);
            auto p = Prepare(timeline, {Stamp(serial), {}});
            CHECK(p->WorkBank() == ((serial - 1) & 1) && p->HistoryBank() == (p->WorkBank() ^ 1));
            Commit(timeline, p, serial);
            timeline.Retire(serial > delay ? serial - delay : 0, 18);
            CHECK(timeline.InFlight() <= delay);
        }
        timeline.Retire(64, 18); CHECK(timeline.InFlight() == 0);
    }
}

static void AnimatedAreaUvRows() {
    gpu::AreaAnimatedUv first, second;
    first.head.material = first.tail.material = 10;
    first.head.tail = 99;
    first.head.valid = first.tail.valid = 1;
    first.head.matrix[0][2] = 0.125f;
    first.head.matrix[1][2] = 0.25f;
    first.tail.matrix[0][5] = 0.5f;
    first.tail.matrix[1][5] = 0.75f;
    const auto *head = reinterpret_cast<const unsigned char *>(&first.head);
    float shaderLane = 0;
    std::memcpy(&shaderLane, head + 8 * sizeof(float), sizeof(float));
    CHECK(shaderLane == 0.25f);
    auto held = first;
    CHECK(held == first);
    held.tail.valid = 0;
    CHECK(!(held == first));
    second = first;
    second.head.material = second.tail.material = 11;
    second.head.tail = 100;
    second.head.matrix[0][2] = 0.875f;
    CHECK(!(second == first));
    CHECK(first.head.matrix[0][2] == 0.125f);
}

static void CertifiedLightBodyAlpha() {
    using I = native_frontend::Image;
    I image;
    image.width = image.height = 4;
    image.address = native_frontend::Address::Clamp;
    image.encoding = I::Encoding::Rgba;
    image.packedFormat = I::PackedFormat::BC3;
    image.mips = {{4,4,0,16,16}, {2,2,16,16,16}};
    image.packed.resize(32);
    image.packed[0] = image.packed[1] = image.packed[16] = 255;
    CHECK(image.HasUnitBc3Alpha());
    image.address = native_frontend::Address::Repeat;
    CHECK(image.HasUnitBc3Alpha());
    image.packed[18] = 1; // Select the nonunit endpoint in the smaller mip.
    CHECK(!image.HasUnitBc3Alpha());
    image.packed[18] = 0;
    image.encoding = I::Encoding::YCoCg;
    CHECK(!image.HasUnitBc3Alpha());
    image.encoding = I::Encoding::Rgba;
    image.packed.resize(31);
    CHECK(!image.HasUnitBc3Alpha());

    gpu::RigidConditionalEmission hidden, black;
    black.color[3] = 1.0f;
    CHECK(black.TotalRgb() == hidden.TotalRgb());
    CHECK(!(black == hidden));
}

static void AdditiveArtworkPowerPublication() {
    gpu::RigidConditionalEmission firstOwner;
    firstOwner.materialIndex = 17;
    firstOwner.textures[0] = 32;
    auto otherOwner = firstOwner;
    auto published = firstOwner;
    std::array<gpu::RigidConditionalEmission, 2> banks{published, published};
    const std::array<float, 4> powers{0.0f, 0.00001f, 1.0f, 0.0f};
    unsigned crossings = 0;
    for (size_t frame = 0; frame < powers.size(); ++frame) {
        auto appearance = published;
        appearance.SetArtworkPower(gpu::PositiveEmissionRgb({powers[frame], 0, 0}));
        crossings += appearance.ArtworkPowered() != published.ArtworkPowered();
        auto &bank = banks[frame % banks.size()];
        if (!(bank == appearance)) bank = appearance;
        CHECK(bank.ArtworkPowered() == (powers[frame] > 0.0f));
        CHECK(bank.SameEmission(firstOwner));
        CHECK(bank.TotalRgb() == firstOwner.TotalRgb());
        CHECK(!otherOwner.ArtworkPowered());
        published = appearance;
    }
    CHECK(crossings == 2);
    CHECK(banks[0].ArtworkPowered());
    banks[0] = published;
    CHECK(banks[0] == banks[1]);

    firstOwner.Layer(0)[0] = 1.0f;
    firstOwner.SetArtworkPower(gpu::PositiveEmissionRgb(firstOwner.TotalRgb()));
    firstOwner.Layer(0)[0] = 0.0f;
    firstOwner.Layer(1)[1] = 1.0f;
    CHECK(firstOwner.ArtworkPowered() == gpu::PositiveEmissionRgb(firstOwner.TotalRgb()));
    CHECK(firstOwner.textures[0] == otherOwner.textures[0]);
    CHECK(!otherOwner.ArtworkPowered());
}

static void CompiledThreeSurfaceProp() {
    OwnedNativeRoot map;
    map.snapshot.stamp=Stamp(1);
    map.filteredStaticDiagnostic=true;
    auto product=std::make_shared<native_frontend::Products>();
    product->instance={{1,42,1},Mesh(),Transform(0)};
    auto image=std::make_shared<native_frontend::Image>();
    image->revision={10,1};
    image->width=image->height=4;
    image->usage=native_frontend::Image::Usage::Diffuse;
    image->encoding=native_frontend::Image::Encoding::YCoCg;
    image->packedFormat=native_frontend::Image::PackedFormat::BC3;
    image->packed.resize(16);
    image->mips.push_back({4,4,0,16,16});
    constexpr uint32_t counts[]={40,0,20,84};
    auto &g=product->geometry;
    for(uint32_t ordinal=0;ordinal<4;++ordinal) {
        auto &surface=product->surfaceMaterials.emplace_back();
        surface.ordinal=ordinal;
        const auto firstVertex=uint32_t(g.vertices.size());
        const auto firstIndex=uint32_t(g.indices.size());
        const auto triangles=counts[ordinal];
        g.surfaces.push_back({ordinal,firstVertex,triangles?3u:0u,firstIndex,triangles*3});
        if(!triangles) {
            surface.diagnosticOmitted=true;
            continue;
        }
        for(uint32_t v=0;v<3;++v) {
            auto &vertex=g.vertices.emplace_back();
            vertex.position[0]=float(v==1);
            vertex.position[1]=float(v==2);
            vertex.normal[2]=vertex.tangent[0]=vertex.bitangent[1]=vertex.sign=1;
        }
        for(uint32_t triangle=0;triangle<triangles;++triangle)
            g.indices.insert(g.indices.end(),{firstVertex,firstVertex+1,firstVertex+2});
        surface.image=image;
        surface.imageRevision=image->revision;
        surface.material.declaration=ordinal==0?"prop top":ordinal==2?"prop shelf":"prop sides";
        surface.material.registers={1};
        surface.material.stages=1;
        auto &binding=product->opaqueSurfaces.emplace_back();
        binding.ordinal=ordinal;
        binding.hasPrimaryUv=true;
        binding.primaryUvMatrix[2]=float(ordinal);
    }
    map.products={product};
    map.snapshot.instances={product->instance};
    StaticPrepareLimits limits{2,9,432,4,3,1,16,1048576};
    std::vector<uint32_t> draws;
    std::shared_ptr<const PreparedStaticWorld> prepared;
    CHECK(PrepareCompiledStaticWorld(map,limits,{0,0},draws,prepared).code==AdmissionCode::UnsupportedGeometry);
    const auto error=PrepareCompiledStaticWorld(map,limits,{0,0},draws,prepared,true);
    if(error)std::fprintf(stderr,"Compiled three-surface prop preparation: %s\n",error.reason);
    CHECK(!error);
    CHECK((draws==std::vector<uint32_t>{0,1}));
    CHECK((prepared->compiledSharedDraws==std::vector<uint32_t>{0}));
    CHECK(prepared->geometries.size()==1 && prepared->draws[0].indexCount==432 &&
          prepared->draws[0].material==gpu::Absent && prepared->facts.size()==144);
    CHECK(prepared->instances[0].firstGeometry==prepared->instances[1].firstGeometry &&
          prepared->instances[0].currentTransformIndex!=prepared->instances[1].currentTransformIndex);
    CHECK(prepared->facts[39].stableMaterialId!=prepared->facts[40].stableMaterialId &&
          prepared->facts[40].stableMaterialId==prepared->facts[59].stableMaterialId &&
          prepared->facts[59].stableMaterialId!=prepared->facts[60].stableMaterialId);
    for(uint32_t primitive:{39u,40u,59u,60u}) {
        CHECK(prepared->facts[primitive].legacyCanonicalPrimitive==primitive &&
              prepared->policies[primitive].materialIndex==prepared->facts[primitive].materialIndex &&
              prepared->policies[primitive].sourcePrimitive==primitive);
        float uv;
        const auto vertex=prepared->indices[3*primitive];
        std::memcpy(&uv,reinterpret_cast<const uint8_t *>(prepared->raw.data())+
            prepared->compact.streams[gpu::Uv].offset+vertex*8,4);
        CHECK(uv==(primitive<40?0.f:primitive<60?2.f:3.f));
    }
    --limits.indices;
    CHECK(PrepareCompiledStaticWorld(map,limits,{0,0},draws,prepared,true).code==AdmissionCode::CapacityExceeded);
    CHECK(!prepared);
}

static void CompiledCutoutShadowPolicy() {
    using namespace native_frontend;
    OwnedNativeRoot map;
    map.snapshot.stamp=Stamp(1);
    auto product=std::make_shared<native_frontend::Products>();
    product->nativeStaticArea=true;
    product->instance={{1,42,1},Mesh(),Transform(0)};
    product->geometry.vertices.resize(3);
    for (auto& vertex : product->geometry.vertices) {
        vertex.normal[2]=1; vertex.tangent[0]=1; vertex.bitangent[1]=1; vertex.sign=1;
    }
    product->geometry.vertices[1].position[0]=1;
    product->geometry.vertices[2].position[1]=1;
    product->geometry.indices={0,1,2};
    product->geometry.surfaces={{0,0,3,0,3}};
    auto image=std::make_shared<Image>();
    image->revision={10,1};
    image->width=image->height=4;
    image->usage=Image::Usage::Diffuse;
    image->encoding=Image::Encoding::YCoCg;
    image->packedFormat=Image::PackedFormat::BC3;
    image->packed.resize(16);
    image->mips.push_back({4,4,0,16,16});
    auto& surface=product->surfaceMaterials.emplace_back();
    surface.image=image;
    surface.imageRevision=image->revision;
    surface.material.declaration="perforated interaction";
    surface.material.registers={1};
    surface.material.stages=2;
    auto mask=std::make_shared<Image>(*image);
    mask->revision={11,1};
    mask->usage=Image::Usage::Coverage;
    mask->encoding=Image::Encoding::GreenAlpha;
    mask->packedFormat=Image::PackedFormat::BC1;
    mask->packed.resize(8);
    mask->mips={{4,4,0,8,8}};
    auto& binding=product->opaqueSurfaces.emplace_back();
    binding.coverage=mask;
    binding.coverageRevision=mask->revision;
    binding.alphaCutoff=.5f;
    map.products={product};
    map.snapshot.instances={product->instance};
    StaticPrepareLimits limits{2,3,3,1,1,2,16,1048576};
    for (unsigned bits=0;bits<8;++bits) {
        binding.frontCutout=(bits&1)!=0;
        binding.noEmitterShadow=(bits&2)!=0;
        binding.cutoutShadow=(bits&4)!=0;
        std::vector<uint32_t> draws;
        std::shared_ptr<const PreparedStaticWorld> prepared;
        const auto error=PrepareCompiledStaticWorld(map,limits,{},draws,prepared);
        if (error) std::fprintf(stderr,"Cutout area preparation: %s\n",error.reason);
        CHECK(!error);
        CHECK(prepared->policies.size()==1 && prepared->facts.size()==1);
        const auto& policy=prepared->policies.front();
        CHECK(policy.triangleClass==prepared->facts.front().triangleClassAndFlags);
        CHECK(policy.triangleClass==((binding.frontCutout?g::CompiledFrontCutout:0u) |
                                     (binding.cutoutShadow?g::CompiledCutoutShadow:0u)));
        CHECK(policy.materialFlags==(3u | (binding.noEmitterShadow?g::CandidateNoEmitterShadow:0u)));
        CHECK(prepared->coverage[1]!=g::Absent && prepared->coverage[3]==0x3f000000u);
    }
}

static void CompiledMoverLifecycle() {
    SceneTimeline timeline(8);
    auto rows=std::make_shared<FixedMapSceneRows>();
    rows->drawables=1;
    rows->moverSources.resize(66, Mesh());
    {
        OwnedNativeRoot map;
        map.snapshot.stamp=Stamp(1);
        auto product=std::make_shared<native_frontend::Products>();
        product->instance={{1,42,1},Mesh(),Transform(0)};
        product->geometry.vertices.resize(3);
        for (auto& vertex : product->geometry.vertices) {
            vertex.normal[2]=1; vertex.tangent[0]=1; vertex.bitangent[1]=1; vertex.sign=1;
        }
        product->geometry.vertices[1].position[0]=1;
        product->geometry.vertices[2].position[1]=1;
        product->geometry.indices={0,1,2};
        product->geometry.surfaces={{0,0,3,0,3}};
        auto image=std::make_shared<native_frontend::Image>();
        image->revision={10,1};
        image->width=image->height=4;
        image->usage=native_frontend::Image::Usage::Diffuse;
        image->encoding=native_frontend::Image::Encoding::YCoCg;
        image->packedFormat=native_frontend::Image::PackedFormat::BC3;
        image->packed.resize(16);
        image->mips.push_back({4,4,0,16,16});
        auto& surface=product->surfaceMaterials.emplace_back();
        surface.image=image;
        surface.imageRevision=image->revision;
        surface.material.declaration="compiled opaque";
        surface.material.registers={1};
        surface.material.stages=1;
        product->opaqueSurfaces.emplace_back();
        map.products={product};
        map.snapshot.instances={product->instance};
        StaticPrepareLimits limits{2,3,3,1,1,1,16,1048576};
        std::shared_ptr<const PreparedStaticWorld> prepared;
        const auto error=PrepareCompiledStaticWorld(map,limits,{0,0},rows->moverDraws,prepared);
        if (error) std::fprintf(stderr,"Compiled mover preparation: %s\n",error.reason);
        CHECK(!error);
        CHECK((rows->moverDraws==std::vector<uint32_t>{0,1}));
        CHECK((prepared->compiledSharedDraws==std::vector<uint32_t>{0}));
        CHECK(prepared->members.size()==1 && prepared->geometries.size()==1 &&
              prepared->indices.size()==3 && prepared->facts.size()==1 &&
              prepared->rigidCount==2 && prepared->instances.size()==2);
        CHECK(prepared->draws[0].material==prepared->draws[1].material &&
              prepared->draws[0].stableMaterial==prepared->draws[1].stableMaterial &&
              prepared->instances[0].firstGeometry==prepared->instances[1].firstGeometry);
        CHECK(prepared->instances[0].currentTransformIndex!=prepared->instances[1].currentTransformIndex &&
              prepared->routes[0].legacyCustomId!=prepared->routes[1].legacyCustomId);

        CompiledPropBinding variant{surface,product->opaqueSurfaces.front()};
        auto colored=std::make_shared<native_frontend::Image>(*image);
        colored->revision={11,1};
        colored->packed.front()=127;
        variant.surface.image=colored;
        variant.surface.imageRevision=colored->revision;
        variant.surface.material.declaration="compiled colored opaque";
        limits.materials=limits.textures=2;
        CHECK(!PrepareCompiledStaticWorld(map,limits,{0,0},rows->moverDraws,prepared,
                                         true,{variant},{gpu::Absent,0}));
        const auto& original=prepared->draws[0];
        const auto& replacement=prepared->draws[1];
        CHECK(original.firstIndex==replacement.firstIndex &&
              original.indexCount==replacement.indexCount &&
              original.material!=replacement.material &&
              original.stableMaterial!=replacement.stableMaterial &&
              prepared->compiledSharedDraws==std::vector<uint32_t>{0});
        const auto& geometry=prepared->geometries[prepared->instances[1].firstGeometry];
        CHECK(geometry.uniformMaterialIndex==replacement.material &&
              geometry.uniformStableMaterialId==replacement.stableMaterial &&
              prepared->routes[1].uniformMaterial==replacement.material &&
              prepared->facts.size()==1 && prepared->indices.size()==3);
        limits.materials=1;
        CHECK(PrepareCompiledStaticWorld(map,limits,{0,0},rows->moverDraws,prepared,
                                        true,{variant},{gpu::Absent,0}).code==AdmissionCode::CapacityExceeded);
        CHECK(!prepared);
    }
    PublishedInstance area{};
    rows->first.push_back(area);
    rows->continuous.push_back(area);
    auto native=std::make_shared<CompiledMoverState>(66);
    const auto write=[&](uint32_t row,const InstanceSnapshot& value) {
        auto next=std::make_shared<CompiledMoverState>(*native);
        next->Set(row,value);
        native=std::move(next);
    };
    const auto view=[&](uint64_t serial) {
        const auto stamp=Stamp(serial);
        CHECK(timeline.Capture(stamp)==SceneResult::Ok);
        auto resources=Resources(stamp,rows->drawables+native->active);
        std::shared_ptr<const ScenePublication> out;
        CHECK(timeline.PrepareFixedMap(stamp,0,serial,rows,resources,out,native)==SceneResult::Ok);
        CHECK(out->Instances().size()==1 && &out->Instances()[0]==
              (timeline.CommittedSerial()?&rows->continuous[0]:&rows->first[0]));
        return out;
    };
    const InstanceHandle first{1,7,1}, sibling{1,8,1};
    InstanceSnapshot mover{first,Mesh(),Transform(20)};
    write(64,mover);
    write(65,{sibling,Mesh(),Transform(200)});
    write(63,{{1,9,1},Mesh(),Transform(300)});
    const auto closed=view(1);
    CHECK(closed->ChangedMovers()==std::vector<uint32_t>({63,64,65}) && closed->ActiveMovers()==3 && closed->WorkBank()==0);
    CHECK(!closed->FixedMover(64).continuous && !closed->FixedMover(65).continuous);
    CHECK(closed->FixedMover(64).current.source==closed->FixedMover(65).current.source);
    Commit(timeline,closed,1);
    mover.transform=Transform(90);
    write(64,mover);
    const auto rejected=view(2);
    CHECK(rejected->WorkBank()==1 && rejected->FixedMover(64).continuous);
    CHECK(timeline.Record(rejected)==SceneResult::Ok);
    timeline.Reject();
    timeline.Discard();
    CHECK(timeline.Committed()==closed);
    mover.transform=Transform(60);
    write(64,mover);
    const auto open=view(3);
    CHECK(open->WorkBank()==1 && open->PredecessorSerial()==1 &&
          open->FixedMover(64).previous.row0[3]==20 && open->FixedMover(65).previous.row0[3]==200);
    Commit(timeline,open,3);
    const auto settled=view(4);
    CHECK(settled->ChangedMovers()==std::vector<uint32_t>{64} && settled->FixedMover(64).previous.row0[3]==60);
    Commit(timeline,settled,4);
    const auto clean=view(5);
    CHECK(clean->ChangedMovers().empty() && clean->WorkBank()==1);
    Commit(timeline,clean,5);
    write(64,{});
    const auto absent=view(6);
    CHECK(absent->ChangedMovers()==std::vector<uint32_t>{64} && absent->WorkBank()==0 && absent->ActiveMovers()==2 &&
          !absent->FixedMover(64).current.handle.generation);
    Commit(timeline,absent,6);
    mover.handle={1,7,2};
    mover.transform=Transform(40);
    write(64,mover);
    const auto recreated=view(7);
    CHECK(recreated->WorkBank()==1 && !recreated->FixedMover(64).continuous &&
          recreated->FixedMover(64).previous.row0[3]==40 &&
          recreated->FixedMover(64).current.source==closed->FixedMover(64).current.source &&
          recreated->FixedMover(65).current.handle==sibling && recreated->FixedMover(65).continuous);
    Commit(timeline,recreated,7);
    CHECK(closed->FixedMover(64).current.handle==first && closed->FixedMover(64).current.transform.row0[3]==20);
}

static void EmptyLogicalMembership() {
    SceneTimeline timeline(8); InstanceHandle h{1, 0, 1};
    RootSnapshot root{Stamp(1), {{h, Mesh(), Transform(1), false, true}}};
    CHECK(timeline.Capture(root.stamp) == SceneResult::Ok);
    std::shared_ptr<const ScenePublication> p;
    CHECK(timeline.Prepare(root, {}, Resources(root.stamp, 1), p) == SceneResult::IncoherentResources);
    CHECK(timeline.Prepare(root, {}, Resources(root.stamp, 0), p) == SceneResult::Ok);
    CHECK(p->Instances().size() == 1 && !p->Instances()[0].continuous);
    Commit(timeline, p, 1);
    root.stamp = Stamp(2); root.instances[0].completedEmptyStaticArea = false;
    CHECK(timeline.Capture(root.stamp) == SceneResult::Ok);
    CHECK(timeline.Prepare(root, {}, Resources(root.stamp, 1), p) == SceneResult::MissingProduct);
    CHECK(timeline.CommittedSerial() == 1);
    CHECK(timeline.Prepare(root, Products(), Resources(root.stamp, 1), p) == SceneResult::Ok);
    CHECK(!p->Instances()[0].continuous && p->WorkBank() == 1);
    Commit(timeline, p, 2);
    root.stamp = Stamp(3); root.instances[0].completedEmptyStaticArea = true;
    CHECK(timeline.Capture(root.stamp) == SceneResult::Ok);
    CHECK(timeline.Prepare(root, {}, Resources(root.stamp, 0), p) == SceneResult::Ok);
    CHECK(!p->Instances()[0].continuous && p->WorkBank() == 0);
}
static void StaticPreparationChunks() {
    {
      using namespace renderer_clean::connected;
      DescriptorEvents events{};CHECK(!DescriptorDecisionValid(events));
      DescriptorMark(nullptr,DescriptorEvent::NoCallReuse);
      DescriptorMark(&events,DescriptorEvent::Rebuilt);DescriptorMark(&events,DescriptorEvent::Rebuilt);
      for(auto event:{DescriptorEvent::SceneRevision,DescriptorEvent::Response,DescriptorEvent::Coverage,
          DescriptorEvent::SkyBuffer,DescriptorEvent::ImageTable,DescriptorEvent::SkyPresenceOrCubeList,
          DescriptorEvent::UvMode,DescriptorEvent::UvBuffer,DescriptorEvent::MaterialAppend,
          DescriptorEvent::ImageAppend,DescriptorEvent::EmissionUpdate,DescriptorEvent::SkyPayload})
        DescriptorMark(&events,event);
      CHECK(DescriptorDecisionValid(events) && events[static_cast<size_t>(DescriptorEvent::Rebuilt)]==1);
      CHECK(std::count(events.begin(),events.end(),1u)==13); // Overlapping reasons count once per root.
      DescriptorMark(&events,DescriptorEvent::CheckedReuse);CHECK(!DescriptorDecisionValid(events));
      struct FakeSky {std::vector<int> cubes;};
      const FakeSky empty{},anotherEmpty{},one{{17}},other{{18}};
      const FakeSky *absent=nullptr;
      const auto equal=[](int a,int b){return a==b;};
      const auto effective=[](const FakeSky *sky){return sky && !sky->cubes.empty()?sky->cubes[0]:17;};
      // Both bind the fallback, yet the conservative guard compares owner
      // presence. The renamed event must not claim a physical texture change.
      CHECK(effective(absent)==effective(&empty));
      CHECK(DescriptorSkyPresenceOrCubeListChanged(absent,&empty,equal));
      CHECK(!DescriptorSkyPresenceOrCubeListChanged(&empty,&anotherEmpty,equal));
      CHECK(!DescriptorSkyPresenceOrCubeListChanged(absent,absent,equal));
      CHECK(DescriptorSkyPresenceOrCubeListChanged(&empty,&one,equal));
      CHECK(DescriptorSkyPresenceOrCubeListChanged(&one,&other,equal));
      CHECK(!DescriptorSkyPresenceOrCubeListChanged(&one,&one,equal));
      DescriptorEvents fallback{};
      if(DescriptorSkyPresenceOrCubeListChanged(absent,&empty,equal)) {
        DescriptorMark(&fallback,DescriptorEvent::SkyPresenceOrCubeList);
        DescriptorMark(&fallback,DescriptorEvent::RetiredSkyPresenceOrCubeList);
      }
      CHECK(fallback[static_cast<size_t>(DescriptorEvent::SkyPresenceOrCubeList)]==1 &&
            fallback[static_cast<size_t>(DescriptorEvent::RetiredSkyPresenceOrCubeList)]==1);
    }
    OwnedNativeRoot root;root.snapshot.stamp=Stamp(1);
    auto p=std::make_shared<native_frontend::Products>();
    p->instance={{1,7,2},Mesh(),Transform(3),false,false};
    auto &g=p->geometry;g.vertices.resize(1542);g.indices.resize(1542);
    for(uint32_t i=0;i<1542;++i){auto &v=g.vertices[i];v.position[0]=float(i);v.normal[2]=1;v.tangent[0]=1;v.bitangent[1]=1;v.sign=1;g.indices[i]=i;}
    g.surfaces={{0,0,1539,0,1539},{1,1539,3,1539,3}};
    for(unsigned surface=0;surface<2;++surface){
        auto image=std::make_shared<native_frontend::Image>();image->revision={11+surface,1};image->width=image->height=2;
        for(unsigned pixel=0;pixel<4;++pixel){image->rgba.push_back(surface?0:255);image->rgba.push_back(surface?255:0);image->rgba.push_back(0);image->rgba.push_back(255);}
        native_frontend::SurfaceMaterial material;material.ordinal=surface;material.image=image;material.imageRevision=image->revision;
        material.material.stages=2;material.material.conditionRegister=0;material.material.colorRegisters={1,2,3,4};material.material.registers={1,.75f,.625f,.875f,1};material.material.declaration=surface?"green":"red";p->surfaceMaterials.push_back(material);
    }
    root.products.push_back(p);root.snapshot.instances.push_back(p->instance);
    StaticPrepareLimits limits{1,1542,1542,2,2,2,4,1048576};
    std::shared_ptr<const PreparedStaticWorld> prepared;
    CHECK(!PrepareStaticWorld(root,limits,prepared));CHECK(prepared && prepared->geometries.size()==3);
    CHECK(prepared->instances[0].stableInstanceIdLo==8 && prepared->instances[0].stableInstanceIdHi==2);
    CHECK(prepared->instances[0].geometryCount==3 && prepared->routes[0].geometryCount==3);
    CHECK(prepared->geometries[0].primitiveCount==256 && prepared->geometries[1].legacyPrimitiveBase==256);
    CHECK(prepared->geometries[2].indexBase==1536 && prepared->geometries[2].indexCount==6 && prepared->geometries[2].triangleFactBase==512 && prepared->geometries[2].primitiveCount==2);
    CHECK(prepared->facts[512].materialIndex==0 && prepared->facts[513].materialIndex==1 && prepared->facts[513].legacyCanonicalPrimitive==513);
    CHECK(prepared->indices[1536]==1536 && prepared->textures[0].rgba32f[0]==.75f && prepared->textures[1].rgba32f[1]==.625f);
    CHECK(StaticPreparationMatches(root,*prepared));
    std::shared_ptr<const PreparedStaticWorld> local;
    CHECK(!PrepareStaticWorld(root,limits,local,true));
    CHECK(local->rigidCount==2 && local->instances.size()==2 && local->members.size()==1);
    // Count-only preflight reaches every arena even when geometry, texture and
    // byte limits all fail. Compare to the independently packed small root.
    {
      SceneDemand demand;
      auto small=limits;small.rigidArena={1541,1541,16,1};small.textures=1;small.imagePixels=3;
      CHECK(!MeasureSceneDemand(root,small,4,demand) && demand.complete);
      CHECK(demand.members==1 && demand.rigidMembers==1 && demand.sourceRevisions==1);
      CHECK(demand.vertices==1542 && demand.indices==1542 && demand.nativeSurfaces==2 && demand.selectedSurfaces==2);
      CHECK(demand.instances==local->instances.size() && demand.geometries==local->geometries.size());
      CHECK(demand.textures==local->textures.size() && demand.textures==2 && demand.imagePixels==8 && demand.maxImagePixels==4);
      CHECK(demand.imageBytes==128 && demand.rgbaConversionBytes==128 && demand.materialsUpper==2);
      CHECK(demand.sceneVersionBytes==8256); // Four complete table bundles, no AS.
      unsigned exactExceeded=0;for(const auto &r:demand.limits)if(!r.upperBound && r.required>r.allowed)++exactExceeded;
      CHECK(exactExceeded==5); // vertices, indices, bytes, textures, per-image pixels.
      CHECK(local->raw.size()==12344 && local->indices.size()==1542); // Includes per-stream 16-byte alignment.
      auto exact=limits;exact.rigidArena={1542,1542,16,UINT64_MAX};
      CHECK(!MeasureSceneDemand(root,exact,4,demand) && demand.complete);
      for(const auto &r:demand.limits)CHECK(r.required<=r.allowed);
      CHECK(!CheckRigidArena(root.snapshot.stamp,exact.rigidArena,demand.vertices,demand.indices));
      auto clone=std::make_shared<native_frontend::Products>(*p);clone->instance.handle.slot=43;
      auto empty=std::make_shared<native_frontend::Products>();empty->instance={{1,84,1},Mesh(),Transform(0),false,true};empty->completedEmptyStaticArea=true;
      auto multiple=root;multiple.products.push_back(clone);multiple.snapshot.instances.push_back(clone->instance);
      multiple.products.push_back(empty);multiple.snapshot.instances.push_back(empty->instance);
      CHECK(!MeasureSceneDemand(multiple,small,4,demand) && demand.complete && demand.members==3 && demand.emptyMembers==1);
      CHECK(demand.sourceRevisions==1 && demand.vertices==3084 && demand.indices==3084 && demand.textures==2 && demand.instances==5);
      multiple.products[1].reset();
      CHECK(MeasureSceneDemand(multiple,small,4,demand).code==AdmissionCode::MissingGeometry && !demand.complete);
      exact.rigidArena.vertices=UINT32_MAX;
      CHECK(MeasureSceneDemand(root,exact,4,demand).code==AdmissionCode::ByteOverflow && !demand.complete);
    }
    CHECK(local->geometries.size()==2 && local->geometries[0].primitiveCount==513 && local->geometries[1].indexBase==1539);
    CHECK(local->instances[0].instanceKind==2 && local->instances[0].legacyCustomInstanceId==2 && local->instances[1].legacyCustomInstanceId==3);
    CHECK(local->routes[1].pool==2 && local->routes[1].uniformMaterial==1 && local->alpha[1].pool==2);
    {
      auto area=std::make_shared<native_frontend::Products>(*p);area->nativeStaticArea=true;
      auto world=root;world.products[0]=area;
      auto cap=limits;cap.members=2;cap.rigidArena={4096,4096,4,1048576};
      std::shared_ptr<const PreparedStaticWorld> worldCatalogue;
      CHECK(!PrepareStaticWorld(world,cap,worldCatalogue,true));
      auto rigid=std::make_shared<native_frontend::Products>(*p);
      rigid->instance.handle.slot=30;++rigid->instance.source.asset;
      rigid->surfaceMaterials[0]=p->surfaceMaterials[1];rigid->surfaceMaterials[0].ordinal=0;
      world.products.push_back(rigid);world.snapshot.instances.push_back(rigid->instance);
      std::shared_ptr<const PreparedStaticWorld> appended;
      CHECK(!PrepareRigidSources(world,worldCatalogue,cap,appended));
      CHECK(appended->geometryCounts.responseCount==2 && appended->rigidBatches.size()==1);
      const auto &batch=*appended->rigidBatches.back()->packed;
      CHECK(batch.responses.empty() && batch.textures.empty() && batch.draws[0].material==1 && batch.draws[1].material==1);
    }
    {
      auto changed=std::make_shared<native_frontend::Products>(*p);
      changed->surfaceMaterials[0]=p->surfaceMaterials[1];changed->surfaceMaterials[0].ordinal=0;
      auto current=root;current.snapshot.stamp=Stamp(2);current.products[0]=changed;current.ownedPayloadBytes=4096;
      CHECK(!StaticPreparationMatches(current,*local) && StaticPreparationGeometryMatches(current,*local));
      std::shared_ptr<const PreparedStaticWorld> remapped;
      CHECK(!PrepareStaticMembership(current,local,limits,remapped));
      CHECK(remapped->catalogue==local && remapped->raw.empty() && remapped->indices.empty() && remapped->textures.empty());
      CHECK(remapped->sourceDraws==std::vector<uint32_t>({0,1}) && remapped->draws[0].material==1);
      CHECK(remapped->geometries[0].uniformMaterialIndex==1 && remapped->routes[0].uniformMaterial==1);
      CHECK(remapped->draws[0].stableMaterial!=local->draws[0].stableMaterial &&
          remapped->geometries[0].uniformStableMaterialId==remapped->draws[0].stableMaterial);
      CHECK(StaticPreparationMatches(current,*remapped) && local->draws[0].material==0 && local->routes[0].uniformMaterial==0);
      CHECK(remapped->ownedPayloadBytes>=4096);
      auto small=limits;small.payloadBytes=4095;
      std::shared_ptr<const PreparedStaticWorld> noPartial;
      CHECK(PrepareStaticMembership(current,local,small,noPartial).code==AdmissionCode::CapacityExceeded && !noPartial);
      // Nonresident values still fail; the error owns names after current root
      // destruction. It does not borrow a failed worker's product string.
      changed=std::make_shared<native_frontend::Products>(*changed);current.products[0]=changed;
      changed->surfaceMaterials[0].material.declaration="unresident/current";
      changed->surfaceMaterials[0].material.registers[1]=.125f;
      auto error=PrepareStaticMembership(current,local,limits,remapped);
      CHECK(error.code==AdmissionCode::SourceRevisionUnready && !remapped && error.context);
      CHECK(error.context->find("geometry_candidates=1")!=std::string::npos &&
          error.context->find("material='unresident/current'")!=std::string::npos);
      current.products.clear();changed.reset();char message[2048];FormatAdmissionError(error,message,sizeof(message));
      CHECK(std::string(message).find("source=")!=std::string::npos && std::string(message).find("unresident/current")!=std::string::npos);
      auto invalid=std::make_shared<native_frontend::Products>(*p);invalid->geometry.vertices[0].position[0]+=1;
      current=root;current.products[0]=invalid;
      CHECK(!StaticPreparationGeometryMatches(current,*local));
      auto mismatch=PrepareStaticMembership(current,local,limits,remapped);
      CHECK(mismatch.code==AdmissionCode::SourceRevisionUnready && !remapped && mismatch.context &&
            mismatch.context->find("candidate_difference=bind_geometry")!=std::string::npos &&
            mismatch.context->find("surface=4294967295")!=std::string::npos &&
            mismatch.context->find("omitted=-1")!=std::string::npos);
      invalid=std::make_shared<native_frontend::Products>(*p);invalid->instance.transform.row0[0]=2;
      current.products[0]=invalid;current.snapshot.instances[0]=invalid->instance;
      mismatch=PrepareStaticMembership(current,local,limits,remapped);
      CHECK(mismatch.code==AdmissionCode::SourceRevisionUnready && !remapped && mismatch.context &&
            mismatch.context->find("candidate_difference=nonrigid_transform")!=std::string::npos);
      invalid=std::make_shared<native_frontend::Products>(*p);current.snapshot.instances[0]=invalid->instance;
      invalid->surfaceMaterials[0].diagnosticOmitted=true;
      current.filteredStaticDiagnostic=true;current.products[0]=invalid;
      CHECK(!StaticPreparationGeometryMatches(current,*local));
      CHECK(PrepareStaticMembership(current,local,limits,remapped).code==AdmissionCode::SourceRevisionUnready && !remapped);
    }
    float firstLocal=99;std::memcpy(&firstLocal,local->raw.data(),4);CHECK(firstLocal==0);
    auto moved=std::make_shared<native_frontend::Products>(*p);moved->instance.transform=Transform(9);
    root.products[0]=moved;root.snapshot.instances[0]=moved->instance;
    CHECK(StaticPreparationMatches(root,*local) && !StaticPreparationMatches(root,*prepared));
    moved->instance.transform.row0[0]=2;root.snapshot.instances[0]=moved->instance;
    CHECK(!StaticPreparationMatches(root,*local));
    root.products[0]=p;root.snapshot.instances[0]=p->instance;

    // A preloaded source can be instanced by a new native incarnation without
    // copying/repacking immutable geometry or confusing its dense GPU slot.
    auto clone=std::make_shared<native_frontend::Products>(*p);
    clone->instance.handle={1,19,4};clone->instance.transform=Transform(15);
    root.products.push_back(clone);root.snapshot.instances.push_back(clone->instance);
    StaticPrepareLimits membersLimits=limits;membersLimits.members=3;membersLimits.surfaces=6;
    std::shared_ptr<const PreparedStaticWorld> membership;
    CHECK(!PrepareStaticMembership(root,local,membersLimits,membership));
    CHECK(membership->catalogue==local && membership->raw.empty() && membership->indices.empty());
    CHECK(membership->rigidCount==4 && membership->draws[2].parent==1 && membership->sourceDraws[2]==0);
    CHECK(membership->instances[2].stableInstanceIdLo!=membership->instances[0].stableInstanceIdLo ||
          membership->instances[2].stableInstanceIdHi!=membership->instances[0].stableInstanceIdHi);
    CHECK(StaticPreparationMatches(root,*membership));
    root.products.erase(root.products.begin());root.snapshot.instances.erase(root.snapshot.instances.begin());
    std::shared_ptr<const PreparedStaticWorld> removed;
    CHECK(!PrepareStaticMembership(root,local,membersLimits,removed));
    CHECK(removed->rigidCount==2 && removed->instances[0].legacyCustomInstanceId==2 &&
          removed->instances[0].stableInstanceIdLo==membership->instances[2].stableInstanceIdLo &&
          removed->instances[0].stableInstanceIdHi==membership->instances[2].stableInstanceIdHi);
    auto reused=std::make_shared<native_frontend::Products>(*clone);++reused->instance.handle.generation;
    root.products[0]=reused;root.snapshot.instances[0]=reused->instance;
    CHECK(!StaticPreparationMatches(root,*removed));
    CHECK(!PrepareStaticMembership(root,local,membersLimits,membership));
    CHECK(membership->instances[0].stableInstanceIdLo!=removed->instances[0].stableInstanceIdLo ||
          membership->instances[0].stableInstanceIdHi!=removed->instances[0].stableInstanceIdHi);
    auto unavailable=std::make_shared<native_frontend::Products>(*reused);
    unavailable->surfaceMaterials[0].material.registers[1]=.125f;root.products[0]=unavailable;
    CHECK(PrepareStaticMembership(root,local,membersLimits,membership).code==AdmissionCode::SourceRevisionUnready && !membership);
    root.products[0]=reused;membersLimits.members=0;
    CHECK(PrepareStaticMembership(root,local,membersLimits,membership).code==AdmissionCode::CapacityExceeded && !membership);
    root.products={p};root.snapshot.instances={p->instance};

    // Duplicate source keys must retain catalogue order and the native area's
    // exact incarnation check, even when current membership is reordered.
    {
      auto a=std::make_shared<native_frontend::Products>(*p);a->nativeStaticArea=true;a->instance.transform=Transform(0);
      auto b=std::make_shared<native_frontend::Products>(*a);b->instance.handle.slot=91;
      OwnedNativeRoot areas;areas.snapshot.stamp=Stamp(5);areas.products={a,b};areas.snapshot.instances={a->instance,b->instance};
      auto cap=limits;cap.members=4;cap.vertices=4000;cap.indices=4000;cap.surfaces=8;cap.materials=8;cap.textures=8;cap.payloadBytes=8*1048576;
      std::shared_ptr<const PreparedStaticWorld> indexedCatalogue,indexed;
      CHECK(!PrepareStaticWorld(areas,cap,indexedCatalogue,true));
      auto reordered=areas;reordered.snapshot.stamp=Stamp(6);std::reverse(reordered.products.begin(),reordered.products.end());
      std::reverse(reordered.snapshot.instances.begin(),reordered.snapshot.instances.end());
      CHECK(!PrepareStaticMembership(reordered,indexedCatalogue,cap,indexed));
      CHECK(indexed->members[0].instance.handle==b->instance.handle && indexed->members[1].instance.handle==a->instance.handle);
      CHECK(indexed->sourceDraws==std::vector<uint32_t>({1,0}) && StaticPreparationMatches(reordered,*indexed));
      auto held=indexed;reordered.products.pop_back();reordered.snapshot.instances.pop_back();
      CHECK(PrepareStaticMembership(reordered,indexedCatalogue,cap,indexed).code==AdmissionCode::IncompleteScene && !indexed);
      CHECK(held->members.size()==2 && held->sourceDraws==std::vector<uint32_t>({1,0}));
      auto stale=std::make_shared<native_frontend::Products>(*b);++stale->instance.source.reload;
      reordered=areas;reordered.products[1]=stale;reordered.snapshot.instances[1]=stale->instance;
      CHECK(PrepareStaticMembership(reordered,indexedCatalogue,cap,indexed).code==AdmissionCode::SourceRevisionUnready && !indexed);
    }

    auto current=std::make_shared<native_frontend::Products>(*p);current->surfaceMaterials[1].material.registers[2]=.5f;root.products[0]=current;root.snapshot.stamp=Stamp(2);
    CHECK(!StaticPreparationMatches(root,*prepared));
    std::shared_ptr<const PreparedStaticWorld> rejected=prepared;--limits.indices;
    CHECK(PrepareStaticWorld(root,limits,rejected).code==AdmissionCode::CapacityExceeded && !rejected);
    CHECK(prepared->textures[1].rgba32f[1]==.625f);
    root.products[0]=p;root.filteredStaticDiagnostic=true;limits.indices=1542;limits.surfaces=3;
    p->geometry.surfaces.push_back({2,1542,0,1542,0});
    native_frontend::SurfaceMaterial omitted;omitted.ordinal=2;omitted.diagnosticOmitted=true;p->surfaceMaterials.push_back(omitted);
    std::shared_ptr<const PreparedStaticWorld> withEmpty;
    CHECK(!PrepareStaticWorld(root,limits,withEmpty));
    CHECK(withEmpty->geometries.size()==3 && withEmpty->indices.size()==1542 && withEmpty->facts.size()==514);
    auto malformed=std::make_shared<native_frontend::Products>(*p);
    malformed->surfaceMaterials[2].image=p->surfaceMaterials[0].image;
    auto invalidOmission=root;invalidOmission.products[0]=malformed;
    CHECK(!StaticPreparationMatches(invalidOmission,*withEmpty) && !StaticPreparationGeometryMatches(invalidOmission,*withEmpty));
    root.filteredStaticDiagnostic=false;
    CHECK(PrepareStaticWorld(root,limits,rejected).code==AdmissionCode::UnsupportedMaterial && !rejected);
    root.filteredStaticDiagnostic=true;p->geometry.surfaces[2].vertexCount=1;
    CHECK(PrepareStaticWorld(root,limits,rejected).code==AdmissionCode::UnsupportedGeometry && !rejected);
    p->geometry.surfaces[2].vertexCount=0;p->surfaceMaterials[2].diagnosticOmitted=false;
    CHECK(PrepareStaticWorld(root,limits,rejected).code==AdmissionCode::UnsupportedGeometry && !rejected);
}
static void LateLightHistoryJoin() {
    NativeSphereLight a,b;
    a.identity={1,4,1}; a.revision=1; a.entityNumber=10; a.emitterRadius=4; a.influenceRadius=24; a.radiance={432,216,108};
    b=a;b.identity.slot=9;b.entityNumber=11;b.radiance={2,1,0};
    const std::vector<NativeSphereLight> previous{a,b};
    for(unsigned variant=0;variant<5;++variant) {
        auto now=std::vector<NativeSphereLight>{b,a};
        if(variant==1)now[0].radiance[0]=3;
        if(variant==2)now[1].radiance={0,0,0};
        if(variant==3)now[0].nativeFlags=5;
        if(variant==4)now[1].identity.generation=2;
        SphereLightTable prepared,late,reference;
        CHECK(PackSphereLights(now,{},prepared) && PackSphereLights(now,previous,reference));
        CHECK(PreparedSphereMatches(now,prepared));
        auto stale=now;stale[0].origin[0]+=1;
        CHECK(!PreparedSphereMatches(stale,prepared));
        CHECK(RemapPreparedSphereLights(now,previous,prepared,late));
        CHECK(late.previousToCurrent==reference.previousToCurrent && late.currentToPrevious==reference.currentToPrevious);
        CHECK(late.records.size()==reference.records.size() && (late.records.empty() || !std::memcmp(late.records.data(),reference.records.data(),late.records.size()*112)));
    }
}
static void Md5CapacityDemands() {
    OwnedNativeRoot root;root.snapshot.stamp=Stamp(1);
    for(uint32_t slot:{42u,354u}) {
        auto p=std::make_shared<native_frontend::Products>();
        p->instance={{1,slot,1},Mesh(),Transform(0),false,false};
        p->geometry.vertices.resize(4);p->geometry.indices.resize(6);
        p->geometry.surfaces={{0,0,4,0,6}};p->geometry.skinJointCount=2;
        p->surfaceMaterials.resize(1);
        auto pose=std::make_shared<native_frontend::SkinPose>();pose->joints.resize(2);p->skinPose=pose;
        root.products.push_back(p);root.snapshot.instances.push_back(p->instance);
    }
    StaticPrepareLimits limits{8,256,1024,32,32,32,1024,4*1048576};limits.skin={8,12,2,4,1048576};
    Md5Demand demand;CHECK(!MeasureMd5Demand(root,limits,demand));
    CHECK(demand.complete && demand.owners==2 && demand.sources==1);
    CHECK(demand.current.vertices==8 && demand.current.indices==12 && demand.current.surfaces==2 && demand.current.joints==4);
    CHECK(demand.bind.vertices==4 && demand.bind.indices==6);
    const char *names[]={"vertex","index","surface","joint"};
    const uint64_t used[]={4,6,1,2},required[]={8,12,2,4};
    for(unsigned dimension=0;dimension<4;++dimension) {
        auto small=limits;
        uint32_t *caps[]={&small.skin.vertices,&small.skin.indices,&small.skin.surfaces,&small.skin.joints};
        --*caps[dimension];
        auto error=MeasureMd5Demand(root,small,demand);
        CHECK(error.code==AdmissionCode::CapacityExceeded && error.entity.slot==354 && error.countCapacity);
        CHECK(error.used==used[dimension] && error.additional==used[dimension] && error.observed==required[dimension] && error.limit==required[dimension]-1);
        CHECK(std::string(error.reason).find(names[dimension])!=std::string::npos);
        CHECK(demand.complete && demand.owners==2 && demand.current.vertices==8 && demand.current.indices==12 && demand.current.joints==4);
        char text[1024];FormatAdmissionError(error,text,sizeof(text));CHECK(std::string(text).find("required=")!=std::string::npos);
        std::shared_ptr<const PreparedStaticWorld> absent;
        const auto preparation=PrepareStaticWorld(root,small,absent,true);
        CHECK(!absent && preparation.code==error.code && preparation.used==error.used && preparation.observed==error.observed && preparation.limit==error.limit);
    }
    auto unavailable=limits;unavailable.skin.vertices=0;
    CHECK(MeasureMd5Demand(root,unavailable,demand).code==AdmissionCode::CapacityUnconfigured && demand.complete);
    root.products[1].reset();CHECK(MeasureMd5Demand(root,limits,demand).code==AdmissionCode::MissingGeometry && !demand.complete);
    Md5BufferPlan plan;StaticPrepareLimits::SkinCapacity capacity{8,48,8,16,2*1048576};
    CHECK(!PlanMd5Buffers(capacity,5,plan));
    CHECK(plan.pool.bytes==928 && plan.bindBytes==896 && plan.indexBytes==192 && plan.perSlotBytes==6368 && plan.totalBytes==32928);
    CHECK(plan.allocations==52 && plan.largestBufferBytes==1408);
    const StaticPrepareLimits::SkinCapacity enproProfile{65536,262144,512,8192,536870912};
    Md5BufferPlan enproPlan;CHECK(!PlanMd5Buffers(enproProfile,16,enproPlan));
    CHECK(enproPlan.perSlotBytes==16209860 && enproPlan.totalBytes==267746368 && enproPlan.allocations==162);
    std::cout<<"Configured Enpro MD5 buffer request: slots=16 allocations=162 bytes=267746368 (not measured scene demand/driver allocation)\n";
    const StaticPrepareLimits::SkinCapacity boundedEnpro{196608,1048576,512,8192,536870912};
    Md5BufferPlan four,sixteen;
    CHECK(!PlanMd5Buffers(boundedEnpro,4,four) && four.totalBytes==231563024 && four.allocations==42);
    CHECK(PlanMd5Buffers(boundedEnpro,16,sixteen).code==AdmissionCode::GpuBudgetExceeded && sixteen.totalBytes==847608896);
    // Actual captured root-1 counts are constraints, not a fabricated new scene.
    CHECK(boundedEnpro.vertices>=157544 && boundedEnpro.indices>=776469 && boundedEnpro.surfaces>=78 && boundedEnpro.joints>=1970);
    const StaticPrepareLimits::SkinCapacity sceneEnvelope{262144,2097152,512,8192,536870912};
    CHECK(!PlanMd5Buffers(sceneEnvelope,4,four) && four.totalBytes==358790176 && four.allocations==42);
    CHECK(four.pool.bytes*4ull+512*80*4ull==121798656); // Cold raw/route initialization, not per-frame traffic.
    capacity.bytes=32928;CHECK(!PlanMd5Buffers(capacity,5,plan));--capacity.bytes;
    const auto budget=PlanMd5Buffers(capacity,5,plan);
    CHECK(budget.code==AdmissionCode::GpuBudgetExceeded && budget.observed==32928 && budget.limit==32927);
    gpu::CompactPool pool;CHECK(Md5CompactLayout(8,5,3,pool) && pool.bytes==928 && pool.streams[gpu::PreviousPosition].count==3);
    CHECK(!Md5CompactLayout(8,9,3,pool) && !Md5CompactLayout(UINT32_MAX,0,0,pool));
    capacity={8,48,UINT32_MAX,UINT32_MAX,UINT64_MAX};
    CHECK(PlanMd5Buffers(capacity,UINT32_MAX,plan).code==AdmissionCode::ByteOverflow);
}
namespace renderer_clean {

struct RigidModelCacheTestAccess {
    static void Add(RigidModelCache& cache, const RigidModelKey& key, uint32_t gpuId, size_t bindingCount) {
        cache.keyToIndex_.emplace(key, static_cast<uint32_t>(cache.entries_.size()));
        auto& entry = cache.entries_.emplace_back();
        entry.modelId = gpuId;
        entry.hasDrawables = gpuId != g::Absent;
        entry.hasDynamicLayers = entry.hasDrawables;
        entry.conditionalBindings.resize(bindingCount);
    }
};

} // namespace renderer_clean

static void SkinExitFanTopology() {
    // Nonzero base, different corner order, only the central vertex is closed.
    const auto disk=SkinnedFanMasks({5,6,7, 7,8,5, 5,8,6},5,4);
    CHECK(disk.size()==3 && disk[0]==0x01000000u && disk[1]==0x04000000u && disk[2]==0x01000000u);
    const auto reject=[](const std::vector<uint32_t>& list) {
        for (const auto mask : SkinnedFanMasks(list,5,7)) CHECK(mask==0);
    };
    reject({5,6,7, 5,7,8, 5,8,6, 5,9,10, 5,10,11, 5,11,9}); // disconnected rings
    reject({5,6,7, 5,7,8, 5,6,8}); // inconsistent winding
    reject({5,6,7, 5,7,8, 5,8,9}); // open split
    reject({5,6,7, 5,7,8, 5,8,6, 5,8,6}); // duplicate
    reject({5,6,7, 5,7,8, 5,8,5}); // degenerate
    reject({5,6,7, 5,7,8, 5,8,12}); // invalid index
}

static void RigidWarmModelIdentity() {
    RigidModelCache cache;
    RigidModelKey rejected{}, modelA{}, modelB{};
    modelA.skinVersion = 1;
    modelB.skinVersion = 2;
    RigidModelCacheTestAccess::Add(cache, rejected, g::Absent, 0);
    RigidModelCacheTestAccess::Add(cache, modelA, 0, 1);
    RigidModelCacheTestAccess::Add(cache, modelB, 1, 2);

    const auto makeOwner = [](uint32_t slot, uint32_t entity, uint64_t generation,
                              uint32_t model, size_t bindingCount, float red) {
        RigidSlotDelta owner{};
        owner.slotIndex = slot;
        owner.entityHandle = entity;
        owner.generation = generation;
        owner.modelId = model;
        owner.active = true;
        auto rows = std::make_shared<std::vector<g::RigidConditionalEmission>>(bindingCount);
        rows->back().color[0] = red;
        owner.conditionalEmission = std::move(rows);
        return owner;
    };
    const auto ownerA = makeOwner(4, 12, 1, 0, 1, 0.25f);
    const auto ownerB = makeOwner(5, 13, 2, 1, 2, 0.75f);

    CHECK(!cache.Entries()[ownerA.modelId].hasDrawables);
    CHECK(cache.Entries()[ownerB.modelId].conditionalBindings.size() == 1);
    const auto* cachedA = cache.FindPublishedModel(modelA, ownerA.modelId, ownerA.conditionalEmission->size());
    const auto* cachedB = cache.FindPublishedModel(modelB, ownerB.modelId, ownerB.conditionalEmission->size());
    CHECK(cachedA && cachedA->hasDynamicLayers && cachedA->conditionalBindings.size() == 1);
    CHECK(cachedB && cachedB->hasDynamicLayers && cachedB->conditionalBindings.size() == 2);
    CHECK(!cache.FindPublishedModel(rejected, ownerA.modelId, 0));
    CHECK(!cache.FindPublishedModel(modelA, ownerB.modelId, 1));
    CHECK(!cache.FindPublishedModel(modelB, ownerB.modelId, 1));
    CHECK(!cache.FindPublishedModel(modelB, ownerB.modelId, g::RigidConditionalBindingsPerSlot + 1));

    // Recycle A's slot for a different owner of B's model. The former slot
    // contents must never select its recipe or replace B's own values.
    const auto replacement = makeOwner(ownerA.slotIndex, 12, 3, 1, 2, 0.5f);
    CHECK(replacement.generation != ownerA.generation);
    CHECK(!cache.FindPublishedModel(modelB, ownerA.modelId, ownerA.conditionalEmission->size()));
    CHECK(cache.FindPublishedModel(modelB, replacement.modelId, replacement.conditionalEmission->size()) == cachedB);
    CHECK((ownerA.EmitterRgb(0) == std::array<float, 3>{0.25f, 0.0f, 0.0f}));
    CHECK((ownerB.EmitterRgb(1) == std::array<float, 3>{0.75f, 0.0f, 0.0f}));
    CHECK((replacement.EmitterRgb(1) == std::array<float, 3>{0.5f, 0.0f, 0.0f}));
}

static void RigidEmissionPublication() {
    RigidEmissionTriangle local;
    local.points = {{{0,0,0}, {2,0,0}, {0,2,0}}};
    local.uv = {{{0,0}, {1,0}, {0,1}}};
    local.color = {1,1,1};
    local.surface = 3;
    local.primitive = 1;
    local.canonical = 23;
    local.material = 4;
    local.texture = 7;
    local.width = local.height = 32;
    local.reverseNormal = true;
    PreparedEmission first, moved, reused;
    first.settings = moved.settings = reused.settings = {8, 16, 4, .01f, 0};
    EmissionTriangle a, b, c;
    CHECK(BuildRigidEmissionTriangle(local, Transform(10), {1,3,1}, Mesh(), 5, a));
    CHECK(BuildRigidEmissionTriangle(local, Transform(12), {1,3,1}, Mesh(), 5, b));
    CHECK(BuildRigidEmissionTriangle(local, Transform(12), {1,3,2}, Mesh(), 5, c));
    CHECK(a.record.instanceId == 5 && a.record.primitiveIndex == 23);
    CHECK(a.record.normalAndArea[2] == -1 && a.record.normalAndArea[3] == 2);
    CHECK(a.replay[24] == 4 && a.replay[26] == 23 && a.replay[28] == 7);
    CHECK(a.record.positionAndRadius[0] < b.record.positionAndRadius[0]);
    first.triangles = {a};
    moved.triangles = {b};
    reused.triangles = {c};
    CHECK(NormalizeEmissionDistribution(first) && NormalizeEmissionDistribution(moved)
          && NormalizeEmissionDistribution(reused));
    CombinedEmissionLights packed;
    CHECK(PackCombinedEmissionLights(&moved, &first, {}, packed));
    CHECK(packed.packed.previousToCurrent[0] == 0 && (packed.packed.records[0].padding0 & 2u) != 0);
    CHECK(PackCombinedEmissionLights(&reused, &moved, {}, packed));
    CHECK(packed.packed.previousToCurrent[0] == UINT32_MAX);

    // Dynamic entity RGB updates change only light energy, preserve ordinal identity,
    // and allow zero-radiance off states without membership churn or CDF pollution.
    local.usesEntityRgb = true;
    const std::array<float,3> mint{.83f,1.f,.96f}, amber{.83f,.745f,.431f}, off{0,0,0};
    const auto value = [](uint32_t material, const std::array<float,3> &rgb) {
        g::RigidConditionalEmission binding{};
        binding.materialIndex = material;
        std::copy(rgb.begin(), rgb.end(), binding.color);
        return binding;
    };
    RigidSlotDelta ownerA, ownerB;
    ownerA.conditionalEmission = std::make_shared<const std::vector<g::RigidConditionalEmission>>(
        std::initializer_list<g::RigidConditionalEmission>{value(3, amber), value(4, mint)});
    ownerB.conditionalEmission = std::make_shared<const std::vector<g::RigidConditionalEmission>>(
        std::initializer_list<g::RigidConditionalEmission>{value(3, off), value(4, amber)});
    local.conditionalBinding = 1;
    CHECK(ownerA.EmitterRgb(0) == amber && ownerB.EmitterRgb(0) == off);
    CHECK(BuildRigidEmissionTriangle(local, Transform(10), {1,3,1}, Mesh(), 5, a, ownerA.EmitterRgb(local.conditionalBinding)));
    CHECK(BuildRigidEmissionTriangle(local, Transform(10), {1,4,1}, Mesh(), 6, b, ownerB.EmitterRgb(local.conditionalBinding)));
    CHECK(a.record.materialOrLightId == b.record.materialOrLightId);
    for (unsigned channel = 0; channel < 3; ++channel) {
        CHECK(a.record.radianceAndLuminance[channel] == mint[channel]);
        CHECK(b.record.radianceAndLuminance[channel] == amber[channel]);
    }
    first.triangles = {a,b};
    CHECK(BuildRigidEmissionTriangle(local, Transform(10), {1,3,1}, Mesh(), 5, c, amber));
    CHECK(a.geometry == c.geometry && a.record.identityA == c.record.identityA);
    moved.triangles = {c,b};
    CHECK(NormalizeEmissionDistribution(first) && NormalizeEmissionDistribution(moved));
    bool usedOrdinal = false;
    CHECK(PackCombinedEmissionLightsWithOrdinalMatch(&moved, &first, {}, packed, {1,1,1,2,1}, {1,1,1,1,1}, &usedOrdinal));
    CHECK(usedOrdinal && packed.packed.previousToCurrent[0] == 0 && packed.packed.previousToCurrent[1] == 1);
    CHECK((packed.packed.records[0].padding0 & 6u) == 4u);
    CHECK((packed.packed.records[1].padding0 & 6u) == 0u);
    CHECK(!BuildRigidEmissionTriangle(local, Transform(10), {1,3,1}, Mesh(), 5, c, off, false));
    CHECK(BuildRigidEmissionTriangle(local, Transform(10), {1,3,1}, Mesh(), 5, c, off, true));
    reused.triangles = {c, b};
    CHECK(NormalizeEmissionDistribution(reused));
    CHECK(reused.triangles[0].record.sourcePdf == 0.f && reused.triangles[1].record.sourcePdf > 0.f);
    CHECK(PackCombinedEmissionLightsWithOrdinalMatch(&reused, &moved, {}, packed, {1,1,1,3,1}, {1,1,1,2,1}, &usedOrdinal));
    CHECK(usedOrdinal && packed.emissiveCount == 2 && packed.cdfCount == 1);
    CHECK(packed.packed.previousToCurrent[0] == 0 && packed.packed.records[0].sourcePdf == 0.f);

    // The accepted material row changes even when the identity proposal's RGB
    // sum is unchanged. The replay address still belongs to this owner/ordinal.
    auto layeredA = value(4, mint);
    auto layeredB = value(4, off);
    layeredA.textures[0] = layeredB.textures[0] = 7;
    layeredA.textures[1] = layeredB.textures[1] = 8;
    std::copy(mint.begin(), mint.end(), layeredB.Layer(1));
    CHECK(layeredA.TotalRgb() == layeredB.TotalRgb() && !(layeredA == layeredB));
    local.layered = true;
    CHECK(BuildRigidEmissionTriangle(local, Transform(10), {1,3,1}, Mesh(), 5, a, layeredA.TotalRgb(), true));
    CHECK(BuildRigidEmissionTriangle(local, Transform(10), {1,3,1}, Mesh(), 5, b, off, true));
    CHECK(BuildRigidEmissionTriangle(local, Transform(10), {1,4,1}, Mesh(), 6, c, layeredB.TotalRgb(), true));
    CHECK(a.replay[32] == 3u * g::RigidConditionalBindingsPerSlot + 1u);
    CHECK(a.replay[32] == b.replay[32] && a.replay[32] != c.replay[32]);
    CHECK(a.record.identityA == b.record.identityA && a.record.identityB == b.record.identityB);
    CHECK(a.replay[24] == b.replay[24] && a.replay[26] == b.replay[26] && a.geometry == b.geometry);
    CHECK(b.record.sourceWeight == 0.f);
    local.layered = false;
    CHECK(BuildRigidEmissionTriangle(local, Transform(10), {1,3,1}, Mesh(), 5, a, mint, false));
    CHECK(a.replay[32] == g::Absent);
    CHECK(BuildRigidEmissionTriangle(local, Transform(10), {1,4,1}, Mesh(), 6, b, amber, false));

    CHECK(PackCombinedEmissionLightsWithOrdinalMatch(&first, &reused, {}, packed, {1,1,1,4,1}, {1,1,1,3,1}, &usedOrdinal));
    CHECK(usedOrdinal && packed.emissiveCount == 2 && packed.cdfCount == 2);
    CHECK(packed.packed.previousToCurrent[0] == 0 &&
          (packed.packed.records[0].padding0 & 6u) == 4u && packed.packed.records[0].sourcePdf > 0.f);
}

static void EmissionSignatureAttribution() {
    using namespace renderer_clean::connected;
    PreparedEmission old,current;old.materialSignature=1;current.materialSignature=2;
    EmissionMaterialUpdate first;first.owner={1,2,3};first.source={4,5,6};first.surface=7;
    first.material=8;first.stage=9;first.image={10,11};first.color={1,.5f,.25f,0};
    auto second=first;second.owner.slot=12;second.surface=13;second.material=14;
    old.materials={first,second};current.materials=old.materials;
    const auto has=[](const EmissionDifference &d,EmissionEvent e){return d.events[static_cast<size_t>(e)]!=0;};
    CHECK(has(CompareEmissionMaterials(nullptr,nullptr),EmissionEvent::Disabled));
    CHECK(has(CompareEmissionMaterials(nullptr,&current),EmissionEvent::NoPrevious));
    current.materialSignature=old.materialSignature;
    CHECK(has(CompareEmissionMaterials(&old,&current),EmissionEvent::SignatureUnchanged));
    current.materialSignature=2;
    CHECK(has(CompareEmissionMaterials(&old,&current),EmissionEvent::Unexplained));
    current.materials[0].color[1]=.75f;auto diff=CompareEmissionMaterials(&old,&current);
    CHECK(EmissionDecisionValid(diff) && has(diff,EmissionEvent::RgbChanged) && diff.hasExample &&
          diff.slot==2 && diff.surface==7 && diff.reasonMask==16 && diff.oldRgb[1]==.5f && diff.newRgb[1]==.75f);
    current.materials=old.materials;current.materials[0].material++;
    CHECK(has(CompareEmissionMaterials(&old,&current),EmissionEvent::RowChanged));
    current.materials=old.materials;current.materials[0].stage++;
    CHECK(has(CompareEmissionMaterials(&old,&current),EmissionEvent::StageChanged));
    current.materials=old.materials;current.materials[0].image.revision++;
    CHECK(has(CompareEmissionMaterials(&old,&current),EmissionEvent::ImageChanged));
    current.materials=old.materials;current.materials[0].source.reload++;
    CHECK(has(CompareEmissionMaterials(&old,&current),EmissionEvent::SourceChanged));
    current.materials=old.materials;std::reverse(current.materials.begin(),current.materials.end());
    diff=CompareEmissionMaterials(&old,&current);
    CHECK(has(diff,EmissionEvent::OrderChanged) && !has(diff,EmissionEvent::RgbChanged));
    current.materials=old.materials;current.materials[0].owner.generation++;
    diff=CompareEmissionMaterials(&old,&current);
    CHECK(has(diff,EmissionEvent::Added) && has(diff,EmissionEvent::Removed) && !has(diff,EmissionEvent::RgbChanged));
    current.materials=old.materials;current.materials.push_back(first);
    diff=CompareEmissionMaterials(&old,&current);
    CHECK(has(diff,EmissionEvent::Ambiguous) && has(diff,EmissionEvent::CountChanged));
}
static void ImmutableMaterialRegisters() {
    using native_frontend::MaterialRegisters;
    float input[]={1,.25f,.5f,1};
    auto a=MaterialRegisters::FrozenCopy(input,4);auto witness=a.FrozenWitness();auto b=a;
    const auto &readA=a;const auto &readB=b;
    CHECK(readA.data()==readB.data() && readA.data()!=input);
    input[1]=.75f;CHECK(readA[1]==.25f);
    auto mutableCopy=a;float &reference=mutableCopy[1];reference=.375f;
    CHECK(readA[1]==.25f && mutableCopy.FrozenWitness().expired());
    auto copiedAfterBorrow=mutableCopy;reference=.875f;
    CHECK(copiedAfterBorrow[1]==.375f && mutableCopy[1]==.875f);
    auto assigned=a;assigned.assign(readA.begin(),readA.end());assigned[2]=.125f;
    CHECK(readA[2]==.5f && assigned[2]==.125f);
    auto dataCopy=a;float *pointer=dataCopy.data();auto dataReader=dataCopy;pointer[2]=.75f;
    CHECK(dataReader[2]==.5f && readA[2]==.5f);
    a.clear();CHECK(!witness.expired() && readB[1]==.25f);
    b.clear();CHECK(witness.expired()); // No predecessor/root ownership chain.
    std::string declaration="materials/original.mtr";
    native_frontend::MaterialDeclaration da;da=declaration;auto db=da;
    declaration[0]='X';da="materials/new.mtr";
    CHECK(db.Value()=="materials/original.mtr" && da.Value()=="materials/new.mtr" && da<db);
    const float nan=std::numeric_limits<float>::quiet_NaN();auto invalid=MaterialRegisters::FrozenCopy(&nan,1);
    CHECK(!(invalid==invalid)); // Sharing does not change vector float equality.
}
#include "../CompiledDecalGeometry.h"

static void CompiledDecalOverlap() {
    using namespace renderer_clean::decal_geometry;
    const Triangle lettering{{{0,0,0},{2,0,0},{0,2,0}}};
    const Triangle splitA{{{0,0,.625},{1,0,.625},{0,2,.625}}};
    const Triangle splitB{{{1,0,.625},{2,0,.625},{0,2,.625}}};
    const Triangle stain{{{0,0,.625},{1,0,.625},{0,1,.625}}};
    Chart chart;
    CHECK(Chart::FromTriangle(lettering,chart));
    const auto a=Intersection(chart,splitA), b=Intersection(chart,splitB);
    const auto filter=Intersection(chart,stain);
    CHECK(std::abs(TwiceArea(a)+TwiceArea(b)-1.0)<1e-9);
    CHECK(Overlap(a,b)<1e-9); // A receiver seam is not two applications.
    CHECK(Overlap(a,a)>.49); // A duplicate cannot cover the missing half.
    CHECK(Overlap(a,filter)>.24);
    const auto &interior=ThinCardInterior();
    const Polygon outerSliver{{.00015,0,0},{1,0,0},{.00015,.99985,0}};
    CHECK(std::abs(TwiceArea(outerSliver)-.9997000225)<1e-9);
    CHECK(ThinCardInteriorCovered(Overlap(outerSliver,interior)));
    CHECK(!ThinCardInteriorCovered(Overlap(a,interior)));
    const Polygon centralHole{{.35,.35,0},{.3673,.35,0},{.35,.3673,0}};
    CHECK(TwiceArea(centralHole)<ThinCardEdgeBand);
    CHECK(!ThinCardInteriorCovered(TwiceArea(interior)-Overlap(centralHole,interior)));
    const Triangle farther{{{0,0,1.0},{2,0,1.0},{0,2,1.0}}};
    const auto far=Intersection(chart,farther);
    const Point farDepth=ProjectedDepthPlane({chart.Project(farther[0]),
        chart.Project(farther[1]),chart.Project(farther[2])});
    const Point nearDepth{0,0,.625};
    const auto blockedPart=NearerOverlap(far,farDepth,a,nearDepth,false);
    CHECK(std::abs(TwiceArea(blockedPart)-.5)<1e-9);
    CHECK(Overlap(blockedPart,b)<1e-9);
    CHECK(NearerOverlap(a,nearDepth,far,farDepth,true).empty());
    CHECK(NearerOverlap(a,nearDepth,a,nearDepth,false).empty());
    CHECK(std::abs(TwiceArea(NearerOverlap(a,nearDepth,a,nearDepth,true))-.5)<1e-9);
    int solid{}, remapped{};
    const auto *material=reinterpret_cast<const idMaterial *>(&solid);
    const auto *otherSkinMaterial=reinterpret_cast<const idMaterial *>(&remapped);
    const renderer_clean::gpu::DecalReceiverRange range{3,12,2,9,material};
    CHECK(range.MatchesPermanentMaterial(material,9));
    CHECK(!range.MatchesPermanentMaterial(otherSkinMaterial,9));
    CHECK(!range.MatchesPermanentMaterial(material,10));
    CHECK(!range.MatchesPermanentMaterial(nullptr,9));
    const Point diffuse{.8,.4,.2}, glossy{.2,.2,.4}, card{.1,.2,.3};
    const Point multiplier{.25,.5,1.0}, expected{.275,.4,.9};
    for (int c=0;c<3;++c) {
        CHECK(std::abs((diffuse[c]+glossy[c]+card[c])*multiplier[c]-expected[c])<1e-9);
        if (multiplier[c]<1.0)
            CHECK(std::abs((diffuse[c]+glossy[c])*multiplier[c]+card[c]-expected[c])>.01);
    }
}


static void WorldScreenLightLifecycle() {
    WorldScreenLightSlots<unsigned,2> slots;
    const auto first=*slots.Add(10);
    const auto other=*slots.Add(11);
    CHECK(!slots.Add(12));
    CHECK(first.slot!=other.slot && first.generation!=other.generation);

    // The first screen has no picture lease on this frame, but its owner is
    // still accepted. The other screen was freed and its slot can be reused.
    slots.BeginFrame();
    slots.Keep(10);
    slots.RetireMissing();
    CHECK(slots.Find(10)->generation==first.generation && !slots.Find(11));
    const auto replacement=*slots.Add(12);
    CHECK(replacement.slot==other.slot && replacement.generation!=other.generation);

    slots.Clear();
    CHECK(!slots.Find(10) && !slots.Find(12));
    CHECK(slots.Add(10)->generation>replacement.generation);
}

static void CompiledDecalRowAddresses() {
    constexpr size_t pictureRows = 353;
    constexpr size_t projectedRows = 65536;
    constexpr size_t lightStride = 22;
    constexpr uint32_t brightnessOne = 0x3f800000u;
    constexpr uint32_t projectedSentinel = 0xabcd1234u;
    CHECK(g::ProjectedOwnerBit(0) == 2u);
    CHECK(g::ProjectedOwnerBit(30) == 0x80000000u);
    CHECK(g::ProjectedOwnerBit(30) == g::ProjectedOwnerBit(61));
    for (uint32_t owner=0; owner<31; ++owner)
        CHECK((g::ProjectedOwnerBit(owner) & g::ProjectedWetFlag) == 0u);

    for (const size_t sealedRows : {0u, 9u}) {
        std::vector<g::Uint4> prefix(sealedRows);
        if (sealedRows) {
            prefix[0] = {0, 5, 2, 0}; // Two rigid slots in the permanent directory.
            prefix[5] = {7, 1, 0, 0};
            prefix[7] = {42, 3, 0, 0}; // Primitive 42 uses chart 3.
        }
        const CompiledDecalRowPlan plan(sealedRows);
        plan.SealPrefix(prefix);

        std::vector<g::Uint4> banks[2];
        const std::vector<g::Uint4>* previous[2] = {};
        const auto writer = [&](size_t bank) {
            return [&, bank](size_t row, const g::Uint4* data, size_t count) {
                CHECK(row <= banks[bank].size() && count <= banks[bank].size() - row);
                std::copy_n(data, count, banks[bank].begin() + row);
            };
        };
        const auto publish = [&](size_t bank, const std::vector<g::Uint4>* rows) {
            CHECK(!rows || plan.ValidScreenLights(*rows));
            plan.screenLights.WriteChanges(previous[bank], rows, writer(bank));
            previous[bank] = rows;
        };
        const auto makeLights = [&](uint32_t count, uint32_t generationStart) {
            std::vector<g::Uint4> rows(1 + count * lightStride);
            rows[0] = {count, count ? brightnessOne : 0u, 0, 0};
            for (uint32_t i = 0; i < count; ++i) {
                rows[1 + i * lightStride] = {100 + i, 1000 + i, 1, i};
                rows[1 + i * lightStride + 5].w = generationStart + i;
            }
            return rows;
        };

        // Decode according to the shader wire format, independently of the plan.
        const auto checkDirectory = [&](size_t bank) {
            const auto& rows = banks[bank];
            const auto& directory = rows.front();
            CHECK(directory.w == std::max<size_t>(1, sealedRows));
            CHECK(directory.x == directory.w + pictureRows);
            if (sealedRows) {
                CHECK(directory.y == 5 && directory.z == 2);
                const auto& span = rows[directory.y];
                CHECK(span.y == 1 && rows[span.x].x == 42 && rows[span.x].y == 3);
            } else {
                CHECK(directory.y == 0 && directory.z == 0);
            }
            CHECK(rows[directory.w].x == 0x8000u);
            CHECK(rows[directory.x + projectedRows - 1].x == projectedSentinel);
            return directory.x + projectedRows;
        };
        const auto checkLights = [&](size_t bank, uint32_t count, uint32_t generationStart) {
            const auto& rows = banks[bank];
            const auto base = checkDirectory(bank);
            CHECK(rows[base].x == count && rows[base].y == (count ? brightnessOne : 0u));
            for (uint32_t i = 0; i < count; ++i) {
                const auto row = base + 1 + i * lightStride;
                CHECK(rows[row].x == 100 + i && rows[row].y == 1000 + i && rows[row].w == i);
                CHECK(rows[row + 5].w == generationStart + i);
            }
        };

        std::vector<g::Uint4> projections(projectedRows);
        projections.back().x = projectedSentinel;
        std::vector<g::Uint4> pictures(pictureRows);
        pictures.front().x = 0x8000u;
        for (size_t bank = 0; bank < 2; ++bank) {
            banks[bank].resize(plan.ByteSize() / sizeof(g::Uint4), g::Uint4{~0u, ~0u, ~0u, ~0u});
            plan.WriteInitialRows(prefix, writer(bank));
            const auto projected = banks[bank].front().x;
            CHECK(banks[bank][projected].x == 0);
            CHECK(banks[bank][projected + projectedRows].x == 0);
            writer(bank)(plan.pictures.first, pictures.data(), pictures.size());
            plan.projected.WriteChanges(nullptr, &projections, writer(bank));
        }

        const auto initial = makeLights(137, 40);
        const auto dark = makeLights(0, 0);
        const auto replacement = makeLights(1, 500);
        const auto full = makeLights(1024, 1000);
        const auto overflow = makeLights(1025, 1000);
        CHECK(!plan.ValidScreenLights(overflow));
        CHECK(!plan.ValidScreenLights({{137, brightnessOne, 0, 0}}));

        publish(0, &initial);
        publish(1, &initial);
        checkLights(0, 137, 40);
        checkLights(1, 137, 40);
        publish(0, &dark);
        checkLights(0, 0, 0);
        checkLights(1, 137, 40);
        publish(1, &replacement); // Slot zero reused under a new generation.
        publish(0, &replacement);
        checkLights(1, 1, 500);
        checkLights(0, 1, 500);
        publish(1, nullptr);
        checkLights(1, 0, 0);
        publish(0, &full);
        publish(1, &full);
        checkLights(0, 1024, 1000);
        checkLights(1, 1024, 1000);
        CHECK(checkDirectory(1) + 1 + 1024 * lightStride == plan.spectrumSpill.first);
        CHECK(plan.spectrumSpill.End() == plan.effectCards.first);
        CHECK(plan.effectCards.End() == banks[1].size());
        CHECK(banks[0][plan.effectCards.first].x == 0);
        CHECK(banks[1][plan.effectCards.first].x == 0);
        CHECK(banks[0][plan.spectrumSpill.first].x == 0);
        CHECK(banks[1][plan.spectrumSpill.first].x == 0);

        const std::vector<g::Uint4> spectrum{
            {1, 9, 18, brightnessOne},
            {11, 12, 13, 14},
        };
        plan.spectrumSpill.WriteChanges(nullptr, &spectrum, writer(0));
        plan.spectrumSpill.WriteChanges(nullptr, &spectrum, writer(1));
        plan.spectrumSpill.WriteChanges(&spectrum, nullptr, writer(0));
        CHECK(banks[0][plan.spectrumSpill.first].x == 0);
        CHECK(banks[1][plan.spectrumSpill.first].x == 1);
        CHECK(banks[1][plan.spectrumSpill.first + 1].x == 11);

        std::vector<g::Uint4> cards(1+g::EffectCardRows+g::EffectCardStageRows);
        cards[0] = {1,1+g::EffectCardRows,brightnessOne,0};
        cards[1].x = 52;
        cards.back().x = 73;
        CHECK(plan.ValidEffectCards(cards));
        writer(0)(plan.effectCards.first,cards.data(),cards.size());
        CHECK(banks[0][plan.effectCards.first+1].x == 52);
        CHECK(banks[0][plan.effectCards.first+cards.size()-1].x == 73);
        CHECK(banks[1][plan.effectCards.first].x == 0);
        cards[0].y--;
        CHECK(!plan.ValidEffectCards(cards));
        checkLights(0, 1024, 1000);
        checkLights(1, 1024, 1000);
    }
}

static void PosedEyeBackingCoverage() {
    using namespace renderer_clean::decal_geometry;
    const Triangle iris{{{0,0,0},{1,0,0},{0,1,0}}};
    const Point center{1./3,1./3,0};
    Chart aperture,head;
    CHECK(Chart::FromTriangle(iris,aperture));
    // The independently triangulated support follows the pose. Thin gaps
    // are typical, while a lid in front cannot become the iris substrate.
    Triangle backing{{{-.2,-.2,.003},{1.4,-.1,.015},{-.2,1.6,.007}}};
    CHECK(Chart::FromTriangle(backing,head));
    CHECK(SupportsPosedEye(center,aperture,head));
    std::swap(backing[1],backing[2]);
    CHECK(Chart::FromTriangle(backing,head));
    CHECK(!SupportsPosedEye(center,aperture,head));
    std::swap(backing[1],backing[2]);
    for (auto &p:backing) p[2]=-.002;
    CHECK(Chart::FromTriangle(backing,head));
    CHECK(!SupportsPosedEye(center,aperture,head));
    for (auto &p:backing) p[2]=.126;
    CHECK(Chart::FromTriangle(backing,head));
    CHECK(!SupportsPosedEye(center,aperture,head));
    for (auto &p:backing) { p[0]+=2; p[2]=.01; }
    CHECK(Chart::FromTriangle(backing,head));
    CHECK(!SupportsPosedEye(center,aperture,head));
}

static void DetailedEyePublication() {
    using namespace decal_geometry;
    // Opaque candidate counts per eye from the installed full-detail heads.
    // The same iris still needs just one copy of its stage and face rows.
    struct Pair { unsigned left, right, faces; };
    const Pair pairs[]={
        {84,84,6}, {99,99,7}, {92,99,5}, {67,65,6}, {109,111,5}, // scientist, player, reception, guard, sarge
        {86,86,5}, {21,21,5}, {59,57,4}, {52,53,6}, {59,59,5}    // Campbell, Swann, h5, h3, z3
    };
    size_t rows=22497, charts=849;
    uint32_t payload=0;
    for (const auto &pair:pairs) {
        for (unsigned candidates:{pair.left,pair.right}) {
            EyePayload eye{payload,pair.faces};
            const size_t before=rows;
            CHECK(eye.Reserve(rows,charts,candidates,candidates));
            CHECK(rows==before+2*candidates+1+4*pair.faces);
            charts+=candidates;
            payload+=uint32_t(eye.Rows());
            // Rebase after a directory resize, as in the publication pass.
            for (uint32_t base:{1u,8192u}) {
                auto batch=eye.Batch(base);
                CHECK(batch.x==base+eye.offset && batch.y==1);
                CHECK(batch.z==batch.x+1 && batch.w==pair.faces);
                CHECK(batch.z+4*batch.w==base+payload);
            }
        }
    }
    const EyePayload eye{0,5};
    rows=g::CompiledProjectedDecalRows-21-111; // all existing wound keys
    CHECK(!eye.Reserve(rows,charts,111,1));
    CHECK(!eye.Reserve(rows,g::CompiledProjectedDecalCharts,1,1));
    CHECK(!eye.Reserve(rows,charts,0,0));

    PosedDirectory directory;
    size_t used=1;
    CHECK(directory.Append({{4,7},{4,3}},{0,1},used,1));
    CHECK(directory.Append({{4,3},{4,5}},{5,1},used,1));
    CHECK(directory.Append({{8,3}},{10,1},used,1));
    CHECK(used==1+15+5+4 && directory.charts==4);
    CHECK(!directory.Append({{8,6}},{15,1},used,g::CompiledProjectedDecalCharts-4));
    CHECK(used==25 && directory.entries.size()==5);
    size_t cursor=0;
    unsigned index=0;
    std::vector<g::Uint4> packed(6+15);
    directory.PublishBefore(6,cursor,packed,index,6);
    CHECK(index==3 && packed[1].y==3 && packed[1].w==2 && packed[2].y==5 && packed[3].y==7);
    CHECK(packed[21].x==6 && packed[22].x==11 && packed[23].x==11 && packed[24].x==6);
    ++index; // mixed wound instance 6
    directory.PublishBefore(g::Absent,cursor,packed,index,6);
    CHECK(index==5 && packed[5].x==8 && packed[5].y==3 && packed[25].x==16);
    CHECK(!eye.Reserve(rows,charts,MaxPosedEyeCandidates+1,0));
    CHECK(eye.Reserve(rows,g::CompiledProjectedDecalCharts,111,0));
    CHECK(rows==g::CompiledProjectedDecalRows);

    // Two overlapping native wounds, an iris sharing a wounded primitive,
    // and another head inserted before both. The stage can have UV parameters.
    PosedDirectory wounds;
    size_t cost=1;
    auto queue=[&](uint32_t owner,uint32_t tri,uint32_t tag) {
        wounds.QueueTriangle({owner,tri},{tag,0,0,0},{},{0,0,0,56});
    };
    queue(4,3,30);
    queue(4,8,80);
    CHECK(wounds.CommitWound({{1,0,0,0}},cost,0));
    CHECK(cost==15 && wounds.charts==2);
    queue(4,3,31);
    queue(4,5,51);
    CHECK(wounds.CommitWound({{2,0,0,0},{},{3,0,0,0}},cost,0));
    CHECK(cost==32 && wounds.charts==3);
    queue(6,1,61);
    queue(6,2,62);
    CHECK(!wounds.CommitWound({{}},cost,g::CompiledProjectedDecalCharts-4));
    CHECK(cost==32 && wounds.charts==3);
    queue(6,7,67);
    CHECK(wounds.CommitWound({{}},cost,0));
    CHECK(wounds.Append({{2,1}},{0,1},cost,0));
    CHECK(wounds.Append({{4,3},{4,4}},{5,1},cost,0));
    CHECK(cost==54 && wounds.charts==6);
    packed.assign(7+10,{});
    cursor=index=0;
    wounds.PublishBefore(g::Absent,cursor,packed,index,7);
    CHECK(packed.size()==cost && index==6 && packed[1].x==2 && packed[6].x==6);
    CHECK(packed[2].y==3 && packed[2].w==3 && packed[3].y==4);
    const unsigned offset=packed[2].z;
    CHECK(packed[packed[offset].x].x==1 && packed[packed[offset].z].x==30);
    CHECK(packed[packed[offset+1].x].x==2 && packed[packed[offset+1].z].x==31);
    CHECK(packed[offset+1].z==packed[offset+1].x+3 && packed[offset+2].x==12);
    CHECK(packed[packed[packed[6].z].z].x==67);
    cost=g::CompiledProjectedDecalRows-6;
    queue(7,9,79);
    CHECK(!wounds.CommitWound({{}},cost,0));
    CHECK(wounds.charts==6 && cost==g::CompiledProjectedDecalRows-6);

    // Right sarge aperture and the independently triangulated head behind
    // it. A hit on the last candidate must participate in ambiguity checks.
    const Triangle marker{{{6.746306,-1.154840,10.821107},{6.692615,-.828911,10.697845},{6.759876,-1.256449,10.659348}}};
    const Triangle face{{{6.705354,-1.016830,10.672329},{6.721650,-1.172284,10.781816},{6.708122,-1.051574,10.754496}}};
    Chart aperture{},backing{};
    CHECK(Chart::FromTriangle(marker,aperture) && Chart::FromTriangle(face,backing));
    std::vector<EyeReceiver> receivers(110,EyeReceiver{1,0,aperture});
    for (auto &r:receivers) r.chart.origin[0]+=10;
    receivers.push_back({110,2,backing});
    EyeSupport unique;
    unique.Observe(marker,aperture,receivers);
    CHECK(unique.Resolve()==2);
    receivers.front()={0,3,backing};
    EyeSupport contested;
    contested.Observe(marker,aperture,receivers);
    CHECK(contested.Resolve(2)==g::Absent);
}

static void StockEyeReceiverContinuity() {
    using namespace decal_geometry;
    // Installed full-detail h3 records 52/53 candidates, z3 records 59/59.
    // Do not let the broad phase discard an eye before testing its backing.
    CHECK(MaxPosedEyeCandidates>=59);
    // Posed idle samples: human left aperture and head primitive 1105,
    // zombie left aperture and primitive 645, in accepted model coordinates.
    const Triangle eyes[]={
        {{{7.200760,1.092797,10.316967},{7.183418,.977309,10.347447},{7.200597,1.115052,10.45788}}},
        {{{7.02218,1.892264,10.618781},{7.059576,1.8264,11.020689},{6.816538,2.07539,10.786001}}}
    };
    const Triangle heads[]={
        {{{7.106962,.819197,10.2947},{7.119235,.833442,10.405811},{7.181591,1.10432,10.378719}}},
        {{{6.8313,2.038659,10.659201},{7.018213,1.857108,10.828813},{6.860544,2.033061,10.906468}}}
    };
    for (unsigned i=0;i<2;++i) {
        Chart lens{},head{};
        CHECK(Chart::FromTriangle(eyes[i],lens) && Chart::FromTriangle(heads[i],head));
        const EyeReceiver face{i ? 645u : 1105u,0,head};
        EyeSupport bind;
        bind.Observe(eyes[i],lens,{face});
        CHECK(bind.Resolve()==0);
        EyeSupport pose;
        pose.Observe(eyes[i],lens,{}); // covered facet alone is insufficient
        CHECK(pose.Resolve(bind.Resolve())==g::Absent);
        pose.Observe(eyes[i],lens,{face});
        CHECK(pose.Resolve()==g::Absent);
        CHECK(pose.Resolve(1)==g::Absent);
        CHECK(pose.Resolve(bind.Resolve())==0);
        pose.Observe(eyes[i],lens,{{face.primitive,1,head}});
        CHECK(pose.Resolve(bind.Resolve())==g::Absent);
    }
}

static void WorldScreenBackingCoverage() {
    // Delta Systems Control. Native first-triangle coordinates and signed
    // fourth-point depth, with the interaction surface in UV tile (-1,-1).
    const std::array<ScreenMarkerCorner,4> control{{
        {-1,0,0,1,0}, {0,-1,1,0,0}, {0,0,1,1,0}, {-1,-1,.017627,-.014901,-.621204}}};
    const std::array<unsigned,6> indices{0,1,2,0,3,1};
    CHECK(NativeScreenRectangle(control,indices,22.068,.99949));
    CHECK(!NativeScreenRectangle(control,indices,22.068,-.99949));
    CHECK(!NativeScreenRectangle(control,indices,22.068,.95));
    CHECK(!NativeScreenRectangle(control,{0,1,2,0,3,2},22.068,1.));
    CHECK(!NativeScreenRectangle(control,{0,1,2,0,3,3},22.068,1.));
    auto bad=control;
    bad[3].depth=-1.1;
    CHECK(!NativeScreenRectangle(bad,indices,22.068,1.));
    bad[3]={0,0,1,1,0};
    CHECK(!NativeScreenRectangle(bad,indices,22.068,1.));
    bad[3]={-1,-1,.25,0,0};
    CHECK(!NativeScreenRectangle(bad,indices,22.068,1.));
    bad[3]={-1,-1,0,0,0};
    CHECK(NativeScreenRectangle(bad,indices,22.068,1.));
    using decal_geometry::Triangle;
    // Owner-local marker-space reconstruction from Mars City cinematic frame 503.
    const std::array<float,4> introBounds{0.f,-.001263f,.997932f,1.f};
    WorldScreenBacking intro(introBounds,.6425034);
    const Triangle housingLeft{{{1.4901,1.2391,.7477}, {-.3476,1.2457,.1358},
                                {-.3734,-.1791,1.1455}}};
    const Triangle housingRight{{{1.4901,1.2391,.7477}, {-.3734,-.1791,1.1455},
                                 {1.6128,-.1392,.3029}}};
    CHECK(!intro.Add(housingLeft,.998899f));
    CHECK(intro.Add(housingRight,.999648f));
    CHECK(!intro.Full());
    CHECK(!intro.Overflowed());

    // The reception door backing lies .423 units behind its unit rectangle.
    const std::array<float,4> unit{0.f,0.f,1.f,1.f};
    const Triangle lower{{{0,0,.423025}, {1,0,.423025}, {0,1,.423025}}};
    const Triangle upper{{{1,0,.423025}, {1,1,.423025}, {0,1,.423025}}};
    WorldScreenBacking door(unit,.5);
    CHECK(door.Add(lower,1.f));
    CHECK(door.Add(lower,1.f)); // Duplicate coverage cannot fill the other half.
    CHECK(!door.Full());
    CHECK(door.Add(upper,1.f));
    CHECK(door.Full());

    WorldScreenBacking absent(unit,.5);
    const Triangle tooDeep{{{0,0,.51}, {1,0,.51}, {0,1,.51}}};
    const Triangle foreground{{{0,0,-.02}, {1,0,-.02}, {0,1,-.02}}};
    CHECK(!absent.Add(tooDeep,1.f));
    CHECK(!absent.Add(foreground,1.f));
    CHECK(!absent.Full());
    CHECK(!absent.Overflowed());

    // Fragmentation fails closed instead of being mistaken for a freestanding marker.
    WorldScreenBacking fragmented(unit,.5);
    for (int i=0;i<70 && !fragmented.Overflowed();++i) {
        const double lo=double(2*i+1)/142.0, hi=lo+1.0/142.0;
        CHECK(fragmented.Add({{{lo,0,.2}, {hi,0,.2}, {lo,1,.2}}},1.f));
        CHECK(fragmented.Add({{{hi,0,.2}, {hi,1,.2}, {lo,1,.2}}},1.f));
    }
    CHECK(fragmented.Overflowed());
    CHECK(!fragmented.Full());
}

static void WorldScreenFootprintResidency() {
    const auto view = [](float x, float y, float z) {
        NativeCameraSnapshot camera{};
        camera.origin[0]=x; camera.origin[1]=y; camera.origin[2]=z;
        const float axes[3][3]{{-.03482619f,-.9908747f,-.13020934f},
            {.9993829f,-.03512523f,0.f},{-.00457363f,-.130129f,.99148655f}};
        std::memcpy(camera.axes,axes,sizeof(axes));
        camera.fovX=80.f; camera.fovY=50.534f;
        return camera;
    };
    const auto nearCamera=view(-858.4795f,-1178.5214f,199.3666f);
    const auto farCamera=view(-854.5994f,-1068.2687f,195.3666f);
    const g::Affine identity=Transform(0);
    const WorldScreenProjection nearView(nearCamera,2560,1440), farView(farCamera,2560,1440);
    // The four authored reception patch rectangles at the replay depth.
    const auto receptionPanel=[](float x, float top, float bottom) -> WorldScreenFootprint {
        return {{{x-5.f,-1623.875f,top},{x+5.f,-1623.875f,top},
                 {x+5.f,-1623.875f,bottom},{x-5.f,-1623.875f,bottom}}};
    };
    const WorldScreenFootprint panels[]{receptionPanel(-880.f,176.5f,169.f),
        receptionPanel(-880.f,165.25f,157.75f), receptionPanel(-848.f,176.5f,169.f),
        receptionPanel(-848.f,165.25f,157.75f)};
    for (const auto &panel : panels) {
        CHECK(nearView.Readable(panel,identity,false));
        CHECK(farView.Readable(panel,identity,false));
    }

    NativeCameraSnapshot camera{};
    camera.axes[0][0]=camera.axes[1][1]=camera.axes[2][2]=1.f;
    camera.fovX=camera.fovY=90.f;
    const WorldScreenProjection projection(camera,1000,1000);
    const auto panelAt=[](float depth, float side, float halfSize) -> WorldScreenFootprint {
        return {{{depth,side-halfSize,-halfSize},{depth,side-halfSize,halfSize},
                 {depth,side+halfSize,halfSize},{depth,side+halfSize,-halfSize}}};
    };
    auto cameraFill=panelAt(1.f,0.f,2.f);
    CHECK(projection.Readable(cameraFill,identity,false)); // All four corners outside, like a close-up.
    CHECK(projection.Readable(panelAt(1.f,1.01f,.02f),identity,false)); // Center outside.
    CHECK(!projection.Readable(panelAt(1.f,1.019f,.02f),identity,true)); // Subpixel sliver.
    CHECK(!projection.Readable(panelAt(1.f,0.f,.0015f),identity,false));
    CHECK(projection.Readable(panelAt(1.f,0.f,.0015f),identity,true));
    std::reverse(cameraFill.begin(),cameraFill.end());
    CHECK(!projection.Readable(cameraFill,identity,true));
    const g::Affine mirror{{1,0,0,0},{0,-1,0,0},{0,0,1,0}};
    CHECK(projection.Readable(panelAt(1.f,0.f,.2f),mirror,false));
    auto nearClip=panelAt(.15f,0.f,.03f);
    nearClip[1][0]=nearClip[2][0]=.06f;
    CHECK(projection.Readable(nearClip,identity,false));
    auto behind=panelAt(-1.f,0.f,.2f);
    std::reverse(behind.begin(),behind.end()); // Faces the eye, but has negative view depth.
    CHECK(!projection.Readable(behind,identity,true));

    // A mirror at depth 6 reflects the screen at (2, 5, 0). Its virtual
    // image is at (10, 5, 0), reached by the eye ray through (6, 3, 0).
    auto reflected=panelAt(2.f,5.f,.25f);
    std::reverse(reflected.begin(),reflected.end()); // Front faces the mirror.
    CHECK(!projection.Readable(reflected,identity,true));
    CHECK(projection.Readable(panelAt(10.f,5.f,.25f),identity,false));

    // The previous distance-only order put the far screens below tile 16.
    // Give the five affected screens the measured far rank range and preserve
    // one spare reflection lease behind the visible set and the weapon.
    struct Ranked { unsigned id; WorldScreenRank rank; };
    std::vector<Ranked> candidates{{0,{WorldScreenPriority::Weapon,500.f}},
        {1,{WorldScreenPriority::Offscreen,1.f}}, {2,{WorldScreenPriority::Offscreen,50.f}}};
    for (unsigned i=0;i<19;++i)
        candidates.push_back({100+i,{i<9 ? WorldScreenPriority::Direct : WorldScreenPriority::Offscreen,2.f+float(i)}});
    for (unsigned i=0;i<5;++i)
        candidates.push_back({10+i,{WorldScreenPriority::Direct,19.5f+float(i)}});
    std::stable_sort(candidates.begin(),candidates.end(),
        [](const Ranked &a, const Ranked &b) { return a.rank<b.rank; });
    candidates.erase(candidates.begin()+g::WorldScreenTiles,candidates.end());
    CHECK(candidates.front().id==0u);
    for (unsigned i=0;i<5;++i)
        CHECK(candidates[10+i].id==10u+i);
    CHECK(candidates.back().id==1u);
}

#include "CasingDiagnosticTests.inl"


static void StaticDecalChartEncoding() {
    using namespace renderer_clean::gpu;
    constexpr uint32_t forceGeometric = 0x00010000u;
    constexpr uint32_t emissiveStageOff = 0x00040000u;
    constexpr uint32_t receiverFlag = 0x00100000u;
    constexpr uint32_t independentFlags = forceGeometric | emissiveStageOff | receiverFlag | CompiledFrontCutout | CompiledCutoutShadow;
    CHECK(EncodeCompiledStaticDecalChart(4095u) == CompiledStaticDecalChartMask);
    CHECK((CompiledStaticDecalChartMask & (independentFlags | 0xffu)) == 0u);
    for (uint32_t chart : {0u, 1u, 2u, 4u, 16u, 256u, 4079u}) {
        const uint32_t encoded = EncodeCompiledStaticDecalChart(chart);
        CHECK(((encoded >> 8u) & 0xffu) + ((encoded >> 16u) & 0xf00u) == chart);
        CHECK((encoded & independentFlags) == 0u);
        for (uint32_t flag : {forceGeometric, emissiveStageOff, receiverFlag, CompiledFrontCutout, CompiledCutoutShadow})
            CHECK(((encoded | flag) & independentFlags) == flag);
    }
}

static void PermanentAnimatedDecalBacking() {
    using namespace decal_geometry;
    // The larger Underground wall drip is 0.25 units in front of the wall.
    const Triangle card{{{1919.75,-1176,192},{1919.75,-1064.5,-65},{1919.75,-1064.5,192}}};
    const Triangle wall{{{1920,-1120,192},{1920,-1064.5,-65},{1920,-1064.5,192}}};
    Chart authored;
    CHECK(Chart::FromTriangle(card,authored));
    const auto footprint=Intersection(authored,wall);
    CHECK(footprint.size() == 3);
    CHECK(std::abs(TwiceArea(footprint) - 55.5 / 111.5) < 1.e-12);
    CHECK(std::all_of(footprint.begin(),footprint.end(),[](const Point &p) { return p[2] == .25; }));
    const Triangle unbacked{{{1920,-1185,200},{1920,-1177,191},{1920,-1177,200}}};
    CHECK(Intersection(authored,unbacked).empty());
}

static void MixedAreaDecalTint() {
    using namespace decal_geometry;
    // Identity only. In Delta 1 _area90 five unrelated flare deforms
    // prevent whole-mesh ownership even though the tint owner is native.
    int tokens[2]{};
    auto *area=reinterpret_cast<const idRenderModel *>(&tokens[0]);
    auto *replacement=reinterpret_cast<const idRenderModel *>(&tokens[1]);
    AreaInputAccess access;
    access.Complete(area,true); // ordinary entity, no map construction
    CHECK(!access.DecalTint() && !access.Full());
    access.Construct(area,false);
    CHECK(access.HasOrigin() && access.DecalTint() && !access.Full());
    access.Close();
    CHECK(!access.DecalTint());
    access.Complete(replacement,true);
    CHECK(!access.DecalTint() && !access.Full());
    access.Complete(area,true); // never promote even if the mesh later qualifies
    CHECK(access.DecalTint() && !access.Full());
    AreaInputAccess strict;
    strict.Construct(area,true);
    CHECK(strict.Full() && strict.DecalTint());
    strict.Close();
    strict.Complete(area,false);
    CHECK(!strict.Full() && !strict.DecalTint());

    // Installed splat6 (22:8) and splat14 (75:3) against grate 30:13/26.
    const Triangle art[] = {
        {{{-744.52081298828125,-2417.020751953125,.5},{-782.8055419921875,-2480.4443359375,.5},
          {-806.47222900390625,-2440.1943359375,.5}}},
        {{{-847.75,-2662.5,1},{-795.75,-2618,1},{-760,-2642,1}}}
    };
    const Triangle grate[] = {
        {{{-896,-2528,0},{-884.6875,-2400,0},{-768,-2464,0}}},
        {{{-896,-2656,0},{-896,-2528,0},{-768,-2656,0}}}
    };
    for (unsigned i=0;i<2;++i) {
        Chart card,receiver;
        CHECK(Chart::FromTriangle(art[i],card) && Chart::FromTriangle(grate[i],receiver));
        const auto clipped=Intersection(card,grate[i]);
        CHECK(std::abs(TwiceArea(clipped))>0.01);
        for (const auto &p : clipped) CHECK(p[2]==art[i][0][2]);
        CHECK(CardBackingSupported(clipped.front()[2],clipped.front()[2],
            Dot(card.normal,receiver.normal),2.0,false,false));
    }
}

static void LiquidPoolReceiverIntake() {
    using namespace decal_geometry;
    // Delta 5 wall-card separation and a coincident synthetic brush pair.
    const Triangle artwork{{{2070,64.125,-618},{2075,64.125,-622},{2080,64.125,-618}}};
    Chart chart;
    CHECK(Chart::FromTriangle(artwork,chart));
    CHECK(std::abs(TwiceArea(Intersection(chart,artwork))-1.0)<1.e-12);
    CHECK(LiquidPoolCoplanar(0,0,1));
    CHECK(LiquidPoolCoplanar(-0.0005,0.001,1));
    CHECK(!LiquidPoolCoplanar(-0.003,-0.003,1));
    CHECK(!LiquidPoolCoplanar(-0.0015,0.0015,1));
    CHECK(!LiquidPoolCoplanar(0,0,-1));
    CHECK(!LiquidPoolCoplanar(0,0,0.98));
    CHECK(!LiquidPoolCoplanar(0.125,0.125,1)); // Uses the existing positive-offset route.
    const auto overlap=Intersection(chart,artwork);
    const Point coincidentDepth{0,0,0};
    CHECK(NearerOverlap(overlap,coincidentDepth,overlap,coincidentDepth,false).empty());
    CHECK(std::abs(TwiceArea(NearerOverlap(overlap,coincidentDepth,overlap,
        coincidentDepth,true))-1.0)<1.e-12);
    using namespace renderer_clean::gpu;
    CHECK(EncodeDecalWetMask(0,false)==CompiledDecalWetMaskPresent);
    CHECK(EncodeDecalWetMask(57,true)==
        (CompiledDecalWetMaskPresent|CompiledDecalWetMaskRepeat|57u));
    CHECK((CompiledDecalWetOnly & (7u<<6))==0);
    // The chart retains both its transform row and its radiance bit.
    const uint32_t encoded=(241u<<1)|1u|CompiledDecalChartHasWet|CompiledDecalChartHasOnlyWet;
    CHECK(((encoded&0x3fffffffu)>>1u)==241u && (encoded&1u)==1u);
    constexpr uint32_t projectedBatchCount=255u;
    CHECK(((projectedBatchCount|CompiledDecalChartHasWet)&0x7fffffffu)==projectedBatchCount);
}

static void SlightlyNonparallelDecalBacking() {
    using namespace decal_geometry;
    // Mars City 2 Central Access, _area42/splat3 over the two stebox2 front primitives.
    const Point cardTopLeft{-1728.25,-1547,206}, cardBottomRight{-1691.25,-1535,168};
    const Triangle artwork[] = {
        {{cardTopLeft,cardBottomRight,{-1691.25,-1535,206}}},
        {{cardTopLeft,{-1728.25,-1547,168},cardBottomRight}}
    };
    const Point boxBottomLeft{-1729.71875,-1547.875,168}, boxTopRight{-1687.875,-1534.28125,212};
    const Triangle backing[] = {
        {{{-1729.71875,-1547.875,212},boxBottomLeft,boxTopRight}},
        {{{-1687.875,-1534.28125,168},boxTopRight,boxBottomLeft}}
    };
    for (const Triangle &card : artwork) {
        Chart chart;
        CHECK(Chart::FromTriangle(card,chart));
        double covered = 0.0;
        for (const Triangle &receiver : backing) {
            Chart face;
            CHECK(Chart::FromTriangle(receiver,face));
            const auto footprint=Intersection(chart,receiver);
            const double area=std::abs(TwiceArea(footprint));
            CHECK(area>0.43 && area<0.56);
            covered+=area;
            const auto [low,high]=std::minmax_element(footprint.begin(),footprint.end(),
                [](const Point &a,const Point &b) { return a[2]<b[2]; });
            const double lo=(*low)[2], hi=(*high)[2], facing=Dot(face.normal,chart.normal);
            CHECK(lo>0.359 && hi<0.379 && hi-lo>CardPlaneTolerance);
            CHECK(CardBackingSupported(lo,hi,facing,2.0,false,false));
            CHECK(CardBackingSupported(lo,hi,facing,2.0,false,true));
            CHECK(!CardBackingSupported(lo,hi,facing,2.0,true,false));
            CHECK(!CardBackingSupported(lo,hi,-facing,2.0,false,false));
            CHECK(!CardBackingSupported(lo,hi,0.99,2.0,false,false));
            CHECK(!CardBackingSupported(lo,2.001,facing,2.0,false,false));
            const double halfSpread=(hi-lo)*0.5;
            CHECK(!CardBackingSupported(-halfSpread,halfSpread,facing,2.0,false,false));
            CHECK(!CardBackingSupported(-halfSpread,halfSpread,facing,2.0,false,true));

            const Point depth=ProjectedDepthPlane(
                {chart.Project(receiver[0]),chart.Project(receiver[1]),chart.Project(receiver[2])});
            const auto obscured=NearerOverlap(footprint,depth,footprint,{0.0,0.0,0.125},false);
            CHECK(std::abs(std::abs(TwiceArea(obscured))-area)<1.e-12);
            CHECK(NearerOverlap(footprint,depth,footprint,{0.0,0.0,0.5},true).empty());
        }
        CHECK(std::abs(covered-1.0)<1.e-10);
    }
}

static void FlatAreaCardBacking() {
    using namespace decal_geometry;
    // Installed Delta 5 slopes, in original bproc index order. The backing
    // diagonals differ from the artwork even with identical vertex normals.
    struct Pair { Triangle art,face; Point packed; };
    const Pair cases[]={
        // F10 7087, area 49, 4 -> 34 and 8 -> 33
        { {{{1560,719.875,-688},{1687.875,727.875,-672},{1687.625,720.5,-686.71875}}},
          {{{1687.625,720.53125,-686.90625},{1560,728,-672},{1688,727.96875,-672}}}, {128,14,185} },
        { {{{1560,719.875,-688},{1560,727.875,-672},{1687.875,727.875,-672}}},
          {{{1687.625,720.53125,-686.90625},{1560,720,-687.9375},{1560,728,-672}}}, {128,14,185} },
        // F10 9155, area 50, 100 -> 6 and 101 -> 12
        { {{{1784.125,440,-672},{1792.125,440,-688},{1792.125,184,-688}}},
          {{{1784,440,-672},{1789.375,439.875,-682.65625},{1784,184,-672}}}, {242,128,185} },
        { {{{1784.125,440,-672},{1792.125,184,-688},{1784.125,184,-672}}},
          {{{1792,184.125,-687.9375},{1790.53125,184.125,-685.03125},{1792,439.875,-687.9375}}}, {242,128,185} },
        // F10 9335, area 26, 42 -> 6 and area 50, 172 -> 51
        { {{{2032,64.125,-672},{2032,68.125,-680},{2160,64.125,-672}}},
          {{{2032,64,-672},{2032,72,-687.9375},{2160,64,-672}}}, {128,242,185} },
        { {{{2032,68.125,-680},{1904,64.125,-672},{1904,72.125,-688}}},
          {{{1904.125,72,-687.90625},{2032,72,-687.9375},{1904,64,-672}}}, {128,242,185} }
    };
    for (const auto &pair : cases) {
        Chart art,face;
        CHECK(Chart::FromTriangle(pair.art,art) && Chart::FromTriangle(pair.face,face));
        const auto footprint=Intersection(art,pair.face);
        const double area=std::abs(TwiceArea(footprint));
        CHECK(area>0.02);
        const auto [a,b]=std::minmax_element(footprint.begin(),footprint.end(),
            [](const Point &x,const Point &y) { return x[2]<y[2]; });
        const double lo=(*a)[2],hi=(*b)[2],alignment=Dot(art.normal,face.normal);
        CHECK(!CardBackingSupported(lo,hi,alignment,2,false,false));
        CHECK(!MatchingCardFacet(pair.art,pair.face,lo,hi,alignment,2,area));
        Point n=Difference(pair.packed,Point{127.5,127.5,127.5});
        const double length=std::sqrt(Dot(n,n));
        for (double &v:n) v/=length;
        Triangle normals{n,n,n};
        const auto matches=[&](Point native,Point plane,double low,double high) {
            return MatchingFlatCardPlanes(native,normals,art.normal,plane,low,high,2);
        };
        CHECK(matches(n,face.normal,lo,hi));
        CHECK(!matches({},face.normal,lo,hi));
        CHECK(!matches(n,face.normal,-lo,hi));
        CHECK(!matches(n,face.normal,lo,lo+0.063));
        CHECK(!matches(n,face.normal,1.99,2.01));
        CHECK(!matches(n,n,lo,hi));
        CHECK(!matches(n,{0,1,0},lo,hi));
        normals[2][0]+=0.001;
        CHECK(!matches(n,face.normal,lo,hi));
    }
}

static void FacetedCardBacking() {
    using namespace decal_geometry;
    // Delta 5 F10 6814. Slope 299/413 and vertical face 226/469.
    const Triangle art[]={
        {{{1481.9375,745.90625,-672},{1471.875,742.34375,-688},{1477.03125,749.03125,-672}}},
        {{{1500.4375,728.375,-688},{1494.1875,730.65625,-704},{1494.1875,730.65625,-688}}}
    };
    const Triangle backing[]={
        {{{1482,746,-672},{1471.9375,742.4375,-688},{1477.125,749.125,-672}}},
        {{{1500.5,728.5,-688},{1494.25,730.75,-704},{1494.25,730.75,-688}}}
    };
    for (unsigned i=0;i<2;++i) {
        Chart chart,face;
        CHECK(Chart::FromTriangle(art[i],chart) && Chart::FromTriangle(backing[i],face));
        const auto footprint=Intersection(chart,backing[i]);
        const double area=std::abs(TwiceArea(footprint)),dot=Dot(chart.normal,face.normal);
        const auto [low,high]=std::minmax_element(footprint.begin(),footprint.end(),
            [](const Point &a,const Point &b) { return a[2]<b[2]; });
        const double lo=(*low)[2],hi=(*high)[2];
        CHECK(!CardBackingSupported(lo,hi,dot,2,false,false));
        auto tri=backing[i];
        for (int j=0;j<3;++j) {
            CHECK(MatchingCardFacet(art[i],tri,lo,hi,dot,2,area));
            std::rotate(tri.begin(),tri.begin()+1,tri.end());
        }
        CHECK(!MatchingCardFacet(art[i],tri,-lo,hi,dot,2,area));
        CHECK(!MatchingCardFacet(art[i],tri,lo,hi,-dot,2,area));
        CHECK(!MatchingCardFacet(art[i],tri,lo,hi,dot,2,0.2));
        tri[1][0]+=1;
        CHECK(!MatchingCardFacet(art[i],tri,lo,hi,dot,2,area));
    }
    // Both halves of the lettering bridge an eleven-facet curved surface.
    const Point a{1443.885986328125,785.4353637695312,-659.98876953125};
    const Point b{1461.8084716796875,760.6536254882812,-634.2076416015625};
    const Point c{1457.589599609375,766.4866943359375,-665.3875732421875};
    const Point d{1448.104248046875,779.602294921875,-628.808837890625};
    const Point rail[]={{1464,760},{1460.125,764.125},{1456.5,768.5},{1453.125,773.125},
                        {1450,778},{1447.125,783.125},{1444.5,788.5}};
    for (const auto &piece : {Triangle{a,b,c},Triangle{a,d,b}}) {
        Chart chart;
        CHECK(Chart::FromTriangle(piece,chart));
        struct Face { CardFacet facet; Polygon footprint; };
        std::vector<Face> faces;
        for (size_t i=0;i<6;++i) {
            auto u=rail[i],v=rail[i+1];
            u[2]=v[2]=-608;
            auto l=u,m=v;
            l[2]=m[2]=-672;
            for (const auto &tri : {Triangle{u,m,v},Triangle{u,l,m}}) {
                const auto poly=Intersection(chart,tri);
                if (std::abs(TwiceArea(poly))<1.e-7) continue;
                Chart face;
                CHECK(Chart::FromTriangle(tri,face));
                for (const auto &p : poly) CHECK(p[2]>.27 && p[2]<1.93);
                faces.push_back({{tri,face.normal,true},poly});
            }
        }
        CHECK(faces.size()==11);
        const auto valid=[&]() { return ContinuousCardSheet(faces.data(),faces.size(),chart.normal); };
        CHECK(valid());
        faces.front().facet.supportedDepth=false;
        CHECK(!valid());
        faces.front().facet.supportedDepth=true;
        const auto saved=faces.front();
        faces.front().facet.normal={0,0,1};
        CHECK(!valid());
        faces.front()=saved;
        for (auto &p : faces.front().facet.triangle) p[2]+=1;
        CHECK(!valid());
        faces.front()=saved;
        faces.push_back(saved);
        CHECK(!valid());
        faces.pop_back();
        faces.pop_back();
        CHECK(!valid());
    }
}

static void LooseRigidDecalBacking() {
    using namespace decal_geometry;
    // Mars City autopsy tabletop: the mark and prop are separate owners,
    // with parallel surfaces separated by 0.25 units.
    const Triangle artwork{{{-2249.75,-3113,211.75},{-2358,-3159,211.75},{-2358,-3113,211.75}}};
    const Triangle tabletop{{{-2288.48,-3158.56,211.5},{-2319.52,-3158.56,211.5},{-2319.52,-3113.44,211.5}}};
    Chart worldChart;
    CHECK(Chart::FromTriangle(artwork,worldChart));
    const auto footprint=Intersection(worldChart,tabletop);
    CHECK(!footprint.empty());
    CHECK(std::all_of(footprint.begin(),footprint.end(),[](const Point &p) { return p[2]==.25; }));
    const Point hit{-2308,-3139,211.5};
    // A rotated receiver still uses the same artwork barycentrics.
    const gpu::Affine receiver{{0,-1,0,-2304},{1,0,0,-3136},{0,0,1,184}};
    auto localArtwork=artwork;
    for (auto &p : localArtwork) p=RigidLocalPoint(p,receiver);
    Chart localChart;
    CHECK(Chart::FromTriangle(localArtwork,localChart));
    const auto uv=worldChart.Project(hit);
    const auto localUv=localChart.Project(RigidLocalPoint(hit,receiver));
    CHECK(std::abs(localUv[0]-uv[0])<1.e-12 && std::abs(localUv[1]-uv[1])<1.e-12 && localUv[2]==.25);
    auto moved=receiver;
    moved.row1[3]+=8;
    CHECK(std::abs(RigidLocalPoint(artwork[0],moved)[0]-localArtwork[0][0])==8);
    Point carried=artwork[0];
    carried[1]+=8;
    CHECK(RigidLocalPoint(carried,moved)==localArtwork[0]);
    CHECK(BackingWinsDepthTie(false,10,11,true,0,3,0,4));
    CHECK(BackingWinsDepthTie(false,11,10,true,0,4,0,3));
    CHECK(BackingWinsDepthTie(false,10,-1,true,0,3,0,4));
    CHECK(!BackingWinsDepthTie(false,10,10,true,0,3,0,4));
    CHECK(BackingWinsDepthTie(false,10,10,true,0,4,0,3));
    const auto front=NearerOverlap(footprint,{0,0,.25},footprint,{0,0,.125},false);
    CHECK(std::abs(TwiceArea(front)-TwiceArea(footprint))<1.e-12);
    CHECK(NearerOverlap(footprint,{0,0,.125},footprint,{0,0,.25},true).empty());
}

static void FixedAreaDecalPieces() {
    using namespace decal_geometry;
    // Central Access splat12 spans the stock elevator leaves at y=-1344.
    const Point bottom{-1951.75,-1408,168}, diagonal{-1951.75,-1280.25,240};
    const Triangle artwork[] = {
        {{bottom,diagonal,{-1951.75,-1280.25,168}}},
        {{bottom,{-1951.75,-1408,240},diagonal}}
    };
    const Point leftEdge{-1952,-1280,168}, seamTop{-1952,-1344,296}, seamBottom{-1952,-1344,168};
    const Point rightEdge{-1952,-1408,168};
    const Triangle left[] = {
        {{leftEdge,seamBottom,seamTop}}, {{leftEdge,seamTop,{-1952,-1280,296}}}
    };
    const Triangle right[] = {
        {{rightEdge,{-1952,-1408,296},seamTop}}, {{rightEdge,seamTop,seamBottom}}
    };
    const auto certified=[](const Chart &chart,const Triangle &tri) {
        auto piece=Intersection(chart,tri);
        if (std::abs(TwiceArea(piece))<=1.e-7) return Polygon{};
        Chart facing;
        CHECK(Chart::FromTriangle(tri,facing));
        const auto [low,high]=std::minmax_element(piece.begin(),piece.end(),
            [](const Point &a,const Point &b) { return a[2]<b[2]; });
        return CardBackingSupported((*low)[2],(*high)[2],Dot(facing.normal,chart.normal),2.0,false,false)
            ? piece : Polygon{};
    };
    for (const auto &source : artwork) {
        Chart chart;
        CHECK(Chart::FromTriangle(source,chart));
        const std::array<Polygon,2> leftPieces{certified(chart,left[0]),certified(chart,left[1])};
        const std::array<Polygon,2> rightPieces{certified(chart,right[0]),certified(chart,right[1])};
        double leftCoverage=0.0,rightCoverage=0.0;
        for (const auto &piece : leftPieces) leftCoverage+=std::abs(TwiceArea(piece));
        for (const auto &piece : rightPieces) rightCoverage+=std::abs(TwiceArea(piece));
        CHECK(leftCoverage>0.24 && rightCoverage>0.24);
        CHECK(std::abs(leftCoverage+rightCoverage-1.0)<1.e-10);
        for (const auto &l : leftPieces) for (const auto &r : rightPieces)
            if (!l.empty() && !r.empty()) CHECK(Overlap(l,r)<1.e-10);
        CHECK(BackingWinsDepthTie(false,2,3,true,0,0,0,3));
        CHECK(BackingWinsDepthTie(false,3,2,true,0,3,0,0));
        const auto &piece=leftPieces.front();
        CHECK(std::abs(TwiceArea(NearerOverlap(piece,{0,0,.25},piece,{0,0,.125},false))-
            TwiceArea(piece))<1.e-12);
    }
    // The adjoining stock splat strip maps to compiled trim in another plane.
    const Triangle wallArtwork{{{-1951.75,-1280.25,168},{-1918.75,-1280.25,240},{-1918.75,-1280.25,168}}};
    const Triangle wallTrim{{{-1936,-1280,248},{-1904,-1280,184},{-1936,-1280,183.96875}}};
    Chart wall;
    CHECK(Chart::FromTriangle(wallArtwork,wall));
    CHECK(std::abs(TwiceArea(certified(wall,wallTrim)))>0.46);
    CHECK(certified(wall,left[0]).empty());

    // Marine HQ fixed splat2 and the stock rigid frame. The adjacent bevel
    // is outside the existing facing tolerance.
    const Triangle frameArtwork{{{-3288.25,-2759.75,248},{-3282.25,-2759.75,232},{-3282.25,-2759.75,248}}};
    const Triangle frame67{{{-3282,-2760,231.994873046875},{-3288,-2760,248},{-3288,-2760,231.994873046875}}};
    const Triangle frame68{{{-3282,-2760,231.994873046875},{-3282,-2760,248},{-3288,-2760,248}}};
    const Triangle bevelArtwork{{{-3288.25,-2759.75,232},{-3282.25,-2767.75,224.25},{-3282.25,-2759.75,232}}};
    const Triangle frameBevel{{{-3282,-2768,224},{-3282,-2760,231.994873046875},{-3288,-2760,231.994873046875}}};
    Chart frame,bevel;
    CHECK(Chart::FromTriangle(frameArtwork,frame) && Chart::FromTriangle(bevelArtwork,bevel));
    CHECK(std::abs(TwiceArea(certified(frame,frame67)))>0.07);
    CHECK(std::abs(TwiceArea(certified(frame,frame68)))>0.91);
    CHECK(certified(bevel,frameBevel).empty());

    const gpu::Affine closed{{0,-1,0,-1956},{1,0,0,-1344},{0,0,1,168}};
    CHECK(SameRigidDecalAnchor(closed,closed));
    auto opened=closed;
    opened.row1[3]+=48;
    CHECK(!SameRigidDecalAnchor(closed,opened));
    auto turned=closed;
    turned.row0[0]=1;
    turned.row1[0]=0;
    turned.row0[1]=0;
    turned.row1[1]=1;
    CHECK(!SameRigidDecalAnchor(closed,turned));
    opened.row1[3]=closed.row1[3];
    CHECK(SameRigidDecalAnchor(closed,opened));
}

static void PlacedParticleLightAuthoring() {
    std::vector<PlacedEffectLight> rows;
    std::istringstream empty("# defaults");
    CHECK(ParsePlacedEffectLights(empty, rows) && rows.empty());
    std::istringstream hell("game/hell func_emitter_56 hh_fire1huge 12 192 0 0 36 1 .35 .1");
    CHECK(ParsePlacedEffectLights(hell, rows) && rows.size() == 1);
    CHECK(rows[0].map == "game/hell" && rows[0].owner == "func_emitter_56");
    CHECK(rows[0].particle == "hh_fire1huge" && rows[0].radiance[1] == .35f);
    std::istringstream wrong("game/hell func_emitter_56 hh_fire1huge 12 5 0 0 36 1 .35 .1");
    CHECK(!ParsePlacedEffectLights(wrong, rows));
    std::istringstream duplicate(
        "game/hell func_emitter_56 hh_fire1huge 12 192 0 0 36 1 .35 .1\n"
        "game/Hell FUNC_EMITTER_56 hh_fire1huge 12 192 0 0 36 1 .35 .1");
    CHECK(!ParsePlacedEffectLights(duplicate, rows));
    std::istringstream artwork(
        "particle hh_fire1huge 12 192 0 0 36 .2\n"
        "material textures/particles/pfirebig2 18 140 0 0 12 1\n"
        "off game/hell func_emitter_56\n"
        "art game/hell func_emitter_57 hh_fire1huge 12 192 0 0 36 .2\n");
    CHECK(ParsePlacedEffectLights(artwork,rows) && rows.size()==4);
    CHECK(rows[0].rule==EffectLightRule::Particle && rows[0].artworkGain==.2f);
    CHECK(rows[1].rule==EffectLightRule::Material && rows[1].particle=="textures/particles/pfirebig2");
    CHECK(rows[2].rule==EffectLightRule::DisablePlacement && rows[2].map=="game/hell");
    CHECK(rows[3].rule==EffectLightRule::ArtworkPlacement && rows[3].offset[2]==36.f);
    std::istringstream conflict("off game/hell fire\nart game/hell fire fx 12 192 0 0 36 1\n");
    CHECK(!ParsePlacedEffectLights(conflict,rows) && rows.size()==4);

    const auto root = std::filesystem::path(__FILE__).parent_path() / "../../../../";
    std::ifstream stock(root / "tools/pt-baseline/stock-lights.v1");
    std::vector<PlacedEffectLight> shipped;
    CHECK(stock && ParsePlacedEffectLights(stock,shipped));
    CHECK(shipped.size() == 1 && shipped[0].rule == EffectLightRule::AppearanceOnly);
    CHECK(shipped[0].particle == "textures/particles/smokepuff");
    std::ifstream cameraData(root / "tools/pt-baseline/card-view.v1");
    TransientCardViewPolicy camera;
    CHECK(cameraData && camera.Read(cameraData));
    constexpr auto dust = "textures/particles/dustcloud";
    CHECK(!camera.Calibrate(dust, {"alphascrubsmoke", 0}));
    CHECK(!camera.Calibrate(dust, {"hell_lavasparks", 0}));
    CHECK(camera.Calibrate(dust, {"hell_lavasparks", 1}));
    CHECK(camera.Calibrate("Textures/Particles/DustCloud", {"ENPRO_PLASMABURST", 4}));
    CHECK(camera.Calibrate(dust, {"enpro_plasma_tube_blue", 0}));
    CHECK(!camera.Calibrate(dust, {"enpro_plasma_tube_blue", 1}));
    CHECK(!camera.Calibrate(dust, {"hell_lavasparks", -1}));
    CHECK(!camera.Calibrate(dust, {})); // A runtime smoke snapshot has no original stage ID.
    CHECK(!camera.Calibrate("textures/particles/smokepuffalpha", {"hell_lavasparks", 1}));
    CHECK(!camera.Calibrate("textures/particles/smokepuff", {"firejet", 3}));
    CHECK(!camera.Calibrate("itemHighlightflare", {}));
    CHECK(!camera.Calibrate("textures/sfx/outsidedustpass1", {}));
    CHECK(!camera.Calibrate("textures/sfx/bubble", {"bubbles3", 1}));
    CHECK(camera.Calibrate("textures/particles/p_lightning6", {"delta2b_analyzer_", 3}));
    CHECK(camera.Calibrate("models/weapons/plasmagun/pl_can_blue", {}));
    CHECK(camera.Calibrate("textures/sfx/bioscanbeam", {}));
    CHECK(camera.Calibrate("textures/particles/pfiresmall", {"firejet", 2}));
    CHECK(camera.Calibrate("textures/particles/spark3", {}));

    std::istringstream badCamera("native textures/particles/dustcloud\nglow hell_lavasparks 1x textures/particles/dustcloud");
    CHECK(!camera.Read(badCamera));
    CHECK(!camera.Calibrate("textures/particles/spark3", {}));

    std::istringstream overrideRules(
        "material textures/particles/smokepuff 10 128 0 0 36 .5\n"
        "art game/enpro pipeburstfire2 comm_fire2 8 128 0 0 16 .2\n");
    CHECK(ParsePlacedEffectLights(overrideRules,rows));
    MergeEffectLightRules(shipped,rows);
    CHECK(shipped.size()==2 && shipped[0].rule==EffectLightRule::Material);
    CHECK(shipped[0].particle=="textures/particles/smokepuff" && shipped[0].artworkGain==.5f);
    CHECK(shipped[1].rule==EffectLightRule::ArtworkPlacement);
    std::ostringstream largeCatalog;
    for (size_t i=0;i<MaxEffectLightRules;++i)
        largeCatalog << "material effects/fire_" << i << " 8 128 0 0 0 1\n";
    std::istringstream fullCatalog(largeCatalog.str());
    CHECK(ParsePlacedEffectLights(fullCatalog,rows) && rows.size()==MaxEffectLightRules);
    std::istringstream overflow(largeCatalog.str()+"material effects/extra 8 128 0 0 0 1");
    CHECK(!ParsePlacedEffectLights(overflow,rows) && rows.size()==MaxEffectLightRules);

    // Stock lights and explicit compatibility overrides fit, even when >16 positive records
    // are present and one joins in an otherwise unrepresented area.
    std::vector<NativeSphereLight> active(18);
    for (uint32_t i=0;i<active.size();++i) {
        active[i].identity = {1,0x80000000u|i,1};
        active[i].portalArea = i<17 ? 2 : 7;
        active[i].radiance = {1,0,0};
    }
    NativeSphereLight stockLamp;
    stockLamp.identity = {1,7,1};
    std::vector<NativeSphereLight> slots{stockLamp};
    CHECK(AppendEffectLightRows(slots,active,19)==0 && slots.size()==19);
    CHECK(slots.front().identity==stockLamp.identity && slots.back().identity==active.back().identity);
    slots.resize(1);
    CHECK(AppendEffectLightRows(slots,active,3)==16);
    CHECK(slots.front().identity==stockLamp.identity && slots[1].portalArea!=slots[2].portalArea);
    CHECK(AppendEffectLightRows(slots,active,3)==18 && slots.size()==3);

    // Plasma trails have a one-second native birth lifetime, regardless of
    // observer. A reused particle slot must never inherit another birth's light.
    CHECK(!LiveEffectBirthFraction(999,1000,1.f));
    CHECK(LiveEffectBirthFraction(1000,1000,1.f)==0.f);
    CHECK(LiveEffectBirthFraction(1250,1000,1.f)==.25f);
    CHECK(!LiveEffectBirthFraction(2000,1000,1.f));
    const auto beam = MeasureNativeEffect(true,0.f,256.f);
    CHECK(beam.area==512.f && beam.midpoint==.5f);
    CHECK(MeasureNativeEffect(true,4.f,256.f).area==1024.f);
    CHECK(MeasureNativeEffect(true,4.f,0.f).area==0.f);
    const auto sprite = MeasureNativeEffect(false,16.f,18.f);
    CHECK(sprite.area==288.f && sprite.midpoint==0.f);
    CHECK(MeasureNativeEffect(false,16.f,0.f).area==0.f);

    std::vector<float> ages;
    VisitPlacedEffectParticles(2700,-2.f,2.25f,0.f,1.2f,1.f,0.f,1200,7,
        [&](int,float frac){ages.push_back(frac);});
    CHECK(ages.size()==2 && std::abs(ages[0]-700.f/1200.f)<1.e-6f && ages[1]<ages[0]);
    // Hell's lifted 1.2 s, seven-particle stage. Start a cycle at 2 s,
    // then stop before its third birth. A native stop does not erase live puffs.
    const auto power = [](int ms) {
        return PlacedEffectStageFraction(ms,-2.f,2.25f,0.f,1.2f,1.f,0.f,1200,7);
    };
    CHECK(power(1999) == 0.f && power(2000) == 1.f/7.f);
    CHECK(power(2249) == 2.f/7.f && power(2700) == 2.f/7.f);
    CHECK(power(3372) == 0.f);
    CHECK(PlacedEffectStageFraction(5000,0.f,0.f,0.f,1.2f,1.f,1.f,1200,7) == 0.f);

    NativeSphereLight native, placed;
    native.identity = {1, 17, 1};
    placed.identity = {1, 0x80000000u | 17u, 1};
    native.revision = placed.revision = 1;
    native.radiance = placed.radiance = {1.f, .35f, .1f};
    native.emitterRadius = placed.emitterRadius = 12.f;
    native.influenceRadius = placed.influenceRadius = 192.f;
    SphereLightTable packed;
    CHECK(PackSphereLights({native, placed}, {native}, packed));
    CHECK(packed.records.size() == 2 && packed.currentToPrevious[0] == 0);
    CHECK(packed.currentToPrevious[1] == UINT32_MAX && packed.records[1].identityA == placed.identity.slot);
    ++placed.identity.generation;
    CHECK(PackSphereLights({native, placed}, {native}, packed));
    CHECK(packed.currentToPrevious[1] == UINT32_MAX);
}

int main() {
    const std::pair<const char*, void(*)()> tests[] = {
        {"world screen light lifecycle", WorldScreenLightLifecycle},
        {"compiled decal addresses across both lighting banks", CompiledDecalRowAddresses},
        {"posed iris backing", PosedEyeBackingCoverage},
        {"detailed posed eye publication and capacity", DetailedEyePublication},
        {"world screen backing coverage", WorldScreenBackingCoverage},
        {"world screen visible footprint and tile priority", WorldScreenFootprintResidency},
        {"compiled decal clip partition and ordered overlap", CompiledDecalOverlap},
        {"rigid warm model identity and owner binding extent", RigidWarmModelIdentity},
        {"rigid emitter canonical primitive and motion history", RigidEmissionPublication},
        {"emissive signature reason attribution", EmissionSignatureAttribution},
        {"immutable material values/mutable isolation/lifetime", ImmutableMaterialRegisters},
        {"posed direct shadow fan certification", SkinExitFanTopology},
        {"complete MD5 capacity demands and buffer plan", Md5CapacityDemands},
        {"late submitted light history join", LateLightHistoryJoin},
        {"passive casing diagnostic", CasingDiagnostic},
        {"production static chunks/materials", StaticPreparationChunks},
        {"completed-empty logical membership", EmptyLogicalMembership},
        {"cutout shadow eligibility preserves winding, native policy and coverage", CompiledCutoutShadowPolicy},
        {"compiled mover accepted lifecycle across banks", CompiledMoverLifecycle},
        {"animated area UV keeps per-stage and owner bank state", AnimatedAreaUvRows},
        {"physical light body requires unit BC3 alpha and independent coverage", CertifiedLightBodyAlpha},
        {"additive artwork power crosses zero independently of emitted RGB", AdditiveArtworkPowerPublication},
        {"compiled multisurface prop preserves omitted ordinal", CompiledThreeSurfaceProp},
        {"wire sentinels", WireSentinels}, {"addressing and empty pools", AddressingAndEmptyPools},
        {"sparse prepared triangle", SparsePreparedTriangle},
        {"identity and dense routes", IdentityAndDenseRoutes}, {"coherent commit/rejected predecessor", CoherentCommitAndRejectedPredecessor},
        {"deletion/reuse/delayed products", DeletionReuseAndDelayedProducts}, {"physical receipts/auxiliary submission", PhysicalReceiptsAndAuxiliarySubmission},
        {"capacity/supersession", CapacityAndSupersession}, {"last reader/no predecessor chain", LastReaderOwnershipAndNoChain},
        {"warm checkpoint abort/content/predecessor", WarmCheckpointAbortRestoresOriginalState},
        {"warm checkpoint late retirement/acceptance", WarmCheckpointLateRetirementAndAcceptance},
        {"committed content protection", CommittedContentProtection}, {"material content version", MaterialContentVersionSurvivesMetadataChange}, {"indexed preparation joins", IndexedPreparationJoins},
        {"continuity/owned capture", ContinuityBoundariesAndOwnedCapture}, {"delayed completion/two banks", DelayedCompletionTwoBanks},
        {"stock eye receiver continuity through partial lid occlusion", StockEyeReceiverContinuity},
        {"static decal charts preserve independent triangle flags", StaticDecalChartEncoding},
        {"permanent animated wall decal clips to the certified receiver", PermanentAnimatedDecalBacking},
        {"mixed compiled area preserves decal tint without whole-mesh authority", MixedAreaDecalTint},
        {"wet-only coplanar receiver and mask record", LiquidPoolReceiverIntake},
        {"compiled sloped decal receivers", FlatAreaCardBacking},
        {"matched and continuously curved receiver facets", FacetedCardBacking},
        {"slightly nonparallel backing uses the entire clipped overlap", SlightlyNonparallelDecalBacking},
        {"loose rigid decal coverage, local coordinates, and competing receivers", LooseRigidDecalBacking},
        {"fixed area decals split across stock rigid receivers and preserve the sealed pose", FixedAreaDecalPieces},
        {"opt-in placed particle light authoring, timing and identity", PlacedParticleLightAuthoring},
        {"borrowed snapshot/explicit packed lights", BorrowedSnapshotPackedLights}
    };
    try {
        for (auto test : tests) { test.second(); std::cout << "PASS " << test.first << '\n'; }
    } catch (const std::exception& e) { std::cerr << "FAIL " << e.what() << '\n'; return 1; }
    std::cout << sizeof(tests) / sizeof(tests[0]) << " foundation fixtures passed (CPU only)\n";
    return 0;
}
