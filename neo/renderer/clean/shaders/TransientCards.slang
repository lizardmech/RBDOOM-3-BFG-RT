// SPDX-License-Identifier: GPL-3.0-or-later
#include "OrdinaryGlassShared.hlsli"
#include "upt_receiver_flags.hlsli"

[[vk::binding(0,0)]] ByteAddressBuffer vertices;
[[vk::binding(1,0)]] ConstantBuffer<GlassView> view;
[[vk::binding(2,0)]] Texture2DArray<uint4> receiver;
[[vk::binding(3,0)]] Texture2D<float> paneDepth;
[[vk::binding(4,0)]] SamplerState repeatSampler;
[[vk::binding(5,0)]] SamplerState clampSampler;
[[vk::binding(9,0)]] SamplerState blackBorderSampler;
[[vk::binding(6,0)]] Texture2D<float4> layer;
#if CARD_EXTENDED
[[vk::binding(10,0)]] Texture2D<float4> transmissionLayer;
#endif
#if CARD_HDR16
[[vk::binding(7,0), vk::image_format("rgba16f")]] RWTexture2D<float4> beauty;
#else
[[vk::binding(7,0), vk::image_format("rgba32f")]] RWTexture2D<float4> beauty;
#endif
[[vk::binding(0,1)]] Texture2D<float4> materialTextures[];
struct PointStage {
    float4 s, t, falloff, projectedS, projectedT;
    float4 origin, rgb;
    uint4 images;
};
[[vk::binding(11,0)]] StructuredBuffer<PointStage> interactionLights;
struct CardPush {
    uint4 words;
    float4 light, stage, bumpS, bumpT;
    uint4 interaction, lightIndices;
};
[[vk::push_constant]] ConstantBuffer<CardPush> push;
#define draw push.words

struct CardVertex {
    float4 clip : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : TEXCOORD1;
    float depth : TEXCOORD2;
    float3 world : TEXCOORD3;
    float3 normal : TEXCOORD4;
    float4 tangent : TEXCOORD5;
    float2 bumpUv : TEXCOORD6;
};

CardVertex cardVs(uint vertex : SV_VertexID)
{
    const uint base = (draw.x + vertex) * 72u;
    const float3 position = asfloat(vertices.Load3(base)) - view.origin.xyz;
    const float depth = dot(position, view.forward.xyz);
    const float nearPlane = (draw.z & 32u) != 0u ? max(view.extent.z, kGlassCoverageNear) : kGlassCoverageNear;
    CardVertex output;
    output.clip = float4(-dot(position, view.left.xyz) / view.forward.w,
                          dot(position, view.up.xyz) / view.left.w, depth - nearPlane, depth);
    output.clip.xy += 2.0 * view.jitter.zw * float2(1,-1) * depth / view.extent.xy;
    output.uv = asfloat(vertices.Load2(base + 12u));
    output.color = asfloat(vertices.Load4(base + 20u));
    output.depth = depth;
    output.world = position;
    output.normal = 0.0;
    output.tangent = 0.0;
    output.bumpUv = 0.0;
    if ((draw.z & (16384u|32768u)) != 0u) {
        // Lit vertices store the untransformed coordinates for the bump
        // separately from the independently transformed lobe UV.
        output.normal = asfloat(vertices.Load3(base + 36u));
        output.tangent = asfloat(vertices.Load4(base + 48u));
        const float3 uv = float3(asfloat(vertices.Load2(base + 64u)),1.0);
        output.bumpUv = float2(dot(push.bumpS.xyz,uv),dot(push.bumpT.xyz,uv));
    }
    return output;
}

bool cardVisible(float depth, float2 pixel, bool weapon)
{
    const float2 screen = (pixel - view.jitter.zw) / view.extent.xy;
    const float2 coord = screen * view.source.xy + view.jitter.xy - 0.5;
    const int2 lo = int2(floor(coord + 0.001));
    const int2 hi = int2(ceil(coord - 0.001));
    float3 planePoint = 0.0, planeNormal = 0.0;
    bool plane = !weapon && any(lo != hi) && all(lo >= 0) && all(hi < int2(view.source.xy));
    bool blocked = false;
    for (int y=lo.y;y<=hi.y;++y) for (int x=lo.x;x<=hi.x;++x) {
        const int2 q = clamp(int2(x,y), int2(0), int2(view.source.xy)-1);
        const uint control = receiver.Load(int4(q,3,0)).w;
        if ((control & 1u) == 0u) { plane = false; continue; }
        const bool receiverWeapon = (control & UPT_RECEIVER_DEPTH_HACK) != 0u;
        const float3 point = asfloat(receiver.Load(int4(q,0,0)).xyz);
        const float z = dot(point-view.origin.xyz,view.forward.xyz);
        const float n = view.extent.z;
        if (weapon == receiverWeapon) blocked |= depth >= z + (weapon ? 0.004 : -0.02);
        else blocked |= (weapon ? 0.25 : 1.0)*(0.999-n/depth) >=
            (receiverWeapon ? 0.25 : 1.0)*(0.999-n/z);
        plane = plane && !receiverWeapon && isfinite(z) && z > 0.0;
        if (plane) {
            const float3 normal = asfloat(receiver.Load(int4(q,1,0)).xyz);
            plane = abs(dot(normal,normal)-1.0) < 1e-3;
            if (all(q==lo)) { planePoint=point; planeNormal=normal; }
            else plane = plane && LateSameReceiverPlane(planePoint,planeNormal,point,normal);
        }
    }
    if (plane) {
        const float2 ndc = 2.0*screen-1.0;
        const float3 ray = view.forward.xyz - ndc.x*view.forward.w*view.left.xyz -
                                             ndc.y*view.left.w*view.up.xyz;
        const float denominator = dot(planeNormal,ray);
        if (abs(denominator)>=1e-3) {
            const float z = dot(planeNormal,planePoint-view.origin.xyz)/denominator;
            if (isfinite(z) && z>0.0) return depth<z-0.02;
        }
    }
    return !blocked;
}

float4 cardTexture(uint index, uint flags, float2 uv)
{
    const uint image = NonUniformResourceIndex(index);
    if ((flags & 2u) != 0u) return materialTextures[image].Sample(repeatSampler,uv);
    if ((flags & 256u) != 0u) return materialTextures[image].Sample(blackBorderSampler,uv);
    return materialTextures[image].Sample(clampSampler,uv);
}

float4 cardLinear(float4 value)
{
    return lerp(value/12.92,pow((value+0.055)/1.055,2.4),step(0.04045,value));
}

float3 interactionColor(CardVertex vertex, float4 texel, bool front)
{
    const bool diffuse = (draw.z & 16384u) != 0u;
    const float face = front ? 1.0 : -1.0;
    float3 n = normalize(vertex.normal)*face;
    if (push.interaction.x != 0xffffffffu) {
        const float2 xy = cardTexture(push.interaction.x,push.interaction.y,vertex.bumpUv).wy*2.0-1.0;
        const float3 t = normalize(vertex.tangent.xyz-n*dot(n,vertex.tangent.xyz));
        const float3 b = cross(n,t) * vertex.tangent.w * face;
        n = normalize(t*xy.x+b*xy.y+n*sqrt(abs(1.0-dot(xy,xy))));
    }
    const float3 v = normalize(-vertex.world);
    const float4 world = float4(vertex.world+view.origin.xyz,1.0);
    if ((draw.z & 65536u) != 0u) {
        const float2 chroma = (texel.xy - 128.0/255.0)/(1.0+texel.z*31.875);
        texel.rgb = saturate(texel.w+float3(chroma.x-chroma.y,chroma.y,-chroma.x-chroma.y));
    }

    float3 response = cardLinear(saturate(texel)).rgb;
    float roughness = 1.0;
    if (!diffuse) {
        // Native legacy specular-to-roughness conversion.
        const float luma = dot(texel.rgb,float3(.2125,.7154,.0721));
        const float contrast = saturate((luma-.214)/(1.0-.214))+saturate(luma/.214)-1.0;
        float f0 = .04*exp2(2.0*contrast);
        const float brightness = cardLinear(float4(2.0*luma)).x;
        const float exponent = max(0.0,8.0*brightness/f0-2.0);
        f0 *= min(1.0,brightness/(f0*.25));
        roughness = sqrt(2.0/(exponent+2.0));
        if (1.0-roughness < .7) response = float3(f0);
        roughness = sqrt(roughness);
    }

    float3 sum = 0.0;
    for (uint i=0;i<4u;++i) {
        const uint index = push.lightIndices[i];
        if (index == 0xffffffffu) break;
        const PointStage light = interactionLights[index];
        const float3 box = float3(dot(light.s,world),dot(light.t,world),dot(light.falloff,world));
        if (any(box < 0.0) || any(box > 1.0)) continue;
        const float3 l = normalize(light.origin.xyz-world.xyz);
        const float nl = saturate(dot(n,l));
        if (!(nl > 0.0)) continue;
        float weight = nl;
        if (!diffuse) {
            const float3 h = normalize(l+v);
            const float nh = saturate(dot(n,h));
            const float lh = saturate(dot(l,h));
            float r4 = roughness*roughness;
            r4 *= r4;
            const float d = 1.0+nh*nh*(r4-1.0);
            weight *= r4/max(1e-8,4.0*d*d*lh*lh*(roughness+.5));
        }
        const float2 uv = float2(dot(light.projectedS,world),dot(light.projectedT,world));
        const float3 projection = materialTextures[NonUniformResourceIndex(light.images.x)].Sample(blackBorderSampler,uv).rgb;
        const float3 falloff = materialTextures[NonUniformResourceIndex(light.images.y)].Sample(clampSampler,float2(box.z,.5)).rgb;
        sum += weight * light.rgb.xyz * cardLinear(float4(saturate(projection*falloff),1.0)).rgb;
    }
    return sum*response*vertex.color.rgb;
}

float4 sampleCard(CardVertex vertex, bool front)
{
    if ((!front && (draw.z & 8u) != 0u) || (front && (draw.z & 16u) != 0u))
        discard;
    const bool weapon = (draw.z & 32u) != 0u;
    // Convert the native clip-Z-only translation to an equivalent axial depth
    // for comparisons against the accepted opaque surface, weapon and pane.
    float depth = vertex.depth;
    if (push.stage.y != 0.0) {
        const float n = push.stage.x;
        const float projectionScale = weapon ? 0.25 : 1.0;
        const float biasedNear = n + push.stage.y / projectionScale;
        if (biasedNear <= 0.0 || 0.999*depth < biasedNear) discard;
        depth *= n / biasedNear;
    }
    if (!cardVisible(depth,vertex.clip.xy,weapon)) discard;
    if (draw.w != 0u) {
        const float stored = paneDepth.Load(int3(uint2(vertex.clip.xy),0));
        const float z = kGlassCoverageNear / (1.0-stored);
        const float n = view.extent.z;
        const bool behind = stored<1.0 && (weapon ?
            0.25*(0.999-n/depth) >= 0.999-n/z : depth>=z);
        if (behind != (draw.w==1u)) discard;
    }
    const float4 texel = cardTexture(draw.y,draw.z,vertex.uv);
    if ((draw.z & (16384u|32768u)) != 0u) return float4(interactionColor(vertex,texel,front),0.0);
    if ((draw.z & 128u) != 0u && texel.a*push.stage.w < push.stage.z) discard;
    // The native world texture_color shader converts all four channels
    // after filtering, modulation and the alpha test. Alpha-free additive
    // and inverse RGB still ignore source alpha in their RGB blend factors.
    const float4 value = saturate(texel * vertex.color);
    return cardLinear(value);
}

#if CARD_EXTENDED
struct CardTargets {
    float4 contribution : SV_Target0;
    float4 transmission : SV_Target1;
};

CardTargets cardPs(CardVertex vertex, bool front : SV_IsFrontFace)
{
    const float4 source = sampleCard(vertex,front);
    CardTargets outputs;
    outputs.contribution = float4(source.rgb*push.light.rgb,source.a);
    // Both targets use identical blend state. Zero a channel's source term
    // for transmission, unless the source defines the inverse RGB factor.
    outputs.transmission = float4((draw.z & 512u) != 0u ? source.rgb : float3(0.0),source.a);
    return outputs;
}
#else
float4 cardPs(CardVertex vertex, bool front : SV_IsFrontFace) : SV_Target0
{
    const float4 source = sampleCard(vertex,front);
    const bool smoke = (draw.z & 1u) != 0u;
    return float4(source.rgb * push.light.rgb * (smoke || (draw.z & 64u) != 0u ? source.a : 1.0),
                  smoke ? source.a : 0.0);
}

#endif

float4 clearVs(uint vertex : SV_VertexID) : SV_Position
{
    const float2 xy = float2((vertex << 1u) & 2u, vertex & 2u);
    return float4(2.0*xy-1.0,0.0,1.0);
}

#if CARD_EXTENDED
CardTargets clearPs()
{
    CardTargets outputs;
    outputs.contribution = 0.0;
    outputs.transmission = float4(1.0,1.0,1.0,0.0);
    return outputs;
}
#else
float4 clearPs() : SV_Target0 { return 0.0; }
#endif

[numthreads(8,8,1)]
void resolveCards(uint3 tid : SV_DispatchThreadID)
{
    uint2 pixel = tid.xy + draw.xy;
    if (any(pixel >= draw.zw)) return;
    const float4 contribution = layer.Load(int3(pixel,0));
#if CARD_EXTENDED
    const float3 transmission = transmissionLayer.Load(int3(pixel,0)).rgb;
#else
    const float3 transmission = float3(1.0-contribution.a);
#endif
    if (!any(contribution.rgb) && all(transmission==1.0)) return;
    float4 color = beauty[pixel];
    color.rgb = contribution.rgb + transmission*color.rgb;
    beauty[pixel] = color;
}
