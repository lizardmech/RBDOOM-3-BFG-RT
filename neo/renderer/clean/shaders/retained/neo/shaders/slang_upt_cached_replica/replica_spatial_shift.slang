import replica_types;
import replica_buffers;
import replica_scene;
import replica_path;
import replica_spatial_common;
import upt04_primary_surface_live_contract;

[shader("compute")]
[numthreads(8,8,1)]
void RcpSpatialShiftCompute(uint3 thread:SV_DispatchThreadID)
{
#if RCP_BASIC_TEMPORAL
    if(RcpBasicTemporalEnabled())return;
#endif
    uint2 size=RcpDimensions();
    if(any(thread.xy>=size)) return;
    RcpCachedSkyProbeReset();
    RcpSkyPerfBegin(2u);
#if RCP_REUSE_WORK_PROBE
    RcpReuseBegin(RcpSkyActivitySnapshot(),2u+thread.z);
#endif
    RcpFreshSkyProbeReset();
    uint pixelCount=size.x*size.y;
    uint index=thread.y*size.x+thread.x;
    RcpWorkBegin(index+(2u+thread.z)*pixelCount);
    int2 paired=RcpPairedNeighbor(int2(thread.xy),thread.z);
    RcpDirectedRecord output=(RcpDirectedRecord)0;
    if(RcpInside(paired))
    {
        Upt04PrimarySurfaceRecord source=RcpNativePrimary(thread.xy,false);
        Upt04PrimarySurfaceRecord destination=RcpNativePrimary(uint2(paired),false);
        if(RcpSpatialPairEligible(source,destination))
        {
            RcpReservoir path=RcpUnpack(gRcpHistory[index]);
            if(path.c>0 && path.W>0 && path.pHat>0)
            {
                RcpShift shifted=RcpShiftPath(path,RcpSurfaceFromPrimary(destination,
                    uint(paired.y)*size.x+uint(paired.x)),false);
                output.value=float4(shifted.F,shifted.J);
                output.state=float2(shifted.newJacobianBase,shifted.defined?1.0f:0.0f);
#if RCP_CACHED_SKY_PROBE
                if((gRcpSettings.frame&7u)==5u)
                    RcpCachedSkyCycleProbeAccumulate(RcpCachedSkyCycleProbe(path,shifted,
                        RcpSurfaceFromPrimary(source,index),false));
#endif
            }
        }
    }
    #if RCP_REUSE_WORK_PROBE
    // Exactly one layer owns each output pixel in the selected phase.
    if(RcpSkyActivitySnapshot() && RcpReuseLayerSelected(thread.z))
        gRcpOutput[thread.xy]=RcpReuseValues();
    #endif
    // Includes every rejected pair. No old directed value survives this frame.
    gRcpDirected[thread.z*pixelCount+index]=output;
#if RCP_FRESH_SKY_PROBE
    if(thread.z==0u && (gRcpSettings.frame&7u)==2u)
    {
        float4 counters=RcpFreshSkyProbeValues();
        gRcpOutput[thread.xy].xyz=float3(counters.xy,counters.z+32.0f*counters.w);
    }
#endif
#if RCP_CACHED_SKY_PROBE && !RCP_SKY_CENSUS
    if(thread.z==0u && (gRcpSettings.frame&7u)==2u)
        gRcpOutput[thread.xy]=RcpCachedSkyProbeCounts();
    if(thread.z==0u && (gRcpSettings.frame&7u)==5u)
        gRcpOutput[thread.xy]=RcpCachedSkyCycleProbeValues();
#endif

#if RCP_SKY_VISIBILITY_PROBE && !RCP_REUSE_WORK_PROBE
    if(thread.z==0u) {
        if((gRcpSettings.frame&7u)==5u)gRcpOutput[thread.xy]=RcpSkyPerfValues();
        if((gRcpSettings.frame&7u)==7u)gRcpOutput[thread.xy]=float4(RcpSkyPerfValues().x,0,0,0);
    }
#endif
}
