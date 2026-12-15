// SPDX-License-Identifier: GPL-3.0-or-later
// Accepted primary receiver planes. Motion stores the previous world-space hit
// position only for a continuous rigid or skinned instance.
import upt04_receiver_decals;
import upt_scene_contract;
import upt_projected_decal_address;

[[vk::binding(0,0)]] Texture2DArray<uint4> receiver;
[[vk::binding(1,0)]] Texture2D<uint4> previousPosition;
[[vk::binding(2,0)]] RWTexture2D<float> depth;
[[vk::binding(3,0)]] RWTexture2D<float2> motion;
[[vk::binding(4,0)]] RWTexture2D<float4> albedo;
[[vk::binding(5,0)]] RWTexture2D<float4> specular;
[[vk::binding(6,0)]] RWTexture2D<float4> normalRoughness;
[[vk::binding(7,0)]] RWTexture2D<float> specularDistance;
[[vk::binding(8,0)]] SamplerState materialSampler;
[[vk::binding(9,0)]] StructuredBuffer<uint4> decalRows;
[[vk::binding(10,0)]] StructuredBuffer<float4> currentPath;

struct View {
    float4 origin;  // w: far plane (current), history valid (previous)
    float4 forward; // w: horizontal tangent
    float4 left;    // w: vertical tangent
    float4 up;      // w: near plane (current), logical texture count (previous)
};
struct Cameras { View current; View previous; };
[[vk::push_constant]] ConstantBuffer<Cameras> cameras;

float2 project(View view, float3 relative, float z)
{
    return -float2(dot(view.left.xyz, relative) / view.forward.w,
                   dot(view.up.xyz, relative) / view.left.w) * (0.5 / z) + 0.5;
}

[numthreads(8,8,1)]
void main(uint3 thread : SV_DispatchThreadID)
{
    uint2 size;
    depth.GetDimensions(size.x, size.y);
    uint2 p = thread.xy;
    if (any(p >= size)) return;

    uint control = receiver.Load(int4(p, 3, 0)).w;
    bool valid = (control & 1u) != 0u;
    // Terminal sky is a directional signal. Use rotation, not the aperture's
    // translation, for sky radiance motion. True misses stay black.
    bool sky = (control & 0x4000u) != 0u;
    float3 pos = asfloat(receiver.Load(int4(p, 0, 0)).xyz);
    float3 relative = pos - cameras.current.origin.xyz;
    float z = dot(cameras.current.forward.xyz, relative);
    float nearZ = cameras.current.up.w;
    float farZ = cameras.current.origin.w;
    depth[p] = valid && !sky && z > 0.0
        ? saturate(farZ * (1.0 - nearZ / max(z, nearZ)) / (farZ - nearZ)) : 1.0;

    const float invalid = 3.402823466e+38;
    float2 mv = float2(invalid);
    const uint4 packedSpec = receiver.Load(int4(p, 5, 0));
    if (valid && cameras.previous.origin.w > 0.5 && z > 0.0) {
        float4 prevHit = asfloat(previousPosition.Load(int3(p, 0)));
        // The low nibble is the receiver class. Decal chart IDs occupy higher bits.
        bool staticSurface = (packedSpec.w & 0xFu) == 0u;
        // Reset local history for changed/recycled owners, instead of treating
        // their current hit as a valid previous-frame object position.
        if (sky || staticSurface || prevHit.w > 0.5) {
            float3 oldRelative = sky ? relative :
                (staticSurface ? pos : prevHit.xyz) - cameras.previous.origin.xyz;
            float oldZ = dot(cameras.previous.forward.xyz, oldRelative);
            if (oldZ > 0.0) {
                float2 delta = project(cameras.previous, oldRelative, oldZ)
                             - project(cameras.current, relative, z);
                if (all(isfinite(delta))) mv = delta;
            }
        }
    }
    motion[p] = mv;
    float4 diffuseGuide = 0.0;
    float4 specularGuide = 0.0;
    if (valid && !sky) {
        diffuseGuide = float4(asfloat(receiver.Load(int4(p, 4, 0)).xyz), 1.0);
        specularGuide = float4(asfloat(packedSpec.xyz), 1.0);
        const uint permanent = (packedSpec.w & kUptOpaqueDecalChartMask) >> 16u;
        const uint projected = UptUnpackProjectedDecal(packedSpec.w);
        const uint textureCount = uint(cameras.previous.up.w);
        if (textureCount!=0u && (permanent!=0u || projected!=0u)) {
            const UptReceiverDecal decal = UptApplyProjectedDecal(
                UptLoadReceiverDecal(permanent,pos,decalRows,materialSampler,textureCount,
                    asfloat(receiver.Load(int4(p, 3, 0)).xyz)),
                projected,pos,decalRows,materialSampler,textureCount,
                asfloat(receiver.Load(int4(p, 3, 0)).xyz),true);
            if (decal.marked) {
                diffuseGuide.rgb = saturate((diffuseGuide.rgb+decal.diffuse)*decal.multiplier);
                specularGuide.rgb = saturate(specularGuide.rgb*decal.multiplier);
            }
        }
    }
    albedo[p] = diffuseGuide;
    specular[p] = specularGuide;
    normalRoughness[p] = valid && !sky
        ? float4(asfloat(receiver.Load(int4(p, 2, 0)).xyz), asfloat(receiver.Load(int4(p, 1, 0)).w))
        : float4(cameras.current.forward.xyz, 1.0);
    // Current camera sample only. The path pass stores world-space
    // segment length, with zero for diffuse, sky and miss.
    const float hitDistance = abs(currentPath[p.y * size.x + p.x].w);
    specularDistance[p] = valid && !sky && isfinite(hitDistance) ? hitDistance : 0.0;
}
