import replica_emitter_trace;
import replica_types;
#ifdef RCP_PRIMARY_MIRRORS
import replica_material;
#endif
import replica_buffers;
import replica_scene;
import replica_path;
import replica_direct;
import upt04_primary_surface_live_contract;
import upt04_material_contract;
#ifdef RCP_RECEIVER_INITIAL_DIAGNOSTICS
import replica_receiver_diagnostics;
#endif

#if RCP_COMPILED_CUTOUT_RAY_WITNESS && RCP_SPLIT_STAGE == 1
import upt04_backend_rayquery;
import upt04_hit_contract;

void WriteCutoutRayWitness(uint2 pixel)
{
#if UPT_COMPILED_FRONT_CUTOUT
    if(pixel.y!=0u || pixel.x>=7u)return;
#else
    if(pixel.y!=0u || pixel.x>=3u)return;
#endif
    Upt04TraceRequest ray;
    ray.origin=float3(-312.0,3960.0,-158.0);
    ray.direction=normalize(float3(-52.8,-40.0,40.0));
    ray.tMin=0.01;
    ray.tMax=pixel.x==0u?80.0:90.0;
    Upt04VisibilityIgnore ignore=Upt04NoVisibilityIgnore();
    bool emitterShadow=pixel.x<2u;
#if UPT_COMPILED_FRONT_CUTOUT
    if(pixel.x>=3u) {
        // Preflighted interior stock _area0 texels. The native normal points down.
        const bool back=pixel.x==4u;
        const bool hole=pixel.x==5u;
        ray.origin=hole?float3(3904.0,358.4,38.0):float3(3925.6,308.0,back?42.0:38.0);
        ray.direction=float3(0.0,0.0,back?-1.0:1.0);
        ray.tMax=4.0;
        emitterShadow=pixel.x==6u;
    }
#endif
    Upt04HitFacts result=emitterShadow
        ? Upt04TraceVisibilityRayQuery(ray,ignore,RcpFixedCutoutDirectEnabled())
        : Upt04TraceRayQueryProof(ray,true,true,ignore,true);
    gRcpCanonical[pixel.x]=float4(float(result.status),result.hitT,
        float(result.instanceId),float(result.primitiveId));
}
#endif

[shader("raygeneration")]
void RcpInitialRayGen()
{
    uint2 pixel=DispatchRaysIndex().xy;
    uint2 size=RcpDimensions();
    if(any(pixel>=size)) return;
#if RCP_COMPILED_CUTOUT_RAY_WITNESS && RCP_SPLIT_STAGE == 1
    if((gRcpSettings.options&0x80000000u)!=0u) {
        WriteCutoutRayWitness(pixel);
        return;
    }
#endif
    RcpSkyPerfBegin(0u);
    RcpFreshSkyProbeReset();
    uint index=pixel.y*size.x+pixel.x;
    RcpTraceBegin(index);
#if RCP_SPLIT_STAGE == 2
    RcpWorkResume(index);
#else
    RcpWorkBegin(index);
#endif
    uint seed=RcpHash(index^RcpHash(gRcpSettings.frame));
    Upt04PrimarySurfaceRecord nativePrimary=RcpNativePrimary(pixel,false);
#ifdef RCP_PRIMARY_MIRRORS
    // Reject ordinary hits before the receiver decode. Both stages still use
    // the same final delta eligibility, including overrides and cutouts.
    if (nativePrimary.geometricNormalAndRoughness.w > kRcpMirrorMaxRoughness) return;
#endif
    Upt04PreparedDirectMaterial material;
    RcpSurface primary=RcpSurfaceFromPrimary(nativePrimary,index,material);
#ifdef RCP_PRIMARY_MIRRORS
    if (!primary.valid || !primary.deltaPrimary) return;
    float specularDistance;
    float3 mirror = RcpExactReflection(primary,seed,specularDistance);
    // Borrow the unpublished current bank only. Keep all four values at FP32
    // until PATH combines them with Direct and publishes its fresh reservoir.
    gRcpFresh[index].a = asuint(float4(mirror,specularDistance));
#else
    RcpTraceValue(1u,primary.pos);RcpTraceValue(2u,primary.ns);RcpTraceValue(3u,primary.wo);RcpTraceValue(4u,primary.albedo);RcpTraceValue(5u,primary.F0);RcpTraceValue(6u,float3(primary.roughness,primary.pSpec,primary.viewDepth));
#ifdef RCP_RECEIVER_INITIAL_DIAGNOSTICS
    gRcpReceiverInitialValues[index]=(RcpReceiverInitialValues)0;
    gRcpReceiverInitialValues[index].normalAndRoughness=float4(material.normal,material.roughness);
    gRcpReceiverInitialValues[index].viewAndValidity=float4(material.viewDirection,float(material.valid));
#endif
#if RCP_SPLIT_STAGE == 2
    float4 direct=gRcpCanonical[index];
#else
    float4 direct=RcpNativeDirectEnabled()?RcpNativeDirect(nativePrimary,material,pixel):float4(0);
#endif
#if RCP_SPLIT_STAGE == 1
    gRcpCanonical[index]=direct;
#else
    bool transientEnergy;
    float3 directBsdf;
    bool basicZeroObservation;
    RcpLWBegin(0u,index);
    float specularDistance;
    RcpReservoir fresh=RcpProduce(primary,seed,transientEnergy,directBsdf,basicZeroObservation,specularDistance);
#if RCP_BASIC_TEMPORAL
    if(RcpBasicTemporalEnabled() && fresh.pHat==0 && fresh.W==0) {
        // Only the producer can distinguish a completed supported zero from
        // absent/failed/unsupported work. Never infer validity from black RGB.
        if(basicZeroObservation && Upt04PrimarySurfaceRecordValid(nativePrimary)
            && !Upt04PrimarySurfaceRequiresObjectMotion(nativePrimary))
            fresh=RcpBasicMakeZero(seed,1.0f,0u);
        else fresh.c=0;
    }
#endif
#ifdef RCP_RECEIVER_INITIAL_DIAGNOSTICS
    gRcpReceiverInitialValues[index].direct=direct;
    gRcpReceiverInitialValues[index].bsdf=float4(directBsdf,0);
#endif
    if(RcpNativeDirectEnabled()) gRcpOutput[pixel]=float4(direct.xyz+directBsdf,direct.w);
    gRcpFresh[index]=RcpPack(fresh);
#if RCP_SKY_VISIBILITY_PROBE && !RCP_REUSE_WORK_PROBE
    if(RcpCachedSkyPath(fresh)&&fresh.pHat>0)RcpSkyPerfAt(1u,3u);
    if((gRcpSettings.frame&7u)<=1u) {
        float4 counters=RcpSkyPerfValues();
        // Best-light publication still consumes Direct's encoded alpha.
        gRcpOutput[pixel]=float4(counters.xy,counters.z+32.0f*counters.w,direct.w);
    }
#endif
    // Keep current-ray distance separate from resampled RGB. Use the sign
    // bit for transient energy, including a flagged zero-distance miss.
    gRcpCanonical[index]=float4(fresh.F,asfloat(asuint(specularDistance) |
        (transientEnergy ? 0x80000000u : 0u)));
#if RCP_FRESH_SKY_PROBE
    float3 bypass=direct.xyz+directBsdf;
    float3 rounded=f16tof32(f32tof16(bypass));
    float4 safety=float4(!RcpFinite(bypass) || RcpMax3(abs(bypass))>65504.0f?1:0,
        RcpFreshSkyProbeValues().x>0 && fresh.pHat<=0 && fresh.c==1?1:0,
        RcpFreshSkyProbeValues().x>0 && fresh.pHat<=0 && fresh.c!=1?1:0,
        RcpFinite(rounded)?RcpMax3(abs(rounded-bypass))/max(1.e-7f,RcpMax3(abs(bypass))):1);
    RcpFreshSkySafetySet(safety);
    // Preserve Direct's encoded light-ID alpha until best-light publication.
    float4 counters=RcpFreshSkyProbeValues();
    if((gRcpSettings.frame&7u)==0u)
        gRcpOutput[pixel]=float4(counters.xy,counters.z+32.0f*counters.w,direct.w);
    if((gRcpSettings.frame&7u)==4u)
        gRcpOutput[pixel]=float4(safety.x+2.0f*safety.y+4.0f*safety.z,safety.w,0,direct.w);
#endif
#if RCP_CACHED_SKY_PROBE
    if((gRcpSettings.frame&7u)==0u)
    {
        float4 probe=RcpCachedSkyInitialProbe();
        if(RcpCachedSkyPath(fresh) && fresh.pHat>0)
        {
            RcpShift self=RcpShiftPath(RcpUnpack(RcpPack(fresh)),primary,false);
            probe.y=max(probe.y,RcpMax3(abs(self.F-fresh.F))/max(1.e-7f,RcpMax3(fresh.F)));
            probe.z+=!self.defined || abs(self.J-1.0f)>1.e-5f
                || !RcpFinite(self.F)?1.0f:0.0f;
        }
        gRcpOutput[pixel]=probe;
    }
    if((gRcpSettings.frame&7u)==7u) gRcpOutput[pixel]=RcpCachedSkyEligibilityProbe();
#if RCP_SKY_CENSUS
    gRcpOutput[pixel]=float4(RcpCachedSkyInitialProbe().x,0,0,direct.w);
#endif
#endif
#ifdef RCP_SELF_SHIFT_DIAGNOSTICS
    // Private validation build only: reinterpret the existing initial work row
    // as F/J, new base/support and query deltas. No extra persistent allocation
    // or production invocation. Compare the actual native path with itself.
    uint visibilityBefore=gRcpWork[index].rays.z;
    uint continuationBefore=gRcpWork[index].rays.y;
    RcpShift self=RcpShiftPath(RcpUnpack(RcpPack(fresh)),primary,false);
    uint visibility=gRcpWork[index].rays.z-visibilityBefore;
    uint continuation=gRcpWork[index].rays.y-continuationBefore;
    gRcpWork[index].rays=uint4(asuint(self.F),asuint(self.J));
    gRcpWork[index].services=uint4(asuint(self.newJacobianBase),
        self.defined?1u:0u,visibility,continuation);
#endif
#endif
#endif // RCP_PRIMARY_MIRRORS
}
