#include "OrdinaryGlassShared.hlsli"
#include "upt_receiver_flags.hlsli"

import replica_scene;
import upt04_initial_bindings;
import upt04_light_contract;
import upt04_local_light_proposal;
import upt04_material_texture_decode;
import upt04_material_set_live_probe;
import upt04_receiver_decals;

#if GLASS_HDR16
[[vk::binding(596,0), vk::image_format("rgba16f")]] RWTexture2D<float4> beauty;
#else
[[vk::binding(596,0), vk::image_format("rgba32f")]] RWTexture2D<float4> beauty;
#endif
[[vk::binding(597,0)]] Texture2D<uint> hitPane;
[[vk::binding(598,0)]] ByteAddressBuffer vertices;
[[vk::binding(599,0)]] ByteAddressBuffer draws;
[[vk::binding(600,0)]] ConstantBuffer<GlassView> view;
[[vk::binding(601,0)]] Texture2DArray<uint4> primaryReceiver;
[[vk::binding(602,0)]] SamplerState glassClamp;
[[vk::binding(603,0)]] Texture2DArray<uint4> primaryIdentity;

#if GLASS_DISTORTION
[[vk::binding(604,0)]] Texture2D<float4> transmissionSnapshot;
[[vk::binding(605,0)]] Texture2D<float> paneDepth;

// Use the same sample footprint as pane occlusion, including at Quality scale.
bool GlassBackground(int2 pixel, float paneZ, out float depth, out bool surface)
{
    const float2 screen = (float2(pixel) + 0.5 - view.jitter.zw) / view.extent.xy;
    const float2 sample = screen * view.source.xy + view.jitter.xy - 0.5;
    const int2 lo = int2(floor(sample + 0.001));
    const int2 hi = int2(ceil(sample - 0.001));
    depth = 0.0;
    surface = (primaryReceiver.Load(int4(clamp(lo,int2(0),int2(view.source.xy)-1),3,0)).w & 1u) != 0u;
    for (int y = lo.y; y <= hi.y; ++y) for (int x = lo.x; x <= hi.x; ++x) {
        const int2 q = clamp(int2(x,y), int2(0), int2(view.source.xy)-1);
        const uint control = primaryReceiver.Load(int4(q,3,0)).w;
        const bool hit = (control & 1u) != 0u;
        if (hit != surface || (control & UPT_RECEIVER_DEPTH_HACK) != 0u) return false;
        if (!hit) continue;
        const float3 position = asfloat(primaryReceiver.Load(int4(q,0,0)).xyz);
        const float z = dot(position - view.origin.xyz, view.forward.xyz);
        if (!(z > paneZ + 0.5) || !isfinite(z)) return false;
        if (depth != 0.0 && abs(z - depth) > max(1.5, 0.01 * depth)) return false;
        if (depth == 0.0) depth = z;
    }
    return true;
}

bool GlassTransmissionSample(int2 pixel, uint drawId, float originalDepth, bool originalHit)
{
    const uint code = hitPane.Load(int3(pixel, 0));
    if (code == 0u || ((code - 1u) >> 16u) != drawId) return false;
    // Undo the coverage projection at this tap, not at the original pixel.
    const float projectedDepth = paneDepth.Load(int3(pixel, 0));
    if (!(projectedDepth < 1.0)) return false;
    const float paneZ = kGlassCoverageNear / (1.0 - projectedDepth);
    float depth;
    bool surface;
    return GlassBackground(pixel, paneZ, depth, surface) && surface == originalHit &&
        abs(depth - originalDepth) <= max(1.5, 0.01 * originalDepth);
}

float2 GlassTransmissionSlope(float3 direction, float forward)
{
    return float2(dot(direction, view.left.xyz), dot(direction, view.up.xyz)) / forward;
}

float3 GlassTransmission(uint2 pixel, uint drawId, float3 ray, float3 smoothNormal,
    float3 bumpedNormal, float paneZ, float3 original)
{
    if (all(bumpedNormal == smoothNormal)) return original;
    float originalDepth;
    bool originalHit;
    if (!GlassBackground(int2(pixel), paneZ, originalDepth, originalHit)) return original;

    // Project both thin-pane directions to the same receiver depth. Subtract the
    // smooth direction so only the authored pattern moves the straight-through image.
    // A sky miss uses the angular limit of the projection.
    const float airToGlass = 1.0 / 1.5;
    const float3 smooth = refract(ray, smoothNormal, airToGlass);
    const float3 bumped = refract(ray, bumpedNormal, airToGlass);
    const float smoothForward = dot(smooth, view.forward.xyz);
    const float bumpedForward = dot(bumped, view.forward.xyz);
    if (!(smoothForward > 1e-4 && bumpedForward > 1e-4)) return original;
    const float depthRatio = originalHit ? 1.0 - paneZ / originalDepth : 1.0;
    const float2 slope = GlassTransmissionSlope(bumped, bumpedForward) -
        GlassTransmissionSlope(smooth, smoothForward);
    float2 offset = -slope * depthRatio * view.extent.xy / (2.0 * float2(view.forward.w, view.left.w));
    const float magnitude = length(offset);
    if (!(magnitude >= 0.1 && isfinite(magnitude))) return original;
    offset *= min(1.0, kGlassDistortionLimit / magnitude);
    const float2 target = float2(pixel) + offset;
    const int2 lo = int2(floor(target));
    const int2 end = int2(view.snapshot.xy + view.snapshot.zw);
    if (any(lo < int2(view.snapshot.xy)) || any(lo + 1 >= end)) return original;
    // Walk the crossed pixel cells, including both neighbors at a corner.
    // Checking the end taps alone can jump over a one-pixel foreground edge.
    const int2 step = int2(offset.x < 0.0 ? -1 : 1, offset.y < 0.0 ? -1 : 1);
    const float2 interval = 1.0 / max(abs(offset), 1e-6);
    float2 nextEdge = 0.5 * interval;
    int2 crossed = int2(pixel);
    [loop]
    for (int i = 0; i < 18 && min(nextEdge.x, nextEdge.y) <= 1.0; ++i) {
        const bool crossX = nextEdge.x <= nextEdge.y + 1e-5;
        const bool crossY = nextEdge.y <= nextEdge.x + 1e-5;
        if (crossX && crossY &&
            (!GlassTransmissionSample(crossed + int2(step.x, 0), drawId, originalDepth, originalHit) ||
             !GlassTransmissionSample(crossed + int2(0, step.y), drawId, originalDepth, originalHit)))
            return original;
        if (crossX) { crossed.x += step.x; nextEdge.x += interval.x; }
        if (crossY) { crossed.y += step.y; nextEdge.y += interval.y; }
        if (!GlassTransmissionSample(crossed, drawId, originalDepth, originalHit)) return original;
    }

    float3 taps[4];
    [unroll]
    for (int i = 0; i < 4; ++i) {
        const int2 q = lo + int2(i & 1, i >> 1);
        if (!GlassTransmissionSample(q, drawId, originalDepth, originalHit)) return original;
        taps[i] = transmissionSnapshot.Load(int3(q - int2(view.snapshot.xy),0)).rgb;
    }
    const float2 w = frac(target);
    return lerp(lerp(taps[0],taps[1],w.x),lerp(taps[2],taps[3],w.x),w.y);
}
#endif

float4 SampleGlass(uint image, float2 uv, bool wrap)
{
    if (wrap) return gUpt04MaterialTextures[NonUniformResourceIndex(image)].SampleLevel(gUpt04MaterialSampler, uv, 0);
    return gUpt04MaterialTextures[NonUniformResourceIndex(image)].SampleLevel(glassClamp, uv, 0);
}

float2 GlassUv(float2 uv, uint byteOffset)
{
    const float3 st = float3(uv, 1.0);
    const float3 u = asfloat(draws.Load3(byteOffset));
    const float3 v = asfloat(draws.Load3(byteOffset + 12u));
    return float2(dot(st, u), dot(st, v));
}

float3 GlassBitangent(GlassVertex vertex)
{
    return cross(vertex.normal, vertex.tangent) *
        (vertex.handedness < 0.0 ? -1.0 : 1.0);
}

float3 GlassNormal(GlassDraw draw, GlassVertex a, GlassVertex b, GlassVertex c,
    float3 barycentric, float2 bumpUv, float3 ray, float3 geometricNormal,
    out float3 smoothNormal, out float3 transmissionNormal)
{
    smoothNormal = geometricNormal;
    transmissionNormal = geometricNormal;
    const float3 normal = GlassTransform(draw,
        a.normal * barycentric.x + b.normal * barycentric.y + c.normal * barycentric.z, 0.0);
    const float normalLength = dot(normal, normal);
    if (!(normalLength > 1e-8 && isfinite(normalLength))) return geometricNormal;
    const float3 meshNormal = normal * rsqrt(normalLength);
    const float side = dot(meshNormal, geometricNormal) < 0.0 ? -1.0 : 1.0;
    const float3 n = meshNormal * side;
    const float3 smooth = reflect(ray, n);
    const float3 unbumped = dot(n, ray) < 0.0 && dot(smooth, geometricNormal) > 0.0
        ? n : geometricNormal;
    smoothNormal = dot(n, ray) < 0.0 ? n : geometricNormal;
    transmissionNormal = smoothNormal;
    if (draw.mesh.z == ~0u) return unbumped;

    const float3 tangent = GlassTransform(draw,
        a.tangent * barycentric.x + b.tangent * barycentric.y + c.tangent * barycentric.z, 0.0);
    const float3 t = tangent - n * dot(n, tangent);
    const float tangentLength = dot(t, t);
    if (!(tangentLength > 1e-8 && isfinite(tangentLength))) return unbumped;
    const float3 tx = t * rsqrt(tangentLength);
    const float3 bitangent = GlassTransform(draw, GlassBitangent(a) * barycentric.x +
        GlassBitangent(b) * barycentric.y + GlassBitangent(c) * barycentric.z, 0.0);
    const float3 ty = cross(n, tx);
    const float sign = dot(ty, bitangent) < 0.0 ? -1.0 : 1.0;
    // NativeSourceProvider certifies the image as BC3 CFM_NORMAL_DXT5.
    const float2 bump = SampleGlass(draw.mesh.z, bumpUv,
        (draw.coverageControl.w & 2u) != 0u).wy * 2.0 - 1.0;
    const float3 ns = tx * bump.x + ty * (sign * bump.y) +
        n * sqrt(max(0.0, 1.0 - dot(bump, bump)));
    const float lengthSq = dot(ns, ns);
    if (!(lengthSq > 1e-8 && isfinite(lengthSq)) || dot(ns, ray) >= 0.0) return unbumped;
    const float3 bumpedNormal = ns * rsqrt(lengthSq);
    if (dot(n, ray) < 0.0) transmissionNormal = bumpedNormal;
    return dot(reflect(ray, bumpedNormal), geometricNormal) > 0.0 ? bumpedNormal : unbumped;
}

float GlassFresnel(float cosine)
{
    const float grazing = 1.0 - saturate(cosine);
    const float square = grazing * grazing;
    return 0.04 + 0.96 * square * square * grazing;
}

// Native translucent interactions do not cast a shadow ray. This thin-sheet
// approximation uses current analytic lights. Keep the distance fade for
// stock spheres and the single terminal reflection ray as the only extra trace.
float3 GlassDirect(float3 position, float3 n, float3 v, uint firstLight)
{
    float3 sum = 0.0;
    for (uint i = 0; i < 8u; ++i) {
        const uint id = draws.Load(firstLight + 4u * i);
        if (id == ~0u) break;
        const Upt04UnifiedLightRecord light = Upt04LoadCurrentLightRecord(id);
        float3 l;
        float fade, omega;
        float3 radiance = max(light.radianceAndLuminance.rgb, 0.0);
        if (Upt04IsRectangle(light)) {
            const Upt04LocalLightSample probe = Upt04SampleAnalyticLight(light, position, float2(0.5));
            if (probe.status != kUpt04SampleValidPositive) continue;
            l = probe.direction;
            radiance = probe.radiance;
            fade = 1.0f;
            // Same bounded projected-solid-angle scale as the stock highlight.
            omega = saturate(0.31830988618f / probe.solidAnglePdf);
        } else {
            const float3 delta = light.positionAndRadius.xyz - position;
            const float distanceSq = dot(delta, delta);
            if (!(distanceSq > 1e-6)) continue;
            const float range = light.uvOrDoomParams.x;
            fade = saturate(1.0 - distanceSq / (range * range));
            const float radius = light.positionAndRadius.w;
            omega = saturate(radius * radius / distanceSq);
            l = delta * rsqrt(distanceSq);
        }
        if (dot(n, l) <= 0.0) continue;
        const float3 halfway = l + v;
        const float3 h = halfway * rsqrt(max(dot(halfway, halfway), 1e-6));
        const float gloss = pow(saturate(dot(n, h)), 16.0);
        // A clear dielectric reflects direct light. A broad diffuse term
        // makes the pane glow and hides the separately lit geometry behind it.
        const float fresnel = GlassFresnel(dot(v, h));
        sum += radiance * (omega * fade * fade * fresnel * gloss);
    }
    return sum;
}

// Display pixels can represent a footprint between internal samples. Both
// screen ordering and the optical resolve use this same pane test.
bool GlassVisible(float z, uint receiverMaterial, float3 pa, float3 planeNormal, int2 lo, int2 hi)
{
    for (int y = lo.y; y <= hi.y; ++y) for (int x = lo.x; x <= hi.x; ++x) {
        const int2 q = clamp(int2(x,y), int2(0), int2(view.source.xy)-1);
        const uint control = primaryReceiver.Load(int4(q,3,0)).w;
        if (receiverMaterial != 0u) {
            if ((control & (1u | UPT_RECEIVER_DEPTH_HACK)) != 1u) return false;
            const uint version = (control & UPT_RECEIVER_VERSION_MASK) >> 16u;
            const uint stableMaterial = version == 2u ? primaryReceiver.Load(int4(q,2,0)).w
                : primaryIdentity.Load(int4(q,0,0)).x;
            if (stableMaterial != receiverMaterial) return false;
            const float3 receiver = asfloat(primaryReceiver.Load(int4(q,0,0)).xyz);
            if (abs(dot(receiver - pa, planeNormal)) > 0.04) return false;
            continue;
        }
        if ((control & 1u) == 0u) continue;
        const float3 receiver = asfloat(primaryReceiver.Load(int4(q,0,0)).xyz);
        const float receiverZ = dot(receiver - view.origin.xyz, view.forward.xyz);
        if ((control & UPT_RECEIVER_DEPTH_HACK) != 0u) {
            const float n = view.extent.z;
            if (0.999 - n / z >= 0.25 * (0.999 - n / receiverZ)) return false;
        } else if (z >= receiverZ - 0.02) return false;
    }
    return true;
}

#ifdef UPT_COMPILED_DECALS

void ResolveFreeScreens(uint2 pixel, float3 ray, float paneT, int2 lo, int2 hi)
{
    const bool front = view.screens.x == 2u;
    const bool weapon = view.screens.x == 3u;
    if (front && paneT == 0.0) return;
    const float forward = dot(ray, view.forward.xyz);
    float endZ = 1.0e30;
    bool planar = !front && !weapon && any(lo != hi) &&
        all(lo >= int2(0)) && all(hi < int2(view.source.xy));
    float3 planePoint = 0.0;
    float3 planeNormal = 0.0;
    for (int y = lo.y; y <= hi.y; ++y) for (int x = lo.x; x <= hi.x; ++x) {
        const int2 q = clamp(int2(x,y), int2(0), int2(view.source.xy)-1);
        const uint control = primaryReceiver.Load(int4(q,3,0)).w;
        if ((control & 1u) == 0u) {
            planar = false;
            continue;
        }
        const float3 receiver = asfloat(primaryReceiver.Load(int4(q,0,0)).xyz);
        const float z = dot(receiver - view.origin.xyz, view.forward.xyz);
        const float n = view.extent.z;
        const bool weaponReceiver = (control & UPT_RECEIVER_DEPTH_HACK) != 0u;
        planar = planar && !weaponReceiver && isfinite(z) && z > 0.0;
        if (planar) {
            const float3 normal = asfloat(primaryReceiver.Load(int4(q,1,0)).xyz);
            const float normalSq = dot(normal, normal);
            planar = abs(normalSq - 1.0) < 1e-3;
            if (planar && all(q == lo)) {
                planeNormal = normal;
                planePoint = receiver;
            } else if (planar) {
                planar = LateSameReceiverPlane(planePoint, planeNormal, receiver, normal);
            }
        }
        float projected = 0.999 - n / z;
        if (weaponReceiver) projected *= 0.25;
        if (weapon) projected *= 4.0;
        const float denominator = 0.999 - projected;
        const float limit = weapon==weaponReceiver ? z + (weapon ? 0.004 : -0.02)
            : (denominator>0.0 ? n/denominator : 1.0e30);
        endZ = min(endZ, limit);
    }
    if (planar) {
        // All taps represent one surface. Compare its depth on the marker's display ray.
        const float denominator = dot(planeNormal, ray);
        if (abs(denominator) >= 1e-3) {
            const float z = (dot(planeNormal, planePoint - view.origin.xyz) / denominator) * forward;
            if (isfinite(z) && z > 0.0) endZ = z - 0.02;
        }
    }
    float nearT = front || paneT == 0.0 ? 0.1 : paneT;
    if (weapon) {
        const float n = view.extent.z;
        nearT = max(0.1,n/forward);
        if (paneT>0.0) {
            const float denominator = 0.999 - 4.0*(0.999 - n/(forward*paneT));
            if (denominator>0.0) endZ=min(endZ,n/denominator);
        }
    }
    const float farT = front ? paneT : endZ / forward;
    float3 contribution;
    float3 transmission;
    if (nearT < farT && UptFreeScreenLayers(view.origin.xyz, ray, nearT, farT,
            gUpt04MaterialSampler, contribution, transmission, weapon, true)) {
        float4 hdr = beauty[pixel];
        hdr.rgb = contribution + transmission * hdr.rgb;
        beauty[pixel] = hdr;
    }
}
#endif

[numthreads(8,8,1)]
void main(uint3 t : SV_DispatchThreadID)
{
    const uint2 pixel = t.xy + view.source.zw;
    if (any(pixel >= uint2(view.extent.xy))) return;
    const bool optics = view.screens.x == 0u;
    const uint code = optics || view.screens.y != 0u ? hitPane.Load(int3(pixel,0)) : 0u;
    if (code == 0u && (optics || view.screens.x == 2u)) return;
    const float2 screen = (float2(pixel) + 0.5 - view.jitter.zw) / view.extent.xy;
    const float2 ndc = 2.0 * screen - 1.0;
    const float3 ray = normalize(view.forward.xyz - ndc.x * view.forward.w * view.left.xyz -
                                              ndc.y * view.left.w * view.up.xyz);
    const float2 guideCoord = screen * view.source.xy + view.jitter.xy - 0.5;
    const int2 lo = int2(floor(guideCoord + 0.001));
    const int2 hi = int2(ceil(guideCoord - 0.001));
#ifdef UPT_COMPILED_DECALS
    if (code == 0u) {
        ResolveFreeScreens(pixel, ray, 0.0, lo, hi);
        return;
    }
#endif
    const uint key = code - 1u;
    const uint drawOffset = (key >> 16u) * kGlassDrawBytes;
    const GlassDraw draw = draws.Load<GlassDraw>(drawOffset);
    const uint first = (draw.mesh.x + (key & 65535u) * 3u) * 48u;
    const GlassVertex a = vertices.Load<GlassVertex>(first);
    const GlassVertex b = vertices.Load<GlassVertex>(first + 48u);
    const GlassVertex c = vertices.Load<GlassVertex>(first + 96u);
    const float3 pa = GlassTransform(draw, a.position, 1.0);
    const float3 e1 = GlassTransform(draw, b.position - a.position, 0.0);
    const float3 e2 = GlassTransform(draw, c.position - a.position, 0.0);
    const float3 pvec = cross(ray, e2);
    const float det = dot(e1, pvec);
    const float3 org = view.origin.xyz - pa;
    const float3 qvec = cross(org, e1);
    float distance = abs(det) >= 1e-8 ? dot(e2,qvec) / det : 0.0;
    const float3 planeNormal = normalize(cross(e1, e2));
    const uint receiverMaterial = draws.Load(drawOffset + 212u);
    const bool visible = distance >= 0.1 && distance < 100000.0 &&
        GlassVisible(dot(ray, view.forward.xyz) * distance, receiverMaterial, pa, planeNormal, lo, hi);
#ifdef UPT_COMPILED_DECALS
    if (!optics) {
        ResolveFreeScreens(pixel, ray, visible ? distance : 0.0, lo, hi);
        return;
    }
#endif
    if (!visible) return;
    const float3 position = view.origin.xyz + ray * distance;
    const float z = dot(ray, view.forward.xyz) * distance;
    const float2 bc = float2(dot(org,pvec), dot(ray,qvec)) / det;
    const float wa = 1.0 - bc.x - bc.y;
    const float2 uv = a.uv*wa + b.uv*bc.x + c.uv*bc.y;
    float3 ng = planeNormal;
    if (dot(ng,ray)>0.0) ng = -ng;
    const float3 barycentric = float3(wa, bc);
    const uint flags = draw.coverageControl.w;
    // A certified mirror already owns depth and guides. Replace only its
    // beauty, in the receiver pass before any ordinary glass in front.
    const bool mirror = (flags & 512u) != 0u;
    if (receiverMaterial != 0u && !mirror) {
        const uint image = draws.Load(drawOffset + 184u);
        const float4 texel = SampleGlass(image, GlassUv(uv, drawOffset + 188u), (flags & 1024u) != 0u);
        float4 hdr = beauty[pixel];
        hdr.rgb = lerp(hdr.rgb, Upt04MaterialSrgbToLinear3(texel.rgb), saturate(texel.a));
        beauty[pixel] = hdr;
        return;
    }
    const bool filterOnly = (flags & 256u) != 0u;
    const bool lit = (flags & (32u | 128u)) != 0u && draws.Load(drawOffset + 152u) != ~0u;
    float4 hdr = beauty[pixel];
    float3 n = ng;
    float reflectance = mirror ? 1.0 : 0.0;
    if (!filterOnly && !mirror) {
        float3 smoothNormal, transmissionNormal;
        n = GlassNormal(draw, a, b, c, barycentric,
            draw.mesh.z == ~0u ? uv : GlassUv(uv, drawOffset + 104u), ray, ng,
            smoothNormal, transmissionNormal);
        reflectance = GlassFresnel(dot(n, -ray));
#if GLASS_DISTORTION
        hdr.rgb = GlassTransmission(pixel, key >> 16u, ray, smoothNormal, transmissionNormal, z, hdr.rgb);
#endif
        hdr.rgb *= 1.0 - reflectance;
        if (lit)
            hdr.rgb += GlassDirect(position, n, -ray, drawOffset + 152u);
    }
    if (reflectance > 0.0) {
        const float3 reflected = RcpGlassRadiance(position, ng, reflect(ray, n), uint(view.extent.w));
        hdr.rgb = mirror ? reflected : hdr.rgb + reflectance * reflected;
    }
    if ((filterOnly || mirror) && draw.mesh.w != ~0u) {
        const float4 f = SampleGlass(draw.mesh.w, GlassUv(uv, drawOffset + 128u),
            (flags & 4u) != 0u);
        hdr.rgb *= (flags & 8u) != 0u ? Upt04MaterialYCoCgToRgb(f) : f.rgb;
    }
    beauty[pixel] = hdr;
}
