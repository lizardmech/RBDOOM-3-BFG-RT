import upt04_material_contract;
import upt04_primary_surface_live_contract;
import upt04_path_event_contract;
import upt04_light_contract;
import upt05_material_openpbr;
import upt_scene_contract;
#ifdef UPT_COMPILED_DECALS
import upt04_receiver_decals;
import upt_projected_decal_address;
#endif

public Upt04PreparedDirectMaterial Upt04PreparePrimaryDirectProbe(
    Upt04PrimarySurfaceRecord surface)
{
    Upt04PreparedDirectMaterial result = (Upt04PreparedDirectMaterial)0;
    if (!Upt04PrimarySurfaceRecordValid(surface) ||
        (surface.materialAndSurface.z & kUptMaterialUnitAlphaLightBody) != 0u)
        return result;
    result.normal = Upt05OpenPbrSafeNormalize(
        surface.shadingNormalAndOpacity.xyz,
        Upt05OpenPbrSafeNormalize(
            surface.geometricNormalAndRoughness.xyz,
            float3(0.0f, 0.0f, 1.0f)));
    result.viewDirection = Upt05OpenPbrSafeNormalize(
        surface.viewDirectionAndReserved.xyz, result.normal);
    result.baseColor = saturate(surface.albedoAndAlphaCutoff.xyz);
    result.roughness = clamp(
        saturate(surface.geometricNormalAndRoughness.w), 0.02f, 1.0f);
    result.specularF0 = saturate(surface.specularF0AndReserved.xyz);
#ifdef UPT_COMPILED_DECALS
    const uint chart=(surface.materialAndSurface.w&kUptOpaqueDecalChartMask)>>16u;
    const uint projected=UptUnpackProjectedDecal(surface.materialAndSurface.w);
    if (chart != 0u || projected!=0u) {
        result.decal=UptApplyProjectedDecal(UptLoadReceiverDecal(chart,surface.worldPositionAndViewDepth.xyz,result.viewDirection),
            projected,surface.worldPositionAndViewDepth.xyz,result.viewDirection);
        result.geometricNormal=Upt05OpenPbrSafeNormalize(surface.geometricNormalAndRoughness.xyz,result.normal);
    }
#endif
    result.valid = 1u;
    return result;
}

public Upt04MaterialEvaluation Upt04EvaluatePreparedDirectProbe(
    Upt04PreparedDirectMaterial prepared,
    float3 lightDirection,
    float3 incidentRadiance)
{
    Upt04MaterialEvaluation result = (Upt04MaterialEvaluation)0;
    if (prepared.valid == 0u
        || !all(isfinite(lightDirection))
        || !all(isfinite(incidentRadiance)))
        return result;
    Upt05OpenPbrParameters parameters;
    parameters.baseColor = prepared.baseColor;
    parameters.roughness = prepared.roughness;
    parameters.specularF0 = prepared.specularF0;
    Upt05OpenPbrEvaluation evaluated;
    if (prepared.deltaPrimary != 0u) {
        // Only the continuous lobe competes with direct light sampling.
        evaluated = (Upt05OpenPbrEvaluation)0;
        const float3 wi = Upt05OpenPbrSafeNormalize(lightDirection, prepared.normal);
        evaluated.brdf = Upt05OpenPbrEvaluateEonDiffuse(
            prepared.baseColor * saturate(1.0f - Upt05OpenPbrMaxComponent(prepared.specularF0)),
            prepared.roughness, prepared.normal, wi, prepared.viewDirection);
        evaluated.directionalPdf = saturate(dot(prepared.normal, wi)) * kUpt05PbrInvPi;
        evaluated.lobeMask = 1u;
        evaluated.valid = uint(evaluated.directionalPdf > 0.0f);
    } else {
        evaluated = Upt05OpenPbrEvaluatePrepared(parameters, prepared.normal,
            lightDirection, prepared.viewDirection);
    }
    const float cosine = saturate(dot(prepared.normal, lightDirection));
    result.weightedContribution = evaluated.brdf
        * max(incidentRadiance, float3(0.0f)) * cosine;
    result.target = max(result.weightedContribution.x,
        max(result.weightedContribution.y, result.weightedContribution.z));
    result.directionalPdf = evaluated.directionalPdf;
    result.lobeMask = evaluated.lobeMask;
#ifdef UPT_COMPILED_DECALS
    if (prepared.decal.marked) {
        const float3 wi=Upt05OpenPbrSafeNormalize(lightDirection,prepared.normal);
        const float3 wo=prepared.viewDirection;
        const float ngCosine=UptDecalDiffuseCosine(prepared.geometricNormal,wi,wo);
        if (any(prepared.decal.diffuse>0.0)) {
            const float pSpec=prepared.deltaPrimary!=0u ? 0.0f : Upt05OpenPbrSpecularProbability(prepared.specularF0,prepared.roughness);
            const float specPdf=Upt05OpenPbrGgxReflectionPdf(prepared.roughness,prepared.normal,wi,wo);
            result.directionalPdf=ngCosine>0.0 ?
                lerp(ngCosine*kUpt05PbrInvPi,specPdf,pSpec) : 0.0;
            result.weightedContribution+=max(incidentRadiance,float3(0.0)) *
                UptDecalDiffuseResponse(prepared.decal,prepared.geometricNormal,wi,wo);
            result.lobeMask |= 1u;
        }
        result.weightedContribution*=prepared.decal.multiplier;
        result.target=max(result.weightedContribution.x,max(result.weightedContribution.y,result.weightedContribution.z));
        result.valid=result.directionalPdf>0.0 && all(isfinite(result.weightedContribution)) ? 1u : 0u;
        return result;
    }
#endif
    if (evaluated.valid == 0u)
        return (Upt04MaterialEvaluation)0;
    result.valid = all(isfinite(result.weightedContribution)) ? 1u : 0u;
    return result;
}

public Upt04MaterialEvaluation Upt04EvaluatePrimaryDirectProbe(
    Upt04PrimarySurfaceRecord surface,
    float3 lightDirection,
    float3 incidentRadiance)
{
    return Upt04EvaluatePreparedDirectProbe(
        Upt04PreparePrimaryDirectProbe(surface),
        lightDirection,
        incidentRadiance);
}

public bool Upt04PrimaryContinuationAvailable(Upt04PrimarySurfaceRecord surface)
{
    return Upt04PrimarySurfaceRecordValid(surface)
        && (any(max(surface.albedoAndAlphaCutoff.xyz, float3(0.0f)) > 0.0f)
            || any(max(surface.specularF0AndReserved.xyz, float3(0.0f)) > 0.0f));
}

public Upt04PathEvent Upt04SamplePrimaryContinuation(
    Upt04PrimarySurfaceRecord surface,
    float lobeRandom,
    float2 directionRandom)
{
    Upt04PathEvent result = (Upt04PathEvent)0;
    if (!Upt04PrimaryContinuationAvailable(surface)
        || !isfinite(lobeRandom) || lobeRandom < 0.0f || lobeRandom >= 1.0f
        || !all(isfinite(directionRandom))
        || any(directionRandom < 0.0f) || any(directionRandom >= 1.0f))
        return result;
    const float3 normal = Upt05OpenPbrSafeNormalize(
        surface.shadingNormalAndOpacity.xyz,
        Upt05OpenPbrSafeNormalize(
            surface.geometricNormalAndRoughness.xyz,
            float3(0.0f, 0.0f, 1.0f)));
    const float3 viewDirection = Upt05OpenPbrSafeNormalize(
        surface.viewDirectionAndReserved.xyz, normal);
    Upt05OpenPbrParameters parameters;
    parameters.baseColor = saturate(surface.albedoAndAlphaCutoff.xyz);
    parameters.roughness = saturate(surface.geometricNormalAndRoughness.w);
    parameters.specularF0 = saturate(surface.specularF0AndReserved.xyz);
    const Upt05OpenPbrSample sampled = Upt05SampleOpenPbr(
        parameters,
        normal,
        viewDirection,
        lobeRandom,
        directionRandom);
    if (sampled.valid == 0u || !Upt04FinitePositive(sampled.directionalPdf))
        return result;
    result.direction = sampled.direction;
    result.pdf = sampled.directionalPdf;
    result.throughput = sampled.throughput;
    result.lobeMask = sampled.lobeMask;
    result.valid = all(isfinite(result.throughput)) ? 1u : 0u;
    return result;
}
