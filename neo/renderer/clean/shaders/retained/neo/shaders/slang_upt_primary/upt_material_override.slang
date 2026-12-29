#if UPT_COMPILED_DECALS
import upt_material_response;
[[vk::binding(575,3)]] ByteAddressBuffer gUptMaterialOverrides;

// Dynamic interactions, fallback albedo, sky, and special light/dissolve bodies
// do not have a single fixed BRDF texture recipe.
public bool UptMaterialMapCompatible(uint flags)
{
    return (flags & (0x80u | 0x40000u | 0x200000u | 0x04000000u | 0x08000000u | 0x10000000u)) == 0u;
}

// Keep the row layout in step with gpu::MaterialEditRowStart/Bytes.
uint UptMaterialEditRow(uint key) { return 16u + 48u * key; }

public bool UptHasCutoutShadowEdits() { return (gUptMaterialOverrides.Load(0u) & 4u) != 0u; }

public uint UptCutoutShadowMode(uint key)
{
    if (key == 0u) return 0u;
    return (gUptMaterialOverrides.Load(UptMaterialEditRow(key) + 12u) >> 3u) & 3u;
}

float3 UptMaterialMapTexel(uint offset, uint width, int2 pixel)
{
    const uint word = gUptMaterialOverrides.Load(offset + 4u * (uint(pixel.y) * width + uint(pixel.x)));
    return float3(word & 255u, (word >> 8u) & 255u, (word >> 16u) & 255u) / 255.0f;
}

float3 UptSampleMaterialMap(uint4 mapRow, float2 uv)
{
    const int2 size = int2(mapRow.yz);
    const float2 center = frac(uv) * float2(size) - 0.5f;
    const int2 lo = (int2(floor(center)) + size) % size;
    const int2 hi = (lo + 1) % size;
    const float2 f = frac(center);
    return lerp(lerp(UptMaterialMapTexel(mapRow.x, mapRow.y, lo),
                     UptMaterialMapTexel(mapRow.x, mapRow.y, int2(hi.x, lo.y)), f.x),
                lerp(UptMaterialMapTexel(mapRow.x, mapRow.y, int2(lo.x, hi.y)),
                     UptMaterialMapTexel(mapRow.x, mapRow.y, hi), f.x), f.y);
}

public float3 UptEditBaseColor(uint key, uint flags, float2 uv, float3 color, out bool overridden)
{
    overridden = false;
    if (key == 0u) return color;
    const uint active = gUptMaterialOverrides.Load(0u);
    if ((active & 2u) == 0u) return color;
    const uint row = UptMaterialEditRow(key);
    const uint4 edit = gUptMaterialOverrides.Load4(row);
    const uint4 albedo = gUptMaterialOverrides.Load4(row + 32u);
    const bool bitmap = albedo.x != 0u && UptMaterialMapCompatible(flags) && all(isfinite(uv));
    const float3 base = bitmap ? UptSampleMaterialMap(albedo, uv) : color;
    const uint strength = edit.z & 65535u;
    overridden = bitmap || strength != 0u;
    if (strength == 0u || (bitmap && (edit.w & 4u) == 0u)) return base;
    const float3 rgb = float3(edit.y & 255u, (edit.y >> 8u) & 255u, (edit.y >> 16u) & 255u) / 255.0f;
    const float weight = float(strength) / 65535.0f;
    switch (edit.z >> 16u) {
        case 1u: return base + weight * (base * rgb - base);
        case 2u: return base + weight * (max(base, rgb) - base);
        case 3u: return base + weight * (min(base, rgb) - base);
        default: return base + weight * (rgb - base);
    }
}

public void UptApplyMaterialOverride(uint key, uint flags, float2 uv, float3 inputBase,
    inout float3 base, inout float3 specularF0, inout float roughness)
{
    if (key == 0u || (gUptMaterialOverrides.Load(0u) & 1u) == 0u) return;
    const uint row = UptMaterialEditRow(key);
    const uint4 edit = gUptMaterialOverrides.Load4(row);
    const uint4 response = gUptMaterialOverrides.Load4(row + 16u);
    const bool bitmap = response.x != 0u && UptMaterialMapCompatible(flags) && all(isfinite(uv));
    const bool useRoughness = (edit.x & 1u) != 0u && (!bitmap || (edit.w & 1u) != 0u);
    const bool useMetalness = (edit.x & 2u) != 0u &&
        (!bitmap || (response.w & 1u) == 0u || (edit.w & 2u) != 0u);
    // response.w uses MaterialResponseFlags in PtMaterialMaps.inl.
    // A validated native estimate masks text R without sampling bitmap R.
    const bool sampleRoughness = bitmap && !useRoughness && (response.w & 4u) == 0u;
    const bool sampleMetalness = bitmap && !useMetalness && (response.w & 1u) != 0u;
    bool applyMetal = sampleMetalness;
    float metalness = 0.0f;
    if (sampleRoughness || sampleMetalness) {
        const float2 value = UptSampleMaterialMap(response, uv).xy;
        if (sampleRoughness) roughness = UptAuthoredRoughness(value.x);
        metalness = value.y;
    }
    if (useRoughness) roughness = float((edit.x >> 2u) & 32767u) / 32767.0f;
    if (useMetalness) {
        applyMetal = true;
        metalness = float(edit.x >> 17u) / 32767.0f;
    }
    if (applyMetal) {
        const float3 color = saturate(inputBase);
        base = color * (1.0f - metalness);
        specularF0 = lerp(float3(0.04f), color, metalness);
    }
}
#endif
