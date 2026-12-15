// SPDX-License-Identifier: GPL-3.0-or-later
#include "WorldScreenWeaponLayout.hlsli"
[[vk::binding(1,0)]] Texture2D<float4> whiteBackground;
[[vk::binding(2,0), vk::image_format("rgba16f")]] RWTexture2D<float4> atlas;
struct ScreenPackConstants {
    uint2 tileOrigin;
    uint rgbTransmission;
    uint lightSlot;
    uint lightGeneration;
};
[[vk::push_constant]] ConstantBuffer<ScreenPackConstants> pack;

groupshared float3 meanSums[64];
groupshared float3 centroidSums[64];

void ReduceEmission(uint lane)
{
    // Stratified samples at the centers of 8 by 8 blocks. Alpha and
    // destination-colour transmission do not contribute to emitted RGB.
    float3 sum = 0.0;
    for (uint i = lane; i < 4800u; i += 64u) {
        uint2 p = pack.tileOrigin + uint2(i % 80u, i / 80u) * 8u + 4u;
        float3 c = atlas[p].rgb;
        sum += all(isfinite(c)) ? max(c, 0.0) : float3(0.0);
    }
    meanSums[lane] = sum;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 32u; stride != 0u; stride >>= 1u) {
        if (lane < stride) meanSums[lane] += meanSums[lane + stride];
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0u) {
        uint width, height;
        atlas.GetDimensions(width, height);
        uint2 address = uint2(pack.lightSlot * 2u, height - 1u);
        const uint generation = pack.lightGeneration;
        atlas[address] = float4(meanSums[0] / 4800.0, 0.0);
        // Three exactly representable binary16 digits, even after slot reuse.
        atlas[address + uint2(1, 0)] = float4(float(generation & 2047u),
            float((generation >> 11u) & 2047u), float(generation >> 22u), 0.0);
    }
}

// Sum every source texel so thin glyphs cannot disappear between reduction taps.
void ReduceWeaponEmission(uint quadrant, uint lane)
{
    const uint2 quadrantSize=uint2(320,240);
    const uint2 origin=quadrantSize*uint2(quadrant&1u,quadrant>>1u);
    float3 sum=0.0, moments=0.0;
    for (uint i=lane; i<320u*240u; i+=64u) {
        const uint2 p=origin+uint2(i%320u,i/320u);
        const float3 texel=atlas[pack.tileOrigin+p].rgb;
        const float3 c=all(isfinite(texel)) ? max(texel,0.0) : float3(0.0);
        const float weight=dot(c,float3(0.2126,0.7152,0.0722));
        const float2 uv=(float2(p)+0.5)/float2(640,480);
        sum+=c;
        moments+=float3(uv,1.0)*weight;
    }
    meanSums[lane]=sum;
    centroidSums[lane]=moments;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride=32u; stride!=0u; stride>>=1u) {
        if (lane<stride) {
            meanSums[lane]+=meanSums[lane+stride];
            centroidSums[lane]+=centroidSums[lane+stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane==0u) {
        const uint2 address=WeaponScreenSummaryAddress(pack.lightSlot,quadrant);
        const float3 moment=centroidSums[0];
        atlas[address]=float4(meanSums[0]/(320.0*240.0),0.0);
        atlas[address+uint2(1,0)]=float4(moment.z>0.0 ? moment.xy/moment.z : float2(0.0),0.0,0.0);
    }
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex, uint3 group : SV_GroupID)
{
    if (pack.rgbTransmission==2u) {
        ReduceWeaponEmission(group.x,lane);
        return;
    }
    if (pack.lightGeneration != 0u) {
        ReduceEmission(lane);
        return;
    }
    const uint2 pixel = pack.tileOrigin + id.xy;
    const float3 emitted = atlas[pixel].rgb;
    const float3 transmission = whiteBackground.Load(int3(id.xy, 0)).rgb - emitted;
    if (pack.rgbTransmission != 0u) {
        uint width, height;
        atlas.GetDimensions(width, height);
        atlas[pixel + uint2(0, height / 2u)] = float4(transmission, 0.0);
        // Every texel in this tile has the same storage mode.
        atlas[pixel] = float4(emitted, -1.0);
    } else {
        atlas[pixel] = float4(emitted, saturate(dot(transmission, float3(1.0 / 3.0))));
    }
}
