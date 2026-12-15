import replica_types;
import replica_buffers;
import replica_scene;
import replica_path;
import replica_light;
import upt04_primary_surface_live_contract;
import upt_scene_contract;
import upt04_light_contract;
import upt04_initial_bindings;
import upt04_initial_control;
#if RCP_BASIC_TEMPORAL
import replica_material;
#endif
#include "replica_basic_temporal.hlsli"

bool RcpAdmitHistory(inout RcpReservoir history)
{
#if RCP_LIGHT_WORK_PROBE
    if(!(history.c>0) || history.age>=RcpMaxAge() || !RcpPathWithinContinuationLimit(history)) {RcpLWCount(19u);return false;}
#else
    if(!(history.c>0) || history.age>=RcpMaxAge() || !RcpPathWithinContinuationLimit(history)) return false;
#endif
#if RCP_LIGHT_TEMPORAL
    if(RcpLightCachePath(history)) {
#if RCP_LIGHT_WORK_PROBE
        if(!RcpLightCacheValid(history))return false;
        if(history.age>=4u) {RcpLWCount(21u);return false;}
#else
        if(!RcpLightCacheValid(history) || history.age>=4u)return false;
#endif
        ++history.age;
        return true; // Explicitly retain suffix lighting; root visibility remains live.
    }
#endif
#if RCP_CACHED_SKY
    if(RcpCachedSkyPath(history))
    {
        RcpSkyPerfAt(2u,0u);
        RcpCachedSkyValidityProbeCount(3u);
        if(!RcpCachedSkyRadianceValid(history) || history.age>=4u)
        {
            RcpSkyPerfAt(2u,1u);
            RcpCachedSkyProbeCount(3u);
            RcpCachedSkyValidityProbeCount(!RcpCachedSkyEnabled()
                || history.rcPrim!=RcpCachedSkyEpoch()?0u:1u);
            return false;
        }
        if(!RcpRevalidateSkyHistory(history))return false;
        RcpSkyPerfAt(4u,0u);
        if(!RcpCachedSkyValid(history))RcpSkyPerfAt(4u,3u);
        RcpCachedSkyValidityProbeCount(2u);
    }
#endif
    // Reject stale sky tags even when their selected contribution is zero:
    // their confidence still participates in normalization. Ordinary zero
    // proposals retain the existing semantics and need no light/anchor reads.
    if(!(history.W>0 && history.pHat>0)) return true;
    if(!RcpRemapHistoryLight(history,asfloat(gRcpNative.policy.w))) return false;
    if(!RcpCachedSkyPath(history) && RcpConnection(history)<RcpDepth(history) && (gRcpSettings.options&8u)!=0
        && !RcpAnchorValid(history.ref)) return false;
    ++history.age;
    return true;
}

// Approved fast-only feedback policy. Native light ownership supplies the
// classification; this is not an additional light sampler or history page.
bool RcpStableTerminal(RcpReservoir path)
{
    if(RcpNativeEmissionPath(path)) return true;
    // Pure NEE replay resamples the current proposal; its stored emitter ID
    // does not certify the emitter reached by this shift after a light change.
    if(RcpConnection(path)>RcpDepth(path) && RcpTechnique(path)==RcpTechniqueNee)
        return false;
    if(path.rcLightId>=gUpt04Control.currentLightCount) return false;
    Upt04UnifiedLightRecord light=Upt04LoadCurrentLightRecord(path.rcLightId);
    // Analytic stability bits are not assigned to mesh emitters. Their native
    // publication metadata certifies unchanged geometry and emission mapping;
    // RcpAdmitHistory has already checked identity and current light support.
    if(light.type==kUpt04LightEmissiveTriangle) return (light.padding0&7u)==1u;
    return (light.flags&kUpt04LightStableCacheable)!=0
        && (light.flags&kUpt04LightUnstableDynamic)==0 && (light.padding0&4u)!=0;
}

RcpReservoir RcpTemporalPairFeedback(RcpReservoir canonical,RcpReservoir history,
    RcpSurface destination,RcpSurface source,float cap,float random,
    bool transientEnergy,bool allowBackgroundFeedback)
{
    if(transientEnergy && !allowBackgroundFeedback) return (RcpReservoir)0;
    float currentConfidence=max(1.0f,canonical.c);
    float historyConfidence=min(history.c,cap);
#if RCP_LIGHT_TEMPORAL
    if(RcpLightTemporalEnabled())historyConfidence=min(historyConfidence,4.0f);
#endif
    RcpShift forward=(RcpShift)0;
#if RCP_REUSE_WORK_PROBE
    RcpReuseSetStream(0u);
#endif
#if RCP_LIGHT_WORK_PROBE
    RcpLWStream(2u);
#endif
    if(history.W>0 && history.pHat>0) forward=RcpShiftPath(history,destination,false);
#if RCP_CACHED_SKY_PROBE
    if((gRcpSettings.frame&7u)==4u)
        RcpCachedSkyCycleProbeAccumulate(RcpCachedSkyCycleProbe(history,forward,source,true));
#endif
    float shiftedTarget=RcpLuminance(forward.F);
    if(transientEnergy && allowBackgroundFeedback
        && forward.defined && forward.J>0 && isfinite(forward.J)
        && shiftedTarget>0 && RcpFinite(forward.F) && history.W>0
        && RcpStableTerminal(history))
    {
        history.F=forward.F; history.pHat=shiftedTarget;
        history.rcJacobianBase=forward.newJacobianBase;
        history.W*=forward.J;
        history.c=historyConfidence;
        // Present the fresh flash without repeatedly suppressing it with the
        // retained background's confidence. No inverse shift is needed here.
        if(isfinite(history.W) && history.W>0) return history;
    }
    if(transientEnergy) return (RcpReservoir)0;
    float historyMass=0;
    if(forward.defined && shiftedTarget>0 && history.W>0)
    {
        float coverage=historyConfidence*history.pHat
            /(currentConfidence*shiftedTarget*forward.J+historyConfidence*history.pHat);
        historyMass=coverage*shiftedTarget*history.W*forward.J;
    }
    float inverseTarget=0;
    if(canonical.pHat>0)
    {
#if RCP_REUSE_WORK_PROBE
        RcpReuseSetStream(1u);
#endif
#if RCP_LIGHT_WORK_PROBE
        RcpLWStream(3u);
#endif
        RcpShift inverse=RcpShiftPath(canonical,source,true);
        if(inverse.defined) inverseTarget=RcpLuminance(inverse.F)*inverse.J;
    }
    float canonicalMass=canonical.pHat>0?currentConfidence*canonical.pHat
        /(currentConfidence*canonical.pHat+historyConfidence*inverseTarget)
        *canonical.pHat*canonical.W:0;
    float sum=canonicalMass+historyMass;
    if(sum>0 && isfinite(sum))
    {
        if(random*sum<historyMass)
        {
            canonical=history;
            canonical.F=forward.F; canonical.pHat=shiftedTarget;
            canonical.rcJacobianBase=forward.newJacobianBase;
        }
        canonical.W=sum/canonical.pHat;
    }
    else { canonical.W=0; canonical.F=0; canonical.pHat=0; }
    canonical.c=min(255.0f,currentConfidence+historyConfidence);
    return canonical;
}

public RcpReservoir RcpTemporalPair(RcpReservoir canonical,RcpReservoir history,
    RcpSurface destination,RcpSurface source,float cap,float random)
{
    return RcpTemporalPairFeedback(canonical,history,destination,source,cap,random,
        false,false);
}

[shader("raygeneration")]
void RcpTemporalRayGen()
{
    uint2 pixel=DispatchRaysIndex().xy;
    uint2 size=RcpDimensions();
    if(any(pixel>=size)) return;
    RcpCachedSkyProbeReset();
    RcpSkyPerfBegin(1u);
#if RCP_REUSE_WORK_PROBE
    RcpReuseBegin(RcpSkyActivitySnapshot(),0u);
#endif
    RcpFreshSkyProbeReset();
    uint index=pixel.y*size.x+pixel.x;
#if RCP_BASIC_TEMPORAL
    if(RcpBasicTemporalEnabled()) {RcpBasicTemporalRayGen(pixel,size,index);return;}
#endif
#if RCP_LIGHT_WORK_PROBE
    RcpLWBegin(1u,index);RcpLWCount(0u);
    RcpLWCount(gRcpSettings.history!=0?3u:20u);
#endif
    RcpWorkBegin(index+size.x*size.y);
    Upt04PrimarySurfaceRecord currentNative=RcpNativePrimary(pixel,false);
    RcpReservoir current=RcpUnpack(gRcpFresh[index]);
    current.F=gRcpCanonical[index].xyz;
#if RCP_LIGHT_WORK_PROBE
    if(current.W>0 && current.pHat>0)RcpLWCount(1u);
    if(RcpLightCachePath(current))RcpLWCount(2u);
#endif
#if RCP_REUSE_WORK_PROBE
    if(current.W>0 && current.pHat>0)RcpReuseInput(0u);
#endif
    bool transientEnergy=(gRcpSettings.options&1024u)!=0
        && gRcpSettings.spatialSamples==0 && (asuint(gRcpCanonical[index].w)&0x80000000u)!=0u;
    // Preserve only displayed RGB across the pair, not another full reservoir.
    float3 freshRadiance=transientEnergy?current.F*current.W:float3(0);
    float effectiveCap=RcpHistoryCap();
    bool ordinaryHistory=false;
    bool evaluatedPair=false;
#if RCP_SKY_CENSUS
    bool staleSkyAdmitted=false;
#endif
    bool refresh=(gRcpSettings.options&16u)!=0
        && (RcpHash(index^RcpHash(gRcpSettings.frame)^0xf5631u)&31u)==0;
    // Opt-in native performance policy, separate from reference comparison.
    // Previous points on a moving object can lie inside its current geometry,
    // making inverse visibility zero while positive history still adds mass.
    // The existing prepared record supplies this check without a service read.
    bool freshMoving=false;
    if((gRcpSettings.options&256u)!=0 && Upt04PrimarySurfaceRequiresObjectMotion(currentNative))
    {
        float3 displacement=currentNative.worldPositionAndViewDepth.xyz
            - currentNative.previousPositionOrMotion.xyz;
        freshMoving=!Upt04PrimarySurfaceHasValidObjectMotion(currentNative)
            || dot(displacement,displacement)>1.0e-8f;
    }

    if(gRcpSettings.history!=0 && (gRcpSettings.options&1u)!=0
        && Upt04PrimarySurfaceRecordValid(currentNative) && !refresh && !freshMoving
        && (currentNative.materialAndSurface.z & kUptMaterialAnimatedUv) == 0u)
    {
        int2 center; float expectedDepth;
        bool projectionValid=RcpHistoryProjection(currentNative,center,expectedDepth);
        const int2 offsets[8]={int2(-1,-1),int2(1,1),int2(-1,1),int2(1,-1),
            int2(0,-1),int2(0,1),int2(-1,0),int2(1,0)};
        uint start=RcpHash(index^RcpHash(gRcpSettings.frame))&7u;
        bool dualEnabled=(gRcpSettings.options&128u)!=0;
        uint attempts=dualEnabled?7u:6u;
        for(uint attempt=0;attempt<attempts;++attempt)
        {
            bool dual=dualEnabled && attempt==5;
            bool fallback=attempt==attempts-1;
            if(!projectionValid && !fallback) continue;
            int2 donorPixel=center+(attempt==0?int2(0,0):offsets[(start+attempt-1)&7u]);
            if(dual)
            {
                if(!RcpInside(center)) continue;
                uint forward=gRcpForward[center.y*size.x+center.x];
                if(forward==~0u) continue;
                donorPixel=center+int2(pixel)-int2(forward%size.x,forward/size.x);
                if(all(donorPixel==center)) continue;
            }
            if(fallback) donorPixel=RcpPermuteFallback(int2(pixel),RcpHash(gRcpSettings.frame^0x8a511e9bu));
            if(!RcpInside(donorPixel)) continue;
            Upt04PrimarySurfaceRecord previousNative=RcpNativePrimary(uint2(donorPixel),true);
            if ((previousNative.materialAndSurface.z & kUptMaterialAnimatedUv) != 0u) continue;
            RcpGeometryWork(4u); // donor reached the eligibility check
#if RCP_LIGHT_WORK_PROBE
            RcpLWCount(4u);
            if(fallback)
            {
                if(!Upt04PrimarySurfaceRecordValid(previousNative)) { RcpLWCount(5u);RcpGeometryWork(5u); continue; }
            }
            else if(!RcpNativeEligible(currentNative,previousNative,expectedDepth)) { RcpLWCount(5u);RcpGeometryWork(5u); continue; }
#else
            if(fallback)
            {
                if(!Upt04PrimarySurfaceRecordValid(previousNative)) { RcpGeometryWork(5u); continue; }
            }
            else if(!RcpNativeEligible(currentNative,previousNative,expectedDepth)) { RcpGeometryWork(5u); continue; }
#endif
            uint donorIndex=donorPixel.y*size.x+donorPixel.x;
            RcpReservoir history=RcpUnpack(gRcpHistory[donorIndex]);
#if RCP_SKY_STALE_TEST == 3 || RCP_SKY_STALE_TEST == 4
            // Untimed fault injection only: stale zero-energy proposals still
            // carry confidence and must reject before the zero shortcut.
            if(RcpCachedSkyPath(history) && (RCP_SKY_STALE_TEST!=4 || (gRcpSettings.frame&3u)==2u))
            { history.rcPrim=RcpCachedSkyEpoch()-1u; history.W=0; history.pHat=0; history.F=0; }
#endif
#if RCP_SKY_VISIBILITY_ZERO_DONORS
            // Dedicated fault probe only: preserve radiance/visibility identity
            // while zeroing energy. Admission must still check the suffix.
            if(RcpCachedSkyPath(history)) { history.W=0;history.pHat=0;history.F=0; }
#endif
#if RCP_REUSE_WORK_PROBE
            if(history.W>0 && history.pHat>0)RcpReuseInput(1u);
#endif
#if RCP_LIGHT_WORK_PROBE
            RcpLWCount(6u);
            bool lightDonor=RcpLightCachePath(history);
            RcpLWCount(lightDonor?7u:RcpCachedSkyPath(history)?8u:RcpNativeEmissionPath(history)?9u:10u);
            bool admitted=RcpAdmitHistory(history);
            RcpLWCount(admitted?11u:12u);
            RcpLWCount(lightDonor?(admitted?13u:14u):(admitted?15u:16u));
            if(!admitted) {RcpGeometryWork(6u);break;}
#else
            if(!RcpAdmitHistory(history)) { RcpGeometryWork(6u); break; }
#endif
#if RCP_REUSE_WORK_PROBE
            if(history.W>0 && history.pHat>0)RcpReuseInput(2u);
#endif
#if RCP_SKY_CENSUS
            staleSkyAdmitted=RcpCachedSkyPath(history) && !RcpCachedSkyValid(history);
#endif
            ordinaryHistory=!fallback && !dual;
            if((gRcpSettings.options&32u)!=0)
            {
                float score=float(gRcpDuplication[donorIndex])/288.0f;
                effectiveCap=lerp(RcpHistoryCap(),1.0f,pow(saturate(score),.1f));
            }
            current=RcpTemporalPairFeedback(current,history,
                RcpSurfaceFromPrimary(currentNative,index),
                RcpSurfaceFromPrimary(previousNative,donorIndex),effectiveCap,
                RcpRandom(RcpHash(gRcpSettings.frame),index,7),
                transientEnergy,ordinaryHistory);
            evaluatedPair=true;
#if RCP_LIGHT_WORK_PROBE
            RcpLWStream(1u);RcpLWCount(17u);
#endif
            RcpGeometryWork(7u);
            break;
        }
    }
    // A fresh background winner can still contain flash energy in its RIS
    // weight. Do not feed any such aggregate back when no clean donor survived.
    if(transientEnergy && !evaluatedPair) current=(RcpReservoir)0;
#if RCP_LIGHT_WORK_PROBE
    RcpLWStream(1u);
    if(RcpLightCachePath(current))RcpLWCount(29u);
    if(current.W>0 && current.pHat>0)RcpLWCount(30u);
#endif
    if(!transientEnergy || current.c>0)
        current.header=(current.header&~0x4000u)
            |((ordinaryHistory && current.c>=effectiveCap)?0u:0x4000u);
#if RCP_REDUCED_BUFFERS
    // The only Fresh read above is this invocation's own index; every donor
    // read uses the distinct, immutable previous gRcpHistory bank. No lane can
    // read another lane's work value, so Temporal can overwrite Fresh in place.
    gRcpFresh[index]=RcpPack(current);
#else
    gRcpResult[index]=RcpPack(current);
#endif
    // Keep the canonical RGB paired with the stored reservoir. Presentation
    // below uses the local fresh flash, without a second persistent buffer.
    gRcpCanonical[index]=float4(current.F,abs(gRcpCanonical[index].w));
#if RCP_CACHED_SKY_PROBE
#if RCP_SKY_CENSUS
    float4 validity=RcpCachedSkyValidityProbeCounts();
    gRcpOutput[pixel]=float4(gRcpOutput[pixel].x,validity.x,staleSkyAdmitted?1:0,
        (current.age>0 && current.W>0 && !RcpNativeEmissionPath(current)?1:0)
        +2*(validity.z>0?1:0));
#else
    if((gRcpSettings.frame&7u)==1u) gRcpOutput[pixel]=RcpCachedSkyProbeCounts();
    if((gRcpSettings.frame&7u)==4u) gRcpOutput[pixel]=RcpCachedSkyCycleProbeValues();
    if((gRcpSettings.frame&7u)==6u) gRcpOutput[pixel]=RcpCachedSkyValidityProbeCounts();
#endif
#endif
    if(gRcpSettings.spatialSamples==0)
    {
        float3 radiance=transientEnergy?freshRadiance:current.F*current.W;
        RcpPresent(pixel,RcpFinite(radiance)?max(radiance,float3(0)):float3(0),currentNative);
    }
#if RCP_FRESH_SKY_PROBE
    if((gRcpSettings.frame&7u)==1u)
    {
        float4 counters=RcpFreshSkyProbeValues();
        gRcpOutput[pixel].xyz=float3(counters.xy,counters.z+32.0f*counters.w);
    }
#endif

#if RCP_SKY_VISIBILITY_PROBE && !RCP_REUSE_WORK_PROBE
    if(RcpCachedSkyPath(current)&&current.W>0&&current.pHat>0) {
        RcpSkyPerfAt(4u,2u);
        if(!RcpCachedSkyValid(current))RcpSkyPerfAt(4u,3u);
    }
    if((gRcpSettings.frame&7u)>=2u&&(gRcpSettings.frame&7u)<=4u)gRcpOutput[pixel]=RcpSkyPerfValues();
#endif
#if RCP_REUSE_WORK_PROBE
    if(RcpSkyActivitySnapshot())gRcpOutput[pixel]=RcpReuseValues();
#endif
}
