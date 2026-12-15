// Narrow local primary material/classifier port. See port_primary_material.py
// and before-primary-material-service for exact source provenance. No umbrella
// imports or secondary material policy. Dynamic response is supplied by caller.
import upt_scene_contract;
#if UPT_COMPILED_DECALS
import upt_material_override;
#endif
import upt_primary_geometry;
import upt_primary_texture;
public struct UptPrimaryMaterialControls {
    public float4 textureInfo, restirInfo, toyInfo;
    public float emissiveMapContrast;
    public float emissiveViewScale;
};
public struct UptPrimaryShadingInput {
    public uint materialId,materialIndex,surfaceClass,translucentSubtype,triangleClassAndFlags;
    public float2 texCoord;
    public float4 vertexColor,vertexColorAdd;
    public bool suppressArtworkDiffuse;
};
public struct UptPrimaryMaterial
{
    public uint materialId;
    public uint materialIndex;
    public uint flags;
    public float alphaCutoff;
    public float3 diffuseAlbedo;
    public float roughness;
    public float3 specularF0;
    public float opacity;
    public float3 emissiveRadiance;
    public uint emissiveTextureIndex;
};

float4 UptPrimaryMaterialTexture(UptPrimaryMaterialControls control,uint index,uint width,uint height,float2 uv,float4 fallback)
{return UptPrimarySampleTexture(index,width,height,uv,fallback,control.textureInfo);}
#if UPT_COMPILED_MERGED_RIGID
public float4 UptPrimaryDissolveTexel(UptPrimaryMaterialControls controls, uint textureIndex, float2 uv)
{
    if (textureIndex >= uint(controls.textureInfo.x) || !all(isfinite(uv))) return float4(-1.0f);
    return gUptPrimaryTextures[NonUniformResourceIndex(textureIndex)]
        .SampleLevel(gUptPrimaryMaterialSampler, frac(uv), 0.0f);
}
#endif
static const uint RT_SMOKE_MATERIAL_ADDITIVE_DECAL = 0x00000004u;
static const uint RT_SMOKE_MATERIAL_ALPHA_FROM_DIFFUSE_DARK_KEY = 0x00000100u;
static const uint RT_SMOKE_MATERIAL_ALPHA_FROM_DIFFUSE_LUMA = 0x00000040u;
static const uint RT_SMOKE_MATERIAL_ALPHA_FROM_DIFFUSE_MAGENTA_KEY = 0x00001000u;
static const uint RT_SMOKE_MATERIAL_ALPHA_TEST = 0x00000001u;
static const uint RT_SMOKE_MATERIAL_DIFFUSE_YCOCG = 0x00000002u;
static const uint RT_SMOKE_MATERIAL_EMISSIVE = 0x00000008u;
static const uint RT_SMOKE_MATERIAL_FORCE_DEBUG_ALBEDO = 0x00000080u;
static const uint RT_SMOKE_MATERIAL_OVERRIDE_ZERO_ROUGHNESS = 0x00000001u;
static const uint RT_SMOKE_MATERIAL_SKY_ENVIRONMENT = 0x00040000u;
static const uint RT_SMOKE_SURFACE_CLASS_SKINNED_DEFORMED = 2u;
static const uint RT_SMOKE_SURFACE_CLASS_TRANSLUCENT = 3u;
static const uint RT_SMOKE_TEXTURE_FLAG_TOY_FAKE_PBR_SPECULAR = 0x00000080u;
static const uint RT_SMOKE_TEXTURE_FLAG_USE_EMISSIVE_MAPS = 0x00000020u;
static const uint RT_SMOKE_TEXTURE_FLAG_USE_NORMAL_MAPS = 0x00000008u;
static const uint RT_SMOKE_TEXTURE_FLAG_USE_SPECULAR_MAPS = 0x00000010u;
static const uint RT_SMOKE_TRANSLUCENT_SUBTYPE_GUI_SCREEN = 5u;
static const uint RT_SMOKE_TRANSLUCENT_SUBTYPE_OBJECT_GLASS = 1u;
static const uint RT_SMOKE_TRANSLUCENT_SUBTYPE_PORTAL_WINDOW = 4u;
static const uint RT_SMOKE_TRANSLUCENT_SUBTYPE_SMOKE_PARTICLE = 2u;
static const uint RT_SMOKE_TRIANGLE_EMISSIVE_STAGE_OFF = 0x00040000u;



static const uint RT_MATCLASS_ROUTE_REAL_PBR_RMAO = 1u;
static const uint RT_MATCLASS_ROUTE_LEGACY_SPEC_GLOSS = 2u;
static const uint RT_MATCLASS_ROUTE_SURFACE_TYPE_FALLBACK = 3u;
static const uint RT_MATCLASS_ROUTE_SHIFT = 10u;
static const uint RT_MATCLASS_ROUTE_MASK = 0x0fu;
static const uint RT_MATCLASS_NORMAL_DECODE_NONE = 0u;
static const uint RT_MATCLASS_NORMAL_DECODE_RGB8_RG = 1u;
static const uint RT_MATCLASS_NORMAL_DECODE_COMPRESSED_WY = 2u;
static const uint RT_MATCLASS_NORMAL_DECODE_SHIFT = 18u;
static const uint RT_MATCLASS_NORMAL_DECODE_MASK = 0x03u;
static const uint RT_MATCLASS_SURFACE_CLASS_METAL = 1u;
static const uint RT_MATCLASS_SURFACE_CLASS_RICOCHET = 9u;
static const uint RT_MATCLASS_SURFACE_CLASS_SPECIAL = 10u;
static const uint RT_MATCLASS_EMISSIVE_INTENT = 0x02000000u;
static const uint RT_SMOKE_MATERIAL_OVERRIDE_FULL_METAL = 0x00001000u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DRIVE_LEGACY_SPEC = 0x00000002u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_RUNTIME_REGS = 0x00000004u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_COLOR = 0x00000008u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_ALPHA = 0x00000010u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_CONDITION = 0x00000020u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_TEX_MATRIX = 0x00000040u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_VIDEO = 0x00000080u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_DECAL = 0x00000100u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_GUI_RENDER = 0x00000200u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_PROGRAM = 0x00000400u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_FLIPBOOK = 0x00000800u;
static const uint RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_MASK = 0x00000ffcu;

public uint UptPrimaryMatClassRoute(UptSceneResponse material)
{
    return (material.classification1 >> RT_MATCLASS_ROUTE_SHIFT) & RT_MATCLASS_ROUTE_MASK;
}

public uint UptPrimaryMatClassSurfaceClass(UptSceneResponse material)
{
    return material.classification1 & 0x0fu;
}

public uint UptPrimaryMatClassNormalDecodeMode(UptSceneResponse material)
{
    return (material.classification1 >> RT_MATCLASS_NORMAL_DECODE_SHIFT) & RT_MATCLASS_NORMAL_DECODE_MASK;
}

public float UptPrimaryMatClassUnpackUnit8(uint packed, uint shift)
{
    return (float((packed >> shift) & 0xffu)) * (1.0 / 255.0);
}

public float UptPrimaryMatClassRoughness(UptSceneResponse material)
{
    return UptPrimaryMatClassUnpackUnit8(material.classification2, 0u);
}

public float UptPrimaryMatClassMetallic(UptSceneResponse material)
{
    return UptPrimaryMatClassUnpackUnit8(material.classification2, 8u);
}

public float UptPrimaryMatClassTransmission(UptSceneResponse material)
{
    return UptPrimaryMatClassUnpackUnit8(material.classification2, 16u);
}

public float UptPrimaryMatClassF0(UptSceneResponse material)
{
    return UptPrimaryMatClassUnpackUnit8(material.classification2, 24u);
}

public bool UptPrimaryMatClassHasPackedBsdf(UptSceneResponse material)
{
    const uint route = UptPrimaryMatClassRoute(material);
    const uint surfaceClass = UptPrimaryMatClassSurfaceClass(material);
    return route == RT_MATCLASS_ROUTE_SURFACE_TYPE_FALLBACK &&
        surfaceClass != RT_MATCLASS_SURFACE_CLASS_SPECIAL;
}

public bool UptPrimaryMatClassDrivesLegacySpec(UptSceneResponse material)
{
    const uint route = UptPrimaryMatClassRoute(material);
    const uint surfaceClass = UptPrimaryMatClassSurfaceClass(material);
    return
        (material.classification0 & RT_SMOKE_MATERIAL_CLASSIFIER_DRIVE_LEGACY_SPEC) != 0u &&
        route == RT_MATCLASS_ROUTE_LEGACY_SPEC_GLOSS &&
        surfaceClass == RT_MATCLASS_SURFACE_CLASS_RICOCHET;
}

public uint UptPrimaryMatClassDynamicFlags(UptSceneResponse material)
{
    return material.classification0 & RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_MASK;
}


public bool UptPrimaryMaterialHasFullMetalOverride(UptSceneResponse material)
{
    return (material.classification0 & RT_SMOKE_MATERIAL_OVERRIDE_FULL_METAL) != 0u;
}

public void UptPrimaryApplyFullMetalOverride(UptSceneResponse material, inout float3 albedo, inout float3 specularF0)
{
    if (!UptPrimaryMaterialHasFullMetalOverride(material))
    {
        return;
    }

    // Runtime full-metal keeps mirror energy high, but uses albedo chroma as
    // a reduced tint so dark legacy diffuse maps do not erase the reflection.
    const float maxAlbedo = max(albedo.r, max(albedo.g, albedo.b));
    const float3 albedoChroma = maxAlbedo > 1.0e-4
        ? saturate(albedo / maxAlbedo)
        : float3(1.0, 1.0, 1.0);
    const float3 neutralMirrorF0 = float3(0.85, 0.85, 0.85);
    const float tintStrength = 0.45;
    specularF0 = max(specularF0, neutralMirrorF0 * lerp(float3(1.0, 1.0, 1.0), albedoChroma, tintStrength));
    albedo = float3(0.0, 0.0, 0.0);
}

public float3 UptPrimaryMatClassDynamicDebugColor(UptSceneResponse material)
{
    const uint dynamicFlags = UptPrimaryMatClassDynamicFlags(material);
    if (dynamicFlags == 0u)
    {
        return float3(0.03, 0.03, 0.03);
    }

    return float3(
        (dynamicFlags & (RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_COLOR | RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_ALPHA | RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_CONDITION)) != 0u ? 1.0 : 0.0,
        (dynamicFlags & (RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_TEX_MATRIX | RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_FLIPBOOK | RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_VIDEO | RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_GUI_RENDER)) != 0u ? 1.0 : 0.0,
        (dynamicFlags & (RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_RUNTIME_REGS | RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_DECAL | RT_SMOKE_MATERIAL_CLASSIFIER_DYNAMIC_PROGRAM)) != 0u ? 1.0 : 0.0);
}

public float2 UptPrimaryMatClassNormalXY(UptSceneResponse material, float4 bump, float globalFlipGreen)
{
    const uint normalDecodeMode = UptPrimaryMatClassNormalDecodeMode(material);
    if (normalDecodeMode == RT_MATCLASS_NORMAL_DECODE_RGB8_RG)
    {
        return bump.rg;
    }
    if (normalDecodeMode == RT_MATCLASS_NORMAL_DECODE_COMPRESSED_WY)
    {
        const float normalY = globalFlipGreen > 0.5 ? -bump.y : bump.y;
        return float2(bump.w, normalY);
    }

    const float normalY = globalFlipGreen > 0.5 ? -bump.y : bump.y;
    return float2(bump.w, normalY);
}

public float3 UptPrimaryMatClassMetallicF0(UptSceneResponse material, float3 albedo)
{
    const float classifiedMetallic = UptPrimaryMatClassMetallic(material);
    const float classifiedF0 = UptPrimaryMatClassF0(material);
    const float3 dielectricF0 = float3(classifiedF0, classifiedF0, classifiedF0);
    return lerp(dielectricF0, max(saturate(albedo), dielectricF0), saturate(classifiedMetallic));
}

public void UptPrimaryApplyMaterialClassifierBsdfInternal(
    UptSceneResponse material,
    inout float3 albedo,
    float3 specularTexel,
    bool hasSpecularTexel,
    inout float3 specularF0,
    inout float roughness)
{
    const bool canUseSpecularTexel =
        hasSpecularTexel &&
        material.specularTextureIndex != 0xffffffffu;
    if (canUseSpecularTexel && UptPrimaryMatClassRoute(material) == RT_MATCLASS_ROUTE_REAL_PBR_RMAO)
    {
        const float rmaoRoughness = max(0.05, saturate(specularTexel.r));
        const float rmaoMetallic = saturate(specularTexel.g);
        roughness = rmaoRoughness;
        specularF0 = lerp(float3(0.04, 0.04, 0.04), saturate(albedo), rmaoMetallic);
        albedo *= 1.0 - rmaoMetallic;
        return;
    }

    if (UptPrimaryMatClassDrivesLegacySpec(material))
    {
        specularF0 = max(specularF0, UptPrimaryMatClassMetallicF0(material, albedo));
        return;
    }

    if (!UptPrimaryMatClassHasPackedBsdf(material))
    {
        return;
    }

    const float classifiedRoughness = UptPrimaryMatClassRoughness(material);
    const bool hasIncomingTexturedRoughness =
        material.specularTextureIndex != 0xffffffffu &&
        roughness < 0.999;

    if (!hasIncomingTexturedRoughness)
    {
        roughness = saturate(classifiedRoughness);
    }
    const float classifiedMetallic = saturate(UptPrimaryMatClassMetallic(material));
    specularF0 = UptPrimaryMatClassMetallicF0(material, albedo);
    albedo *= 1.0 - classifiedMetallic;
}

public void UptPrimaryApplyMaterialClassifierBsdfWithSpecularTexel(
    UptSceneResponse material,
    inout float3 albedo,
    float3 specularTexel,
    inout float3 specularF0,
    inout float roughness)
{
    UptPrimaryApplyMaterialClassifierBsdfInternal(material, albedo, specularTexel, true, specularF0, roughness);
}

public void UptPrimaryApplyMaterialClassifierBsdf(UptSceneResponse material, inout float3 albedo, inout float3 specularF0, inout float roughness)
{
    UptPrimaryApplyMaterialClassifierBsdfInternal(material, albedo, float3(0.0, 0.0, 0.0), false, specularF0, roughness);
}



public float UptPrimaryLinear1(float c)
{
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
public float3 UptPrimaryLinear3(float3 c)
{
    return float3(UptPrimaryLinear1(c.r), UptPrimaryLinear1(c.g), UptPrimaryLinear1(c.b));
}
public void UptPrimaryPBRFromSpecmap(float3 specMap, out float3 F0, out float roughness)
{
    const float specLum = dot(float3(0.2125, 0.7154, 0.0721), specMap);
    F0 = float3(0.04, 0.04, 0.04);
    const float contrastMid = 0.214;
    const float contrastAmount = 2.0;
    float contrast = saturate((specLum - contrastMid) / (1.0 - contrastMid));
    contrast += saturate(specLum / contrastMid) - 1.0;
    contrast = exp2(contrastAmount * contrast);
    F0 *= contrast;
    const float linearBrightness = UptPrimaryLinear1(2.0 * specLum);
    const float specPow = max(0.0, ((8.0 * linearBrightness) / max(F0.y, 1.0e-4)) - 2.0);
    F0 *= min(1.0, linearBrightness / max(F0.y * 0.25, 1.0e-4));
    roughness = sqrt(2.0 / (specPow + 2.0));
    const float glossiness = saturate(1.0 - roughness);
    const float metallic = step(0.7, glossiness);
    const float3 glossColor = UptPrimaryLinear3(specMap.rgb);
    F0 = lerp(F0, glossColor, metallic);
    roughness = sqrt(roughness);
}
public bool UptPrimaryMaterialUsesUnlitColorFallback(UptSceneResponse material, uint surfaceClass, uint translucentSubtype)
{
    if (surfaceClass != RT_SMOKE_SURFACE_CLASS_TRANSLUCENT)
    {
        return false;
    }
    if (translucentSubtype == RT_SMOKE_TRANSLUCENT_SUBTYPE_OBJECT_GLASS ||
        translucentSubtype == RT_SMOKE_TRANSLUCENT_SUBTYPE_PORTAL_WINDOW ||
        translucentSubtype == RT_SMOKE_TRANSLUCENT_SUBTYPE_GUI_SCREEN)
    {
        return false;
    }

    if ((material.flags & RT_SMOKE_MATERIAL_ADDITIVE_DECAL) != 0u)
    {
        return true;
    }

    return translucentSubtype == RT_SMOKE_TRANSLUCENT_SUBTYPE_SMOKE_PARTICLE &&
        material.alphaTextureIndex == 0xffffffffu;
}
public float3 UptPrimaryConstrainShadingNormal(float3 shadingNormal, float3 geometryNormal)
{
    const float minGeometryDot = 0.02;
    geometryNormal = UptPrimarySafeNormalize(geometryNormal, float3(0.0, 0.0, 1.0));
    shadingNormal = UptPrimarySafeNormalize(shadingNormal, geometryNormal);
    const float geometryDot = dot(shadingNormal, geometryNormal);
    if (geometryDot >= minGeometryDot)
    {
        return shadingNormal;
    }
    float3 tangentComponent = shadingNormal - geometryNormal * geometryDot;
    const float tangentLengthSquared = dot(tangentComponent, tangentComponent);
    if (tangentLengthSquared <= 1e-8)
    {
        return geometryNormal;
    }
    tangentComponent *= rsqrt(tangentLengthSquared);
    const float tangentScale = sqrt(max(1.0 - minGeometryDot * minGeometryDot, 0.0));
    return UptPrimarySafeNormalize(tangentComponent * tangentScale + geometryNormal * minGeometryDot, geometryNormal);
}
public float3 UptPrimaryConstrainShadingNormalToView(
    float3 shadingNormal, float3 baseNormal, float3 geometryNormal, float3 viewDir)
{
    // Surface sidedness comes from the unperturbed normal and the already
    // oriented geometry normal, never from the mapped normal's camera dot.
    if (dot(baseNormal, geometryNormal) < 0.0)
        shadingNormal = -shadingNormal;
    shadingNormal = UptPrimaryConstrainShadingNormal(shadingNormal, geometryNormal);

    // Remove only the below-view component. With dot(Ng,V) >= 0 this also
    // preserves the geometric hemisphere. The small positive margin survives
    // packed receiver normal quantization and avoids the BSDF's NoV=0 rejection.
    const float minimumViewDot = 1.0e-3;
    const float viewDot = dot(shadingNormal, viewDir);
    if (viewDot < minimumViewDot)
        shadingNormal = UptPrimarySafeNormalize(
            shadingNormal + viewDir * (minimumViewDot - viewDot), geometryNormal);
    return shadingNormal;
}
public float4 UptPrimarySampleDecodedDiffuseTexture(UptPrimaryMaterialControls control, UptSceneResponse material, float2 texCoord)
{
    float4 texel = UptPrimaryMaterialTexture(control, material.diffuseTextureIndex, material.textureWidth, material.textureHeight, texCoord, material.debugAlbedo);
    const bool textureDecodeEnabled = (((uint)control.textureInfo.w) & 4u) != 0u;
    if ((material.flags & kUptMaterialAdditiveArtwork) != 0u)
        texel.rgb = UptNativeRgbToLinear(saturate(texel.rgb));
    else if (textureDecodeEnabled && (material.flags & RT_SMOKE_MATERIAL_DIFFUSE_YCOCG) != 0u)
    {
        texel.rgb = UptPrimaryYCoCgToRgb(texel);
    }
    return texel;
}
public float4 UptPrimarySampleDiffuseTexture(UptPrimaryMaterialControls control, UptSceneResponse material, float2 texCoord)
{
    return (material.flags & RT_SMOKE_MATERIAL_FORCE_DEBUG_ALBEDO) != 0u
        ? material.debugAlbedo
        : UptPrimarySampleDecodedDiffuseTexture(control, material, texCoord);
}
public float4 UptPrimarySampleSurfaceAlbedo(UptPrimaryMaterialControls control, UptSceneResponse material, float2 texCoord, uint surfaceClass, uint translucentSubtype, float4 vertexColor, float4 vertexColorAdd)
{
    float4 albedo = UptPrimarySampleDiffuseTexture(control, material, texCoord);
    if (UptOpaqueFlow(material.flags)) albedo.rgb *= material.debugAlbedo.rgb;
    // Filter iris tint belongs to the accepted color, not to its white key.
    if (surfaceClass == RT_SMOKE_SURFACE_CLASS_SKINNED_DEFORMED &&
        (material.flags & RT_SMOKE_MATERIAL_ALPHA_FROM_DIFFUSE_DARK_KEY) != 0u)
        albedo.rgb *= material.debugAlbedo.rgb;
    if (surfaceClass == RT_SMOKE_SURFACE_CLASS_TRANSLUCENT && translucentSubtype == RT_SMOKE_TRANSLUCENT_SUBTYPE_GUI_SCREEN)
    {
        albedo = material.diffuseTextureIndex != 0xffffffffu
            ? float4(albedo.rgb * vertexColor.rgb, albedo.a * vertexColor.a)
            : vertexColor;
    }
    return saturate(albedo);
}
public float4 UptPrimarySampleAlphaTexture(UptPrimaryMaterialControls control, UptSceneResponse material, float2 texCoord)
{
    return material.alphaTextureIndex != 0xffffffffu
        ? UptPrimaryMaterialTexture(control, material.alphaTextureIndex, material.alphaTextureWidth, material.alphaTextureHeight, texCoord, UptPrimarySampleDiffuseTexture(control, material, texCoord))
        : UptPrimarySampleDiffuseTexture(control, material, texCoord);
}
public float UptPrimaryAlphaCoverage(UptPrimaryMaterialControls control, UptSceneResponse material, float2 texCoord)
{
    if ((material.flags & RT_SMOKE_MATERIAL_ALPHA_FROM_DIFFUSE_DARK_KEY) != 0u)
    {
        const float3 decoded = UptPrimarySampleDecodedDiffuseTexture(control, material, texCoord).rgb;
        return 1.0 - max(max(decoded.r, decoded.g), decoded.b);
    }
    if ((material.flags & RT_SMOKE_MATERIAL_ALPHA_FROM_DIFFUSE_LUMA) != 0u)
    {
        const float3 decoded = UptPrimarySampleDecodedDiffuseTexture(control, material, texCoord).rgb;
        return max(max(decoded.r, decoded.g), decoded.b);
    }
    if ((material.flags & RT_SMOKE_MATERIAL_ALPHA_FROM_DIFFUSE_MAGENTA_KEY) != 0u)
    {
        const float3 decoded = UptPrimarySampleDecodedDiffuseTexture(control, material, texCoord).rgb;
        const float keyDistance = max(abs(decoded.r - 1.0), max(abs(decoded.g), abs(decoded.b - 1.0)));
        return keyDistance <= 0.08 ? 0.0 : 1.0;
    }
    return UptPrimarySampleAlphaTexture(control, material, texCoord).a;
}
public float3 UptPrimaryMapNormal(float2 xy,float3 normal,float3 tangent,float3 bitangent,bool posedFrame)
{
    // Match interaction.ps for compressed samples just outside the unit disk.
    // The common normalization of the local vector cancels on normalization below.
    if (posedFrame) {
        const float z = sqrt(abs(1.0 - dot(xy,xy)));
        return UptPrimarySafeNormalize(tangent*xy.x + bitangent*xy.y + normal*z,normal);
    }
    float3 decoded = float3(xy, 0.0);
    const float xyLengthSquared = dot(decoded.xy, decoded.xy);
    if (xyLengthSquared >= 1.0)
    {
        decoded.xy *= rsqrt(xyLengthSquared);
        decoded.z = 0.0;
    }
    else
    {
        decoded.z = sqrt(1.0 - xyLengthSquared);
    }
    return UptPrimarySafeNormalize(tangent * decoded.x + bitangent * decoded.y + normal * decoded.z, normal);
}
public float3 UptPrimaryDecodeNormalTexture(UptPrimaryMaterialControls control, UptSceneResponse material, float2 texCoord, float3 normal, float3 tangent, float3 bitangent, bool posedFrame)
{
    if ((material.normalTextureIndex == 0xffffffffu) || ((((uint)control.textureInfo.w) & RT_SMOKE_TEXTURE_FLAG_USE_NORMAL_MAPS) == 0u))
    {
        return normal;
    }
    const float4 bump = UptPrimaryMaterialTexture(control, material.normalTextureIndex, material.normalTextureWidth, material.normalTextureHeight, texCoord, float4(0.5, 0.5, 1.0, 1.0)) * 2.0 - 1.0;
    if (!all(bump == bump))
    {
        return normal;
    }
    const float2 normalXY = UptPrimaryMatClassNormalXY(material, bump, control.restirInfo.y);
    return UptPrimaryMapNormal(normalXY,normal,tangent,bitangent,posedFrame);
}
public float3 UptPrimarySampleDirectSpecular(UptPrimaryMaterialControls control, UptSceneResponse material, float2 texCoord)
{
    if ((material.specularTextureIndex == 0xffffffffu) || ((((uint)control.textureInfo.w) & RT_SMOKE_TEXTURE_FLAG_USE_SPECULAR_MAPS) == 0u))
    {
        return float3(0.0, 0.0, 0.0);
    }
    return saturate(UptPrimaryMaterialTexture(control, material.specularTextureIndex, material.specularTextureWidth, material.specularTextureHeight, texCoord, float4(0.0, 0.0, 0.0, 1.0)).rgb);
}
public float3 UptPrimarySampleEmissive(UptPrimaryMaterialControls control, UptSceneResponse material, float2 texCoord, uint surfaceClass, bool activeEmissiveStage)
{
    if ((material.flags & RT_SMOKE_MATERIAL_EMISSIVE) == 0u ||
        !activeEmissiveStage ||
        ((((uint)control.textureInfo.w) & RT_SMOKE_TEXTURE_FLAG_USE_EMISSIVE_MAPS) == 0u))
    {
        return float3(0.0, 0.0, 0.0);
    }

    float3 emissive = max(material.emissiveColor.rgb, float3(0.0, 0.0, 0.0));
    if (material.emissiveTextureIndex != 0xffffffffu)
    {
        const float3 texel = UptPrimaryMaterialTexture(control, material.emissiveTextureIndex,
            material.emissiveTextureWidth, material.emissiveTextureHeight, texCoord, float4(1.0)).rgb;
        emissive = (material.flags & kUptMaterialNativeAdditiveSrgb) != 0u
            ? UptNativeAdditiveRadiance(texel, emissive, control.emissiveMapContrast) : emissive * saturate(texel);
    }

    return emissive * 1.75;
}
public bool UptPrimaryToyFakePBRSpecularEnabled(UptPrimaryMaterialControls control)
{
    return (((uint)control.textureInfo.w) & RT_SMOKE_TEXTURE_FLAG_TOY_FAKE_PBR_SPECULAR) != 0u;
}
public float UptPrimaryMaterialEmissionScale(UptPrimaryMaterialControls control, uint surfaceClass)
{
    // Zero also covers clients of the primary shader with the old zero-filled control word.
    if (surfaceClass <= RT_SMOKE_SURFACE_CLASS_SKINNED_DEFORMED && control.emissiveViewScale > 0.0)
        return control.emissiveViewScale;
    return max(control.toyInfo.z, 0.0);
}

public UptPrimaryMaterial UptPrimaryBuildMaterial(UptPrimaryMaterialControls control, UptSceneResponse response, UptPrimaryShadingInput payload,float2 specularUv,float2 coverageUv)
{
    if ((response.flags & kUptMaterialUnitAlphaLightBody) != 0u) {
        UptPrimaryMaterial body = (UptPrimaryMaterial)0;
        body.materialId = payload.materialId;
        body.materialIndex = payload.materialIndex;
        body.flags = response.flags;
        body.roughness = body.opacity = 1.0f;
        body.emissiveTextureIndex = kUptSceneAbsent;
        if ((response.flags & kUptMaterialSkinnedDissolve) != 0u) {
            body.emissiveRadiance = response.emissiveColor.rgb;
            return body;
        }
        const uint width = response.emissiveTextureWidth, height = response.emissiveTextureHeight;
        const float2 halfTexel = 0.5f / float2(width, height);
        const float2 uv = response.classification0 == 2u ? payload.texCoord
            : clamp(payload.texCoord, halfTexel, 1.0f - halfTexel);
        const float3 texel = UptPrimaryMaterialTexture(control,
            response.emissiveTextureIndex, width, height, uv, float4(0.0f)).rgb;
        body.emissiveRadiance = response.classification0 != 0u ? UptUnlitPictureLinear(texel)
            : response.emissiveColor.rgb * texel;
        return body;
    }
    const UptSceneResponse smokeMaterial = response;
    float4 albedo = UptPrimarySampleSurfaceAlbedo(control, smokeMaterial, payload.texCoord, payload.surfaceClass, payload.translucentSubtype, payload.vertexColor, payload.vertexColorAdd);
    bool baseColorOverridden = false;
#if UPT_COMPILED_DECALS
    albedo.rgb = UptEditBaseColor(smokeMaterial.classification0 >> 16u,
        smokeMaterial.flags, payload.texCoord, albedo.rgb, baseColorOverridden);
#endif
    float3 materialAlbedo = albedo.rgb;
    const float3 specularColor = UptPrimarySampleDirectSpecular(control, smokeMaterial, specularUv);
    float3 specularF0 = specularColor;
    float roughness = 1.0;
    if (UptPrimaryToyFakePBRSpecularEnabled(control))
    {
        UptPrimaryPBRFromSpecmap(saturate(specularColor), specularF0, roughness);
    }
    UptPrimaryApplyMaterialClassifierBsdfWithSpecularTexel(smokeMaterial, materialAlbedo, saturate(specularColor), specularF0, roughness);
    const bool fullMetalOverride = UptPrimaryMaterialHasFullMetalOverride(smokeMaterial);
    UptPrimaryApplyFullMetalOverride(smokeMaterial, materialAlbedo, specularF0);
    if ((smokeMaterial.classification0 & RT_SMOKE_MATERIAL_OVERRIDE_ZERO_ROUGHNESS) != 0u)
    {
        roughness = 0.0;
        if (!fullMetalOverride)
        {
            specularF0 = max(specularF0, float3(0.85, 0.85, 0.85));
        }
    }
#if UPT_COMPILED_DECALS
    UptApplyMaterialOverride(smokeMaterial.classification0 >> 16u, smokeMaterial.flags,
        specularUv, albedo.rgb,
        materialAlbedo, specularF0, roughness);
#endif
    const bool activeEmissiveStage = (payload.triangleClassAndFlags & RT_SMOKE_TRIANGLE_EMISSIVE_STAGE_OFF) == 0u;

    UptPrimaryMaterial material = (UptPrimaryMaterial)0;
    material.materialId = payload.materialId;
    material.materialIndex = payload.materialIndex;
    material.flags = smokeMaterial.flags;
    material.alphaCutoff = smokeMaterial.alphaCutoff;
    material.diffuseAlbedo = payload.suppressArtworkDiffuse && !baseColorOverridden
        ? float3(0.0f) : materialAlbedo;
    material.roughness = roughness;
    material.specularF0 = specularF0;
    material.opacity = (smokeMaterial.flags & RT_SMOKE_MATERIAL_ALPHA_TEST) != 0u
        ? UptPrimaryAlphaCoverage(control, smokeMaterial, coverageUv)
        : 1.0;
    material.emissiveRadiance = UptPrimarySampleEmissive(control, smokeMaterial, payload.texCoord,
        payload.surfaceClass, activeEmissiveStage) * UptPrimaryMaterialEmissionScale(control, payload.surfaceClass);
    if (activeEmissiveStage && UptPrimaryMaterialUsesUnlitColorFallback(smokeMaterial, payload.surfaceClass, payload.translucentSubtype))
    {
        material.emissiveRadiance = max(material.emissiveRadiance, materialAlbedo);
    }
    material.emissiveTextureIndex = smokeMaterial.emissiveTextureIndex;
    if ((smokeMaterial.flags & RT_SMOKE_MATERIAL_SKY_ENVIRONMENT) != 0u)
    {
        material.diffuseAlbedo = float3(0.0, 0.0, 0.0);
        material.specularF0 = float3(0.0, 0.0, 0.0);
        material.roughness = 1.0;
        material.opacity = 1.0;
        material.emissiveRadiance = max(smokeMaterial.emissiveColor.rgb, float3(0.0, 0.0, 0.0));
        material.emissiveTextureIndex = 0xffffffffu;
    }
    return material;
}
