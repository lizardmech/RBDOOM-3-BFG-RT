// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef PT_SPECTRUM_WRITING_COMMON
#define PT_SPECTRUM_WRITING_COMMON

struct Lobe { float4 s, t, rgb; uint4 image; };
struct Light {
    float4 s, t, falloff, rotatedS, rotatedT;
    float4 origin, rgb;
    uint4 images;
};

float SpectrumLinear(float v) {
    return v <= .04045 ? v / 12.92 : pow((v + .055) / 1.055,2.4);
}

float3 SpectrumLinearRgb(float3 rgb) {
    return float3(SpectrumLinear(rgb.r),SpectrumLinear(rgb.g),SpectrumLinear(rgb.b));
}

float2 SpectrumArtUv(Lobe lobe, float2 uv) {
    const float3 p = float3(uv,1);
    return float2(dot(lobe.s.xyz,p),dot(lobe.t.xyz,p));
}

float3 SpectrumDecodeLobe(uint encoding, float4 texel) {
    if (encoding == 0) return texel.rgb;
    const float2 chroma = (texel.xy - 128.0 / 255.0) / (1.0 + texel.z * 31.875);
    return saturate(texel.w + float3(chroma.x-chroma.y,chroma.y,-chroma.x-chroma.y));
}

float3 SpectrumVertexTint(Lobe lobe, float3 rgb) {
    return lobe.image.w == 1 ? rgb : lobe.image.w == 2 ? 1.0-rgb : float3(1.0);
}

float3 SpectrumVertexColor(uint packed) {
    return float3((uint3(packed) >> uint3(0,8,16)) & 255) / 255.0;
}

bool SpectrumProject(Light light, float3 world, out float2 uv, out float z) {
    const float4 point = float4(world,1);
    const float3 box = float3(dot(light.s,point),dot(light.t,point),dot(light.falloff,point));
    z = box.z;
    uv = float2(dot(light.rotatedS,point),dot(light.rotatedT,point));
    return all(box >= 0.0) && all(box <= 1.0);
}

float3 SpectrumIncident(Light light, float3 projection, float3 falloff) {
    return SpectrumLinearRgb(saturate(projection*falloff))*light.rgb.xyz;
}

float3 SpectrumDiffuse(Lobe lobe, float3 art, float3 vertexColor, float cosine) {
    return SpectrumLinearRgb(art)*lobe.rgb.xyz*SpectrumVertexTint(lobe,vertexColor)*cosine;
}
#endif
