// Physical set 3 from CONTRACT_CLOSURE.md. Four explicit pools require no new
// descriptor-array indexing feature. Logical counts come only from gUptScene.
import upt_scene_contract;

// Unchanged PathTraceDynamicMaterialRecord ABI (three float4 rows + four u32).
// Keep evaluation order in the material service; publication is a bitwise copy.
public struct UptSceneDynamicStage
{
    public float4 color, texMatrix0, texMatrix1;
    public uint materialIndex, materialId, stageIndex, flags;
};
public [[vk::binding(512,3)]] ConstantBuffer<UptSceneCounts> gUptScene;
public [[vk::binding(513,3)]] StructuredBuffer<UptSceneInstance> gUptSceneInstances;
public [[vk::binding(514,3)]] StructuredBuffer<UptSceneGeometry> gUptSceneGeometries;
public [[vk::binding(515,3)]] StructuredBuffer<UptSceneTransform> gUptSceneCurrentTransforms;
public [[vk::binding(516,3)]] StructuredBuffer<UptSceneTransform> gUptScenePreviousTransforms;
public [[vk::binding(517,3)]] StructuredBuffer<UptSceneCoverage> gUptSceneCoverage;
public [[vk::binding(518,3)]] StructuredBuffer<UptSceneResponse> gUptSceneResponses;
public [[vk::binding(519,3)]] StructuredBuffer<UptSceneFeature> gUptSceneFeatures;
public [[vk::binding(520,3)]] StructuredBuffer<UptSceneParameters> gUptSceneParameters;
public [[vk::binding(521,3)]] StructuredBuffer<UptSceneDynamicStage> gUptSceneDynamicStages;
#if UPT_COMPILED_MERGED_RIGID
public struct UptDissolve
{
    public float2 cutoffs, inset;
    public uint image;
};
public bool UptSkinnedDissolveState(UptSceneInstance instance, uint material, out UptDissolve state)
{
    state = (UptDissolve)0;
    const uint entries = instance.topologyEpoch & 7u;
    if (instance.instanceKind != 3u || entries == 0u || entries > 4u) return false;
    const uint base = instance.topologyEpoch >> 3u;
    uint count, stride;
    gUptSceneDynamicStages.GetDimensions(count, stride);
    if (base > count || entries > count - base) return false;
    for (uint i = 0u; i < entries; ++i) {
        const UptSceneDynamicStage row = gUptSceneDynamicStages[base + i];
        if (row.materialIndex == material) {
            state.cutoffs = row.color.xy;
            state.inset = row.color.zw;
            state.image = row.materialId; // RigidConditionalEmission.textures[0] for a skinned row
            return true;
        }
    }
    return false;
}

// The retained sampler repeats. Clamp to LOD0 texel centres for native
// clamped masks so the opposite edge never enters the bilinear footprint.
public float2 UptDissolveUv(float2 uv, UptDissolve state)
{
    return state.inset.x > 0.0f ? clamp(uv, state.inset, 1.0f - state.inset) : uv;
}

// Test the nearer, unbiased depth first. The biased replacement color is
// visible only where that depth failed and its own depth test passed.
public uint UptSkinnedDissolvePart(float alpha, float2 cutoffs)
{
    return alpha >= cutoffs.x ? 1u : alpha >= cutoffs.y ? 2u : 0u;
}

public bool UptLayeredStaticInstance(uint customId)
{
    return customId == 1u || (customId & kUptSceneStaticBucketBit) != 0u;
}
public uint UptAreaLayeredStage(uint materialIndex)
{
    return gUptScene.dynamicStageCount + materialIndex;
}
public uint UptRigidLayeredStage(UptSceneInstance instance, uint materialIndex)
{
    const uint count = instance.topologyEpoch ^ 0x80000000u;
    if (instance.instanceKind != 2u || count > 8u ||
        instance.currentTransformIndex >= gUptScene.currentTransformCount)
        return kUptSceneAbsent;
    const uint base = instance.currentTransformIndex * 8u;
    for (uint i = 0u; i < count; ++i) {
        if (gUptSceneDynamicStages[base + i].materialIndex == materialIndex)
            return base + i;
    }
    return kUptSceneAbsent;
}
public bool UptLoadLayeredStage(uint address, uint materialIndex, out UptSceneDynamicStage row)
{
    row = (UptSceneDynamicStage)0;
    uint count, stride;
    gUptSceneDynamicStages.GetDimensions(count, stride);
    if (address >= count || stride != 64u) return false;
    row = gUptSceneDynamicStages[address];
    return row.materialIndex == materialIndex && row.materialId != kUptSceneAbsent;
}
public bool UptArtworkStagePowered(uint address, uint materialIndex)
{
    uint count, stride;
    gUptSceneDynamicStages.GetDimensions(count, stride);
    if (address >= count || stride != 64u) return false;
    const UptSceneDynamicStage row = gUptSceneDynamicStages[address];
    return row.materialIndex == materialIndex && row.texMatrix0.w == 1.0f;
}
public uint UptLayeredInteractionResponse(UptSceneDynamicStage row, uint canonical)
{
    const float encoded = row.texMatrix1.w;
    return encoded >= 1.0f && encoded <= float(gUptScene.responseCount)
        ? uint(encoded) - 1u : canonical;
}
public uint UptLayeredTexture(UptSceneDynamicStage row, uint layer)
{
    return layer == 0u ? row.materialId : layer == 1u ? row.stageIndex : row.flags;
}
public float3 UptLayeredColor(UptSceneDynamicStage row, uint layer)
{
    return layer == 0u ? row.color.xyz : layer == 1u ? row.texMatrix0.xyz : row.texMatrix1.xyz;
}
public UptSceneDynamicStage UptAnimationStage(uint slot)
{
    uint count, stride;
    gUptSceneDynamicStages.GetDimensions(count, stride);
    const uint capacity = 32u; // gpu::FlowLimit
    if (slot >= capacity || count < capacity || stride != 64u) return (UptSceneDynamicStage)0;
    return gUptSceneDynamicStages[count - capacity + slot];
}
public float4 UptFlowRecord(uint slot)
{
    return UptAnimationStage(slot).color;
}
public float2 UptFlowUv(float4 row, float2 uv, float2 basis)
{
    const float displacement = dot(row.zw,basis);
    return uv + row.xy + float2(displacement,-displacement);
}
// The two rows hold coverage/diffuse and bump/specular respectively.
public bool UptAnimatedAreaUv(uint material, uint stage, float2 sourceUv, uint2 extent, out float2 uv)
{
    uv = float2(0.0f);
    uint count, stride;
    gUptSceneDynamicStages.GetDimensions(count, stride);
    const uint address = UptAreaLayeredStage(material);
    if (address >= count || stride != 64u || any(extent == 0u)) return false;
    UptSceneDynamicStage row = gUptSceneDynamicStages[address];
    if (row.materialIndex != material || row.stageIndex != 1u) return false;
    if (stage >= 2u) {
        const uint tail = UptAreaLayeredStage(row.materialId);
        if (tail <= address || tail >= count) return false;
        row = gUptSceneDynamicStages[tail];
        if (row.materialIndex != material || row.stageIndex != 1u) return false;
    }
    const bool second = (stage & 1u) != 0u;
    const float3 u = second ? float3(row.texMatrix0.zw, row.texMatrix1.x) : row.color.xyz;
    const float3 v = second ? row.texMatrix1.yzw : float3(row.color.w, row.texMatrix0.xy);
    const float3 source = float3(sourceUv, 1.0f);
    uv = float2(dot(u, source), dot(v, source));
    if (!all(isfinite(uv))) return false;
    // The retained LOD0 sampler wraps. Clamp to edge texel centers before
    // sampling, including the transformed coordinate exactly on a seam.
    const float2 halfTexel = 0.5f / float2(extent);
    uv = clamp(uv, halfTexel, 1.0f - halfTexel);
    return true;
}

public bool UptRigidSurfaceColor(UptSceneInstance instance, uint materialIndex, out float4 color)
{
    color = float4(0.0);
    const uint bindingsPerSlot = 8u;
    const uint count = instance.topologyEpoch ^ 0x80000000u;
    if(instance.instanceKind != 2u || count > bindingsPerSlot || instance.currentTransformIndex >= gUptScene.currentTransformCount)
        return false;
    const uint base = bindingsPerSlot * instance.currentTransformIndex;
    for(uint i = 0; i < count; ++i) {
        const UptSceneDynamicStage record = gUptSceneDynamicStages[base + i];
        if(record.materialIndex == materialIndex) {
            color = record.color;
            return true;
        }
    }
    return false;
}
public bool UptRigidConditionalRgb(UptSceneInstance instance, uint materialIndex, out float3 rgb)
{
    const uint address = UptRigidLayeredStage(instance, materialIndex);
    rgb = float3(0.0);
    if (address == kUptSceneAbsent) return false;
    const UptSceneDynamicStage row = gUptSceneDynamicStages[address];
    rgb = row.color.xyz + row.texMatrix0.xyz + row.texMatrix1.xyz;
    return true;
}
#endif
public [[vk::binding(522,3)]] StructuredBuffer<uint> gUptSceneEmitters;
public [[vk::binding(523,3)]] StructuredBuffer<UptSceneMergedMotion> gUptSceneMergedMotion;
public [[vk::binding(524,3)]] StructuredBuffer<uint> gUptSceneMergedMotionIndexes;
public [[vk::binding(525,3)]] StructuredBuffer<float4> gUptScenePreviousStaticPositions;
public [[vk::binding(526,3)]] StructuredBuffer<uint> gUptScenePreviousStaticIndices;
public [[vk::binding(527,3)]] StructuredBuffer<UptSceneTriangleFact> gUptScenePreviousStaticFacts;

#define UPT_DECLARE_POOL(prefix,slot) \
public [[vk::binding(512+slot+0,3)]] StructuredBuffer<float4> prefix##Position; \
public [[vk::binding(512+slot+1,3)]] StructuredBuffer<float4> prefix##Normal; \
public [[vk::binding(512+slot+2,3)]] StructuredBuffer<float4> prefix##Uv; \
public [[vk::binding(512+slot+3,3)]] StructuredBuffer<float4> prefix##Color; \
public [[vk::binding(512+slot+4,3)]] StructuredBuffer<float4> prefix##ColorAdd; \
public [[vk::binding(512+slot+5,3)]] StructuredBuffer<float4> prefix##Tangent; \
public [[vk::binding(512+slot+6,3)]] StructuredBuffer<float4> prefix##Bitangent; \
public [[vk::binding(512+slot+7,3)]] StructuredBuffer<uint> prefix##Indices; \
public [[vk::binding(512+slot+8,3)]] StructuredBuffer<UptSceneTriangleFact> prefix##Facts;
UPT_DECLARE_POOL(gUptStatic,16)
UPT_DECLARE_POOL(gUptDynamic,25)
UPT_DECLARE_POOL(gUptRigid,34)
UPT_DECLARE_POOL(gUptSkinned,43)
#undef UPT_DECLARE_POOL
public [[vk::binding(564,3)]] StructuredBuffer<float4> gUptDynamicPreviousPositions;
public [[vk::binding(565,3)]] StructuredBuffer<float4> gUptSkinnedPreviousPositions;
