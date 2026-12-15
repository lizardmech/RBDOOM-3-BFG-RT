// Dedicated lean primary candidate policy and committed facts. Full shading is
// performed after TraceRay. Modifier-profile bins are a separate consumer gate.
import upt_scene_contract;
import upt_scene_bindings;
import upt_scene_geometry;
import upt_primary_coverage;
import upt_primary_binary16;

public static const uint kUptPrimaryHitCommitted=1u;
public static const uint kUptPrimaryHitFrontFace=2u;
public static const uint kUptPrimaryHitInvalidMetadata=4u;
public struct UptPrimaryTraceControls {
    public UptPrimaryCoverageControls coverage;
    public float glassMode;
    public bool collectSignage;
};
public UptPrimaryLeanPayload UptPrimaryInitLeanPayload(uint rayMode)
{
    UptPrimaryLeanPayload p=(UptPrimaryLeanPayload)0;
    p.trace.hit.instanceOrdinal=p.trace.hit.geometryIndex=p.trace.hit.primitiveIndex=0xffffffffu;
    p.trace.rayMode=rayMode;
    p.trace.ignoreInstanceId=p.trace.ignorePrimitiveIndex=p.trace.ignoreMaterialId=0xffffffffu;
    p.signageMaterialIndex=0xffffffffu;return p;
}
public UptPrimaryHitFacts UptPrimaryCommittedFacts(uint ordinal,uint geometry,uint primitive,
    float hitT,float2 barycentrics,bool frontFace)
{
    UptPrimaryHitFacts hit=(UptPrimaryHitFacts)0;
    hit.instanceOrdinal=ordinal;hit.geometryIndex=geometry;hit.primitiveIndex=primitive;
    hit.hitT=hitT;hit.barycentricX=barycentrics.x;hit.barycentricY=barycentrics.y;
    hit.flags=kUptPrimaryHitCommitted|(frontFace?kUptPrimaryHitFrontFace:0u);
    UptSceneTriangleAddress facts;
    if(!UptSceneResolveFacts(ordinal,geometry,primitive,false,facts)||
        facts.fact.materialIndex>=gUptScene.coverageCount||facts.fact.materialIndex>=gUptScene.responseCount)
        hit.flags|=kUptPrimaryHitInvalidMetadata;
    return hit;
}
bool UptPrimaryFeatureGlass(uint materialIndex)
{
    // Match the old table-wide availability gate and exact record receipts.
    if(gUptScene.featureCount<gUptScene.responseCount||materialIndex>=gUptScene.responseCount)return false;
    UptSceneFeature f=gUptSceneFeatures[materialIndex];
    return f.recordAbiVersion==4u&&f.parameterRecordIndex==materialIndex&&f.materialKind==5u&&
        (f.materialCaps&0x10u)!=0u&&(f.materialCaps&0x80000000u)==0u&&
        (f.lobeCaps&8u)!=0u&&(f.passSupport&0x20u)!=0u;
}
bool UptPrimaryBucketCardFacesRay(UptSceneTriangleAddress triangle,float3 rayDirection)
{
    float3 p0=UptScenePosition(triangle,0u).xyz,p1=UptScenePosition(triangle,1u).xyz,p2=UptScenePosition(triangle,2u).xyz;
    float3 face=cross(p1-p0,p2-p0);
    if(!(dot(face,face)>1.0e-12))return false;
    if(dot(face,UptSceneNormal(triangle,0u).xyz)<0.0)face=-face;
    return dot(face,rayDirection)<0.0;
}
// True requests IgnoreHit. False accepts this candidate; it does not terminate
// traversal. Invalid facts never set an unrelated candidate's payload state.
public bool UptPrimaryIgnoreLeanCandidate(inout UptPrimaryLeanPayload payload,UptPrimaryTraceControls controls,
    uint ordinal,uint geometry,uint primitive,float hitT,float2 barycentrics,float3 rayDirection,bool frontFace)
{
    UptSceneTriangleAddress facts;
    if(!UptSceneResolveFacts(ordinal,geometry,primitive,false,facts))return false;
    uint customId=facts.instance.legacyCustomInstanceId;
    uint materialIndex=facts.fact.materialIndex;
    if(materialIndex>=gUptScene.coverageCount||materialIndex>=gUptScene.responseCount)return false;
    if(payload.trace.rayMode==2u&&customId==payload.trace.ignoreInstanceId&&
        ((facts.instance.instanceKind==3u && facts.instance.geometryCount==2u
             ? facts.legacyPrimitive : primitive)==payload.trace.ignorePrimitiveIndex||
         facts.fact.stableMaterialId==payload.trace.ignoreMaterialId))return true;
    uint flags=gUptSceneCoverage[materialIndex].materialFlags;
#if UPT_COMPILED_MERGED_RIGID
    if ((flags & kUptMaterialUnitAlphaLightBody) != 0u) {
        float4 color;
        if (payload.trace.rayMode == 2u ||
            !UptRigidSurfaceColor(facts.instance, materialIndex, color) || color.w != 1.0f)
            return true;
    }
    if ((flags & kUptMaterialRigidConditionalEmitter) != 0u) {
        float3 rgb;
        if (UptRigidConditionalRgb(facts.instance, materialIndex, rgb) &&
            (payload.trace.rayMode == 2u || !any(rgb > 0.0f))) return true;
    }
#endif
#if UPT_COMPILED_VISIBLE_SKY
    if(payload.trace.rayMode==2u&&(flags&0x20000000u)!=0u)return true;
#endif
    if((flags&0x40000u)!=0u)return false; // Both sides of sky remain blocking.
    uint triangleFlags=facts.fact.triangleClassAndFlags;
#if UPT_COMPILED_FRONT_CUTOUT
    if(UptCompiledFrontCutoutRejects(triangleFlags,frontFace))return true;
#endif
    if(controls.glassMode>=0.5) {
        uint surfaceClass=triangleFlags&kUptTriangleSurfaceClassMask,subtype=(triangleFlags>>24u)&15u;
        bool subtypeGlass=surfaceClass==3u&&(subtype==4u||(subtype==1u&&(flags&0x400u)!=0u));
        if(UptPrimaryFeatureGlass(materialIndex)||subtypeGlass||(flags&(0x400u|0x200u))!=0u) {
            if(controls.glassMode>=1.5)return false;
            payload.trace.debugFlags|=1u;return true;
        }
        if(controls.glassMode>=1.5&&(flags&(4u|16u|0x800u))!=0u)return true;
    }
    // The accepted lean profile passes semantic liquid cards through; the
    // modifier profile owns their separate four-entry candidate transport.
    if((flags&0x10000u)!=0u)return true;
    if((controls.coverage.safetyMask&1u)==0u) {
        bool detail=(flags&0x2000u)!=0u;
        bool signage=controls.collectSignage&&(flags&(4u|8u))==(4u|8u);
        if(detail||signage) {
            if(signage) {
                if(!UptSceneResolveVertices(primitive,facts))return false;
                bool bucket=facts.instance.instanceKind==0u&&customId!=0u;
                if(!bucket||UptPrimaryBucketCardFacesRay(facts,rayDirection)) {
                    if(payload.signageMaterialIndex==0xffffffffu||!(hitT>=payload.signageHitT)) {
                        float3 w=float3(1.0-barycentrics.x-barycentrics.y,barycentrics.x,barycentrics.y);
                        float2 uv=UptSceneUv(facts,0u).xy*w.x+UptSceneUv(facts,1u).xy*w.y+UptSceneUv(facts,2u).xy*w.z;
                        payload.signageMaterialIndex=materialIndex;
                        // GLSL.std.450 packing preserves the accepted pair
                        // without requiring shaderFloat16/shaderInt16 features.
                        payload.signagePackedUv=UptPrimaryPackUv(uv);
                        payload.signageHitT=hitT;
                    }
                }
            }
            return true;
        }
    }
    bool invalidMetadata;
    return UptPrimaryPreparedCoverageRejects(controls.coverage,facts,primitive,barycentrics,payload.trace.rayMode,frontFace,invalidMetadata);
}
