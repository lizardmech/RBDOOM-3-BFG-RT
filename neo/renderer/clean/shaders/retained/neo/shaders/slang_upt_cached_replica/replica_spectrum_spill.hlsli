// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../../SpectrumWritingCommon.hlsli"

static const uint kSpectrumSpillLightRows = 8u;
static const uint kSpectrumSpillDrawRows = 9u;
static const uint kSpectrumSpillTriangleRows = 7u;

float4 RcpSpectrumTexel(uint index, float2 uv, uint address)
{
    if (address == 0u)
        return gUpt04MaterialTextures[NonUniformResourceIndex(index)].SampleLevel(gUpt04MaterialSampler,uv,0.0);
    uint w,h;
    gUpt04MaterialTextures[NonUniformResourceIndex(index)].GetDimensions(w,h);
    const float2 size = float2(w,h);
    const float2 halfTexel = 0.5/size;
    const float4 filtered = gUpt04MaterialTextures[NonUniformResourceIndex(index)].SampleLevel(
        gUpt04MaterialSampler,clamp(uv,halfTexel,1.0-halfTexel),0.0);
    // Mix against opaque black outside the edge, as the picture
    // sampler does, without another sampler binding in the path pipeline.
    const float2 inBounds = saturate(min(uv,1.0-uv)*size+0.5);
    return address == 2u ? lerp(float4(0,0,0,1),filtered,inBounds.x*inBounds.y) : filtered;
}

float3 RcpFreshSpectrumSpill(uint2 pixel, Upt04PrimarySurfaceRecord primary)
{
    const uint base = asuint(gRcpNative.currentUp.w);
    if (base==0u || !RcpNativeEmissionEnabled() || RcpReflectionDomain() ||
        gRcpSettings.depth==0u || (primary.materialAndSurface.z & 0x40000u)!=0u) return 0.0;
    const uint4 header = gUptDecalRows[base];
    if (header.x==0u) return 0.0;
    const uint index = pixel.y*RcpDimensions().x+pixel.x;
    const RcpSurface receiver = RcpSurfaceFromPrimary(primary,index);
    if (!receiver.valid) return 0.0;
    const uint seed = RcpHash(index^RcpHash(gRcpSettings.frame)^0xe91b7f45u);
    const uint drawBase = base+header.y;
    const float totalWeight = asfloat(gUptDecalRows[drawBase+(header.x-1u)*kSpectrumSpillDrawRows+8u].x);
    const float drawTarget = RcpRandom(seed,0u,0u)*totalWeight;
    uint lo = 0u, hi = header.x-1u;
    while (lo<hi) {
        const uint mid = (lo+hi)/2u;
        const float before = asfloat(gUptDecalRows[drawBase+mid*kSpectrumSpillDrawRows+8u].x);
        if (drawTarget<before) hi = mid;
        else lo = mid+1u;
    }
    const uint draw = drawBase+lo*kSpectrumSpillDrawRows;
    const uint4 receipt = gUptDecalRows[draw+7u];
    const float4 distribution = asfloat(gUptDecalRows[draw+8u]);
    const uint triangleBase = base+header.z+receipt.x*kSpectrumSpillTriangleRows;
    const float triangleTarget = RcpRandom(seed,0u,1u)*distribution.y;
    lo = 0u;
    hi = receipt.y-1u;
    while (lo<hi) {
        const uint mid = (lo+hi)/2u;
        const float before = asfloat(gUptDecalRows[triangleBase+mid*kSpectrumSpillTriangleRows].w);
        if (triangleTarget<before) hi = mid;
        else lo = mid+1u;
    }

    const uint row = triangleBase+lo*kSpectrumSpillTriangleRows;
    const uint4 a = gUptDecalRows[row], b = gUptDecalRows[row+1u], c = gUptDecalRows[row+2u];
    const float3 p0 = asfloat(a.xyz);
    const float3 ab = asfloat(b.xyz)-p0, ac = asfloat(c.xyz)-p0;
    const float u = sqrt(RcpRandom(seed,0u,2u)), v = RcpRandom(seed,0u,3u);
    const float3 bary = float3(1.0-u,u*v,u*(1.0-v));
    const float3x4 affine = float3x4(asfloat(gUptDecalRows[draw]),asfloat(gUptDecalRows[draw+1u]),
        asfloat(gUptDecalRows[draw+2u]));
    const float3 position = mul(affine,float4(p0+ab*bary.y+ac*bary.z,1.0));
    const float3 segment = position-receiver.pos;
    const float distance2 = dot(segment,segment);
    if (!(distance2>0.0) || !isfinite(distance2)) return 0.0;
    const float3 wi = segment*rsqrt(distance2);
    // Doom's front is cross(ac,ab). The generated reversed copy therefore
    // has disjoint receiver support when the material was lowered to front cull.
    const float3 geometric = normalize(cross(mul(affine,float4(ac,0)),mul(affine,float4(ab,0))));
    const float side = dot(geometric,-wi);
    const uint cull = receipt.w;
    if ((cull==0u && side<=0.0) || (cull==1u && side>=0.0)) return 0.0;
    const float3 diffuse = RcpEvalLobe(receiver,wi,RcpDiffuse);
    if (!any(diffuse>0.0)) return 0.0;

    const uint light = base+1u+receipt.z*kSpectrumSpillLightRows;
    const Light stage = {asfloat(gUptDecalRows[light]),asfloat(gUptDecalRows[light+1u]),
        asfloat(gUptDecalRows[light+2u]),asfloat(gUptDecalRows[light+3u]),
        asfloat(gUptDecalRows[light+4u]),asfloat(gUptDecalRows[light+5u]),
        asfloat(gUptDecalRows[light+6u]),gUptDecalRows[light+7u]};
    float2 projectionUv;
    float falloffZ;
    if (!SpectrumProject(stage,position,projectionUv,falloffZ)) return 0.0;
    const uint4 n0 = gUptDecalRows[row+3u], n1 = gUptDecalRows[row+4u], n2 = gUptDecalRows[row+5u];
    float3 normal = normalize(mul(affine,float4(asfloat(n0.xyz)*bary.x+
        asfloat(n1.xyz)*bary.y+asfloat(n2.xyz)*bary.z,0.0)));
    if (cull==2u && side<0.0) normal = -normal;
    const float nl = saturate(dot(normal,normalize(stage.origin.xyz-position)));
    if (!(nl>0.0)) return 0.0;

    const float3 incident = SpectrumIncident(stage,RcpSpectrumTexel(stage.images.x,projectionUv,2u).rgb,
        RcpSpectrumTexel(stage.images.y,float2(falloffZ,0.5),1u).rgb);
    if (!any(incident>0.0)) return 0.0;
    const uint lobeRow = draw+3u;
    const Lobe lobe = {asfloat(gUptDecalRows[lobeRow]),asfloat(gUptDecalRows[lobeRow+1u]),
        asfloat(gUptDecalRows[lobeRow+2u]),gUptDecalRows[lobeRow+3u]};
    const float4 uv01 = asfloat(gUptDecalRows[row+6u]);
    const float2 uv = uv01.xy*bary.x+uv01.zw*bary.y+asfloat(uint2(n1.w,n2.w))*bary.z;
    const float3 vertex = SpectrumVertexColor(b.w)*bary.x+SpectrumVertexColor(c.w)*bary.y+
        SpectrumVertexColor(n0.w)*bary.z;
    const float3 art = SpectrumDecodeLobe(lobe.image.y,
        RcpSpectrumTexel(lobe.image.x,SpectrumArtUv(lobe,uv),lobe.image.z));
    const float3 emission = SpectrumDiffuse(lobe,art,vertex,nl)*incident*asfloat(header.w);
    // The draw has probability area*incidentPeak/totalWeight. The nested
    // triangle area distribution makes its conditional density 1/area.
    const float geometry = abs(side)/distance2;
    const float3 result = diffuse*emission*(geometry*totalWeight/distribution.z);
    if (!RcpFinite(result) || !any(result>0.0)) return 0.0;
    // This endpoint isn't in the AS. Trace to the true art position: the
    // usual emitter offset could jump across an opaque backing near a mark.
    return RcpVisible(receiver.pos,receiver.ng,position,geometric,true,true,false) ? result : float3(0.0);
}
