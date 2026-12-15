// SPDX-License-Identifier: GPL-3.0-or-later
#include "upt_receiver_flags.hlsli"

#include "SpectrumWritingCommon.hlsli"
struct Draw {
    float4 row0, row1, row2;
    Lobe diffuse, specular;
    uint4 mesh;
};
struct View {
    float4 origin, forward, left, up;
    float4 extent; // Width, height, near, weapon near
    float4 jitter;
};

[[vk::binding(0,0)]] ByteAddressBuffer vertices;
[[vk::binding(1,0)]] ByteAddressBuffer indices;
[[vk::binding(2,0)]] StructuredBuffer<Draw> draws;
[[vk::binding(3,0)]] StructuredBuffer<Light> lights;
[[vk::binding(4,0)]] ConstantBuffer<View> view;
[[vk::binding(5,0)]] Texture2DArray<uint4> receiver;
[[vk::binding(6,0)]] SamplerState wrapSampler;
[[vk::binding(7,0)]] SamplerState clampSampler;
[[vk::binding(8,0)]] SamplerState blackSampler;
[[vk::binding(9,0)]] Texture2D<float4> layer;
[[vk::binding(10,0), vk::image_format("rgba32f")]] RWTexture2D<float4> beauty;
[[vk::binding(0,1)]] Texture2D<float4> textures[];
struct Push { uint4 words; };
[[vk::push_constant]] ConstantBuffer<Push> parameters;
#define push parameters.words

struct Vertex {
    float4 clip : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float3 color : TEXCOORD3;
};

float3 Transform(Draw d, float3 p, float w) {
    float4 v = float4(p,w);
    return float3(dot(d.row0,v),dot(d.row1,v),dot(d.row2,v));
}

Vertex spectrumVs(uint vertex : SV_VertexID) {
    Draw d = draws[push.x];
    uint offset = (d.mesh.x + indices.Load((d.mesh.y + vertex)*4u)) * 36u;
    Vertex outVertex;
    outVertex.world = Transform(d, asfloat(vertices.Load3(offset)), 1.0);
    outVertex.normal = Transform(d, asfloat(vertices.Load3(offset + 12)), 0.0);
    outVertex.uv = asfloat(vertices.Load2(offset + 24));
    uint color = vertices.Load(offset + 32);
    outVertex.color = SpectrumVertexColor(color);
    float3 relative = outVertex.world - view.origin.xyz;
    float z = dot(relative,view.forward.xyz);
    outVertex.clip = float4(-dot(relative,view.left.xyz) / view.forward.w,
                             dot(relative,view.up.xyz) / view.left.w, z - view.extent.z,z);
    outVertex.clip.xy += 2.0 * view.jitter.xy * float2(1,-1) * z / view.extent.xy;
    return outVertex;
}

float3 SampleLobe(Lobe lobe, float2 uv) {
    const float2 st = SpectrumArtUv(lobe,uv);
    uint image = NonUniformResourceIndex(lobe.image.x);
    float4 texel;
    if (lobe.image.z == 1) texel = textures[image].Sample(clampSampler,st);
    else if (lobe.image.z == 2) texel = textures[image].Sample(blackSampler,st);
    else texel = textures[image].Sample(wrapSampler,st);
    return SpectrumDecodeLobe(lobe.image.y,texel);
}

// This is the native legacy specular-map conversion used by the raster interaction.
float3 Specular(float3 rgb, float nl, float nh, float lh) {
    float luminosity = dot(float3(.2125,.7154,.0721),rgb);
    float contrast = saturate((luminosity-.214)/(1.0-.214)) + saturate(luminosity/.214)-1.0;
    float f0 = .04 * exp2(2.0*contrast);
    float linearBrightness = SpectrumLinear(2.0*luminosity);
    float power = max(0.0,8.0*linearBrightness/f0-2.0);
    f0 *= min(1.0,linearBrightness/(f0*.25));
    float roughness = sqrt(2.0/(power+2.0));
    float3 reflectance = (1.0-roughness >= .7) ? SpectrumLinearRgb(rgb) : float3(f0);
    roughness = sqrt(roughness);
    float r2 = roughness*roughness;
    r2 *= r2;
    float d = 1.0 + nh*nh*(r2-1.0);
    return reflectance * (nl*r2/max(1e-8,4.0*d*d*lh*lh*(roughness+.5)));
}

float4 spectrumPs(Vertex vertex, bool front : SV_IsFrontFace) : SV_Target0 {
    float3 relative = vertex.world-view.origin.xyz;
    float z = dot(relative,view.forward.xyz);
    int2 pixel = int2(vertex.clip.xy);
    uint control = receiver.Load(int4(pixel,3,0)).w;
    // A valid sky aperture still has a physical first hit. Only a true miss is open.
    if ((control & 1u) != 0u) {
        float3 hit = asfloat(receiver.Load(int4(pixel,0,0)).xyz);
        float hitZ = dot(hit-view.origin.xyz,view.forward.xyz);
        if ((control & UPT_RECEIVER_DEPTH_HACK) != 0u) {
            float weaponNear = max(view.extent.w,view.extent.z);
            if (1.0-view.extent.z/z >= .25*(1.0-weaponNear/hitZ)) discard;
        } else {
            // Allow only representation error at nominally coplanar opaque depth.
            float tolerance = 4.0 * 1.1920929e-7 * max(1.0,max(abs(hit.x),max(abs(hit.y),abs(hit.z))));
            if (z > hitZ+tolerance) discard;
        }
    }
    Draw draw = draws[push.x];
    Light light = lights[draw.mesh.z];
    float2 uv;
    float zFalloff;
    if (!SpectrumProject(light,vertex.world,uv,zFalloff)) discard;
    float3 n = normalize(vertex.normal);
    if (!front && draw.mesh.w == 2u) n = -n;
    float3 wi = normalize(light.origin.xyz-vertex.world);
    float3 wo = normalize(-relative);
    float nl = saturate(dot(n,wi));
    if (nl == 0.0) discard;
    float3 projection = textures[NonUniformResourceIndex(light.images.x)].Sample(blackSampler,uv).rgb;
    float3 falloff = textures[NonUniformResourceIndex(light.images.y)].Sample(clampSampler,float2(zFalloff,.5)).rgb;
    float3 incident = SpectrumIncident(light,projection,falloff);
    float3 surface = 0.0;
    if (draw.diffuse.image.x != 0xffffffffu)
        surface += SpectrumDiffuse(draw.diffuse,SampleLobe(draw.diffuse,vertex.uv),vertex.color,nl);
    if (draw.specular.image.x != 0xffffffffu) {
        float3 h = wi+wo;
        h *= rsqrt(max(dot(h,h),1e-8));
        surface += Specular(SampleLobe(draw.specular,vertex.uv),nl,saturate(dot(n,h)),
            saturate(dot(wi,h))) * draw.specular.rgb.xyz * SpectrumVertexTint(draw.specular,vertex.color);
    }
    return float4(surface*incident,0);
}

[numthreads(8,8,1)]
void spectrumResolve(uint3 thread : SV_DispatchThreadID) {
    uint2 pixel = thread.xy+push.xy;
    if (any(pixel >= push.zw)) return;
    float3 value = layer.Load(int3(pixel,0)).rgb;
    if (any(value != 0.0)) beauty[pixel] = beauty[pixel]+float4(value,0);
}
