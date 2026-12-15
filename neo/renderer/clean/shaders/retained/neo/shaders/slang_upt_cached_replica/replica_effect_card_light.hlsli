// SPDX-License-Identifier: GPL-3.0-or-later

static const uint kEffectCardRows = 9u;
static const uint kEffectCardStageRows = 4u;

float4 RcpEffectCardLinear(float4 encoded)
{
    return select(encoded <= 0.04045,encoded/12.92,pow((encoded+0.055)/1.055,2.4));
}

float4 RcpEffectCardColor(uint packed)
{
    return float4(uint4(packed,packed>>8,packed>>16,packed>>24)&255u)/255.0;
}

float3 RcpEffectCardEmission(uint stage, uint count, float2 uv, float4 vertex)
{
    float3 emission = 0.0;
    for (uint i=0u; i<count; ++i,stage+=kEffectCardStageRows) {
        const uint4 binding = gUptDecalRows[stage];
        const float4 s = asfloat(gUptDecalRows[stage+1u]);
        const float4 t = asfloat(gUptDecalRows[stage+2u]);
        const float4 color = float4(s.w,t.w,asfloat(gUptDecalRows[stage+3u].x),asfloat(binding.w));
        const float3 st = float3(uv,1.0);
        const float4 texel = RcpSpectrumTexel(binding.x,float2(dot(s.xyz,st),dot(t.xyz,st)),
            (binding.y>>4)&3u);
        if (texel.a*color.a<asfloat(binding.z)) continue;
        const uint mode = (binding.y>>2)&3u;
        const float4 value = RcpEffectCardLinear(saturate(texel*color*
            (mode==1u ? vertex : (mode==2u ? 1.0-vertex : 1.0))));
        const uint blend = binding.y&3u;
        if (blend==3u) emission *= 1.0-value.rgb;
        else if (blend==2u) emission *= 1.0-value.a;
        else emission += value.rgb*(blend==1u ? value.a : 1.0);
    }
    return emission;
}

float3 RcpFreshEffectCardLight(uint2 pixel,Upt04PrimarySurfaceRecord primary)
{
    const uint base = gRcpNative.effectCards.x;
    if (base==0u || !RcpNativeEmissionEnabled() || !RcpNativeDirectEnabled() ||
        !(gUpt04Control.emissiveScale>0.0) || RcpReflectionDomain() ||
        gRcpSettings.depth==0u || (primary.materialAndSurface.z&0x40000u)!=0u) return 0.0;
    const uint4 header = gUptDecalRows[base];
    const uint index = pixel.y*RcpDimensions().x+pixel.x;
    const RcpSurface receiver = RcpSurfaceFromPrimary(primary,index);
    if (!receiver.valid || header.x==0u) return 0.0;

    const uint seed = RcpHash(index^RcpHash(gRcpSettings.frame)^0x8ebcd735u);
    const float total = asfloat(header.z);
    const float target = RcpRandom(seed,0u,0u)*total;
    uint lo = 0u, hi = header.x-1u;
    while (lo<hi) {
        const uint mid = (lo+hi)/2u;
        const float end = asfloat(gUptDecalRows[base+1u+mid*kEffectCardRows+8u].w);
        if (target<end) hi=mid;
        else lo=mid+1u;
    }
    const uint row = base+1u+lo*kEffectCardRows;
    const uint4 policy = gUptDecalRows[row+7u];
    const float4 geometry = asfloat(gUptDecalRows[row+8u]);
    const float previous = lo==0u ? 0.0 : asfloat(gUptDecalRows[row+8u-kEffectCardRows].w);
    const float cardWeight = geometry.w-previous;
    if (!(cardWeight>0.0)) return 0.0;
    float3 p[4];
    const uint shape = policy.y&3u;
    if (shape==0u) {
        [unroll] for (uint i=0u;i<4u;++i) p[i]=asfloat(gUptDecalRows[row+i].xyz);
    } else if (shape==1u) {
        const float3 forward = geometry.xyz-receiver.pos;
        if (!(dot(forward,forward)>1.e-8)) return 0.0;
        const float3 axis = normalize(forward);
        const float3 upRef = abs(axis.z)<0.999 ? float3(0,0,1) : float3(0,1,0);
        const float3 left = normalize(cross(upRef,axis));
        const float3 up = cross(axis,left);
        [unroll] for (uint i=0u;i<4u;++i) {
            const float2 delta = asfloat(gUptDecalRows[row+i].yz)-geometry.yz;
            p[i] = geometry.xyz+delta.x*left+delta.y*up;
        }
    } else {
        const float3 center = 0.25*(asfloat(gUptDecalRows[row].xyz)+asfloat(gUptDecalRows[row+1u].xyz)+
            asfloat(gUptDecalRows[row+2u].xyz)+asfloat(gUptDecalRows[row+3u].xyz));
        const float3 lateral = cross(geometry.xyz,center-receiver.pos);
        if (!(dot(lateral,lateral)>1.e-16)) return 0.0;
        const float3 width = normalize(lateral);
        [unroll] for (uint i=0u;i<4u;++i) {
            const float4 vertex = asfloat(gUptDecalRows[row+i]);
            p[i] = vertex.xyz+vertex.w*width;
        }
    }
    const uint tri = policy.y>>4;
    const uint3 ids0 = uint3(tri,tri>>2,tri>>4)&3u;
    const uint3 ids1 = uint3(tri>>6,tri>>8,tri>>10)&3u;
    const float3 n0 = cross(p[ids0.z]-p[ids0.x],p[ids0.y]-p[ids0.x]);
    const float3 n1 = cross(p[ids1.z]-p[ids1.x],p[ids1.y]-p[ids1.x]);
    const float double0 = length(n0), double1 = length(n1);
    const float area = (double0+double1)*0.5;
    if (!(area>0.0)) return 0.0;
    const bool first = RcpRandom(seed,0u,1u)*(double0+double1)<double0;
    const uint3 ids = first ? ids0 : ids1;
    const float3 n = first ? n0/double0 : n1/double1;
    const float u = sqrt(RcpRandom(seed,0u,2u)), v = RcpRandom(seed,0u,3u);
    const float3 bary = float3(1.0-u,u*v,u*(1.0-v));
    const float3 position = p[ids.x]*bary.x+p[ids.y]*bary.y+p[ids.z]*bary.z;
    const float3 delta = position-receiver.pos;
    const float distance2 = dot(delta,delta);
    if (!(distance2>0.0) || !isfinite(distance2)) return 0.0;
    const float3 wi = delta*rsqrt(distance2);
    const float side = dot(n,-wi);
    const uint cull = (policy.y>>2)&3u;
    if ((cull==0u && side<=0.0) || (cull==1u && side>=0.0) || side==0.0) return 0.0;
    const float3 response = RcpEvalLobe(receiver,wi,RcpDiffuse);
    if (!any(response>0.0)) return 0.0;

    const float4 uv01 = asfloat(gUptDecalRows[row+4u]), uv23 = asfloat(gUptDecalRows[row+5u]);
    const float2 uvs[4] = {uv01.xy,uv01.zw,uv23.xy,uv23.zw};
    const float2 uv = uvs[ids.x]*bary.x+uvs[ids.y]*bary.y+uvs[ids.z]*bary.z;
    const uint4 colors = gUptDecalRows[row+6u];
    const float4 vertex = RcpEffectCardColor(colors[ids.x])*bary.x+
        RcpEffectCardColor(colors[ids.y])*bary.y+RcpEffectCardColor(colors[ids.z])*bary.z;
    const float3 artwork = RcpEffectCardEmission(base+header.y+policy.x,policy.w,uv,vertex);
    // Same linear radiance calibration as a textured opaque emitter. The
    // area is the reciprocal conditional density, with no sphere normalization.
    const float gain = 1.75*gUpt04Control.emissiveScale*asfloat(policy.z);
    const float3 result = response*artwork*(gain*(area*total/cardWeight)*abs(side)/distance2);
    if (!RcpFinite(result) || !any(result>0.0)) return 0.0;
    return RcpVisible(receiver.pos,receiver.ng,position,n,true,true,false) ? result : float3(0.0);
}
