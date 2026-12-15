// Stage 4 lean primary entry points. Standalone prepared-scene dependency closure.
import upt_primary_trace;
import upt_primary_response;
import upt_primary_surface;
import upt_primary_geometry;
import upt_primary_motion;
import upt_primary_publication;
import upt_primary_fallback;
import upt_primary_material;
import upt_primary_texture;
import upt_primary_binary16;
import upt_scene_contract;
import upt_scene_bindings;
import upt_scene_geometry;
import upt_sky_material;
#include "upt_primary_controls.hlsli"
#ifndef UPT_PRIMARY_NORMAL_DIAGNOSTIC
#define UPT_PRIMARY_NORMAL_DIAGNOSTIC 0
#endif
[[vk::binding(0,0)]] RaytracingAccelerationStructure gUptPrimaryScene;
[[vk::binding(2,0)]] ConstantBuffer<UptPrimaryPassControls> gUptPrimary;
[[vk::binding(126,0)]] TextureCube<float4> gUptPrimarySky;

UptPrimaryMaterialControls MaterialControls()
{
    UptPrimaryMaterialControls c;
    c.textureInfo = gUptPrimary.TextureInfo;
    c.restirInfo = gUptPrimary.RestirPTInfo;
    c.toyInfo = gUptPrimary.ToyPathInfo;
    c.emissiveMapContrast = gUptPrimary.ProducerReservedTail[0].z;
    c.emissiveViewScale = gUptPrimary.ProducerReservedTail[0].w;
    return c;
}
uint2 TileOffset(){return uint2(uint(max(gUptPrimary.DispatchTileInfo.x,0.0)),uint(max(gUptPrimary.DispatchTileInfo.y,0.0)));}
UptPrimaryTraceControls TraceControls()
{
    UptPrimaryTraceControls c;c.coverage.material=MaterialControls();c.coverage.lightInfo=gUptPrimary.LightInfo;
    c.coverage.portalWindowInfo=gUptPrimary.PortalWindowInfo;c.coverage.pixel=DispatchRaysIndex().xy+TileOffset();
    c.coverage.safetyMask=uint(gUptPrimary.SafetyInfo.x);c.glassMode=gUptPrimary.RestirPTSurfaceInfo.x;
    c.collectSignage=gUptPrimary.DecalInfo2.z>=0.5;return c;
}
float SkyLinear(float v){return v<=0.04045?v/12.92:pow((v+0.055)/1.055,2.4);}
float3 SkyRadiance(float3 direction)
{
    // Same fixed-cube, mip-0 and encoded-to-linear contract as feature HLSL P0.
    // Sky brightness applies to both the authored cube and white fallback.
    float3 radiance=float3(1.0);
    if((uint(max(gUptPrimary.TextureInfo.w,0.0))&0x1000u)!=0u) {
        float3 encoded=gUptPrimarySky.SampleLevel(gUptPrimaryMaterialSampler,normalize(direction),0.0).rgb;
        radiance=float3(SkyLinear(encoded.r),SkyLinear(encoded.g),SkyLinear(encoded.b));
    }
    return radiance*max(gUptPrimary.SafetyInfo.y,0.0);
}
bool ResolveInput(inout UptPrimaryHitFacts hit,float3 rayDirection,
    out UptSceneTriangleAddress triangle,out UptPrimarySurfaceInput input,out UptSceneResponse response)
{
    triangle=(UptSceneTriangleAddress)0;input=(UptPrimarySurfaceInput)0;response=(UptSceneResponse)0;
    if((hit.flags&1u)==0u)return false;
    if((hit.flags&4u)!=0u)return false;
    if(!UptSceneResolveTriangle(hit.instanceOrdinal,hit.geometryIndex,hit.primitiveIndex,false,triangle)||
        triangle.fact.materialIndex>=gUptScene.responseCount) {hit.flags|=4u;return false;}
    input.frame=UptPrimaryLoadFrame(triangle,float2(hit.barycentricX,hit.barycentricY),rayDirection);
    input.shading.materialId=triangle.fact.stableMaterialId;input.shading.materialIndex=triangle.fact.materialIndex;
    input.shading.triangleClassAndFlags=triangle.fact.triangleClassAndFlags;
    input.shading.surfaceClass=triangle.fact.triangleClassAndFlags&kUptTriangleSurfaceClassMask;
    input.shading.translucentSubtype=input.shading.surfaceClass==3u
        ? (triangle.fact.triangleClassAndFlags>>24u)&15u : 0u;
    input.shading.texCoord=input.frame.texCoord;input.shading.vertexColor=input.frame.vertexColor;input.shading.vertexColorAdd=input.frame.vertexColorAdd;
    input.hitT=hit.hitT;input.instanceId=triangle.instance.legacyCustomInstanceId;input.primitiveIndex=triangle.legacyPrimitive;
    response=UptPrimaryLoadResponse(input.shading.materialIndex,uint(max(gUptPrimary.DecalInfo2.y,0.0)));
    if ((response.flags & kUptMaterialAdditiveArtwork) != 0u && gUptPrimary.ToyPathInfo.z > 0.0f)
    {
        input.shading.suppressArtworkDiffuse = (response.classification1 & kUptArtworkConstantPower) != 0u;
#if UPT_COMPILED_MERGED_RIGID
        if ((response.classification1 & kUptArtworkBoundPower) != 0u) {
            const uint material = input.shading.materialIndex;
            const uint address = UptLayeredStaticInstance(input.instanceId)
                ? UptAreaLayeredStage(material) : UptRigidLayeredStage(triangle.instance, material);
            input.shading.suppressArtworkDiffuse = UptArtworkStagePowered(address, material);
        }
#endif
    }
    if ((triangle.instance.instanceKind == 2u || triangle.instance.instanceKind == 3u) &&
        (response.flags & kUptMaterialRigidEmitterTint) != 0u)
        response.emissiveColor.xyz = UptSceneRigidEmitterTint(triangle.instance);
#if UPT_COMPILED_MERGED_RIGID
    if ((response.flags & kUptMaterialSkinnedDissolve) != 0u) {
        UptDissolve burn;
        if (UptSkinnedDissolveState(triangle.instance, input.shading.materialIndex, burn)) {
            // Active burn coverage replaces any cutout used by the living skin.
            response.flags &= ~1u;
            const float4 texel = UptPrimaryDissolveTexel(MaterialControls(), burn.image,
                UptDissolveUv(input.shading.texCoord, burn));
            if (texel.a >= 0.0f && UptSkinnedDissolvePart(texel.a, burn.cutoffs) == 2u) {
                response.flags |= kUptMaterialUnitAlphaLightBody;
                response.emissiveColor.rgb = UptUnlitPictureLinear(texel.rgb);
                // The material's geometry and motion remain the same, but an
                // unlit band cannot reuse the lit receiver's history.
                input.shading.materialId ^= 0x408dd559u;
            }
        }
    }
    if ((response.flags & kUptMaterialLayeredEmitter) != 0u) {
        uint address = UptLayeredStaticInstance(triangle.instance.legacyCustomInstanceId)
            ? UptAreaLayeredStage(input.shading.materialIndex)
            : UptRigidLayeredStage(triangle.instance, input.shading.materialIndex);
        UptSceneDynamicStage row;
        float3 combined = float3(0.0f);
        if (UptLoadLayeredStage(address, input.shading.materialIndex, row)) {
            if ((response.flags & kUptMaterialRigidInteractionSwitch) != 0u) {
                const uint activeResponse = UptLayeredInteractionResponse(row, input.shading.materialIndex);
                if (activeResponse != input.shading.materialIndex)
                    response = gUptSceneResponses[activeResponse];
            }
            [unroll]
            for (uint layer = 0u; layer < 3u; ++layer) {
                uint textureIndex = UptLayeredTexture(row, layer);
                float3 color = UptLayeredColor(row, layer);
                if (textureIndex >= uint(gUptPrimary.TextureInfo.x) || !any(color > 0.0f)) continue;
                uint width, height;
                gUptPrimaryTextures[NonUniformResourceIndex(textureIndex)].GetDimensions(width, height);
                const float3 texel = UptPrimarySampleTexture(textureIndex, width, height,
                    input.shading.texCoord, float4(0.0f), gUptPrimary.TextureInfo).rgb;
                combined += (response.flags & kUptMaterialNativeAdditiveSrgb) != 0u
                    ? UptNativeAdditiveRadiance(texel, color, gUptPrimary.ProducerReservedTail[0].z)
                    : color * saturate(texel);
            }
        }
        response.emissiveColor.xyz = combined;
        response.emissiveTextureIndex = kUptSceneAbsent;
    }
    // Skinned burn bands share the unlit endpoint, but already carry
    // their texel colour. A rigid lookup clears its out parameter on failure.
    if ((response.flags & (kUptMaterialUnitAlphaLightBody | kUptMaterialSkinnedDissolve)) == kUptMaterialUnitAlphaLightBody) {
        UptRigidSurfaceColor(triangle.instance, input.shading.materialIndex, response.emissiveColor);
    }
    if ((response.flags & (kUptMaterialRigidConditionalEmitter | kUptMaterialLayeredEmitter))
        == kUptMaterialRigidConditionalEmitter) {
        float3 rgb;
        UptRigidConditionalRgb(triangle.instance, input.shading.materialIndex, rgb);
        response.emissiveColor.xyz = rgb;
    }
#endif
    // The two-section world skin has one authored two-sided alpha surface.
    // Preserve its UV derivatives and turn its base normal toward the hit
    // side before sampling the normal map, as in the secondary decoder.
    if(triangle.instance.instanceKind==3u && triangle.instance.geometryCount==2u &&
        (response.flags&1u)!=0u) {
        float3 oriented=input.frame.geometricNormal;
        if(dot(oriented,rayDirection)>0.0)oriented=-oriented;
        if(dot(input.frame.normal,oriented)<0.0)input.frame.normal=-input.frame.normal;
    }
    return true;
}
bool IsGui(UptPrimarySurfaceInput input){return input.shading.surfaceClass==3u&&input.shading.translucentSubtype==5u;}
// Explicit §6.6 correction: remain a valid, opaque, texture-free magenta hit.
// No source identity/history is fabricated; impossible identities reject reuse.
[shader("raygeneration")]
void UptPrimaryRayGen()
{
    uint2 pixel=DispatchRaysIndex().xy+TileOffset();
    uint2 dimensions=uint2(uint(max(gUptPrimary.DispatchTileInfo.z,0.0)),uint(max(gUptPrimary.DispatchTileInfo.w,0.0)));
    if(dimensions.x==0u||dimensions.y==0u)dimensions=DispatchRaysDimensions().xy;
    if(any(pixel>=dimensions))return;
    float2 jitter=gUptPrimary.RayReconstructionInfo.z>=0.5?gUptPrimary.RayReconstructionInfo.xy:float2(0);
    float2 uv=(float2(pixel)+0.5-jitter)/float2(max(dimensions,uint2(1)));float2 ndc=uv*2.0-1.0;
    RayDesc ray;ray.Origin=gUptPrimary.CameraOriginAndTMax.xyz;
    ray.Direction=normalize(gUptPrimary.CameraForwardAndTanX.xyz+
        gUptPrimary.CameraLeftAndTanY.xyz*(-ndc.x*gUptPrimary.CameraForwardAndTanX.w)+
        gUptPrimary.CameraUpAndDebugMode.xyz*(-ndc.y*gUptPrimary.CameraLeftAndTanY.w));
    ray.TMin=0.1;ray.TMax=gUptPrimary.CameraOriginAndTMax.w;
    bool collectSignage=gUptPrimary.DecalInfo2.z>=0.5;
    UptPrimaryLeanPayload payload=UptPrimaryInitLeanPayload(collectSignage?4u:3u);
    bool viewmodel = false;
#if defined(UPT_COMPILED_VIEWMODEL)
    const float viewmodelNear=gUptPrimary.ProducerReservedTail[0].x;
    // Bit 6 is the viewer's world pose, visible only to terminal optical rays.
    TraceRay(gUptPrimaryScene,RAY_FLAG_NONE,0x3f,0,0,0,ray,payload);
    if(viewmodelNear>0.0) {
        const float forward=dot(ray.Direction,gUptPrimary.CameraForwardAndTanX.xyz);
        RayDesc viewRay=ray;
        viewRay.TMin=max(ray.TMin,viewmodelNear/forward);
        if(forward>0.0 && viewRay.TMin<viewRay.TMax) {
            UptPrimaryLeanPayload viewHit=UptPrimaryInitLeanPayload(3u);
            TraceRay(gUptPrimaryScene,RAY_FLAG_NONE,0x80,0,0,0,viewRay,viewHit);
            if((viewHit.trace.hit.flags&1u)!=0u) {
                // Doom's infinite-far projection [0,1] followed by ApplyDepthHack.
                // Compare depth only. Shading and motion retain the physical hit.
                const float weaponDepth=0.25*(0.999-viewmodelNear/(forward*viewHit.trace.hit.hitT));
                const float worldDepth=(payload.trace.hit.flags&1u)!=0u
                    ? 0.999-viewmodelNear/(forward*payload.trace.hit.hitT) : 1.0;
                if(weaponDepth<worldDepth) { payload=viewHit; viewmodel=true; }
            }
        }
    }
#else
    TraceRay(gUptPrimaryScene,RAY_FLAG_NONE,0xbf,0,0,0,ray,payload);
#endif
    const uint decalTextureCount=uint(gUptPrimary.TextureInfo.x);
    bool liquidFront=false, skinFront=false;
    UptPrimarySurface surface=(UptPrimarySurface)0;UptSceneTriangleAddress triangle;UptPrimarySurfaceInput input;UptSceneResponse response;
    bool resolved=ResolveInput(payload.trace.hit,ray.Direction,triangle,input,response);
    uint motionStatus=7u;float3 previous=float3(0);bool motionValid=false;
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
    const uint witnessBank=uint(gUptPrimary.ProducerReservedTail[0].y);
    const bool observe=witnessBank!=0u && all(pixel==uint2(dimensions.x*3u/8u,dimensions.y/3u));
    uint witnessWord=0u;
#endif
    uint2 weaponOwner=0u;
    if(resolved&&!IsGui(input)) {
        UptPrimarySurfaceInput filterInput=input;UptSceneResponse filterResponse=response;bool filterApplied=false;
        if((response.flags&16u)!=0u) {
            UptPrimaryLeanPayload receiver=UptPrimaryInitLeanPayload(2u);
            receiver.signageMaterialIndex=payload.signageMaterialIndex;receiver.signagePackedUv=payload.signagePackedUv;receiver.signageHitT=payload.signageHitT;
            receiver.trace.debugFlags=payload.trace.debugFlags;receiver.trace.ignoreInstanceId=input.instanceId;
            receiver.trace.ignorePrimitiveIndex=input.primitiveIndex;receiver.trace.ignoreMaterialId=input.shading.materialId;
            RayDesc retrace=ray;retrace.TMin=max(ray.TMin,max(payload.trace.hit.hitT-0.05,0.001));
            TraceRay(gUptPrimaryScene,RAY_FLAG_NONE,0x3f,0,0,0,retrace,receiver);
            UptSceneTriangleAddress receiverTriangle;UptPrimarySurfaceInput receiverInput;UptSceneResponse receiverResponse;
            bool receiverResolved=ResolveInput(receiver.trace.hit,ray.Direction,receiverTriangle,receiverInput,receiverResponse);
            if(receiverResolved&&!IsGui(receiverInput)) {
                payload=receiver;triangle=receiverTriangle;input=receiverInput;response=receiverResponse;filterApplied=true;
            } else if((receiver.trace.hit.flags&5u)==5u) {payload=receiver;resolved=false;}
        }
        if(resolved) {
            float3 sky=float3(0);
            const bool skyResponse=(response.flags&0x40000u)!=0u;
            const bool skyFacing=dot(input.frame.geometricNormal,ray.Direction)>0.0;
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
            uint skyStatus=7u,recipe=0u,face=7u;
            float3 sampled=float3(0);
            if(skyResponse&&(skyFacing||observe)) {
#else
            if(skyResponse&&skyFacing) {
#endif
                float3 evaluated;
                float3 skyDirection=ray.Direction;
                uint skyTransform=triangle.instance.instanceKind==3u?3u:
                    (input.shading.surfaceClass==0u?0u:2u);
                if(triangle.instance.instanceKind==2u) {
                    UptSceneTransform transform=gUptSceneCurrentTransforms[triangle.instance.currentTransformIndex];
                    skyDirection=transform.row0.xyz*ray.Direction.x+transform.row1.xyz*ray.Direction.y+transform.row2.xyz*ray.Direction.z;
                    skyTransform=1u;
                }
                uint status=UptSkyEvaluate(input.shading.materialIndex,skyDirection,skyTransform,input.frame.vertexColor,
                    gUptPrimary.SafetyInfo.y,gUptPrimaryMaterialSampler,evaluated
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
                    ,recipe,sampled,face
#endif
                    );
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
                skyStatus=status;
                if(skyFacing)
#endif
                {
                    if(status==2u){sky=evaluated;response.emissiveColor=float4(1);}
                    else sky=SkyRadiance(ray.Direction);
                }
            }
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
            if(observe) {
                if(witnessBank==1u) {
                    const uint3 encoded=uint3(round(saturate(sampled)*511.0));
                    witnessWord=0x80000000u | (face<<27u) | (encoded.b<<18u) | (encoded.g<<9u) | encoded.r;
                } else {
                    const bool hardwareFront=(payload.trace.hit.flags&kUptPrimaryHitFrontFace)!=0u;
                    witnessWord=0x80080000u | recipe | min(input.primitiveIndex,65535u) |
                        (skyStatus<<16u) | (hardwareFront?1u<<20u:0u) |
                        (skyFacing?1u<<21u:0u) | (skyResponse?1u<<22u:0u);
                }
            }
#endif
            surface=UptPrimaryBuildSurface(MaterialControls(),response,input,ray.Origin,ray.Direction,sky);
#ifdef UPT_COMPILED_DECALS
            if (gUptPrimary.ProducerReservedTail[1].x>0.5) {
                liquidFront=!viewmodel && !filterApplied &&
                    dot(input.frame.geometricNormal,ray.Direction)>0.0 &&
                    (surface.material.flags&(1u|0x40000u))==0u;
            }
#endif
            skinFront=triangle.instance.instanceKind==3u && !filterApplied &&
                dot(input.frame.geometricNormal,ray.Direction)>0.0 &&
                dot(input.frame.normal,ray.Direction)<0.0;
            if(filterApplied)UptPrimaryApplyFilter(surface,MaterialControls(),filterResponse,filterInput.shading);
            if(collectSignage&&payload.signageMaterialIndex!=0xffffffffu) {
                UptSceneResponse signage=UptPrimaryLoadResponse(payload.signageMaterialIndex,uint(max(gUptPrimary.DecalInfo2.y,0.0)));
                UptPrimaryApplySignage(surface,MaterialControls(),signage,UptPrimaryUnpackUv(payload.signagePackedUv),payload.signageHitT,ray.Direction,gUptPrimary.DecalInfo.yz);
            }
            if (viewmodel && triangle.instance.instanceKind==3u && !filterApplied)
                weaponOwner=uint2(triangle.instance.stableInstanceIdLo,triangle.instance.stableInstanceIdHi);
            motionValid=UptPrimaryObjectMotion(triangle,surface.worldPos,previous,motionStatus);
#if UPT_PRIMARY_NORMAL_DIAGNOSTIC == 4 || UPT_PRIMARY_NORMAL_DIAGNOSTIC == 5
            float3 diagnosticN0=UptSceneNormal(triangle,0u).xyz,diagnosticN1=UptSceneNormal(triangle,1u).xyz,diagnosticN2=UptSceneNormal(triangle,2u).xyz;
            float2 diagnosticHitBary=float2(payload.trace.hit.barycentricX,payload.trace.hit.barycentricY);
            surface.material.roughness=diagnosticHitBary.x;surface.material.opacity=diagnosticHitBary.y;
#if UPT_PRIMARY_NORMAL_DIAGNOSTIC == 4
            surface.material.diffuseAlbedo=diagnosticN0;surface.material.specularF0=diagnosticN1;surface.material.emissiveRadiance=diagnosticN2;
#else
            float3 diagnosticBary=float3(1.0-diagnosticHitBary.x-diagnosticHitBary.y,diagnosticHitBary.x,diagnosticHitBary.y);
            float3 diagnosticPre=diagnosticN0*diagnosticBary.x+diagnosticN1*diagnosticBary.y+diagnosticN2*diagnosticBary.z;
            float diagnosticLength=dot(diagnosticPre,diagnosticPre);
            float3 diagnosticNormalized=UptPrimarySafeNormalize(diagnosticPre,input.frame.geometricNormal);
            surface.material.diffuseAlbedo=diagnosticPre;surface.material.specularF0=float3(diagnosticLength,rsqrt(diagnosticLength),diagnosticNormalized.x);surface.material.emissiveRadiance=float3(diagnosticNormalized.yz,diagnosticBary.x);
#endif
#endif
        }
    }
    if((payload.trace.hit.flags&5u)==5u) {surface=UptPrimaryInvalidMetadataSurface(payload.trace.hit.hitT,ray.Origin,ray.Direction);motionValid=false;motionStatus=24u;}
    if((uint(gUptPrimary.SafetyInfo.x)&0x40u)==0u)
        UptPrimaryPublish(pixel,surface,gUptPrimary.PrevCameraOriginAndValid.w>=0.5,motionValid,previous,motionStatus
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
            ,witnessWord
#endif
            ,gUptPrimary.RayReconstructionInfo.z>=0.5,viewmodel,weaponOwner,decalTextureCount,liquidFront,skinFront
            );
}
[shader("anyhit")]
void UptPrimaryAnyHit(inout UptPrimaryLeanPayload payload,BuiltInTriangleIntersectionAttributes attributes)
{
    if(UptPrimaryIgnoreLeanCandidate(payload,TraceControls(),InstanceIndex(),GeometryIndex(),PrimitiveIndex(),RayTCurrent(),
          attributes.barycentrics,WorldRayDirection(),HitKind()==HIT_KIND_TRIANGLE_FRONT_FACE))IgnoreHit();
}
[shader("closesthit")]
void UptPrimaryClosestHit(inout UptPrimaryLeanPayload payload,BuiltInTriangleIntersectionAttributes attributes)
{
    payload.trace.hit=UptPrimaryCommittedFacts(InstanceIndex(),GeometryIndex(),PrimitiveIndex(),RayTCurrent(),attributes.barycentrics,HitKind()==HIT_KIND_TRIANGLE_FRONT_FACE);
}
[shader("miss")]
void UptPrimaryMiss(inout UptPrimaryLeanPayload payload){payload.trace.hit.flags=0u;}
