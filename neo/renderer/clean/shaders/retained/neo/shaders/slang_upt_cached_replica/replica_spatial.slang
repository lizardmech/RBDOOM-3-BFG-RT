import replica_types;
import replica_buffers;
import replica_scene;
import replica_path;
import replica_spatial_common;
import upt04_primary_surface_live_contract;

#if RCP_BASIC_SPATIAL
import replica_material;
import replica_light;
#include "replica_basic_temporal.hlsli"
#include "replica_basic_spatial.hlsli"
#endif

#ifdef RCP_SPATIAL_COMPARE
[[vk::binding(110,0)]] RWStructuredBuffer<float4> gRcpSpatialErrors;
#endif

void RcpSpatialStream(inout RcpReservoir selected,inout float mass,
    inout float3 rgb,RcpReservoir candidate,float3 integrand,
    float jacobianBase,float weight,float random)
{
    if(!(weight>0) || !isfinite(weight)) return;
    float target=RcpLuminance(integrand);
    if(!(target>0)) return;
    rgb+=integrand*(weight/target);
    float nextMass=mass+weight;
    if(random*nextMass<weight)
    {
        selected=candidate;
        selected.F=integrand;
        selected.pHat=target;
        selected.rcJacobianBase=jacobianBase;
    }
    mass=nextMass;
}

[shader("compute")]
[numthreads(8,8,1)]
void RcpSpatialCompute(uint3 thread:SV_DispatchThreadID)
{
#if RCP_BASIC_TEMPORAL
#if RCP_BASIC_SPATIAL
    if(RcpBasicTemporalEnabled() && (gRcpSettings.options&0x02000000u)!=0u) {
        RcpBasicSpatialCompute(thread.xy);return;
    }
#endif
    if(RcpBasicTemporalEnabled())return; // Temporal already presents; surrogate history is not strict Spatial input.
#endif
    uint2 size=RcpDimensions();
    if(any(thread.xy>=size)) return;
    RcpSkyPerfBegin(3u);
    RcpReuseBegin(false,0u);
    RcpFreshSkyProbeReset();
    uint index=thread.y*size.x+thread.x;
    uint pixelCount=size.x*size.y;
    RcpWorkBegin(index+(2u+gRcpSettings.spatialSamples)*pixelCount);
    RcpReservoir center=RcpUnpack(gRcpHistory[index]);
    center.F=gRcpCanonical[index].xyz;
    Upt04PrimarySurfaceRecord centerNative=RcpNativePrimary(thread.xy,false);
    RcpReservoir selected=center;
    float mass=0,centerCoverage=0,confidence=max(1.0f,center.c);
    float3 rgb=0;
#if RCP_SKY_CENSUS >= 2
    uint staleSkyRejected=0;
    bool staleSkyAdmitted=false,validSkyAdmitted=false;
#endif
#ifdef RCP_SPATIAL_COMPARE
    float4 errors=0;
#endif
    uint count=RcpSpatialBudget(center);
    uint seed=RcpHash(index^RcpHash(gRcpSettings.frame)^0x972c318bu);
    if(Upt04PrimarySurfaceRecordValid(centerNative))
    {
        for(uint sample=0;sample<count;++sample)
        {
            bool paired=(gRcpSettings.spatialFlags&2u)!=0
                && sample<gRcpSettings.spatialSamples;
            int2 neighborPixel;
            if(paired) neighborPixel=RcpPairedNeighbor(int2(thread.xy),sample);
            else
            {
                float angle=2.0f*RcpPi*RcpRandom(seed,sample,0);
                float radius=gRcpSettings.spatialRadius*sqrt(RcpRandom(seed,sample,1));
                neighborPixel=int2(thread.xy)
                    +int2(round(float2(cos(angle),sin(angle))*radius));
            }
            if(!RcpInside(neighborPixel) || all(neighborPixel==int2(thread.xy)))
            { centerCoverage+=1; continue; }
            Upt04PrimarySurfaceRecord neighborNative=RcpNativePrimary(uint2(neighborPixel),false);
            if(!RcpSpatialPairEligible(centerNative,neighborNative))
            { centerCoverage+=1; continue; }
            uint neighborIndex=uint(neighborPixel.y)*size.x+uint(neighborPixel.x);
            RcpReservoir neighbor=RcpUnpack(gRcpHistory[neighborIndex]);
            if(!(neighbor.c>0) || !RcpPathWithinContinuationLimit(neighbor)) { centerCoverage+=1; continue; }
#if RCP_LIGHT_TEMPORAL
            // Compatibility admission only; pair generation and weights are unchanged.
            if(RcpLightCachePath(neighbor) && !RcpLightCacheValid(neighbor)) {centerCoverage+=1;continue;}
#endif
#if RCP_SKY_STALE_TEST == 1 || RCP_SKY_STALE_TEST == 2 || RCP_SKY_STALE_TEST == 4
            // Fault-injection shader only: corrupt a local donor after the
            // directed pass produced its cache, proving that combination
            // rejects even a seemingly usable precomputed shift. No bank edit.
            if(RcpCachedSkyPath(neighbor) && (RCP_SKY_STALE_TEST!=4 || (gRcpSettings.frame&3u)<=1u))
            {
                neighbor.rcPrim=RcpCachedSkyEpoch()-1u;
                if(RCP_SKY_STALE_TEST==2 || (RCP_SKY_STALE_TEST==4 && (gRcpSettings.frame&3u)==1u))
                { neighbor.W=0; neighbor.pHat=0; neighbor.F=0; }
            }
#endif
#if RCP_CACHED_SKY
            // Validate before pair weights/confidence, including zero donors
            // and the precomputed directed-shift path.
            if(RcpCachedSkyPath(neighbor) && !RcpCachedSkyValid(neighbor))
            {
#if RCP_SKY_CENSUS >= 2
                ++staleSkyRejected;
#endif
                centerCoverage+=1; continue;
            }
#if RCP_SKY_CENSUS >= 2
            staleSkyAdmitted|=RcpCachedSkyPath(neighbor) && !RcpCachedSkyValid(neighbor);
            validSkyAdmitted|=RcpCachedSkyPath(neighbor) && RcpCachedSkyValid(neighbor);
#endif
#endif

            RcpShift forward=(RcpShift)0,inverse=(RcpShift)0;
            bool useCache=paired;
#ifdef RCP_SPATIAL_FORCE_LOCAL
            // Diagnostic variant only: retain identical pair positions and
            // recompute both directions against the same immutable history.
            useCache=false;
#endif
            if(useCache)
            {
                forward=RcpReadDirected(sample*pixelCount+neighborIndex);
                inverse=RcpReadDirected(sample*pixelCount+index);
            }
            else
            {
                if(neighbor.W>0 && neighbor.pHat>0)
                    forward=RcpShiftPath(neighbor,RcpSurfaceFromPrimary(centerNative,index),false);
                if(center.W>0 && center.pHat>0)
                    inverse=RcpShiftPath(center,RcpSurfaceFromPrimary(neighborNative,neighborIndex),false);
            }
#ifdef RCP_SPATIAL_COMPARE
            if(paired)
            {
                RcpShift checkedForward=(RcpShift)0,checkedInverse=(RcpShift)0;
                if(useCache)
                {
                    if(neighbor.W>0 && neighbor.pHat>0)
                        checkedForward=RcpShiftPath(neighbor,RcpSurfaceFromPrimary(centerNative,index),false);
                    if(center.W>0 && center.pHat>0)
                        checkedInverse=RcpShiftPath(center,RcpSurfaceFromPrimary(neighborNative,neighborIndex),false);
                }
                else
                {
                    checkedForward=RcpReadDirected(sample*pixelCount+neighborIndex);
                    checkedInverse=RcpReadDirected(sample*pixelCount+index);
                }
                errors.x=max(errors.x,max(RcpMax3(abs(checkedForward.F-forward.F)),
                    max(abs(checkedForward.J-forward.J),abs(checkedForward.newJacobianBase-forward.newJacobianBase))));
                errors.y=max(errors.y,max(RcpMax3(abs(checkedInverse.F-inverse.F)),
                    max(abs(checkedInverse.J-inverse.J),abs(checkedInverse.newJacobianBase-inverse.newJacobianBase))));
                errors.z+=any(RcpPairedNeighbor(neighborPixel,sample)!=int2(thread.xy))?1.0f:0.0f;
                errors.z+=(checkedForward.defined!=forward.defined || checkedInverse.defined!=inverse.defined)?1.0f:0.0f;
                bool finitePair=RcpFinite(forward.F) && RcpFinite(inverse.F)
                    && RcpFinite(checkedForward.F) && RcpFinite(checkedInverse.F)
                    && all(isfinite(float4(forward.J,inverse.J,checkedForward.J,checkedInverse.J)))
                    && all(isfinite(float4(forward.newJacobianBase,inverse.newJacobianBase,
                        checkedForward.newJacobianBase,checkedInverse.newJacobianBase)));
                errors.z+=finitePair?0.0f:1.0f;
                errors.w+=1.0f; // Makes an unexercised zero-error map observable.
            }
#endif
            float currentConfidence=max(1.0f,center.c);
            float neighborConfidence=min(neighbor.c,20.0f);
            float shiftedTarget=RcpLuminance(forward.F);
            float inverseTarget=inverse.defined?RcpLuminance(inverse.F)*inverse.J:0.0f;
            float centerDenominator=currentConfidence*center.pHat
                +float(count)*neighborConfidence*inverseTarget;
            centerCoverage+=centerDenominator>0
                ? currentConfidence*center.pHat/centerDenominator:1.0f;
            confidence+=neighborConfidence;
            if(forward.defined && shiftedTarget>0 && neighbor.W>0)
            {
                float donorDenominator=currentConfidence*shiftedTarget*forward.J
                    +float(count)*neighborConfidence*neighbor.pHat;
                float weight=donorDenominator>0
                    ? (neighborConfidence*neighbor.pHat/donorDenominator)
                        *shiftedTarget*neighbor.W*forward.J:0.0f;
                RcpSpatialStream(selected,mass,rgb,neighbor,forward.F,
                    forward.newJacobianBase,weight,RcpRandom(seed,sample,2));
            }
        }
    }
    else centerCoverage=float(count);
    RcpSpatialStream(selected,mass,rgb,center,center.F,center.rcJacobianBase,
        centerCoverage/float(count)*center.pHat*center.W,RcpRandom(seed,count,3));
    if(mass>0) selected.W=mass/selected.pHat;
    else { selected.W=0; selected.F=0; selected.pHat=0; }
    selected.c=min(255.0f,confidence);
#if !RCP_REDUCED_BUFFERS
    gRcpFresh[index]=RcpPack(selected);
#endif
    // Ordinary consumers retain the immutable temporal bank, not this final
    // selected reservoir. The reduced package presents RGB without its store.
    float3 radiance=(gRcpSettings.spatialFlags&4u)!=0?rgb:selected.F*selected.W;
#if RCP_CACHED_SKY_PROBE
    // Presentation-only transport across four adjacent untimed frames. Preserve
    // all reservoir, canonical and pair computations. No raw ABI decoder/UAV.
    float4 probe=gRcpOutput[thread.xy];
#if RCP_SKY_CENSUS >= 2
    // Temporal rejects are at most one per pixel (first eligible donor).
    // Integer transport stays exact for the bounded spatial sample budget.
    probe.y+=2.0f*float(staleSkyRejected);
    probe.z+=staleSkyAdmitted?2.0f:0.0f;
    probe.w+=(validSkyAdmitted?4.0f:0.0f)
        +(selected.W>0 && selected.pHat>0 && RcpCachedSkyPath(selected)?8.0f:0.0f);
#endif
    if(!RCP_SKY_CENSUS && (gRcpSettings.frame&7u)==3u)
        probe=float4(center.W>0 && center.pHat>0 && RcpCachedSkyPath(center)?1:0,
            center.W>0 && center.pHat>0 && RcpNativeEmissionPath(center)
                && !RcpCachedSkyPath(center)?1:0,
            selected.W>0 && selected.pHat>0 && RcpCachedSkyPath(selected)?1:0,
            RcpCachedSkyPath(center)?float(center.age)+center.c/256.0f:0);
#endif
#if RCP_FRESH_SKY_PROBE
    uint freshGroup=gRcpSettings.frame&7u;
    float4 freshSkyProbe=freshGroup==3u?RcpFreshSkyProbeValues():gRcpOutput[thread.xy];
    if(freshGroup<=2u) freshSkyProbe=float4(freshSkyProbe.xy,
        uint(freshSkyProbe.z)&31u,uint(freshSkyProbe.z)>>5u);
    if(freshGroup==4u)
    {
        uint flags=uint(freshSkyProbe.x);
        freshSkyProbe=float4(flags&1u,(flags>>1u)&1u,(flags>>2u)&1u,freshSkyProbe.y);
    }
    if(freshGroup==5u) freshSkyProbe=float4(RcpFreshSkyEnabled()?1:0,
        RcpNativeDirectEnabled()?1:0,RcpNativeEmissionEnabled()?1:0,gRcpSettings.history);
    if(freshGroup==6u) freshSkyProbe=float4(center.W>0 && center.pHat>0?1:0,
        selected.W>0 && selected.pHat>0?1:0,center.age,selected.age);
    if(freshGroup==7u) freshSkyProbe=float4(center.c>0?1:0,selected.c>0?1:0,
        center.c,selected.c);
#endif
#if RCP_SKY_VISIBILITY_PROBE && !RCP_REUSE_WORK_PROBE
    float4 visibilityProbe=gRcpOutput[thread.xy];
    if((gRcpSettings.frame&7u)<=1u)
        visibilityProbe=float4(visibilityProbe.xy,uint(visibilityProbe.z)&31u,uint(visibilityProbe.z)>>5u);
    if((gRcpSettings.frame&7u)==6u)visibilityProbe=RcpSkyPerfValues();
    if((gRcpSettings.frame&7u)==7u) {
        visibilityProbe.y=RcpSkyPerfValues().y;
        visibilityProbe.z=RcpCachedSkyPath(selected)&&selected.W>0&&selected.pHat>0?1:0;
        visibilityProbe.w=RcpCachedSkyPath(selected)&&!RcpCachedSkyValid(selected)?1:0;
    }
#endif
#if RCP_REUSE_WORK_PROBE
    float4 reuseProbe=gRcpOutput[thread.xy];
#endif
    RcpPresent(thread.xy,RcpFinite(radiance)?max(radiance,float3(0)):float3(0),centerNative);
#if RCP_CACHED_SKY
    // One untimed output capture; no counters, new rays, or reservoir writes.
    if(RcpSkyActivitySnapshot())gRcpOutput[thread.xy]=float4(
        RcpCachedSkyPath(selected)&&selected.W>0&&selected.pHat>0?1:0,
        RcpCachedSkyPath(selected)?selected.age:0,
        RcpCachedSkyPath(center)&&center.W>0&&center.pHat>0?1:0,
        RcpCachedSkyPath(selected)&&!RcpCachedSkyValid(selected)?1:0);
#endif
#if RCP_FRESH_SKY_PROBE
    gRcpOutput[thread.xy]=freshSkyProbe;
#endif
#if RCP_CACHED_SKY_PROBE
    gRcpOutput[thread.xy]=probe;
#endif
#ifdef RCP_SKY_WORK
    // Existing linear image capture is allowed on exact receivers, while the
    // broad legacy diagnostic readback is rejected. Eight untimed captures
    // transport all four stage rows, four small integer counters per image.
    // Only presentation changes; neither reservoir nor canonical F is altered.
    uint display=(gRcpSettings.frame&7u);
    uint row=(display>>1u)*size.x*size.y+index;
    uint4 counters=(display&1u)!=0u?gRcpWork[row].services:gRcpWork[row].rays;
    gRcpOutput[thread.xy]=float4(counters);
#endif
#ifdef RCP_SPATIAL_COMPARE
    gRcpSpatialErrors[index]=errors;
#endif
#if RCP_SKY_VISIBILITY_PROBE && !RCP_REUSE_WORK_PROBE
    gRcpOutput[thread.xy]=visibilityProbe;
#endif
#if RCP_REUSE_WORK_PROBE
    if(RcpSkyActivitySnapshot())gRcpOutput[thread.xy]=reuseProbe;
#endif
}
