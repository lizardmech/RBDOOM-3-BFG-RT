#define UPT_PUBLIC public
#include "upt_contract.hlsli"

// Mirrors gpu::CompiledFrontCutout in both immutable triangle-class words.
public static const uint kUptCompiledFrontCutout=0x20000000u;
// Triangle class only. Never a response or candidate material flag.
public static const uint kUptCompiledCutoutShadow=0x40000000u;

#if UPT_COMPILED_FRONT_CUTOUT
// Compiled PROC ranges preserve native clockwise triangle order. In the current
// non-flipped static Vulkan instances the authored visible side reports back-facing.
public bool UptCompiledFrontCutoutRejects(uint triangleFlags,bool hardwareFrontFace)
{
    return (triangleFlags&kUptCompiledFrontCutout)!=0u && hardwareFrontFace;
}
#endif

public static const uint kUptSceneAbiVersion = 2u;
public static const uint kUptSceneAbsent = 0xffffffffu;
public static const uint kUptMaterialSpecularSecondaryUv = 0x80000u;
public static const uint kUptMaterialOpaqueEmitter = 0x00400000u;
public static const uint kUptMaterialRigidEmitterTint = 0x00800000u;
public static const uint kUptSceneStaticBucketBit = 0x00800000u;
public static const uint kUptMaterialLayeredEmitter = 0x01000000u;
public static const uint kUptMaterialRigidInteractionSwitch = 0x00200000u;
public static const uint kUptMaterialUnitAlphaLightBody = 0x04000000u;
public float3 UptUnlitPictureLinear(float3 srgb)
{
    return select(srgb <= 0.04045f, srgb / 12.92f, pow((srgb + 0.055f) / 1.055f, float3(2.4f)));
}
public static const uint kUptMaterialAnimatedUv = 0x08000000u;
// Cutouts animate four separate charts. On opaque surfaces this bit selects
// a common turbulent chart and the unused alpha width stores the flow slot.
public bool UptOpaqueFlow(uint flags) {
    return (flags & (kUptMaterialAnimatedUv | 1u)) == kUptMaterialAnimatedUv;
}
public static const uint kUptMaterialSkinnedDissolve = 0x10000000u;
public static const uint kUptMaterialNativeAdditiveSrgb = 0x20000000u;
public static const uint kUptMaterialRigidConditionalEmitter = 0x40000000u;
public static const uint kUptMaterialAdditiveArtwork = 0x80000000u;
// Response classification1, separate from the material and coverage flags.
public static const uint kUptArtworkConstantPower = 1u << 30u;
public static const uint kUptArtworkBoundPower = 1u << 31u;
public static const uint kUptTriangleSurfaceClassMask = 0xffu;

// Static opaque triangles split the 12-bit chart ID between bits 8-15 and
// 24-27. Bit 16 selects the geometric normal. Reading the contiguous receiver
// field here would make normal mapping depend on the chart's low bit.
public uint UptStaticTriangleDecalChart(uint triangleFlags)
{
    return ((triangleFlags >> 8u) & 0xffu) | ((triangleFlags >> 16u) & 0xf00u);
}

public static const uint kUptOpaqueDecalChartMask = 0x0fff0000u;

public float3 UptNativeRgbToLinear(float3 encoded)
{
    return select(encoded <= 0.04045, encoded / 12.92,
        pow((encoded + 0.055) / 1.055, 2.4));
}

public float3 UptNativeAdditiveRadiance(float3 filteredTexel, float3 stageRgb, float mapContrast)
{
    // The native texture-color pass filters encoded RGB, modulates it by
    // the evaluated stage color, then converts to linear. Native ONE,ONE draws
    // arrive with per-stage RGB already clamped. Apply HDR gain after decoding.
    const float3 encoded = saturate(filteredTexel * stageRgb);
    const float3 radiance = UptNativeRgbToLinear(encoded);
    if (mapContrast == 0.0f)
        return radiance;

    // Use the map before stage tint so native fades and saturated cores retain
    // their color. One scalar after decode preserves linear RGB ratios.
    const float peak = max(filteredTexel.x, max(filteredTexel.y, filteredTexel.z));
    return radiance * lerp(1.0f, smoothstep(0.0f, 0.85f, peak), mapContrast);
}

public float3 UptSceneRigidEmitterTint(UptSceneInstance instance)
{
    return asfloat(uint3(instance.reserved0, instance.reserved1, instance.reserved2));
}

public static const uint kUptScenePoolCount = 4u;
#ifndef UPT_LEAN_IDENTITY
#define UPT_LEAN_IDENTITY 0
#endif
public static const uint kUptReceiverAbiVersion = UPT_LEAN_IDENTITY ? 2u : 1u;
public static const uint kUptReceiverSourceAccepted = 1u << 4u;
public static const uint kUptReceiverMotionWritten = 1u << 5u;
public static const uint kUptReceiverEmissionWritten = 1u << 6u;
public static const uint kUptReceiverIdentityWritten = 1u << 7u;
public static const uint kUptReceiverStatusWritten = 1u << 8u;

// Overflow-safe element range. Allocation capacity is never a logical count.
public bool UptSceneRangeValid(uint base, uint count, uint logicalCount)
{
    return base <= logicalCount && count <= logicalCount - base;
}
