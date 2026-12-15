// Prepared addressing only: no legacy route discovery, sampling, coverage or
// material evaluation. Original local implementation of the closed scene ABI.
import upt_scene_bindings;
import upt_scene_contract;
#if UPT_COMPACT_GEOMETRY
import upt_compact_access;
#endif

public struct UptSceneTriangleAddress
{
    public UptSceneInstance instance;
    public UptSceneGeometry geometry;
    public UptSceneTriangleFact fact;
    public uint3 localVertices;
    public uint legacyPrimitive;
};

uint UptSceneIndex(uint pool,uint address)
{
    switch(pool) {
    case 0:return gUptStaticIndices[address];
    case 1:return gUptDynamicIndices[address];
    case 2:return gUptRigidIndices[address];
    default:return gUptSkinnedIndices[address];
    }
}
UptSceneTriangleFact UptSceneFact(uint pool,uint address)
{
    switch(pool) {
    case 0:return gUptStaticFacts[address];
    case 1:return gUptDynamicFacts[address];
    case 2:return gUptRigidFacts[address];
    default:return gUptSkinnedFacts[address];
    }
}

// False means no address may be dereferenced by the caller. Primary coverage
// must turn that result into its explicit conservative fallback hit state.
// Metadata-only consumers must not acquire index/vertex admission rules.
public bool UptSceneResolveFacts(uint ordinal,uint hardwareGeometry,uint primitive,bool secondaryCanonicalization,
    out UptSceneTriangleAddress result)
{
    result=(UptSceneTriangleAddress)0;
    if(gUptScene.abiVersion!=kUptSceneAbiVersion||ordinal>=gUptScene.instanceCount)return false;
    UptSceneInstance instance=gUptSceneInstances[ordinal];
    if(hardwareGeometry>=instance.geometryCount||
        !UptSceneRangeValid(instance.firstGeometry,instance.geometryCount,gUptScene.geometryCount))return false;
    UptSceneGeometry geometry=gUptSceneGeometries[instance.firstGeometry+hardwareGeometry];
    if(geometry.attributePool>=kUptScenePoolCount||instance.instanceKind!=geometry.attributePool||
        primitive>=geometry.primitiveCount||
        geometry.legacyPrimitiveBase>0xffffffffu-primitive)return false;
    if(instance.instanceKind<=1u) {
        // Accepted secondary canonicalization rejects a primitive outside a
        // 256-triangle chunk. Primary HLSL trusts single-geometry CPU topology;
        // preserve that distinction instead of silently broadening secondary.
        if((secondaryCanonicalization&&primitive>=256u)||hardwareGeometry>0xffffffffu/256u||
            geometry.legacyPrimitiveBase!=hardwareGeometry*256u)return false;
    } else if(instance.instanceKind==3u && instance.geometryCount==2u) {
        if((hardwareGeometry==0u)!=(geometry.legacyPrimitiveBase==0u))return false;
    } else if(hardwareGeometry!=0u || geometry.legacyPrimitiveBase!=0u)return false;
    uint4 counts=gUptScene.pools[geometry.attributePool];
    uint canonical=geometry.legacyPrimitiveBase+primitive;
    UptSceneTriangleFact fact;
    if((geometry.geometryFlags&1u)!=0u) {
        if(!UptSceneRangeValid(geometry.triangleFactBase,geometry.primitiveCount,counts.z))return false;
        uint sourcePrimitive=geometry.triangleFactBase+primitive;
        fact=UptSceneFact(geometry.attributePool,sourcePrimitive);
        // Static buckets share global facts but retain bucket-local sampling
        // keys. Skin facts validate source primitive, never merged-dynamic ID.
        uint expectedSource=geometry.attributePool<=1u?sourcePrimitive:canonical;
        if(fact.legacyCanonicalPrimitive!=expectedSource)return false;
    } else {
        fact.materialIndex=geometry.uniformMaterialIndex;
        fact.stableMaterialId=geometry.uniformStableMaterialId;
        fact.triangleClassAndFlags=geometry.uniformTriangleClassFlags;
        fact.legacyCanonicalPrimitive=primitive;
    }
    result.instance=instance;result.geometry=geometry;result.fact=fact;
    result.legacyPrimitive=canonical;
    return true;
}

// Extend an already validated facts receipt without repeating metadata loads.
// Callers must not fabricate a receipt or reuse it across scene publications.
public bool UptSceneResolveVertices(uint primitive,inout UptSceneTriangleAddress result)
{
    UptSceneGeometry geometry=result.geometry;uint4 counts=gUptScene.pools[geometry.attributePool];
    if(primitive>0xffffffffu/3u)return false;
    uint localIndex=primitive*3u;
    if(!UptSceneRangeValid(geometry.indexBase,geometry.indexCount,counts.y)||
        !UptSceneRangeValid(localIndex,3u,geometry.indexCount)||
        !UptSceneRangeValid(geometry.positionBase,geometry.vertexCount,counts.x)||
        !UptSceneRangeValid(geometry.normalBase,geometry.vertexCount,counts.x)||
        !UptSceneRangeValid(geometry.tangentBase,geometry.vertexCount,counts.x)||
        !UptSceneRangeValid(geometry.bitangentBase,geometry.vertexCount,counts.x)||
        !UptSceneRangeValid(geometry.uvBase,geometry.vertexCount,counts.x)||
        !UptSceneRangeValid(geometry.colorBase,geometry.vertexCount,counts.x)||
        !UptSceneRangeValid(geometry.colorAddBase,geometry.vertexCount,counts.x))return false;
    if(result.instance.instanceKind==2u&&result.instance.currentTransformIndex>=gUptScene.currentTransformCount)return false;
    uint index=geometry.indexBase+localIndex;
    uint3 vertices=uint3(UptSceneIndex(geometry.attributePool,index),
        UptSceneIndex(geometry.attributePool,index+1u),UptSceneIndex(geometry.attributePool,index+2u));
    if(any(vertices>=geometry.vertexCount))return false;
    result.localVertices=vertices;return true;
}

public bool UptSceneResolveTriangle(uint ordinal,uint hardwareGeometry,uint primitive,bool secondaryCanonicalization,
    out UptSceneTriangleAddress result)
{
    return UptSceneResolveFacts(ordinal,hardwareGeometry,primitive,secondaryCanonicalization,result)&&
        UptSceneResolveVertices(primitive,result);
}

// Each accessor names exactly one stream. Candidate coverage can request UV
// and alpha without asking for position, normals, tangents or a full vertex.
#if UPT_COMPACT_GEOMETRY
#define UPT_CG(name,field,a) public float4 name(UptSceneTriangleAddress t,uint c){return UptCompactAttribute(t.geometry.attributePool,a,t.geometry.field+t.localVertices[c]);}
UPT_CG(UptScenePosition,positionBase,0)
UPT_CG(UptSceneNormal,normalBase,3)
UPT_CG(UptSceneTangent,tangentBase,4)
UPT_CG(UptSceneBitangent,bitangentBase,5)
UPT_CG(UptSceneColor,colorBase,6)
public float4 UptSceneUv(UptSceneTriangleAddress t,uint c){return UptCompactUvPair(t.geometry.attributePool,t.geometry.uvBase+t.localVertices[c]);}
public float4 UptSceneColorAdd(UptSceneTriangleAddress t,uint c){return float4(0);}
#undef UPT_CG
#else
#define UPT_STREAM_ACCESSOR(name,field,suffix) \
public float4 name(UptSceneTriangleAddress triangle,uint corner) { \
    uint address=triangle.geometry.field+triangle.localVertices[corner]; \
    switch(triangle.geometry.attributePool) { \
    case 0:return gUptStatic##suffix[address]; \
    case 1:return gUptDynamic##suffix[address]; \
    case 2:return gUptRigid##suffix[address]; \
    default:return gUptSkinned##suffix[address]; } }
UPT_STREAM_ACCESSOR(UptScenePosition,positionBase,Position)
UPT_STREAM_ACCESSOR(UptSceneNormal,normalBase,Normal)
UPT_STREAM_ACCESSOR(UptSceneTangent,tangentBase,Tangent)
UPT_STREAM_ACCESSOR(UptSceneBitangent,bitangentBase,Bitangent)
UPT_STREAM_ACCESSOR(UptSceneUv,uvBase,Uv)
UPT_STREAM_ACCESSOR(UptSceneColor,colorBase,Color)
UPT_STREAM_ACCESSOR(UptSceneColorAdd,colorAddBase,ColorAdd)
#undef UPT_STREAM_ACCESSOR

#endif
