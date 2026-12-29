// SPDX-License-Identifier: GPL-3.0-or-later
// Keep authored perceptual roughness through hit classification. The mirror
// path needs exact zero. Finite GGX evaluation and sampling guard alpha later.
public float UptAuthoredRoughness(float red)
{
    return saturate(red);
}

public void UptApplyRmao(float2 rm, inout float3 base, out float3 f0, out float roughness)
{
    roughness = UptAuthoredRoughness(rm.x);
    float metalness = saturate(rm.y);
    f0 = lerp(float3(0.04f), saturate(base), metalness);
    base *= 1.0f - metalness;
}

public float UptArtworkLinear1(float c)
{
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
public float3 UptArtworkLinear3(float3 c)
{
    return float3(UptArtworkLinear1(c.r), UptArtworkLinear1(c.g), UptArtworkLinear1(c.b));
}

// Decode diffuse artwork after editing, before splitting diffuse and metallic
// reflectance. The legacy specular estimate is independent of base color.
// Keep this out of texture reads shared with alpha keys and emission.
public float3 UptBsdfBaseColor(float3 color, bool encodedArtwork)
{
    if (encodedArtwork)
        return UptArtworkLinear3(saturate(color));
    return color;
}

// Same legacy response for camera and continuation rays. Match
// LegacyMapRoughness in PtMaterialMaps.inl. Only the input texel is UNORM.
// The doubled brightness must retain its full [0,2] range.
public void UptLegacyPBRFromSpecmap(float3 specMap, out float3 F0, out float roughness)
{
    const float specLum = dot(float3(0.2125, 0.7154, 0.0721), specMap);
    F0 = float3(0.04, 0.04, 0.04);
    const float contrastMid = 0.214;
    const float contrastAmount = 2.0;
    float contrast = saturate((specLum - contrastMid) / (1.0 - contrastMid));
    contrast += saturate(specLum / contrastMid) - 1.0;
    contrast = exp2(contrastAmount * contrast);
    F0 *= contrast;
    const float linearBrightness = UptArtworkLinear1(2.0 * specLum);
    const float specPow = max(0.0, ((8.0 * linearBrightness) / max(F0.y, 1.0e-4)) - 2.0);
    F0 *= min(1.0, linearBrightness / max(F0.y * 0.25, 1.0e-4));
    roughness = sqrt(2.0 / (specPow + 2.0));
    const float glossiness = saturate(1.0 - roughness);
    const float metallic = step(0.7, glossiness);
    const float3 glossColor = UptArtworkLinear3(specMap.rgb);
    F0 = lerp(F0, glossColor, metallic);
    // Convert GGX alpha to perceptual roughness after classification.
    roughness = sqrt(roughness);
}
