import replica_types;
import replica_material;
import upt04_material_set_live_probe;

public struct RcpWeaponGuiLight
{
    public float4 s, t, falloff;
    public float3 origin;
    public uint projectionTexture;
    public float3 rgb;
    public uint falloffTexture;
};

public bool RcpWeaponGuiLightCoordinates(RcpWeaponGuiLight light, float3 position,
    out float3 uvw, out float3 direction)
{
    uvw = 0.0;
    direction = 0.0;
    if (!any(light.rgb > 0.0)) return false;
    const float4 point = float4(position, 1.0);
    uvw = float3(dot(light.s, point), dot(light.t, point), dot(light.falloff, point));
    if (!all(isfinite(uvw)) || any(uvw < 0.0) || any(uvw > 1.0)) return false;
    const float3 delta = light.origin - position;
    const float d2 = dot(delta, delta);
    if (!isfinite(d2) || d2 <= 1e-8) return false;
    direction = delta * rsqrt(d2);
    return true;
}

public float3 RcpWeaponGuiLightIncident(float3 projection, float3 falloff, float3 rgb)
{
    return Upt04MaterialSrgbToLinear3(saturate(projection * falloff)) * rgb;
}

public float3 RcpWeaponGuiLightResponse(RcpSurface receiver, float3 direction, float3 incident)
{
    return RcpEvalAll(receiver, direction) * incident;
}
