// SPDX-License-Identifier: GPL-3.0-or-later
// Audited UPT wire subset. See docs/renderer_clean/FOUNDATION_STAGE.md.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

class idMaterial;

namespace renderer_clean::gpu {

// Response112 shading flag. Coverage48 and candidate policies use their own flags.
inline constexpr uint32_t MaterialSpecularSecondaryUv = 0x80000u;
constexpr uint32_t Absent = UINT32_MAX;
constexpr uint32_t SceneAbi = 2;
constexpr uint32_t CompactAbi = 1;
constexpr uint32_t PoolCount = 4;
constexpr uint32_t SceneSet = 3;
constexpr uint32_t SceneCountsBinding = 512;
constexpr uint32_t MaterialOverrideBinding = 575;
// Response112 classification0 reserves its low 16 bits for the legacy classifier.
constexpr uint32_t MaterialEditorKeyCount = 1u << 16;
// Active domain mask, one 12-word row per declaration, then RGBA8 map pixels.
constexpr uint32_t MaterialEditRowStart = 16;
constexpr uint32_t MaterialEditRowBytes = 48;
constexpr uint32_t MaterialMapPixelStart = MaterialEditRowStart + MaterialEditorKeyCount * MaterialEditRowBytes;
constexpr uint32_t MaterialMapPixelCapacity = 16u << 20;
constexpr uint32_t MaterialEditorKey(int declIndex) noexcept {
  return declIndex >= 0 && uint32_t(declIndex) < MaterialEditorKeyCount - 1
      ? uint32_t(declIndex) + 1 : 0;
}
constexpr uint32_t CompactPublicationBinding = 566;
constexpr uint32_t CompactPoolsBinding = 567;
constexpr uint32_t CompactRawBinding = 568;
constexpr uint32_t CandidateSet = 4;
constexpr uint32_t CandidateCountsBinding = 576;
constexpr uint32_t CandidateRoutesBinding = 577;
constexpr uint32_t CandidatePoliciesBinding = 578;
constexpr uint32_t CandidateAlphaBinding = 582;
constexpr uint32_t CustomIdLimit = 1u << 24;
constexpr uint32_t StaticBucketInstanceBit = 1u << 23;
constexpr uint32_t OrdinarySbtOffset = 0;
constexpr uint32_t SkinSbtOffset = 2;

enum Attribute : uint32_t { Position, PreviousPosition, Uv, Normal, Tangent, Bitangent, Color, NormalUv, AttributeCount };
constexpr std::array<uint32_t, AttributeCount> Strides = { 12, 12, 8, 4, 4, 4, 4, 8 };

constexpr uint32_t MaterialRigidInteractionSwitch = 0x00200000u;
constexpr uint32_t MaterialOpaqueEmitter = 0x00400000u;
constexpr uint32_t MaterialRigidEmitterTint = 0x00800000u;
constexpr uint32_t MaterialRigidConditionalEmitter = 0x40000000u;
constexpr uint32_t MaterialLayeredEmitter = 0x01000000u;
constexpr uint32_t MaterialUnitAlphaLightBody = 0x04000000u;
constexpr uint32_t MaterialAnimatedUv = 0x08000000u;
constexpr uint32_t MaterialSkinnedDissolve = 0x10000000u;
constexpr uint32_t MaterialNativeAdditiveSrgb = 0x20000000u;
constexpr uint32_t MaterialAdditiveArtwork = 0x80000000u;
// Response word 26, separate from material, coverage, and candidate flags.
constexpr uint32_t ArtworkConstantPower = 1u << 30;
constexpr uint32_t ArtworkBoundPower = 1u << 31;

constexpr bool PositiveEmissionRgb(const std::array<float, 3> &rgb) {
    return rgb[0] > 0.0f || rgb[1] > 0.0f || rgb[2] > 0.0f;
}
constexpr uint32_t SkinnedDissolveBindingsPerSlot = 4;
constexpr uint32_t RigidConditionalBindingsPerSlot = 8;
constexpr uint32_t RigidConditionalOwnerBit = 0x80000000u;

struct Uint4 { uint32_t x, y, z, w; };
struct Affine { float row0[4], row1[4], row2[4]; };
struct SceneInstance {
    uint32_t firstGeometry, geometryCount, currentTransformIndex, previousTransformIndex;
    uint32_t legacyCustomInstanceId, instanceKind, stableInstanceIdLo, stableInstanceIdHi;
    uint32_t previousPositionPool, previousPositionBase, previousPositionCount, continuityFlags;
    uint32_t topologyEpoch, reserved0, reserved1, reserved2;
};
// Binding 521 uses the existing 64-byte dynamic stage layout.
// Last rows of the banked material staging buffer. One per distinct flow
// material, independent of the number of meshes or emitter triangles.
constexpr uint32_t FlowLimit = 32;
inline float FlowPhase(float x, float y, float z, float domain) {
    const float phase = domain * (x * .003f + y * .007f + z * .011f);
    return phase - std::floor(phase);
}
inline void FlowBasis(float phase, float &s, float &c) {
    s = std::sin(6.28318530718f * phase);
    c = std::cos(6.28318530718f * phase);
}

struct RigidConditionalEmission {
    float color[4]{};
    float extraColors[2][4]{};
    uint32_t materialIndex = Absent, textures[3]{Absent, Absent, Absent};

    float *Layer(unsigned layer) { return layer == 0 ? color : extraColors[layer - 1]; }
    const float *Layer(unsigned layer) const { return layer == 0 ? color : extraColors[layer - 1]; }
    std::array<float, 3> TotalRgb() const {
        return {color[0] + extraColors[0][0] + extraColors[1][0],
                color[1] + extraColors[0][1] + extraColors[1][1],
                color[2] + extraColors[0][2] + extraColors[1][2]};
    }
    // Zero selects the canonical response. An alternate's index is stored plus one.
    float InteractionResponse() const { return extraColors[1][3]; }
    // Shading-only state, stored in the unused alpha lane of the second layer.
    bool ArtworkPowered() const { return extraColors[0][3] == 1.0f; }
    void SetArtworkPower(bool powered) { extraColors[0][3] = powered ? 1.0f : 0.0f; }
    bool SameEmission(const RigidConditionalEmission &other) const {
        if (materialIndex != other.materialIndex) return false;
        for (unsigned layer = 0; layer < 3; ++layer) {
            if (textures[layer] != other.textures[layer]) return false;
            for (unsigned channel = 0; channel < 4; ++channel)
                if ((layer != 1 || channel != 3) &&
                    Layer(layer)[channel] != other.Layer(layer)[channel]) return false;
        }
        return true;
    }
    bool operator==(const RigidConditionalEmission &other) const {
        return ArtworkPowered() == other.ArtworkPowered() && SameEmission(other);
    }
};
static_assert(sizeof(RigidConditionalEmission) == 64);
// Coverage, diffuse, bump and specular, two affine rows per stage.
struct AreaAnimatedUv {
    struct Row {
        float matrix[2][6]{};
        uint32_t material = Absent, tail = Absent, valid = 0, reserved = 0;
        bool operator==(const Row &other) const noexcept {
            if (material != other.material || tail != other.tail || valid != other.valid) return false;
            for (unsigned stage = 0; stage < 2; ++stage)
                for (unsigned lane = 0; lane < 6; ++lane)
                    if (matrix[stage][lane] != other.matrix[stage][lane]) return false;
            return true;
        }
    };
    Row head, tail;
    bool operator==(const AreaAnimatedUv &other) const noexcept {
        return head == other.head && tail == other.tail;
    }
};
static_assert(sizeof(AreaAnimatedUv::Row) == 64);
struct SceneGeometry {
    uint32_t attributePool, indexBase, indexCount, positionBase;
    uint32_t vertexCount, normalBase, tangentBase, bitangentBase;
    uint32_t uvBase, colorBase, colorAddBase, triangleFactBase;
    uint32_t uniformMaterialIndex, uniformStableMaterialId, uniformTriangleClassFlags, legacyPrimitiveBase;
    uint32_t primitiveCount, geometryFlags, emissiveMapBase, coveragePolicyIndex;
};
struct TriangleFact { uint32_t materialIndex, stableMaterialId, triangleClassAndFlags, legacyCanonicalPrimitive; };
struct SceneCounts {
    uint32_t abiVersion, instanceCount, geometryCount, publicationGeneration;
    uint32_t currentTransformCount, previousTransformCount, responseCount, coverageCount;
    uint32_t featureCount, parameterCount, dynamicStageCount, emitterCount;
    uint32_t dynamicPreviousPositionCount, skinnedPreviousPositionCount, mergedMotionCount, mergedMotionIndexCount;
    Uint4 pools[PoolCount];
    uint32_t previousStaticVertexCount, previousStaticIndexCount, previousStaticTriangleCount, previousStaticMaterialIndexCount;
};
struct CompactStream { uint32_t offset = Absent, stride = 0, count = 0; };
struct CompactPool {
    CompactStream streams[AttributeCount];
    uint32_t extent = 0, previousExtent = 0, bytes = 0, flags = 0;
    uint32_t generationLo = 0, generationHi = 0, reserved0 = 0, reserved1 = 0;
};
struct CompactPublication {
    uint32_t abiVersion = CompactAbi, generationLo = 0, generationHi = 0, sceneGeneration = 0;
    uint32_t activePools = 0, reserved0 = 0, reserved1 = 0, reserved2 = 0;
};
struct CandidateCounts { uint32_t version, routeCount, materialCount, generation, policyCount[PoolCount]; };
struct CandidateRoute {
    uint32_t legacyCustomId, pool, primitiveCount, geometryCount;
    uint32_t policyBase, uniformMaterial, uniformClass, uniformFlags;
};
// Opaque triangle facts carry a static chart in bits 8-15 and 24-27.
// The upper nibble is reserved for subtype on translucent triangles.
inline constexpr uint32_t CompiledStaticDecalChartMask = 0x0f00ff00u;
inline constexpr uint32_t EncodeCompiledStaticDecalChart(uint32_t chart) {
    return ((chart & 0xffu) << 8u) | ((chart & 0xf00u) << 16u);
}
inline constexpr uint32_t CompiledDecalBinding = 574u;
// Permanent layer flags and the spare word in its UV row. Projected stages
// carry the same mask word in the last lane of their second parameter row.
inline constexpr uint32_t CompiledDecalWetOnly = 1u << 9;
inline constexpr uint32_t CompiledDecalChartHasWet = 1u << 31;
inline constexpr uint32_t CompiledDecalChartHasOnlyWet = 1u << 30;
inline constexpr uint32_t CompiledDecalWetEnabled = 1u << 27;
inline constexpr uint32_t CompiledDecalWetMaskPresent = 1u << 31;
inline constexpr uint32_t CompiledDecalWetMaskRepeat = 1u << 30;
inline constexpr uint32_t EncodeDecalWetMask(uint32_t texture,bool repeat) {
    return CompiledDecalWetMaskPresent | (repeat ? CompiledDecalWetMaskRepeat : 0u) | texture;
}
inline constexpr uint32_t CompiledProjectedDecalRows = 65536u;
inline constexpr uint32_t WorldScreenTiles = 16;
inline constexpr uint32_t WorldScreenLightCapacity = 1024;
inline constexpr uint32_t WorldScreenBackingRanges = 32;
inline constexpr uint32_t WorldScreenRowsPerTile = 6 + WorldScreenBackingRanges / 2;
inline constexpr uint32_t WorldScreenRowCount = 1 + WorldScreenTiles * WorldScreenRowsPerTile;
inline constexpr uint32_t WorldScreenLightRows = 1 + WorldScreenLightCapacity * WorldScreenRowsPerTile;
// The active spectrum spill table occupies a separate range in each decal bank.
inline constexpr uint32_t EffectCardCapacity = 2048, EffectCardRows = 9,
    EffectCardStageCapacity = 4096, EffectCardStageRows = 4;
inline constexpr uint32_t EffectCardTableRows = 1 + EffectCardCapacity * EffectCardRows +
    EffectCardStageCapacity * EffectCardStageRows;
inline constexpr uint32_t SpectrumSpillMaxLights = 16, SpectrumSpillMaxDraws = 2048,
    SpectrumSpillMaxTriangles = 4096;
inline constexpr uint32_t SpectrumSpillLightRows = 8, SpectrumSpillDrawRows = 9,
    SpectrumSpillTriangleRows = 7;
inline constexpr uint32_t SpectrumSpillRows = 1 + SpectrumSpillMaxLights * SpectrumSpillLightRows +
    SpectrumSpillMaxDraws * SpectrumSpillDrawRows + SpectrumSpillMaxTriangles * SpectrumSpillTriangleRows;
inline constexpr uint32_t WorldScreenAtlasTexture = 2047;
inline constexpr uint32_t WorldScreenFirstChart = 4096u - WorldScreenTiles;
// Projected charts use receiver bits 4..15 and 28. This is independent of
// the permanent chart ID, the screen tile range and raw triangle flags.
inline constexpr uint32_t CompiledProjectedDecalCharts = 8191u;
// Projected directory .w: bit zero controls wet sky replay. The remaining
// bits conservatively index owners, never individual charts or spill sources.
// Match UptFindProjectedDecal after static bucket canonicalization.
inline constexpr uint32_t ProjectedWetFlag = 1u;
inline constexpr uint32_t ProjectedOwnerBit(uint32_t instance) {
    return 2u << (instance % 31u);
}
static_assert(1u + 7u * CompiledProjectedDecalCharts <= CompiledProjectedDecalRows);

struct DecalReceiverRange {
    uint32_t ordinal, first, count;
    // CPU-side identity of the accepted effective material for permanent cards.
    uint64_t permanentMaterialRevision = 0;
    const idMaterial *permanentMaterial = nullptr;

    bool MatchesPermanentMaterial(const idMaterial *material, uint64_t revision) const {
        return material && permanentMaterial == material && permanentMaterialRevision == revision;
    }
};
inline constexpr uint32_t CompiledFrontCutout = 0x20000000u; // TriangleFact and CandidatePolicy class flags.
// Separate from the original winding and noShadows policy, for live PT edits.
inline constexpr uint32_t CompiledCutoutShadow = 0x40000000u; // Triangle class word only.
// Sky uses the material flag word. Front sided cutouts use the triangle class word.
inline constexpr uint32_t CandidateSkyAperture = 0x20000000u;
inline constexpr uint32_t CandidateNoEmitterShadow = 0x80000000u;
struct CandidatePolicy { uint32_t materialIndex, triangleClass, materialFlags, sourcePrimitive; };
struct AlphaRoute {
    uint32_t indexBase, indexCount, vertexBase, vertexCount;
    uint32_t primitiveCount, pool, secondSkinPrimitiveBase, reserved1;
};
struct HotVertex48 { float position[3], normal[3], uv[2], color[4]; };
struct SkinBindVertex112 {
    float position[4], normal[4], tangent[4], uv[4], color[4];
    uint32_t joints[4]; float weights[4];
};

// Assert each member, including scalar alignment. This subset is not a complete
// shader/package fingerprint and must never authorize dispatch on its own.
#define RC_LAYOUT(T, bytes) static_assert(sizeof(T) == bytes && alignof(T) == 4 && std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T>, #T " layout")
#define RC_OFFSET(T, field, byte) static_assert(offsetof(T, field) == byte, #T "." #field)
RC_LAYOUT(SkinBindVertex112,112); RC_OFFSET(SkinBindVertex112,position,0); RC_OFFSET(SkinBindVertex112,normal,16);
RC_OFFSET(SkinBindVertex112,tangent,32); RC_OFFSET(SkinBindVertex112,uv,48); RC_OFFSET(SkinBindVertex112,color,64);
RC_OFFSET(SkinBindVertex112,joints,80); RC_OFFSET(SkinBindVertex112,weights,96);
RC_LAYOUT(Uint4, 16); RC_OFFSET(Uint4, x, 0); RC_OFFSET(Uint4, y, 4); RC_OFFSET(Uint4, z, 8); RC_OFFSET(Uint4, w, 12);
RC_LAYOUT(Affine, 48); RC_OFFSET(Affine, row0, 0); RC_OFFSET(Affine, row1, 16); RC_OFFSET(Affine, row2, 32);
RC_LAYOUT(SceneInstance, 64);
RC_OFFSET(SceneInstance, firstGeometry, 0); RC_OFFSET(SceneInstance, geometryCount, 4); RC_OFFSET(SceneInstance, currentTransformIndex, 8); RC_OFFSET(SceneInstance, previousTransformIndex, 12);
RC_OFFSET(SceneInstance, legacyCustomInstanceId, 16); RC_OFFSET(SceneInstance, instanceKind, 20); RC_OFFSET(SceneInstance, stableInstanceIdLo, 24); RC_OFFSET(SceneInstance, stableInstanceIdHi, 28);
RC_OFFSET(SceneInstance, previousPositionPool, 32); RC_OFFSET(SceneInstance, previousPositionBase, 36); RC_OFFSET(SceneInstance, previousPositionCount, 40); RC_OFFSET(SceneInstance, continuityFlags, 44);
RC_OFFSET(SceneInstance, topologyEpoch, 48); RC_OFFSET(SceneInstance, reserved0, 52); RC_OFFSET(SceneInstance, reserved1, 56); RC_OFFSET(SceneInstance, reserved2, 60);
RC_LAYOUT(SceneGeometry, 80);
RC_OFFSET(SceneGeometry, attributePool, 0); RC_OFFSET(SceneGeometry, indexBase, 4); RC_OFFSET(SceneGeometry, indexCount, 8); RC_OFFSET(SceneGeometry, positionBase, 12);
RC_OFFSET(SceneGeometry, vertexCount, 16); RC_OFFSET(SceneGeometry, normalBase, 20); RC_OFFSET(SceneGeometry, tangentBase, 24); RC_OFFSET(SceneGeometry, bitangentBase, 28);
RC_OFFSET(SceneGeometry, uvBase, 32); RC_OFFSET(SceneGeometry, colorBase, 36); RC_OFFSET(SceneGeometry, colorAddBase, 40); RC_OFFSET(SceneGeometry, triangleFactBase, 44);
RC_OFFSET(SceneGeometry, uniformMaterialIndex, 48); RC_OFFSET(SceneGeometry, uniformStableMaterialId, 52); RC_OFFSET(SceneGeometry, uniformTriangleClassFlags, 56); RC_OFFSET(SceneGeometry, legacyPrimitiveBase, 60);
RC_OFFSET(SceneGeometry, primitiveCount, 64); RC_OFFSET(SceneGeometry, geometryFlags, 68); RC_OFFSET(SceneGeometry, emissiveMapBase, 72); RC_OFFSET(SceneGeometry, coveragePolicyIndex, 76);
RC_LAYOUT(TriangleFact, 16); RC_OFFSET(TriangleFact, materialIndex, 0); RC_OFFSET(TriangleFact, stableMaterialId, 4); RC_OFFSET(TriangleFact, triangleClassAndFlags, 8); RC_OFFSET(TriangleFact, legacyCanonicalPrimitive, 12);
RC_LAYOUT(SceneCounts, 144);
RC_OFFSET(SceneCounts, abiVersion, 0); RC_OFFSET(SceneCounts, instanceCount, 4); RC_OFFSET(SceneCounts, geometryCount, 8); RC_OFFSET(SceneCounts, publicationGeneration, 12);
RC_OFFSET(SceneCounts, currentTransformCount, 16); RC_OFFSET(SceneCounts, previousTransformCount, 20); RC_OFFSET(SceneCounts, responseCount, 24); RC_OFFSET(SceneCounts, coverageCount, 28);
RC_OFFSET(SceneCounts, featureCount, 32); RC_OFFSET(SceneCounts, parameterCount, 36); RC_OFFSET(SceneCounts, dynamicStageCount, 40); RC_OFFSET(SceneCounts, emitterCount, 44);
RC_OFFSET(SceneCounts, dynamicPreviousPositionCount, 48); RC_OFFSET(SceneCounts, skinnedPreviousPositionCount, 52); RC_OFFSET(SceneCounts, mergedMotionCount, 56); RC_OFFSET(SceneCounts, mergedMotionIndexCount, 60);
RC_OFFSET(SceneCounts, pools, 64); RC_OFFSET(SceneCounts, previousStaticVertexCount, 128); RC_OFFSET(SceneCounts, previousStaticIndexCount, 132); RC_OFFSET(SceneCounts, previousStaticTriangleCount, 136); RC_OFFSET(SceneCounts, previousStaticMaterialIndexCount, 140);
RC_LAYOUT(CompactStream, 12); RC_OFFSET(CompactStream, offset, 0); RC_OFFSET(CompactStream, stride, 4); RC_OFFSET(CompactStream, count, 8);
RC_LAYOUT(CompactPool, 128); RC_OFFSET(CompactPool, streams, 0); RC_OFFSET(CompactPool, extent, 96); RC_OFFSET(CompactPool, previousExtent, 100); RC_OFFSET(CompactPool, bytes, 104); RC_OFFSET(CompactPool, flags, 108);
RC_OFFSET(CompactPool, generationLo, 112); RC_OFFSET(CompactPool, generationHi, 116); RC_OFFSET(CompactPool, reserved0, 120); RC_OFFSET(CompactPool, reserved1, 124);
RC_LAYOUT(CompactPublication, 32); RC_OFFSET(CompactPublication, abiVersion, 0); RC_OFFSET(CompactPublication, generationLo, 4); RC_OFFSET(CompactPublication, generationHi, 8); RC_OFFSET(CompactPublication, sceneGeneration, 12);
RC_OFFSET(CompactPublication, activePools, 16); RC_OFFSET(CompactPublication, reserved0, 20); RC_OFFSET(CompactPublication, reserved1, 24); RC_OFFSET(CompactPublication, reserved2, 28);
RC_LAYOUT(CandidateCounts, 32); RC_OFFSET(CandidateCounts, version, 0); RC_OFFSET(CandidateCounts, routeCount, 4); RC_OFFSET(CandidateCounts, materialCount, 8); RC_OFFSET(CandidateCounts, generation, 12); RC_OFFSET(CandidateCounts, policyCount, 16);
RC_LAYOUT(CandidateRoute, 32); RC_OFFSET(CandidateRoute, legacyCustomId, 0); RC_OFFSET(CandidateRoute, pool, 4); RC_OFFSET(CandidateRoute, primitiveCount, 8); RC_OFFSET(CandidateRoute, geometryCount, 12);
RC_OFFSET(CandidateRoute, policyBase, 16); RC_OFFSET(CandidateRoute, uniformMaterial, 20); RC_OFFSET(CandidateRoute, uniformClass, 24); RC_OFFSET(CandidateRoute, uniformFlags, 28);
RC_LAYOUT(CandidatePolicy, 16); RC_OFFSET(CandidatePolicy, materialIndex, 0); RC_OFFSET(CandidatePolicy, triangleClass, 4); RC_OFFSET(CandidatePolicy, materialFlags, 8); RC_OFFSET(CandidatePolicy, sourcePrimitive, 12);
RC_LAYOUT(AlphaRoute, 32); RC_OFFSET(AlphaRoute, indexBase, 0); RC_OFFSET(AlphaRoute, indexCount, 4); RC_OFFSET(AlphaRoute, vertexBase, 8); RC_OFFSET(AlphaRoute, vertexCount, 12);
RC_OFFSET(AlphaRoute, primitiveCount, 16); RC_OFFSET(AlphaRoute, pool, 20); RC_OFFSET(AlphaRoute, secondSkinPrimitiveBase, 24); RC_OFFSET(AlphaRoute, reserved1, 28);
RC_LAYOUT(HotVertex48, 48); RC_OFFSET(HotVertex48, position, 0); RC_OFFSET(HotVertex48, normal, 12); RC_OFFSET(HotVertex48, uv, 24); RC_OFFSET(HotVertex48, color, 32);
#undef RC_OFFSET
#undef RC_LAYOUT
static_assert(sizeof(float) == 4, "wire float32");

constexpr bool RangeValid(uint32_t base, uint32_t count, uint32_t logicalCount) {
    return base <= logicalCount && count <= logicalCount - base;
}
constexpr uint32_t SelectedCount(uint32_t local, uint32_t base, uint32_t total) {
    return base > total ? 0 : (local < total - base ? local : total - base);
}
constexpr uint32_t IndexBinding(uint32_t pool) { return 535 + 9 * pool; }
constexpr uint32_t FactBinding(uint32_t pool) { return 536 + 9 * pool; }

bool CompactAddress(const CompactStream&, uint32_t index, uint32_t stride, uint32_t bytes, uint32_t& address);
bool ValidateCompactPool(const CompactPool&, uint32_t pool);
// Host admission for the prepared vertex-addressing subset, with the same local
// index semantics as UptSceneResolveVertices. Not a complete hit/fact resolver.
bool ResolveLocalTriangle(const SceneGeometry&, uint32_t primitive, Uint4 logicalPoolCounts,
    const std::vector<uint32_t>& indices, std::array<uint32_t, 3>& localVertices);
// Dense/custom IDs are publication-local. This does not encode static buckets.
bool CustomId(uint32_t pool, uint32_t ordinal, uint32_t rigidCount, uint32_t skinCount, uint32_t& id);

} // namespace renderer_clean::gpu
