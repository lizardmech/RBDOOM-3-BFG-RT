// Complete private candidate service: resolve policy once, then conditional UV.
// No committed-hit material/shading or estimator policy is implemented here.
import upt_scene_bindings;
#if UPT_COMPACT_GEOMETRY
import upt_compact_access;
#endif
import upt_scene_contract;
import upt04_hit_contract;
import upt04_initial_bindings;
import upt04_material_live_contract;
import upt04_material_emission;
import upt04_material_alpha_clip;
import upt_secondary_metadata;
import upt_skin_exit;
#if UPT_COMPILED_DECALS
import upt_material_override;
#endif

struct UptCandidateCounts {uint version,routeCount,materialCount,generation;uint4 policyCount;};
[[vk::binding(576,4)]] ConstantBuffer<UptCandidateCounts> gUptCandidate;
[[vk::binding(577,4)]] StructuredBuffer<uint4> gUptCandidateRoutes;
[[vk::binding(578,4)]] StructuredBuffer<uint4> gUptCandidateStatic;
[[vk::binding(579,4)]] StructuredBuffer<uint4> gUptCandidateDynamic;
[[vk::binding(580,4)]] StructuredBuffer<uint4> gUptCandidateRigid;
[[vk::binding(581,4)]] StructuredBuffer<uint4> gUptCandidateSkin;
[[vk::binding(582,4)]] StructuredBuffer<uint4> gUptCandidateAlpha;

// A two-section skin still has one contiguous route. AlphaRoute already
// addresses that route for every live secondary stage. Its spare word conveys
// the second section's base without another binding or a geometry scan.
bool UptCandidateSkinSectionPrimitive(uint ordinal,uint4 route,uint geometry,uint primitive,out uint canonical)
{
    canonical=0xffffffffu;
    if(route.y!=3u||route.w!=2u||geometry>=2u)return false;
    const uint4 span=gUptCandidateAlpha[ordinal*2u+1u];
    const uint split=span.z;
    if(span.y!=3u||span.x!=route.z||split==0u||split>=route.z)return false;
    const uint count=geometry==0u?split:route.z-split;
    if(primitive>=count)return false;
    canonical=(geometry==0u?0u:split)+primitive;
    return true;
}

public bool UptCandidateSkinSecondPrimitive(uint ordinal,uint custom,uint geometry,uint primitive,out uint canonical)
{
    canonical=0xffffffffu;
    if(geometry!=1u||gUptCandidate.version!=1u||ordinal>=gUptCandidate.routeCount)return false;
    const uint4 route=gUptCandidateRoutes[ordinal*2u];
    return route.x==custom && UptCandidateSkinSectionPrimitive(ordinal,route,geometry,primitive,canonical);
}

public struct UptCandidateReceipt {public uint ordinal,pool,primitive,materialIndex,triangleClass,flags,fanMask;};
public bool UptCandidateResolve(uint ordinal,uint geometry,uint hardwarePrimitive,
    uint custom,uint canonical,uint materialCount,out UptCandidateReceipt receipt)
{
    receipt=(UptCandidateReceipt)0;receipt.materialIndex=0xffffffffu;
    if(gUptCandidate.version!=1u||ordinal>=gUptCandidate.routeCount||materialCount!=gUptCandidate.materialCount)return false;
    uint4 route=gUptCandidateRoutes[ordinal*2u];
    if(route.x!=custom||route.y>=4u||canonical>=route.z||geometry>=route.w)return false;
    if(route.y<=1u) {
        if(hardwarePrimitive>=256u||geometry>0xffffffffu/256u||
            geometry*256u>0xffffffffu-hardwarePrimitive||geometry*256u+hardwarePrimitive!=canonical)return false;
    } else if(route.y==3u && route.w==2u) {
        uint local;
        if(!UptCandidateSkinSectionPrimitive(ordinal,route,geometry,hardwarePrimitive,local)||
           local!=canonical)return false;
    } else if(geometry!=0u||hardwarePrimitive!=canonical)return false;
    uint4 tail=gUptCandidateRoutes[ordinal*2u+1u];
    uint material,classification,flags;
#if UPT_COMPILED_MERGED_RIGID
    if(route.y==2u && tail.y==0xffffffffu) {
        const uint count=gUptCandidate.policyCount.x; // Shared static arena.
        if(tail.x>count||canonical>=count-tail.x)return false;
        const uint4 policy=gUptCandidateStatic[tail.x+canonical];
        if(policy.w!=canonical)return false;
        material=policy.x;classification=policy.y;flags=policy.z;
    } else
#endif
    if(route.y==2u){material=tail.y;classification=tail.z;flags=tail.w;}
    else {
        uint count=gUptCandidate.policyCount[route.y];
        if(tail.x>count||canonical>=count-tail.x)return false;
        uint address=tail.x+canonical;
        uint4 policy;
        if(route.y==0u)policy=gUptCandidateStatic[address];
        else if(route.y==1u)policy=gUptCandidateDynamic[address];
        else policy=gUptCandidateSkin[address];
        if(policy.w!=(route.y<=1u?address:canonical))return false;
        material=policy.x;classification=policy.y;flags=policy.z;
    }
    if(material>=materialCount)return false;
    receipt.ordinal=ordinal;receipt.pool=route.y;receipt.primitive=canonical;
    if(route.y==3u) {
        // SkinnedFanMasks: private to the candidate stream, never material flags.
        receipt.fanMask=(classification>>24u)&7u;
        classification&=~0x07000000u;
    }
    receipt.materialIndex=material;receipt.triangleClass=classification;receipt.flags=flags;
    return true;
}
#if UPT_COMPACT_GEOMETRY && RCP_PRIMARY_NEE
UptSkinFace UptCandidateSkinFace(uint3 v,uint mask)
{
    UptSkinFace f;
    f.ids=v; f.mask=mask;
    f.p0=UptCompactAttribute(3u,0u,v.x).xyz;
    f.p1=UptCompactAttribute(3u,0u,v.y).xyz;
    f.p2=UptCompactAttribute(3u,0u,v.z).xyz;
    f.n0=UptCompactAttribute(3u,3u,v.x).xyz;
    f.n1=UptCompactAttribute(3u,3u,v.y).xyz;
    f.n2=UptCompactAttribute(3u,3u,v.z).xyz;
    return f;
}
// Only after a single intervening skin hit. Both facts refer to the
// current opaque section of one draw, in the same canonical index space.
public float UptCandidateSkinExit(uint ordinal,uint owner,uint src,uint dst,
    Upt04TraceRequest ray,float distance)
{
    UptCandidateReceipt a,b;
    if(!UptCandidateResolve(ordinal,0u,src,owner,src,gUpt04Control.materialCount,a) ||
       !UptCandidateResolve(ordinal,0u,dst,owner,dst,gUpt04Control.materialCount,b) ||
       a.pool!=3u || a.materialIndex!=b.materialIndex ||
       ((a.flags|b.flags)&(1u|0x80000000u))!=0u) return 0.0;
    uint4 span=gUptCandidateAlpha[ordinal*2u];
    uint4 tail=gUptCandidateAlpha[ordinal*2u+1u];
    if(tail.y!=3u || max(src,dst)>=min(tail.x,span.y/3u)) return 0.0;
    uint i=span.x+src*3u, j=span.x+dst*3u;
    uint3 start=uint3(gUptSkinnedIndices[i],gUptSkinnedIndices[i+1],gUptSkinnedIndices[i+2]);
    uint3 end=uint3(gUptSkinnedIndices[j],gUptSkinnedIndices[j+1],gUptSkinnedIndices[j+2]);
    if(any(start>=span.w) || any(end>=span.w) || (a.fanMask & 7u)==0u || (b.fanMask & 7u)==0u) return 0.0;
    return UptSkinExitWeight(ray.origin,ray.direction,distance,
        UptCandidateSkinFace(start+span.z,a.fanMask),UptCandidateSkinFace(end+span.z,b.fanMask));
}
#endif

uint UptCandidateIndex(uint pool,uint address) {
    switch(pool){case 0:return gUptStaticIndices[address];case 1:return gUptDynamicIndices[address];case 2:return gUptRigidIndices[address];default:return gUptSkinnedIndices[address];}
}
float2 UptCandidateUv(uint pool,uint address) {
#if UPT_COMPACT_GEOMETRY
    return UptCompactAttribute(pool,2,address).xy;
#else
    switch(pool){case 0:return gUptStaticUv[address].xy;case 1:return gUptDynamicUv[address].xy;case 2:return gUptRigidUv[address].xy;default:return gUptSkinnedUv[address].xy;}
#endif
}
public bool UptCandidateAlphaUvs(UptCandidateReceipt receipt,out float2 uv0,out float2 uv1,out float2 uv2)
{
    uv0=uv1=uv2=float2(0);
    uint4 span=gUptCandidateAlpha[receipt.ordinal*2u];
    uint4 tail=gUptCandidateAlpha[receipt.ordinal*2u+1u];
    if(tail.y!=receipt.pool||receipt.primitive>=tail.x||receipt.primitive>(0xffffffffu-2u)/3u)return false;
    uint offset=receipt.primitive*3u;
    if(offset>=span.y||span.y-offset<3u)return false;
    uint3 indices=uint3(UptCandidateIndex(receipt.pool,span.x+offset),
        UptCandidateIndex(receipt.pool,span.x+offset+1u),UptCandidateIndex(receipt.pool,span.x+offset+2u));
    if(any(indices>=span.w))return false;
    uv0=UptCandidateUv(receipt.pool,span.z+indices.x);
    uv1=UptCandidateUv(receipt.pool,span.z+indices.y);
    uv2=UptCandidateUv(receipt.pool,span.z+indices.z);
    return true;
}

public bool UptCandidateRejectsAlpha(UptCandidateReceipt receipt,float2 hitBarycentrics,bool frontFace)
{
#if UPT_DIAGNOSTIC_SKIP_ALPHA_CLIP
    return false; // Retain geometry and non-alpha transmission/self-ignore.
#endif
    if((receipt.flags&(kUpt04AlphaClipTest|kUpt04MaterialSkyEnvironment))!=kUpt04AlphaClipTest)return false;
#ifdef RCP_CANDIDATE_WORK
    UptCandidateWorkEvent(8u); UptCandidateWorkEvent(9u);
#endif
#if UPT_COMPILED_MERGED_RIGID
    UptDissolve burn;
    const bool canBurn = (receipt.flags & kUptMaterialSkinnedDissolve) != 0u;
    const bool burning = canBurn && UptSkinnedDissolveState(gUptSceneInstances[receipt.ordinal], receipt.materialIndex, burn);
    if (burning && frontFace) return true;
    if (canBurn && !burning && (gUptSceneCoverage[receipt.materialIndex].materialFlags & 1u) == 0u)
        return false;
#endif
    float2 uv0,uv1,uv2;
    if(!UptCandidateAlphaUvs(receipt,uv0,uv1,uv2))return false;
    const UptSceneCoverage coverageRecord=gUptSceneCoverage[receipt.materialIndex];
    // Only fields consumed by the unchanged pure diffuse helper. No response112
    // load, legacy material lookup or second flag lookup occurs on this path.
    Upt04SmokeMaterialRecord material=(Upt04SmokeMaterialRecord)0;
    material.flags=receipt.flags;material.alphaCutoff=coverageRecord.alphaCutoff;
    material.alphaTextureIndex=coverageRecord.alphaTextureIndex;
    material.diffuseTextureIndex=coverageRecord.diffuseTextureIndex;
    material.debugAlbedo=coverageRecord.debugAlbedo;
    if(!isfinite(material.alphaCutoff))return false;
    const float3 barycentrics=float3(1.0f-hitBarycentrics.x-hitBarycentrics.y,hitBarycentrics.x,hitBarycentrics.y);
    if(!all(isfinite(barycentrics))||any(barycentrics < -1.0e-4f)||any(barycentrics > 1.0001f))return false;
    float2 texCoord=uv0*barycentrics.x+uv1*barycentrics.y+uv2*barycentrics.z;
#if UPT_COMPILED_MERGED_RIGID
    if (burning) {
        float4 texel;
        return !Upt04AlphaClipSampleTexture(burn.image, UptDissolveUv(texCoord, burn), texel) ||
            UptSkinnedDissolvePart(texel.a, burn.cutoffs) == 0u;
    }
    if ((receipt.flags & kUptMaterialAnimatedUv) != 0u) {
        float2 transformed;
        if (!UptAnimatedAreaUv(receipt.materialIndex, 0u, texCoord,
            uint2(coverageRecord.alphaWidth, coverageRecord.alphaHeight), transformed)) return true;
        float4 texel;
        return !Upt04AlphaClipSampleTexture(material.alphaTextureIndex, transformed, texel)
            || saturate(texel.w) < saturate(material.alphaCutoff);
    }
#endif
    float4 diffuseTexel;
    const bool diffuseValid=Upt04AlphaClipDiffuseTexel(material,texCoord,diffuseTexel);
    float coverage=1.0f;
    if((material.flags&kUpt04AlphaClipFromDiffuseDarkKey)!=0u) {
        if(!diffuseValid)return false;
        coverage=1.0f-max(max(diffuseTexel.x,diffuseTexel.y),diffuseTexel.z);
    } else if((material.flags&kUpt04AlphaClipFromDiffuseLuma)!=0u) {
        if(!diffuseValid)return false;
        coverage=max(max(diffuseTexel.x,diffuseTexel.y),diffuseTexel.z);
    } else if((material.flags&kUpt04AlphaClipFromDiffuseMagentaKey)!=0u) {
        if(!diffuseValid)return false;
        const float keyDistance=max(abs(diffuseTexel.x-1.0f),max(abs(diffuseTexel.y),abs(diffuseTexel.z-1.0f)));
        coverage=keyDistance<=0.08f?0.0f:1.0f;
    } else if(material.alphaTextureIndex!=kUpt04InvalidIdentity) {
        float4 alphaTexel;
        if(!Upt04AlphaClipSampleTexture(material.alphaTextureIndex,texCoord,alphaTexel))return false;
        coverage=alphaTexel.w;
    } else {
        if(!diffuseValid)return false;
        coverage=diffuseTexel.w;
    }
    return isfinite(coverage)&&saturate(coverage)<saturate(material.alphaCutoff);
}
public bool UptCandidatePassesVisibility(UptCandidateReceipt receipt,bool visibility,bool emitterShadow)
{
#if UPT_COMPILED_VISIBLE_SKY
    // Authored sky is a scatter terminal, but does not occlude a finite segment.
    if(visibility && (receipt.flags&0x20000000u)!=0u)return true;
#endif
#if UPT_COMPILED_NO_SHADOW_CUTOUT
    if(visibility && emitterShadow && (receipt.flags & 0x80000000u)!=0u)return true;
#endif
    return UptSecondaryMetadataTransmits(receipt.flags,receipt.triangleClass,visibility);
}

#if UPT_COMPILED_MERGED_RIGID
public bool UptCandidateBodyColor(uint ordinal, uint owner, uint material, bool hardwareFront, out float4 color)
{
    color = float4(0);
    // The native clockwise front reports a hardware back face.
    if (hardwareFront || ordinal >= gUptScene.instanceCount) return false;
    const UptSceneInstance instance = gUptSceneInstances[ordinal];
    return instance.legacyCustomInstanceId == owner &&
        UptRigidSurfaceColor(instance, material, color) && color.w == 1.0f;
}
#endif

public bool UptCandidateIgnores(uint ordinal,uint geometry,uint hardwarePrimitive,Upt04HitFacts candidate,
    bool visibility,bool alpha,bool emitterShadow,bool finiteLightSegment)
{
    UptCandidateReceipt receipt;
#ifdef RCP_CANDIDATE_WORK
    if(!UptCandidateResolve(ordinal,geometry,hardwarePrimitive,candidate.instanceId,candidate.primitiveId,gUpt04Control.materialCount,receipt)) {
        UptCandidateWorkEvent(15u); return false;
    }
#else
    if(!UptCandidateResolve(ordinal,geometry,hardwarePrimitive,candidate.instanceId,candidate.primitiveId,gUpt04Control.materialCount,receipt))return false;
#endif
    // Only direct emitter visibility through certified world/rigid masks.
    // Keep original sidedness for camera, scatter and geometric reconnects.
    if (visibility && emitterShadow && (receipt.triangleClass & kUptCompiledCutoutShadow) != 0u &&
        (receipt.flags & kUpt04AlphaClipTest) != 0u && (receipt.pool == 0u || receipt.pool == 2u)) {
        uint mode = 0u;
#if UPT_COMPILED_DECALS
        if (UptHasCutoutShadowEdits() && receipt.materialIndex < gUptScene.responseCount)
            mode = UptCutoutShadowMode(gUptSceneResponses[receipt.materialIndex].classification0 >> 16u);
#endif
        if (mode == 2u) return true; // Disabled
        if (mode == 0u) {
            // Auto: override native noShadows and winding only. Still test
            // coverage even if the map has no static alpha-tested surfaces.
            receipt.flags &= ~0x80000000u;
            receipt.triangleClass &= ~kUptCompiledFrontCutout;
            alpha = true;
        } // Native keeps both original tests below.
    }
#if UPT_COMPILED_FRONT_CUTOUT
    if(UptCompiledFrontCutoutRejects(receipt.triangleClass,candidate.frontFace!=0u))return true;
#endif
#if UPT_COMPILED_MERGED_RIGID
    if ((receipt.flags & kUptMaterialUnitAlphaLightBody) != 0u) {
#if UPT_ORDINARY_GLASS
        return true;
#else
        float4 color;
        return visibility || receipt.pool != 2u || !UptCandidateBodyColor(ordinal,
            candidate.instanceId, receipt.materialIndex, candidate.frontFace != 0u, color);
#endif
    }
    // A noncasting fan still occludes a geometric reconnect at a covered texel.
    if ((receipt.flags & kUptMaterialAnimatedUv) != 0u && visibility && finiteLightSegment) return true;
    if((receipt.flags & kUptMaterialRigidConditionalEmitter) != 0u) {
        float3 rgb;
        UptRigidConditionalRgb(gUptSceneInstances[ordinal], receipt.materialIndex, rgb);
        if(visibility || !any(rgb > 0.0)) return true;
    }
#endif
    // Ordinary Direct may omit static cutout sampling on a level without
    // sealed area cutouts. A live MD5 dissolve is independent of that seal.
    // A posed, non-casting eye aperture also has coverage independent of the
    // map. Never let its RGB-keyed margin become a solid secondary hit.
    const bool eye = receipt.pool == 3u && (receipt.flags & 0x80000000u) != 0u &&
        (receipt.flags & (kUpt04AlphaClipFromDiffuseDarkKey | kUpt04AlphaClipFromDiffuseLuma)) != 0u;
    if (eye && visibility) return true;
    const bool checkAlpha = alpha || eye || (receipt.flags & kUptMaterialSkinnedDissolve) != 0u;
#ifdef RCP_CANDIDATE_WORK
    if(UptCandidatePassesVisibility(receipt,visibility,emitterShadow)) {
        UptCandidateWorkEvent(7u); return true;
    }
    if(checkAlpha&&UptCandidateRejectsAlpha(receipt,candidate.barycentrics,candidate.frontFace!=0u)) {
        UptCandidateWorkEvent(10u); return true;
    }
    return false;
#else
    return UptCandidatePassesVisibility(receipt,visibility,emitterShadow)||
        (checkAlpha&&UptCandidateRejectsAlpha(receipt,candidate.barycentrics,candidate.frontFace!=0u));
#endif
}
#ifdef RCP_CANDIDATE_WORK
import upt_candidate_work;
#endif

// Committed geometry retains a material ID even when material evaluation will reject it.
public bool UptCandidateResolveCommitted(uint ordinal,uint geometry,uint hardwarePrimitive,
    uint custom,uint canonical,uint materialCount,out UptCandidateReceipt receipt)
{
    receipt=(UptCandidateReceipt)0;receipt.materialIndex=0xffffffffu;
    if(gUptCandidate.version!=1u||ordinal>=gUptCandidate.routeCount||materialCount!=gUptCandidate.materialCount)return false;
    uint4 route=gUptCandidateRoutes[ordinal*2u];
    if(route.x!=custom||route.y>=4u||canonical>=route.z||geometry>=route.w)return false;
    if(route.y<=1u) {
        if(hardwarePrimitive>=256u||geometry>0xffffffffu/256u||
            geometry*256u>0xffffffffu-hardwarePrimitive||geometry*256u+hardwarePrimitive!=canonical)return false;
    } else if(route.y==3u && route.w==2u) {
        uint local;
        if(!UptCandidateSkinSectionPrimitive(ordinal,route,geometry,hardwarePrimitive,local)||
           local!=canonical)return false;
    } else if(geometry!=0u||hardwarePrimitive!=canonical)return false;
    uint4 tail=gUptCandidateRoutes[ordinal*2u+1u];
    uint material,classification,flags;
#if UPT_COMPILED_MERGED_RIGID
    if(route.y==2u && tail.y==0xffffffffu) {
        const uint count=gUptCandidate.policyCount.x; // Shared static arena.
        if(tail.x>count||canonical>=count-tail.x)return false;
        const uint4 policy=gUptCandidateStatic[tail.x+canonical];
        if(policy.w!=canonical)return false;
        material=policy.x;classification=policy.y;flags=policy.z;
    } else
#endif
    if(route.y==2u){material=tail.y;classification=tail.z;flags=tail.w;}
    else {
        uint count=gUptCandidate.policyCount[route.y];
        if(tail.x>count||canonical>=count-tail.x)return false;
        uint address=tail.x+canonical;
        uint4 policy;
        if(route.y==0u)policy=gUptCandidateStatic[address];
        else if(route.y==1u)policy=gUptCandidateDynamic[address];
        else policy=gUptCandidateSkin[address];
        if(policy.w!=(route.y<=1u?address:canonical))return false;
        material=policy.x;classification=policy.y;flags=policy.z;
    }
    receipt.ordinal=ordinal;receipt.pool=route.y;receipt.primitive=canonical;
    if(route.y==3u) {
        // SkinnedFanMasks: private to the candidate stream, never material flags.
        receipt.fanMask=(classification>>24u)&7u;
        classification&=~0x07000000u;
    }
    receipt.materialIndex=material;receipt.triangleClass=classification;receipt.flags=flags;
    return true;
}
public bool UptCandidateCommittedIndices(UptCandidateReceipt receipt,out uint3 vertices)
{
    vertices=uint3(0);
    uint4 span=gUptCandidateAlpha[receipt.ordinal*2u];
    uint4 tail=gUptCandidateAlpha[receipt.ordinal*2u+1u];
    if(tail.y!=receipt.pool||receipt.primitive>=tail.x||receipt.primitive>(0xffffffffu-2u)/3u)return false;
    uint offset=receipt.primitive*3u;
    if(offset>=span.y||span.y-offset<3u)return false;
    // Keep the accepted alpha helper unchanged; group only committed index loads.
    uint address=span.x+offset;
    uint3 local;
#define UPT_COMMITTED_INDICES(buffer) uint3(buffer[address],buffer[address+1u],buffer[address+2u])
    switch(receipt.pool){
    case 0:local=UPT_COMMITTED_INDICES(gUptStaticIndices);break;
    case 1:local=UPT_COMMITTED_INDICES(gUptDynamicIndices);break;
    case 2:local=UPT_COMMITTED_INDICES(gUptRigidIndices);break;
    default:local=UPT_COMMITTED_INDICES(gUptSkinnedIndices);break;}
#undef UPT_COMMITTED_INDICES
    if(any(local>=span.w))return false;
    // Matched prepared publication covers every legacy-admitted selected vertex.
    uint count=gUptScene.pools[receipt.pool].x;
    if(span.z>count||any(local>=count-span.z))return false;
    vertices=span.z+local;return true;
}
