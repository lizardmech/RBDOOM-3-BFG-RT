// CachedPaths material boundary. Reuses the existing Doom EON/GGX/VNDF
// implementation; selected-lobe transport is distinct from mixture sampling.
import replica_types;
import upt04_primary_surface_live_contract;
import upt05_material_openpbr;
#ifdef UPT_COMPILED_DECALS
import upt04_receiver_decals;
#endif

// Mirrors split the singular specular term from the continuous diffuse path.
// Use the authored roughness, before the GGX numerical floor is applied.
public static const float kRcpMirrorMaxRoughness = 0.001f;
public bool RcpMirrorEligible(float roughness, uint materialFlags, float3 f0)
{
    return RcpFullReflections() && roughness >= 0.0f && roughness <= kRcpMirrorMaxRoughness &&
        (materialFlags & kUpt04MaterialAlphaTest) == 0u && any(f0 > 0.0f);
}

public float3 RcpMirrorWeight(RcpSurface surface, out float3 direction)
{
    direction = reflect(-surface.wo, surface.ns);
    const float noV = dot(surface.ns, surface.wo);
    if (!(noV > 0.0f) || !(dot(surface.ng, direction) > 0.0f)) return float3(0);
    float3 weight = Upt05OpenPbrFresnelSchlick(surface.F0, saturate(noV));
#ifdef UPT_COMPILED_DECALS
    if (surface.decal.marked) weight *= surface.decal.multiplier;
#endif
    return weight;
}

public float3 RcpEvalLobe(RcpSurface surface, float3 direction, uint lobe)
{
    float cosine = dot(surface.ns, direction);
    float3 value=0.0;
    if ((surface.deltaPrimary && lobe == RcpSpecular) || dot(surface.ng,direction)<=0.0f) return value;
#ifdef UPT_COMPILED_DECALS
    if (surface.decal.marked && lobe==1u)
        value=UptDecalDiffuseResponse(surface.decal,surface.ng,direction,surface.wo);
#endif
    float3 base=0.0;
    if (cosine>0.0 && dot(surface.ns,surface.wo)>0.0) {
        if (lobe==1u)
            base=Upt05OpenPbrEvaluateEonDiffuse(
                surface.albedo*saturate(1.0f-RcpMax3(surface.F0)),
                surface.roughness,surface.ns,direction,surface.wo);
        else
            base=Upt05OpenPbrEvaluateGgx(surface.F0,surface.roughness,
                surface.ns,direction,surface.wo);
    }
    value+=base*saturate(cosine);
#ifdef UPT_COMPILED_DECALS
    if (surface.decal.marked) value*=surface.decal.multiplier;
#endif
    return value;
}

public float3 RcpEvalAll(RcpSurface surface, float3 direction)
{
    return RcpEvalLobe(surface, direction, 1u)
        + RcpEvalLobe(surface, direction, 2u);
}

public float RcpPdfJoint(RcpSurface surface, float3 direction, uint lobe)
{
    float cosine = dot(surface.ns, direction);
#ifdef UPT_COMPILED_DECALS
    if (surface.decal.marked && lobe==1u && any(surface.decal.diffuse>0.0))
        return (1.0-surface.pSpec) * kUpt05PbrInvPi *
            UptDecalDiffuseCosine(surface.ng,direction,surface.wo);
#endif
    if (cosine <= 0.0f || dot(surface.ns, surface.wo) <= 0.0f
        || dot(surface.ng, direction) <= 0.0f)
        return 0.0f;
    if (lobe == 1u)
        return (1.0f - surface.pSpec) * (saturate(cosine) * kUpt05PbrInvPi);
    if (surface.deltaPrimary) return 0.0f;
    return surface.pSpec * Upt05OpenPbrGgxReflectionPdf(surface.roughness,
        surface.ns, direction, surface.wo);
}

public float RcpPdfMarginal(RcpSurface surface, float3 direction)
{
    return RcpPdfJoint(surface, direction, 1u)
        + RcpPdfJoint(surface, direction, 2u);
}

public uint RcpSelectLobe(RcpSurface surface, float random)
{
    return random < surface.pSpec ? 2u : 1u;
}

public float3 RcpSampleLobe(RcpSurface surface, uint lobe, float u, float v)
{
    if (lobe == 2u)
    {
        float3 direction;
        Upt05OpenPbrSampleGgxVndf(surface.roughness, surface.ns,
            surface.wo, float2(u, v), direction);
        return direction;
    }
    float radius = sqrt(u);
    float angle = kUpt05PbrTwoPi * v;
    float3 proposalNormal=surface.ns;
#ifdef UPT_COMPILED_DECALS
    if (surface.decal.marked && any(surface.decal.diffuse>0.0)) proposalNormal=surface.ng;
#endif
    return Upt05OpenPbrLocalToWorld(proposalNormal, float3(radius * cos(angle),
        radius * sin(angle), sqrt(max(0.0f, 1.0f - u))));
}
