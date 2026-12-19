// SPDX-License-Identifier: GPL-3.0-or-later
public [[vk::binding(574,3)]] StructuredBuffer<uint4> gUptDecalRows;

// Published receiver class, not triangle flags. Low four bits hold the
// surface class. Bits 16..27 remain the permanent chart or screen tile.
// The history guard also needs bit 28 for projected chart 4096.
public static const uint kUptProjectedDecalMask=0x1000fff0u;

public uint UptPackProjectedDecal(uint chart)
{
    return ((chart&0xfffu)<<4u) | ((chart&0x1000u)<<16u);
}

public uint UptUnpackProjectedDecal(uint receiver)
{
    return ((receiver>>4u)&0xfffu) | ((receiver>>16u)&0x1000u);
}

public static const uint kUptScreenFirstChart = 4080u;
public static const uint kUptScreenTileCount = 16u;
public static const uint kUptScreenRowsPerTile = 22u;
public static const uint kUptScreenAtlasTexture = 2047u;

// Use the same current, backend-validated rows as picture composition.
public uint UptWeaponScreenOwnerTag(uint2 owner)
{
    const uint base=gUptDecalRows[0].w;
    if (base==0u) return 0u;
    uint tiles=gUptDecalRows[base].w;
    while (tiles!=0u) {
        const uint tile=firstbitlow(tiles);
        tiles &= tiles-1u;
        const uint row=base+1u+tile*kUptScreenRowsPerTile;
        if (all(gUptDecalRows[row].xy==owner) && gUptDecalRows[row+5u].w!=0u)
            return tile+1u;
    }
    return 0u;
}

public float2 UptWorldScreenUv(StructuredBuffer<uint4> rows,uint row,float3 position)
{
    const float4 point=float4(position,1.0);
    return float2(dot(point,asfloat(rows[row+1u])),dot(point,asfloat(rows[row+2u])));
}

public bool UptProjectWorldScreen(StructuredBuffer<uint4> rows,uint row,float3 position,
    float3 towardViewer,out float2 uv)
{
    const float4 plane=asfloat(rows[row+3u]);
    const float4 bounds=asfloat(rows[row+4u]);
    const float recess=asfloat(rows[row+5u].y);
    const float facing=dot(plane.xyz,towardViewer);
    const float depth=dot(float4(position,1.0),plane);
    uv=0.0;
    if (facing<=0.0 || depth>0.004 || depth < -recess-0.004) return false;
    // A standalone movie already uses the hit's native UV plane.
    const float advance=recess>0.0 ? max(-depth,0.0)/facing : 0.0;
    uv=UptWorldScreenUv(rows,row,position+towardViewer*advance);
    return all(uv>=bounds.xy-0.001) && all(uv<=bounds.zw+0.001);
}

public bool UptWorldScreenPrimitive(uint row,uint primitive)
{
    const uint count=gUptDecalRows[row+5u].x;
    if (count==0u) return true;
    for (uint index=0u;index<count;index+=2u) {
        const uint4 ranges=gUptDecalRows[row+6u+index/2u];
        if ((primitive>=ranges.x && primitive-ranges.x<ranges.y) ||
            (primitive>=ranges.z && primitive-ranges.z<ranges.w))
            return true;
    }
    return false;
}

uint UptWorldScreenRange(uint instance,uint primitive,uint start)
{
    const uint base=gUptDecalRows[0].w;
    if (base==0u) return kUptScreenTileCount;
    // Map static bucket-local hit addresses to the compiled area's fact index.
    if ((instance&0x800000u)!=0u) {
        primitive+=instance&0x7fffffu;
        instance=0u;
    }
    // Freestanding and weapon pictures participate in their own projections.
    // Neither has an opaque backing range to search.
    const uint4 header=gUptDecalRows[base];
    uint occupied=header.x & ~(header.y | header.w) & (~0u << start);
    while (occupied!=0u) {
        const uint tile=firstbitlow(occupied);
        occupied &= occupied-1u;
        const uint row=base+1u+tile*kUptScreenRowsPerTile;
        const uint3 entry=gUptDecalRows[row].xyz;
        if (entry.z!=0u && entry.x==instance && primitive>=entry.y && primitive-entry.y<entry.z &&
            UptWorldScreenPrimitive(row,primitive))
            return tile;
    }
    return kUptScreenTileCount;
}

public bool UptHasWorldScreen(uint instance,uint primitive)
{
    return UptWorldScreenRange(instance,primitive,0u)<kUptScreenTileCount;
}

public uint UptFindWorldScreen(uint instance,uint primitive,float3 position,float3 towardViewer)
{
    const uint base=gUptDecalRows[0].w;
    uint tile=UptWorldScreenRange(instance,primitive,0u);
    uint bestChart=0u, bestGeneration=~0u;
    while (tile<kUptScreenTileCount) {
        const uint row=base+1u+tile*kUptScreenRowsPerTile;
        const uint generation=gUptDecalRows[row+5u].w;
        float2 uv;
        if ((bestChart==0u || (generation!=0u && generation<bestGeneration)) &&
            UptProjectWorldScreen(gUptDecalRows,row,position,towardViewer,uv)) {
            bestChart=kUptScreenFirstChart+tile;
            bestGeneration=generation!=0u ? generation : ~0u;
        }
        tile=UptWorldScreenRange(instance,primitive,tile+1u);
    }
    return bestChart;
}

// Static buckets use the arena fact index. Unified rigid uses its accepted
// instance slot and model-local primitive. Old banks retain their own table.
public uint UptFindBoundDecal(uint instance,uint primitive)
{
    const uint4 directory=gUptDecalRows[0];
    if (instance<2u || ((instance&0x800000u)!=0u)) return 0u;
    if (instance-2u>=directory.z) return 0u;
    const uint2 span=gUptDecalRows[directory.y+instance-2u].xy;
    uint lo=0u,hi=span.y;
    while (lo<hi) {
        const uint mid=(lo+hi)>>1u;
        if (gUptDecalRows[span.x+mid].x<primitive) lo=mid+1u;
        else hi=mid;
    }
    if (lo==span.y) return 0u;
    const uint2 entry=gUptDecalRows[span.x+lo].xy;
    return entry.x==primitive ? entry.y : 0u;
}

public uint UptFindProjectedDecal(uint instance,uint primitive)
{
    const uint base=gUptDecalRows[0].x;
    if (base==0u) return 0u;
    const uint4 header=gUptDecalRows[base];
    const uint count=header.x;
    if (count==0u) return 0u;
    if ((instance&0x800000u)!=0u) {
        primitive+=instance&0x7fffffu;
        instance=0u;
    } else if (instance<2u) {
        return 0u;
    }
    // A collision only costs the original exact search. Header bit 0 is
    // reserved for wet projections. Zero owner bits allow older row producers.
    const uint owners=header.w & ~1u;
    if (owners!=0u && (owners & (2u << (instance % 31u)))==0u) return 0u;
    uint lo=1u,hi=count+1u;
    while (lo<hi) {
        const uint mid=(lo+hi)>>1u;
        const uint2 key=gUptDecalRows[base+mid].xy;
        if (key.x<instance || (key.x==instance && key.y<primitive)) lo=mid+1u;
        else hi=mid;
    }
    return lo<=count && all(gUptDecalRows[base+lo].xy==uint2(instance,primitive)) ? lo : 0u;
}
