#include "OrdinaryGlassShared.hlsli"

[[vk::binding(0,0)]] ByteAddressBuffer vertices;
[[vk::binding(1,0)]] ByteAddressBuffer draws;
[[vk::binding(2,0)]] ConstantBuffer<GlassView> view;
[[vk::binding(3,0)]] SamplerState repeatSampler;
[[vk::binding(4,0)]] SamplerState clampSampler;
[[vk::binding(0,1)]] Texture2D<float4> materialTextures[];
[[vk::push_constant]] ConstantBuffer<uint> pane;

struct CoverageVertex {
    float4 clip : SV_Position;
    nointerpolation uint key : TEXCOORD0;
    nointerpolation uint flags : TEXCOORD1;
    float2 uv : TEXCOORD2;
    nointerpolation uint mask : TEXCOORD3;
};

CoverageVertex vsMain(uint vertex : SV_VertexID)
{
    const GlassDraw draw = draws.Load<GlassDraw>(pane * kGlassDrawBytes);
    const GlassVertex local = vertices.Load<GlassVertex>((draw.mesh.x + vertex) * 48u);
    const float3 p = GlassTransform(draw, local.position, 1.0) - view.origin.xyz;
    const float d = dot(p, view.forward.xyz);
    CoverageVertex v;
    v.clip = float4(-dot(p, view.left.xyz) / view.forward.w,
                     dot(p, view.up.xyz) / view.left.w, d - kGlassCoverageNear, d);
    v.clip.xy += 2.0 * view.jitter.zw * float2(1,-1) * d / view.extent.xy;
    v.key = (pane << 16u) + vertex / 3u + 1u;
    v.flags = draw.coverageControl.w;
    v.uv = local.uv;
    v.mask = draw.mesh.y;
    return v;
}

uint psMain(CoverageVertex v, bool front : SV_IsFrontFace) : SV_Target0
{
    // The native model already contains reversed triangles with their own
    // tangents. Select the raster-facing copy before the private depth test.
    if ((!front && (v.flags & 16u) != 0u) || (front && (v.flags & 64u) != 0u))
        discard;
    // Reject clipped texels before they can win the private pane depth test.
    if (v.mask != ~0u) {
        const uint drawOffset = ((v.key - 1u) >> 16u) * kGlassDrawBytes;
        const float3 st = float3(v.uv, 1.0);
        const float2 uv = float2(dot(st, asfloat(draws.Load3(drawOffset + 80u))),
                                dot(st, asfloat(draws.Load3(drawOffset + 92u))));
        const float2 alpha = asfloat(draws.Load2(drawOffset + 64u));
        const uint index = NonUniformResourceIndex(v.mask);
        const float texel = (v.flags & 1u) != 0u
            ? materialTextures[index].Sample(repeatSampler, uv).a
            : materialTextures[index].Sample(clampSampler, uv).a;
        clip(texel * alpha.y - alpha.x);
    }
    return v.key;
}
