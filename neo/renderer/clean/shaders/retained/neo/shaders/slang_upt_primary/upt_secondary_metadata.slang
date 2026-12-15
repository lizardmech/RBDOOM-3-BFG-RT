// Secondary candidate metadata only. No vertex, texture or primary-coverage
// policy dependency. Canonicalization and visibility ignores remain at caller.
import upt_scene_contract;
import upt_scene_bindings;

// Vulkan read-only word views of ABI2's unchanged byte records. The descriptor
// supplies a byte range; these views explicitly address only required members.
// Diagnostic full-record aliases can coexist at the same storage-buffer slots.
[[vk::binding(513,3)]] StructuredBuffer<uint> secondaryInstanceWords;
[[vk::binding(514,3)]] StructuredBuffer<uint> secondaryGeometryWords;
[[vk::binding(517,3)]] StructuredBuffer<uint> secondaryCoverageWords;
[[vk::binding(536,3)]] StructuredBuffer<uint> secondaryStaticFactWords;
[[vk::binding(545,3)]] StructuredBuffer<uint> secondaryDynamicFactWords;
[[vk::binding(554,3)]] StructuredBuffer<uint> secondaryRigidFactWords;
[[vk::binding(563,3)]] StructuredBuffer<uint> secondarySkinnedFactWords;

uint UptSecondaryFactWord(uint pool,uint address)
{
    switch(pool) {
    case 0:return secondaryStaticFactWords[address];
    case 1:return secondaryDynamicFactWords[address];
    case 2:return secondaryRigidFactWords[address];
    default:return secondarySkinnedFactWords[address];
    }
}

// Preserve upt04_material_alpha_clip's distinct continuation/visibility policy.
// Low-eight-bit class mask is intentional (primary uses a different mask).
public bool UptSecondaryMetadataTransmits(uint flags,uint triangleClass,bool visibility)
{
    if((flags&0x00040000u)!=0u)return false; // Sky blocks from both sides.
    uint mask=0x00002000u|0x00010000u|0x00000004u|0x00000010u|
        0x00000200u|0x00000400u|0x00000800u;
    if(visibility)mask|=0x00000040u|0x00001000u;
    if((flags&mask)!=0u)return true;
    uint subtype=(triangleClass>>24u)&15u;
    return (triangleClass&255u)==3u&&(subtype==1u||subtype==4u);
}

// Validate against the canonical identity already produced by the accepted
// hardware-tuple mapping. Descriptor failure is solid, never a new ignore.
public bool UptSecondaryResolveMetadata(uint ordinal,uint geometry,uint primitive,
    uint legacyInstance,uint legacyPrimitive,uint materialCount,
    out uint materialIndex,out uint triangleClass,out uint flags)
{
    materialIndex=0xffffffffu;triangleClass=0u;flags=0u;
    // Same admission predicates as ResolveFacts(...,true), followed by the
    // canonical identity/material bounds of the original secondary receipt.
    if(gUptScene.abiVersion!=kUptSceneAbiVersion||ordinal>=gUptScene.instanceCount)return false;
    uint instanceWord=ordinal*16u;
    uint firstGeometry=secondaryInstanceWords[instanceWord];
    uint geometryCount=secondaryInstanceWords[instanceWord+1u];
    if(geometry>=geometryCount||
        !UptSceneRangeValid(firstGeometry,geometryCount,gUptScene.geometryCount))return false;
    uint geometryWord=(firstGeometry+geometry)*20u;
    uint pool=secondaryGeometryWords[geometryWord];
    uint kind=secondaryInstanceWords[instanceWord+5u];
    uint primitiveCount=secondaryGeometryWords[geometryWord+16u];
    uint canonicalBase=secondaryGeometryWords[geometryWord+15u];
    if(pool>=kUptScenePoolCount||kind!=pool||primitive>=primitiveCount||
        canonicalBase>0xffffffffu-primitive)return false;
    if(kind<=1u) {
        if(primitive>=256u||geometry>0xffffffffu/256u||canonicalBase!=geometry*256u)return false;
    } else if(canonicalBase!=0u)return false;
    if(kind>=2u&&geometry!=0u)return false;
    uint resolvedMaterial,resolvedClass;
    if((secondaryGeometryWords[geometryWord+17u]&1u)!=0u) {
        uint factBase=secondaryGeometryWords[geometryWord+11u];
        if(!UptSceneRangeValid(factBase,primitiveCount,gUptScene.pools[pool].z))return false;
        uint sourcePrimitive=factBase+primitive;
        uint factWord=sourcePrimitive*4u;
        uint expectedSource=pool<=1u?sourcePrimitive:primitive;
        if(UptSecondaryFactWord(pool,factWord+3u)!=expectedSource)return false;
        resolvedMaterial=UptSecondaryFactWord(pool,factWord);
        resolvedClass=UptSecondaryFactWord(pool,factWord+2u);
    } else {
        resolvedMaterial=secondaryGeometryWords[geometryWord+12u];
        resolvedClass=secondaryGeometryWords[geometryWord+14u];
    }
    if(secondaryInstanceWords[instanceWord+4u]!=legacyInstance||
        canonicalBase+primitive!=legacyPrimitive||resolvedMaterial>=materialCount||
        resolvedMaterial>=gUptScene.coverageCount)return false;
    materialIndex=resolvedMaterial;
    triangleClass=resolvedClass;
    flags=secondaryCoverageWords[materialIndex*12u];
    return true;
}

public bool UptSecondaryCandidateTransmits(uint ordinal,uint geometry,uint primitive,
    uint legacyInstance,uint legacyPrimitive,uint materialCount,bool visibility)
{
    uint materialIndex,triangleClass,flags;
    return UptSecondaryResolveMetadata(ordinal,geometry,primitive,legacyInstance,
        legacyPrimitive,materialCount,materialIndex,triangleClass,flags)&&
        UptSecondaryMetadataTransmits(flags,triangleClass,visibility);
}
