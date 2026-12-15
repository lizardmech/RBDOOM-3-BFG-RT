// Selected enhanced CachedPaths spatial contract. Temporal history is immutable;
// one directed value is retained per receiver and base pairing layer.
import replica_types;
import replica_buffers;
import replica_scene;
import replica_path;
import upt04_primary_surface_live_contract;

public [[vk::binding(106,0)]] RWStructuredBuffer<RcpDirectedRecord> gRcpDirected;
public [[vk::binding(107,0)]] StructuredBuffer<uint> gRcpPairs;

public int2 RcpPairedNeighbor(int2 pixel,uint layer)
{
    uint side=254u-20u*layer;
    uint offset=0;
    for(uint previous=0;previous<layer;++previous)
    {
        uint previousSide=254u-20u*previous;
        offset+=previousSide*previousSide;
    }
    uint transform=RcpHash(gRcpSettings.frame^RcpHash(layer+0xa13f9u));
    bool transpose=(transform&1u)!=0;
    int2 signs=int2((transform&2u)!=0?-1:1,(transform&4u)!=0?-1:1);
    int2 address=(transpose?pixel.yx:pixel)*signs;
    address+=int2((transform>>3u)%side,(transform>>12u)%side);
    // A whole-tile period preserves the pairing while keeping remainder inputs
    // positive after mirroring (the native view is smaller than 65536 pixels).
    address+=int(side)*65536;
    address%=int(side);
    uint packed=gRcpPairs[offset+uint(address.y)*side+uint(address.x)];
    int2 displacement=int2(int(packed<<16u)>>16,int(packed)>>16)*signs;
    return pixel+(transpose?displacement.yx:displacement);
}

public bool RcpSpatialPairEligible(Upt04PrimarySurfaceRecord a,
    Upt04PrimarySurfaceRecord b)
{
    return RcpNativeEligible(a,b,a.worldPositionAndViewDepth.w)
        && RcpNativeEligible(b,a,b.worldPositionAndViewDepth.w);
}

public uint RcpSpatialBudget(RcpReservoir center)
{
    bool shortPath=RcpConnection(center)==2u || RcpDepth(center)==0u;
    bool needsHistory=(center.header&0x4000u)!=0;
    return shortPath && needsHistory
        ? max(gRcpSettings.spatialSamples,gRcpSettings.spatialBoostSamples)
        : gRcpSettings.spatialSamples;
}

public RcpShift RcpReadDirected(uint index)
{
    RcpDirectedRecord packed=gRcpDirected[index];
    RcpShift result;
    result.F=packed.value.xyz;
    result.J=packed.value.w;
    result.newJacobianBase=packed.state.x;
    result.defined=packed.state.y!=0;
    return result;
}
