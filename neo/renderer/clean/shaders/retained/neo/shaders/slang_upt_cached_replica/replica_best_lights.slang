// A reader specialization of the existing native 3x3 best-light owner.
// No added per-pixel sidecar or light/material reevaluation: rank the already
// computed temporal record and resolve only the winning block identity.
import replica_types;
import upt04_light_contract;
#ifndef RCP_RECEIVER_V1
#define RCP_RECEIVER_V1 0
#endif
#if RCP_RECEIVER_V1
// Private analytic-only score. Current receiver attributes are already shaded
// by P0; reuse the exact material conversion/evaluation without new textures.
import upt_receiver_images;
import upt_receiver_contract;
import upt04_primary_surface_live_contract;
import upt04_material_contract;
import upt04_material_primary_live;
import upt04_local_light_proposal;
#define UPT_ADAPTER_PUBLIC public
#define UPT_LEGACY_RECORD Upt04PrimarySurfaceRecord
#include "../slang_upt_primary/upt_receiver_legacy_adapter.hlsli"
#endif


[[vk::binding(0, 0)]] StructuredBuffer<RcpPackedRecord> gRcpBestSource;
[[vk::binding(1, 0)]] [[vk::image_format("rgba32ui")]] RWTexture2D<uint4> gRcpBestOutput;
[[vk::binding(2, 0)]] StructuredBuffer<Upt04UnifiedLightRecord> gRcpBestCurrentLights;
[[vk::binding(3, 0)]] Texture2D<float4> gRcpBestDirect;
#ifdef RCP_BEST_PAIR
[[vk::binding(4, 0)]] [[vk::image_format("rg32ui")]] RWTexture2D<uint2> gRcpSecondBestOutput;
#endif
struct RcpBestControl
{
    uint width, height, currentLightCount, minimumLightIndex;
};
[[vk::push_constant]] ConstantBuffer<RcpBestControl> gRcpBestControl;


#if RCP_RECEIVER_V1
float RcpAnalyticHintOwnScore(uint2 pixel, Upt04UnifiedLightRecord light)
{
#if UPT_REDUCED_BUFFERS
    Upt04PrimarySurfaceRecord primary=UptReceiverLegacy(UptReceiverLoadProduction(pixel,false));
#else
    Upt04PrimarySurfaceRecord primary=UptReceiverLegacy(UptReceiverLoadComplete(pixel,false));
#endif
    if(!Upt04PrimarySurfaceRecordValid(primary)) return 0.0f;
    // A fixed cone midpoint probe defines a ranking proxy for this identity's
    // own integrated reflected light. It contains no discrete-selection/RIS
    // normalization, other-light mass, BSDF-hit estimate or reused GI.
    // It adds no visibility query and is NOT the sampler or its PDF contract.
    Upt04LocalLightSample sample=Upt04SampleAnalyticSphere(light,
        primary.worldPositionAndViewDepth.xyz,float2(0.5f));
    if(sample.status!=kUpt04SampleValidPositive || !(sample.solidAnglePdf>0.0f)) return 0.0f;
    Upt04MaterialEvaluation material=Upt04EvaluatePrimaryDirectProbe(primary,
        sample.direction,sample.radiance);
    if(material.valid==0u) return 0.0f;
    float score=RcpLuminance(material.weightedContribution/sample.solidAnglePdf);
    return isfinite(score)?max(score,0.0f):0.0f;
}
#endif

[numthreads(8, 8, 1)]
void RcpPublishBestLights(uint3 thread : SV_DispatchThreadID)
{
    uint2 origin = thread.xy * 3u;
    if (origin.x >= gRcpBestControl.width || origin.y >= gRcpBestControl.height) return;
    uint bestId = 0xffffffffu;
    float bestScore = 0.0f;
#ifdef RCP_BEST_PAIR
    uint secondId = 0xffffffffu;
    float secondScore = 0.0f;
#endif
    bool nativeDirect = (gRcpBestControl.minimumLightIndex & 0x80000000u) != 0u;
    uint minimumLightIndex = gRcpBestControl.minimumLightIndex & 0x7fffffffu;
    [unroll]
    for (uint y = 0u; y < 3u; ++y)
    [unroll]
    for (uint x = 0u; x < 3u; ++x)
    {
        uint2 pixel = origin + uint2(x, y);
        if (pixel.x >= gRcpBestControl.width || pixel.y >= gRcpBestControl.height) continue;
        if (nativeDirect)
        {
            float4 direct = gRcpBestDirect.Load(int3(pixel, 0));
            uint id = RcpDecodeBestHint(direct.w);
            if(id < minimumLightIndex || id >= gRcpBestControl.currentLightCount) continue;
            // The own-light proxy requires the prepared primary receiver.
            // Legacy receiver routes retain the original Direct-hint score.
#if RCP_RECEIVER_V1
            Upt04UnifiedLightRecord hinted=gRcpBestCurrentLights[id];
            float score=hinted.type==kUpt04LightDoomAnalytic
                ?RcpAnalyticHintOwnScore(pixel,hinted):RcpLuminance(direct.xyz);
#else
            float score=RcpLuminance(direct.xyz);
#endif
#ifdef RCP_BEST_PAIR
            // Maintain the original primary winner block without extra loop
            // continues. Rank the second identity before the unchanged update.
            if(isfinite(score) && score>0.0f && id!=bestId) {
                if(score>bestScore) {secondId=bestId;secondScore=bestScore;}
                else if(id==secondId)secondScore=max(secondScore,score);
                else if(score>secondScore) {secondId=id;secondScore=score;}
            }
#endif
            if(!isfinite(score) || score<=bestScore) continue;
            bestId = id;
            bestScore = score;
            continue;
        }
        RcpPackedRecord candidate = gRcpBestSource[pixel.y * gRcpBestControl.width + pixel.x];
        // Two total vertices means one scattering vertex and its emitter.
        // Both one-bounce NEE and BSDF emitter events supply a native identity.
        if ((candidate.a.y & 15u) != 2u || candidate.c.z >= gRcpBestControl.currentLightCount
            || candidate.c.z < minimumLightIndex) continue;
        float weight = asfloat(candidate.a.z), target = asfloat(candidate.a.w);
        float score = weight * target;
        if (!(weight > 0.0f && target > 0.0f) || !isfinite(score) || score <= bestScore) continue;
        bestId = candidate.c.z;
        bestScore = score;
    }
    uint4 best = uint4(0u);
    if (bestId != 0xffffffffu)
    {
        Upt04UnifiedLightRecord light = gRcpBestCurrentLights[bestId];
        uint eventKind = light.type == kUpt04LightEmissiveTriangle ? 2u : 1u;
        if (light.type == kUpt04LightEmissiveTriangle || light.type == kUpt04LightDoomAnalytic)
            best = uint4(bestId + 1u, Upt04StableLightIdentityFingerprint(light), eventKind, 0u);
    }
    gRcpBestOutput[thread.xy] = best;
#ifdef RCP_BEST_PAIR
    uint2 second=uint2(0u);
#ifndef RCP_BEST_PAIR_EMPTY_TEST
    if(nativeDirect && secondId!=0xffffffffu && secondId!=bestId) {
        Upt04UnifiedLightRecord light=gRcpBestCurrentLights[secondId];
        if(light.type==kUpt04LightDoomAnalytic)
            second=uint2(secondId+1u,Upt04StableLightIdentityFingerprint(light));
    }
#endif
    gRcpSecondBestOutput[thread.xy]=second;
#endif
}
