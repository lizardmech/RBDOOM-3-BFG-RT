import upt04_hit_contract;
import upt04_material_contract;
import upt04_material_live_contract;
import upt_scene_contract;

public static const uint kUpt04MaterialEmissive = 0x00000008u;
public static const uint kUpt04MaterialEmissiveLightCandidate = 0x00020000u;
public static const uint kUpt04MaterialSkyEnvironment = 0x00040000u;
public static const uint kUpt04TriangleEmissiveStageOff = 0x00040000u;

// Outward-wound sky shells emit inward. Both sides still terminate traversal:
// discarding the exterior exposes the emitting opposite wall from outside.
public bool Upt04SkyHitEmits(uint frontFace)
{
    return frontFace == 0u;
}

// Complete the emitter-side material evaluation after the binding owner has
// loaded the material and, when required, sampled its emissive texture.  Keep
// this conversion shared by D0/T0/S0: replaying identical triangle geometry
// with different source radiance changes p-hat between passes and feeds
// brightness errors back through temporal and spatial reuse.
public Upt04MaterialEmissionEvaluation Upt04FinalizeEmissiveEndpoint(
    Upt04SmokeMaterialRecord material,
    uint triangleClassAndFlags,
    float3 emissiveTexel,
    uint emissiveTexelValid,
    float emissiveScale,
    float emissiveTexelBlackFloor,
    float emissiveMapContrast)
{
    Upt04MaterialEmissionEvaluation result =
        (Upt04MaterialEmissionEvaluation)0;
    // This is only the tint of a directional environment terminal. The hit
    // evaluator supplies its cubemap and sky brightness; generic mesh-light
    // textures, black-floor and emissive intensity must not modify it.
    if ((material.flags & kUpt04MaterialSkyEnvironment) != 0u)
    {
        result.radiance = max(material.emissiveColor.xyz, float3(0.0f));
        result.valid = all(isfinite(result.radiance)) ? 1u : 0u;
        return result;
    }
    if ((material.flags & kUpt04MaterialEmissive) == 0u
        || (triangleClassAndFlags & kUpt04TriangleEmissiveStageOff) != 0u)
    {
        result.valid = 1u;
        return result;
    }

    float3 radiance = max(material.emissiveColor.xyz, float3(0.0f));
    if (material.emissiveTextureIndex != kUpt04InvalidIdentity)
    {
        if (emissiveTexelValid == 0u)
            return result;
        if ((material.flags & kUptMaterialNativeAdditiveSrgb) != 0u)
        {
            radiance = UptNativeAdditiveRadiance(emissiveTexel, radiance, emissiveMapContrast);
        }
        else
        {
            const float3 sampledEmission = saturate(emissiveTexel);
            const float largestComponent = max(
                sampledEmission.x, max(sampledEmission.y, sampledEmission.z));
            radiance *= largestComponent > max(emissiveTexelBlackFloor, 0.0f)
                ? sampledEmission : float3(0.0f);
        }
    }
    radiance *= 1.75f * max(emissiveScale, 0.0f);
    if (!all(isfinite(radiance)))
        return result;
    result.radiance = radiance;
    result.valid = 1u;
    return result;
}
