import upt04_material_contract;
import upt_scene_contract;
import upt_scene_bindings;
import upt04_primary_surface_live_contract;
import upt04_material_live_contract;
import upt04_material_classifier;
import upt04_material_emission;
import upt04_material_alpha_clip;
import upt04_material_texture_decode;
import upt04_initial_bindings;
import upt04_initial_control;
import upt04_hit_contract;
import upt04_light_contract;
import upt04_path_event_contract;
import upt04_geometry_contract;
import upt04_material_primary_live;
import upt05_material_openpbr;
#ifdef UPT_COMPILED_DECALS
import upt04_receiver_decals;
#endif

public static const uint kUpt04MaterialDiffuseYCoCg = 0x00000002u;
public static const uint kUpt04MaterialForceDebugAlbedo = 0x00000080u;
public static const uint kUpt04SurfaceClassMask = 0x000000ffu;
public static const uint kUpt04SurfaceClassTranslucent = 3u;
public static const uint kUpt04TranslucentSubtypeShift = 24u;
public static const uint kUpt04TranslucentSubtypeMask = 0x0f000000u;
public static const uint kUpt04TranslucentSubtypeGuiScreen = 5u;

public float Upt04MaterialSrgbToLinear(float encoded)
{
    return encoded <= 0.04045f
        ? encoded / 12.92f
        : pow((encoded + 0.055f) / 1.055f, 2.4f);
}

public float3 Upt04MaterialSrgbToLinear3(float3 encoded)
{
    return float3(
        Upt04MaterialSrgbToLinear(encoded.x),
        Upt04MaterialSrgbToLinear(encoded.y),
        Upt04MaterialSrgbToLinear(encoded.z));
}

// Binding-closure probe retained for static verification. Primary shading uses
// the already evaluated receiver values; the production secondary-hit path
// below consumes the same set-1 material texture table through decoded hit UVs.
public float3 Upt04MaterialBindingProbe(uint materialIndex, float2 uv)
{
    if ((gUpt04Control.shaderProofMode & 0x80000000u) == 0u
        || materialIndex >= gUpt04Control.materialCount)
        return float3(1.0f);
    const Upt04SmokeMaterialRecord material = Upt04LoadMaterialRecord(materialIndex);
    if (material.diffuseTextureIndex == kUpt04InvalidIdentity
        || material.diffuseTextureIndex >= gUpt04Control.logicalTextureCount)
        return max(material.debugAlbedo.xyz, float3(0.0f));
    return max(gUpt04MaterialTextures[NonUniformResourceIndex(material.diffuseTextureIndex)]
        .SampleLevel(gUpt04MaterialSampler, frac(uv), 0.0f).xyz, float3(0.0f));
}

public Upt04MaterialEmissionEvaluation Upt04EvaluateEmissiveEndpoint(
    uint materialIndex,
    uint triangleClassAndFlags,
    uint emissionStageRow,
    float3 ownerRgb,
    float2 uv,
    float2 uvGradient0,
    float2 uvGradient1)
{
    Upt04MaterialEmissionEvaluation result = (Upt04MaterialEmissionEvaluation)0;
    if (materialIndex >= gUpt04Control.materialCount
        || !all(isfinite(uv))
        || !all(isfinite(uvGradient0))
        || !all(isfinite(uvGradient1)))
        return result;

    Upt04SmokeMaterialRecord material = Upt04LoadMaterialRecord(materialIndex);
#if UPT_COMPILED_MERGED_RIGID
    if ((material.flags & kUptMaterialLayeredEmitter) != 0u) {
        UptSceneDynamicStage row;
        if (!UptLoadLayeredStage(emissionStageRow, materialIndex, row)) return result;
        if ((material.flags & kUpt04AlphaClipTest) != 0u) {
            float4 coverage;
            if (!Upt04AlphaClipSampleTexture(material.alphaTextureIndex, uv, coverage)) return result;
            if (saturate(coverage.a) < saturate(material.alphaCutoff)) {
                // Keep the sampled point and its PDF; a hole contributes zero.
                result.valid = 1u;
                return result;
            }
        }
        float3 combined = float3(0.0f);
        [unroll]
        for (uint layer = 0u; layer < 3u; ++layer) {
            const uint textureIndex = UptLayeredTexture(row, layer);
            const float3 color = UptLayeredColor(row, layer);
            if (!any(color > 0.0f) || textureIndex == kUptSceneAbsent) continue;
            if (textureIndex >= gUpt04Control.logicalTextureCount) return result;
            const float3 texel = saturate(gUpt04MaterialTextures[NonUniformResourceIndex(textureIndex)]
                .SampleGrad(gUpt04MaterialSampler, frac(uv), uvGradient0, uvGradient1).rgb);
            if ((material.flags & kUptMaterialNativeAdditiveSrgb) != 0u)
                combined += UptNativeAdditiveRadiance(texel, color, gUpt04Control.emissiveMapContrast);
            else if (max(texel.x, max(texel.y, texel.z)) > max(gUpt04Control.emissiveTexelBlackFloor, 0.0f))
                combined += texel * color;
        }
        material.emissiveColor.xyz = combined;
        material.emissiveTextureIndex = kUptSceneAbsent;
        return Upt04FinalizeEmissiveEndpoint(material, triangleClassAndFlags, float3(1.0f), 1u,
            gUpt04Control.emissiveScale, gUpt04Control.emissiveTexelBlackFloor, gUpt04Control.emissiveMapContrast);
    }
#endif
    if ((material.flags & (kUptMaterialRigidEmitterTint | kUptMaterialRigidConditionalEmitter)) != 0u)
        material.emissiveColor.xyz = ownerRgb;
    float3 emissiveTexel = float3(1.0f);
    uint emissiveTexelValid = 1u;
    if ((material.flags & kUpt04MaterialSkyEnvironment) == 0u
        && material.emissiveTextureIndex != kUpt04InvalidIdentity)
    {
        if (material.emissiveTextureIndex >= gUpt04Control.logicalTextureCount)
            emissiveTexelValid = 0u;
        else
            emissiveTexel =
                gUpt04MaterialTextures[NonUniformResourceIndex(
                    material.emissiveTextureIndex)]
                    .SampleGrad(
                        gUpt04MaterialSampler,
                        frac(uv),
                        uvGradient0,
                        uvGradient1).xyz;
    }
    return Upt04FinalizeEmissiveEndpoint(
        material,
        triangleClassAndFlags,
        emissiveTexel,
        emissiveTexelValid,
        gUpt04Control.emissiveScale,
        gUpt04Control.emissiveTexelBlackFloor, gUpt04Control.emissiveMapContrast);
}

#if UPT_COMPILED_DECALS
import upt_material_override;
#endif

public Upt04PreparedDirectMaterial Upt04PrepareSecondaryResponse(
    Upt04GeometryHitSurface surface, float3 viewDirection,
    Upt04SmokeMaterialRecord material, uint responseIndex, bool suppressArtworkDiffuse = false)
{
    Upt04PreparedDirectMaterial result = (Upt04PreparedDirectMaterial)0;
    // Expose flags already fetched by preparation to native terminal consumers.
    // This is transient material state; unused by other consumers and no ABI change.
    result.reserved0 = material.flags;
    // Sky emits at this endpoint and terminates. It has no reflecting BSDF.
    if ((material.flags & kUpt04MaterialSkyEnvironment) != 0u)
        return result;
    const bool forceDebugAlbedo =
        (material.flags & kUpt04MaterialForceDebugAlbedo) != 0u;
    const bool hasDiffuseTexture =
        material.diffuseTextureIndex != kUpt04InvalidIdentity;
    float2 diffuseUv = surface.texCoord;
    float2 specularUv = (material.flags & kUptMaterialSpecularSecondaryUv) != 0u
        ? surface.normalTexCoord : surface.texCoord;
    float3 shadingNormal = surface.shadingNormal;
#if UPT_COMPILED_MERGED_RIGID
    const bool animated = (material.flags & kUptMaterialAnimatedUv) != 0u;
    const bool switched = (material.flags & kUptMaterialRigidInteractionSwitch) != 0u;
    if (animated || switched) {
        float2 bumpUv = frac(surface.texCoord);
        uint normalIndex = material.normalTextureIndex;
        if (animated && !UptOpaqueFlow(material.flags) &&
            (!UptAnimatedAreaUv(surface.materialIndex, 1u, surface.texCoord,
                uint2(material.textureWidth, material.textureHeight), diffuseUv) ||
             !UptAnimatedAreaUv(surface.materialIndex, 2u, surface.texCoord,
                uint2(material.normalTextureWidth, material.normalTextureHeight), bumpUv) ||
             !UptAnimatedAreaUv(surface.materialIndex, 3u, surface.texCoord,
                uint2(material.specularTextureWidth, material.specularTextureHeight), specularUv))) return result;
        // Compact secondary records omit bump maps. The accepted response still owns it.
        if (switched || UptOpaqueFlow(material.flags)) {
            if (responseIndex >= gUptScene.responseCount) return result;
            normalIndex = gUptSceneResponses[responseIndex].normalTextureIndex;
            if (UptOpaqueFlow(material.flags)) {
                // Secondary geometry already carries the animated colour UV.
                const UptSceneDynamicStage flow = UptAnimationStage(gUptSceneResponses[responseIndex].alphaTextureWidth);
                bumpUv = frac(surface.texCoord + flow.texMatrix0.xy);
                specularUv = surface.texCoord + flow.texMatrix0.zw;
            }
        }
        if (normalIndex >= gUpt04Control.logicalTextureCount) return result;
        const float2 xy = gUpt04MaterialTextures[NonUniformResourceIndex(normalIndex)]
            .SampleLevel(gUpt04MaterialSampler, bumpUv, 0.0f).wy * 2.0f - 1.0f;
        const float lengthSquared = dot(xy, xy);
        const float2 tangent = xy * rsqrt(max(lengthSquared, 1.0f));
        shadingNormal = Upt05OpenPbrSafeNormalize(surface.tangent * tangent.x + surface.bitangent * tangent.y
            + surface.shadingNormal * sqrt(max(0.0f, 1.0f - lengthSquared)), surface.shadingNormal);
    }
#endif
    float4 diffuse = saturate(material.debugAlbedo);
    if (!forceDebugAlbedo && hasDiffuseTexture)
    {
        if (material.diffuseTextureIndex >= gUpt04Control.logicalTextureCount)
            return result;
        diffuse = saturate(
            gUpt04MaterialTextures[NonUniformResourceIndex(material.diffuseTextureIndex)]
                .SampleLevel(gUpt04MaterialSampler, frac(diffuseUv), 0.0f));
        if ((material.flags & kUptMaterialAdditiveArtwork) != 0u)
            diffuse.xyz = UptNativeRgbToLinear(diffuse.xyz);
        else if ((gUpt04Control.availabilityFlags
                & kUpt04MaterialDecodeTextures) != 0u
            && (material.flags & kUpt04MaterialDiffuseYCoCg) != 0u)
        {
            diffuse.xyz = Upt04MaterialYCoCgToRgb(diffuse);
        }
    }
    if ((surface.triangleClassAndFlags & kUpt04SurfaceClassMask) == kUpt04SurfaceClassSkinnedDeformed &&
        (material.flags & kUpt04AlphaClipFromDiffuseDarkKey) != 0u)
        diffuse.xyz *= material.debugAlbedo.xyz;
    if (UptOpaqueFlow(material.flags)) diffuse.xyz *= material.debugAlbedo.xyz;
    bool baseColorOverridden = false;
#if UPT_COMPILED_DECALS
    diffuse.xyz = UptEditBaseColor(material.padding0 >> 16u, material.flags, diffuseUv, diffuse.xyz,
                                  baseColorOverridden);
#endif
    float3 baseColor = diffuse.xyz;
    const uint surfaceClass =
        surface.triangleClassAndFlags & kUpt04SurfaceClassMask;
    const uint translucentSubtype =
        (surface.triangleClassAndFlags & kUpt04TranslucentSubtypeMask)
            >> kUpt04TranslucentSubtypeShift;
    if (surfaceClass == kUpt04SurfaceClassTranslucent
        && translucentSubtype == kUpt04TranslucentSubtypeGuiScreen)
    {
        baseColor = hasDiffuseTexture && !forceDebugAlbedo
            ? diffuse.xyz * surface.vertexColor.xyz
            : surface.vertexColor.xyz;
    }

    float3 specularF0 = float3(0.0f);
    float3 specularTexel = float3(0.0f);
    bool hasSpecularTexel = false;
    float roughness = 1.0f;
    if ((gUpt04Control.availabilityFlags & kUpt04MaterialUseSpecularMaps) != 0u
        && material.specularTextureIndex != kUpt04InvalidIdentity)
    {
        if (material.specularTextureIndex >= gUpt04Control.logicalTextureCount)
            return result;
        specularTexel = saturate(
            gUpt04MaterialTextures[NonUniformResourceIndex(
                material.specularTextureIndex)]
                .SampleLevel(gUpt04MaterialSampler, frac(specularUv), 0.0f).xyz);
        hasSpecularTexel = true;
        specularF0 = specularTexel;
        if ((gUpt04Control.availabilityFlags
                & kUpt04MaterialLegacySpecmapToPbr) != 0u)
        {
            const float specularLuminance = dot(
                float3(0.2125f, 0.7154f, 0.0721f), specularTexel);
            specularF0 = float3(0.04f);
            const float contrastMid = 0.214f;
            float contrast = saturate(
                (specularLuminance - contrastMid) / (1.0f - contrastMid));
            contrast += saturate(specularLuminance / contrastMid) - 1.0f;
            contrast = exp2(2.0f * contrast);
            specularF0 *= contrast;
            const float encodedBrightness = saturate(2.0f * specularLuminance);
            const float linearBrightness =
                Upt04MaterialSrgbToLinear(encodedBrightness);
            const float specularPower = max(
                0.0f,
                (8.0f * linearBrightness) / max(specularF0.y, 1.0e-4f)
                    - 2.0f);
            specularF0 *= min(
                1.0f,
                linearBrightness / max(specularF0.y * 0.25f, 1.0e-4f));
            roughness = sqrt(2.0f / (specularPower + 2.0f));
            const float metallic = step(0.7f, saturate(1.0f - roughness));
            const float3 linearSpecular =
                Upt04MaterialSrgbToLinear3(specularTexel);
            specularF0 = lerp(specularF0, linearSpecular, metallic);
            roughness = sqrt(roughness);
        }
    }

#if UPT_COMPILED_DECALS
    const float3 editorInputBase = baseColor;
#endif
    Upt04ApplyMaterialClassifier(
        material,
        baseColor,
        specularTexel,
        hasSpecularTexel,
        specularF0,
        roughness);

#if UPT_COMPILED_DECALS
    UptApplyMaterialOverride(material.padding0 >> 16u, material.flags,
        specularUv, editorInputBase,
        baseColor, specularF0, roughness);
#endif
    result.normal = Upt05OpenPbrSafeNormalize(
        shadingNormal,
        Upt05OpenPbrSafeNormalize(
            surface.geometricNormal,
            float3(0.0f, 0.0f, 1.0f)));
    result.viewDirection = Upt05OpenPbrSafeNormalize(
        viewDirection, result.normal);
    result.baseColor = suppressArtworkDiffuse && !baseColorOverridden
        ? float3(0.0f) : saturate(baseColor);
    result.roughness = clamp(roughness, 0.02f, 1.0f);
    result.specularF0 = saturate(specularF0);
#ifdef UPT_COMPILED_DECALS
    const uint chart=UptStaticTriangleDecalChart(surface.triangleClassAndFlags);
    if ((surface.triangleClassAndFlags&255u)==0u && chart!=0u) {
        result.decal=UptLoadReceiverDecal(chart,surface.position);
        result.geometricNormal=Upt05OpenPbrSafeNormalize(surface.geometricNormal,result.normal);
    }
#endif
    result.valid = 1u;
    return result;
}

public Upt04PreparedDirectMaterial Upt04PrepareSecondaryDirectProbe(
    Upt04GeometryHitSurface surface, float3 viewDirection)
{
    if (surface.valid == 0u || surface.materialIndex >= gUpt04Control.materialCount)
        return (Upt04PreparedDirectMaterial)0;
    return Upt04PrepareSecondaryResponse(surface, viewDirection,
        Upt04LoadMaterialRecord(surface.materialIndex), surface.materialIndex);
}

public Upt04MaterialEvaluation Upt04EvaluateSecondaryDirectProbe(
    Upt04GeometryHitSurface surface,
    float3 viewDirection,
    float3 lightDirection,
    float3 incidentRadiance)
{
    return Upt04EvaluatePreparedDirectProbe(
        Upt04PrepareSecondaryDirectProbe(surface, viewDirection),
        lightDirection,
        incidentRadiance);
}
