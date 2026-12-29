import upt04_light_contract;
import upt04_initial_bindings;
#include "../../../../PtRadialProfile.hlsli"

// Fixed initial-RIS budget for the first reference-shaped D0 slice. Both
// populated light domains receive proposals; visibility remains one ray for
// the locally selected result, not one ray per trial.
public static const uint kUpt04DirectRisBaselineCandidateCount = 8u;
public static const uint kUpt04DirectRisParityAnalyticCount = 8u;
public static const uint kUpt04DirectRisMaximumEmissiveCount = 16u;
public static const uint kUpt04DirectRisMaximumCandidateCount = 48u;
public static const uint kUpt04SecondaryNeeBounceIndex = 2u;

#ifndef UPT04_SECONDARY_NEE_ONE
#define UPT04_SECONDARY_NEE_ONE 0
#endif

// Study Q1: one pick + one visibility. Prefer the emissive domain when both
// are populated so Exact MIS and the forward schedule share one mixture.
public void Upt04CollapseSecondaryNeeOneCounts(
    inout uint emissiveTrials,
    inout uint analyticTrials)
{
#if UPT04_SECONDARY_NEE_ONE
    if (emissiveTrials > 0u)
    {
        emissiveTrials = 1u;
        analyticTrials = 0u;
    }
    else if (analyticTrials > 0u)
    {
        analyticTrials = 1u;
    }
#endif
}

// ReSTIR PT Enhanced section 7 uses an inverse-square NEE budget, 32 / i^2,
// clamped to one draw for each populated proposal domain. Primary NEE is i=1;
// the first continuation hit is i=2.
public uint Upt04InverseSquareNeeTrialCount(
    uint primaryTrialCount,
    uint bounceIndex)
{
    if (primaryTrialCount == 0u)
        return 0u;
    const uint safeIndex = max(bounceIndex, 1u);
    const uint divisor = safeIndex * safeIndex;
    return max(primaryTrialCount / divisor, 1u);
}

public uint Upt04DirectRisDomainTrialCount(
    Upt04LocalLightRanges ranges,
    uint lightType,
    uint proposalParity,
    uint configuredEmissiveTrials)
{
    const bool hasEmissive = ranges.emissiveCount != 0u;
    const bool hasAnalytic = ranges.analyticCount != 0u;
    if (!hasEmissive && !hasAnalytic)
        return 0u;
    if (proposalParity != 0u)
    {
        if (lightType == kUpt04LightEmissiveTriangle)
            return hasEmissive
                ? min(configuredEmissiveTrials,
                    kUpt04DirectRisMaximumEmissiveCount)
                : 0u;
        return hasAnalytic
            ? min(ranges.analyticCount, kUpt04DirectRisParityAnalyticCount)
            : 0u;
    }
    if (hasEmissive && hasAnalytic)
        return lightType == kUpt04LightEmissiveTriangle
            ? kUpt04DirectRisBaselineCandidateCount / 2u
            : kUpt04DirectRisBaselineCandidateCount
                - kUpt04DirectRisBaselineCandidateCount / 2u;
    if (lightType == kUpt04LightEmissiveTriangle)
        return hasEmissive ? kUpt04DirectRisBaselineCandidateCount : 0u;
    return hasAnalytic ? kUpt04DirectRisBaselineCandidateCount : 0u;
}

public uint Upt04DirectRisCandidateCount(
    Upt04LocalLightRanges ranges,
    uint proposalParity,
    uint configuredEmissiveTrials)
{
    return Upt04DirectRisDomainTrialCount(
            ranges, kUpt04LightEmissiveTriangle, proposalParity,
            configuredEmissiveTrials)
        + Upt04DirectRisDomainTrialCount(
            ranges, kUpt04LightDoomAnalytic, proposalParity,
            configuredEmissiveTrials);
}

public float Upt04DirectRisIdentityPdf(
    Upt04LocalLightRanges ranges,
    uint lightType,
    uint proposalParity,
    uint configuredEmissiveTrials)
{
    const uint domainCount = lightType == kUpt04LightEmissiveTriangle
        ? ranges.emissiveCount : ranges.analyticCount;
    const uint domainTrials = Upt04DirectRisDomainTrialCount(
        ranges, lightType, proposalParity, configuredEmissiveTrials);
    const uint totalTrials = Upt04DirectRisCandidateCount(
        ranges, proposalParity, configuredEmissiveTrials);
    return domainCount != 0u && domainTrials != 0u && totalTrials != 0u
        ? float(domainTrials)
            / float(totalTrials * domainCount)
        : 0.0f;
}

public bool Upt04LocalLightRangesStructurallyValid(
    Upt04LocalLightRanges ranges,
    uint currentLightCount)
{
    const uint totalCount = ranges.emissiveCount + ranges.analyticCount;
    return totalCount >= ranges.emissiveCount
        && ranges.emissiveStart <= currentLightCount
        && ranges.emissiveCount <= currentLightCount - ranges.emissiveStart
        && ranges.analyticStart <= currentLightCount
        && ranges.analyticCount <= currentLightCount - ranges.analyticStart;
}

public uint Upt04LocalLightRangeCount(Upt04LocalLightRanges ranges)
{
    const uint totalCount = ranges.emissiveCount + ranges.analyticCount;
    return totalCount >= ranges.emissiveCount ? totalCount : 0u;
}

public Upt04LocalLightSelection Upt04SelectUniformLocalLight(
    Upt04LocalLightRanges ranges,
    float identityRandom,
    float2 surfaceRandom)
{
    Upt04LocalLightSelection result = (Upt04LocalLightSelection)0;
    const uint totalCount = ranges.emissiveCount + ranges.analyticCount;
    if (totalCount == 0u || totalCount < ranges.emissiveCount
        || !isfinite(identityRandom)
        || identityRandom < 0.0f || identityRandom >= 1.0f
        || !all(isfinite(surfaceRandom))
        || any(surfaceRandom < 0.0f) || any(surfaceRandom >= 1.0f))
        return result;

    const uint localIndex = min(uint(identityRandom * float(totalCount)), totalCount - 1u);
    const bool emissive = localIndex < ranges.emissiveCount;
    result.valid = 1u;
    result.denseIndex = emissive
        ? ranges.emissiveStart + localIndex
        : ranges.analyticStart + (localIndex - ranges.emissiveCount);
    result.type = emissive ? kUpt04LightEmissiveTriangle : kUpt04LightDoomAnalytic;
    // Emissive selection is not a center-point light.  A geometry adapter must
    // replay its triangle before transport may build a visibility segment.
    result.requiresTriangleReplay = emissive ? 1u : 0u;
    result.selectionPdf = 1.0f / float(totalCount);
    result.sampleCoordinates = surfaceRandom;
    return result;
}

public bool Upt04SelectionMatchesRecord(
    Upt04LocalLightSelection selection,
    Upt04UnifiedLightRecord record)
{
    return selection.valid != 0u
        && selection.type == record.type
        && Upt04UnifiedLightRecordStructurallyValid(record);
}

public float3 Upt04BuildPerpendicular(float3 axis)
{
    const float3 candidate = abs(axis.z) < 0.999f
        ? cross(float3(0.0f, 0.0f, 1.0f), axis)
        : cross(float3(0.0f, 1.0f, 0.0f), axis);
    return normalize(candidate);
}

public float Upt04RaySphereNearT(
    float3 origin,
    float3 direction,
    float3 center,
    float radius)
{
    const float3 originToCenter = origin - center;
    const float b = dot(originToCenter, direction);
    const float c = dot(originToCenter, originToCenter) - radius * radius;
    const float discriminant = b * b - c;
    if (discriminant <= 0.0f)
        return 0.0f;
    return -b - sqrt(discriminant);
}

// The receiver P is h in front of aperture F. A back-plane emitter point Y
// at depth d projects to Q = P + t*(Y-P), t = h/(h+d). In aperture coordinates
// Qxy = d/(h+d)*Pxy + t*Yxy. Clip the projected rear box against the aperture.
// This is uniform sampling of the visible part of the rear rectangle: the
// projection is affine with constant dAfront/dArear = t*t. Transport and
// replay both use Q on the *front* plane, so a virtual recess never extends
// the visibility segment into the fixture or creates intersectable geometry.
struct Upt04Aperture
{
    float3 n, u, v;
    float2 lo, hi;
    float areaPdf;
    float2 shift, radii, chord, caps;
};

// Area of a unit circular segment from x to 1. Avoid cancellation near
// tangency, where acos(x) and x*sqrt(1-x*x) nearly coincide.
float Upt04DiscCap(float x)
{
    const float h = 1.0f - x;
    if (h < 0.025f)
        return 1.88561808f * h * sqrt(h) * (1.0f - h * (0.15f + 0.01339286f*h));
    return acos(x) - x * sqrt(max(0.0f, 1.0f - x*x));
}

bool Upt04ProjectDisc(float radius, float t, float2 shift, inout Upt04Aperture a)
{
    a.shift = shift;
    a.radii = float2(radius, radius*t);
    const float r = a.radii.y;
    const float d = length(shift);
    if (d >= radius + r || !(r > 0.0f)) return false;
    float area = 3.14159265359f * r * r;
    if (d > radius - r)
    {
        // The common chord splits the lens into two non-overlapping caps.
        const float2 delta = (radius-r)*(radius+r)*float2(1.0f,-1.0f);
        a.chord = clamp((d*d + delta) / (2.0f*d*a.radii), -1.0f, 1.0f);
        a.caps = a.radii*a.radii * float2(Upt04DiscCap(a.chord.x), Upt04DiscCap(a.chord.y));
        area = a.caps.x + a.caps.y;
    }
    if (!Upt04FinitePositive(area)) return false;
    a.areaPdf = 1.0f / area;
    return Upt04FinitePositive(a.areaPdf);
}

float2 Upt04SampleDisc(Upt04Aperture a, float2 xi)
{
    if (a.caps.x + a.caps.y == 0.0f)
    {
        // Concentric square-to-disc map keeps the deterministic glass probe centred.
        const float2 p = 2.0f*xi - 1.0f;
        if (all(p == 0.0f)) return a.shift;
        const bool horizontal = abs(p.x) > abs(p.y);
        const float r = horizontal ? p.x : p.y;
        const float phi = horizontal ? 0.7853981634f*p.y/r : 1.570796327f-0.7853981634f*p.x/r;
        return a.shift + (a.radii.y*r)*float2(cos(phi),sin(phi));
    }
    // Invert the area CDF along the line of centres, then sample the
    // perpendicular chord. No rejection loop or random dimensions added.
    const float pick = xi.x * (a.caps.x + a.caps.y);
    const bool front = pick < a.caps.x || a.caps.y == 0.0f;
    const float radius = front ? a.radii.x : a.radii.y;
    const float target = (front ? pick : pick-a.caps.x)/(radius*radius);
    float lo = front ? a.chord.x : a.chord.y;
    float hi = 1.0f;
    [loop] for (int i=0; i<18; ++i)
    {
        const float mid = 0.5f*(lo+hi);
        if (Upt04DiscCap(mid) > target) lo = mid;
        else hi = mid;
    }
    const float x = 0.5f*(lo+hi);
    const float y = (2.0f*xi.y-1.0f)*sqrt(max(0.0f,1.0f-x*x));
    const float2 axis = normalize(a.shift) * (front ? 1.0f : -1.0f);
    return (front ? float2(0.0f) : a.shift) + radius*(x*axis+y*float2(-axis.y,axis.x));
}

bool Upt04ProjectAperture(Upt04UnifiedLightRecord light, float3 receiver,
    out Upt04Aperture a)
{
    a = (Upt04Aperture)0;
    a.n = normalize(light.normalAndArea.xyz);
    const float3 p = receiver - light.positionAndRadius.xyz;
    const float h = dot(p, a.n);
    if (!isfinite(h) || h <= 1.0e-5f) return false;

    const float width = asfloat(light.instanceId);
    const float height = light.normalAndArea.w / width;
    if (!Upt04FinitePositive(height)) return false;
    const float twist = asfloat(light.primitiveIndex);
    const float3 axis = abs(a.n.z) < 0.99f
        ? float3(0.0f, 0.0f, 1.0f) : float3(0.0f, 1.0f, 0.0f);
    const float3 u0 = normalize(cross(axis, a.n));
    a.u = u0 * cos(twist) + cross(a.n, u0) * sin(twist);
    a.v = cross(a.n, a.u);

    const float d = light.uvOrDoomParams.y;
    const float t = h / (h + d);
    const float2 halfSize = 0.5f * float2(width, height);
    const float2 shift = (d / (h + d)) * float2(dot(p, a.u), dot(p, a.v));
    if (!Upt04FinitePositive(t) || !all(isfinite(shift))) return false;
    if (Upt04IsDisc(light)) return Upt04ProjectDisc(halfSize.x,t,shift,a);
    a.lo = max(-halfSize, shift - t * halfSize);
    a.hi = min( halfSize, shift + t * halfSize);
    const float2 span = a.hi - a.lo;
    if (any(span <= 0.0f)) return false;
    const float projectedArea = span.x * span.y;
    if (!Upt04FinitePositive(projectedArea)) return false;
    a.areaPdf = 1.0f / projectedArea;
    return Upt04FinitePositive(a.areaPdf);
}

// Evaluate the very same clipped support at the (possibly shifted) receiver.
// The rear preimage is in bounds iff Q lies inside the projected rear box.
public float Upt04RectangleAreaPdf(Upt04UnifiedLightRecord light,
    float3 receiver, float3 endpoint)
{
    Upt04Aperture a;
    if (!Upt04UnifiedLightRecordStructurallyValid(light)
        || !Upt04ProjectAperture(light, receiver, a)) return 0.0f;
    const float3 local = endpoint - light.positionAndRadius.xyz;
    const float2 q = float2(dot(local, a.u), dot(local, a.v));
    // Account only for float round-off of the stored world-space point.
    const float3 magnitude = max(abs(endpoint), abs(light.positionAndRadius.xyz));
    const float eps = 4.0e-7f * max(1.0f, max(magnitude.x, max(magnitude.y, magnitude.z)));
    if (!all(isfinite(local)) || abs(dot(local, a.n)) > eps) return 0.0f;
    if (Upt04IsDisc(light))
    {
        if (length(q) > a.radii.x+eps || length(q-a.shift) > a.radii.y+eps) return 0.0f;
    }
    else if (any(q < a.lo - eps) || any(q > a.hi + eps)) return 0.0f;
    const float3 segment = receiver - endpoint;
    const float d2 = dot(segment, segment);
    if (!isfinite(d2) || d2 <= 1.0e-4f || !(dot(a.n, segment) > 1.0e-6f * sqrt(d2)))
        return 0.0f;
    return a.areaPdf;
}

// PtBeam.h packs the angular profile above the three history bits.
// This is emitted radiance, never a proposal density.
public float Upt04RectangleBeam(Upt04UnifiedLightRecord light, float cosine)
{
    if (!(cosine > 0.0f)) return 0.0f;
    if ((light.padding0 >> 3u) == 0u) return 1.0f;
    if ((light.padding0 >> 31u) != 0u)
    {
        // PtBeam::Curve. The tail already divides intensity by cosine
        // analytically to avoid a singularity near grazing.
        const float mu = saturate(cosine);
        const float b = cos(float((light.padding0 >> 23u) & 255u) * 0.00436332313f);
        const float f = cos(float((light.padding0 >> 14u) & 511u) * 0.00436332313f);
        const float gain = exp2((float((light.padding0 >> 3u) & 2047u) - 32.0f) / 160.0f);
        const float middle = 0.4f / (b - f);
        if (mu <= f)
        {
            const float outer = 0.1f / f;
            const float den = 1.0f + 0.5f * (middle / outer - 1.0f) * (1.0f - mu / f);
            return gain * outer / (den * den);
        }
        const float inner = 0.5f / (1.0f - b);
        const float db = min(middle, inner);
        if (mu < b)
        {
            const float t = (mu - f) / (b - f);
            return gain * (0.1f + (mu - f) * (middle + (1.0f - t) * t * (middle - db))) / mu;
        }
        const float u = (1.0f - mu) / (1.0f - b);
        return gain * (1.0f - (1.0f - mu) * (inner + u * (1.0f - u) * (inner - db))) / mu;
    }
    const float excess = float(light.padding0 >> 17u) * (1.0f / 512.0f);
    const float recovery = 1.0f + float((light.padding0 >> 3u) & 16383u) * (1.0f / 256.0f);
    const float denom = 1.0f + excess * saturate(1.0f - cosine * cosine);
    return recovery * (1.0f + excess) / (denom * denom);
}

Upt04LocalLightSample Upt04SampleRectangle(Upt04UnifiedLightRecord light,
    float3 receiver, float2 random)
{
    Upt04LocalLightSample result = (Upt04LocalLightSample)0;
    Upt04Aperture a;
    if (!Upt04ProjectAperture(light, receiver, a)) return result;
    float2 q;
    if (Upt04IsDisc(light)) q = Upt04SampleDisc(a, random);
    else q = lerp(a.lo, a.hi, random);
    const float3 endpoint = light.positionAndRadius.xyz + (a.u * q.x + a.v * q.y);
    const float3 segment = endpoint - receiver;
    const float d2 = dot(segment, segment);
    if (!isfinite(d2) || d2 <= 1.0e-4f) return result;
    const float distance = sqrt(d2);
    const float cosine = dot(a.n, -segment) / distance;
    if (!(cosine > 1.0e-6f)) return result;
    const float pdf = a.areaPdf * d2 / cosine;
    if (!Upt04FinitePositive(pdf)) return result;
    result.position = endpoint;
    result.normal = a.n;
    result.distance = distance;
    result.direction = segment / distance;
    result.solidAnglePdf = pdf;
    // Analytic-only scratch. Continuation RIS lives in area measure and can
    // take this value directly without a second clip or an inverse lookup.
    result.reserved = asuint(a.areaPdf);
    result.radiance = max(light.radianceAndLuminance.xyz, float3(0.0f))
        * Upt04RectangleBeam(light, cosine);
    if (!all(isfinite(result.radiance))) return (Upt04LocalLightSample)0;
    result.status = any(result.radiance > 0.0f)
        ? kUpt04SampleValidPositive : kUpt04SampleValidZero;
    return result;
}

float3 Upt04ProjectorTexture(uint slot, float2 uv)
{
    uint w, h;
    gUpt04MaterialTextures[NonUniformResourceIndex(slot)].GetDimensions(w, h);
    const float2 border = 0.5f / float2(w, h);
    return gUpt04MaterialTextures[NonUniformResourceIndex(slot)].SampleLevel(
        gUpt04MaterialSampler, clamp(uv, border, 1.0f-border), 0.0f).rgb;
}

// A finite sphere samples visibility. The lens stays fixed at the native
// attachment, even when the shadow sample moves on the sphere. No PDF change.
public float3 Upt04ProjectorResponse(Upt04UnifiedLightRecord light, float3 receiver)
{
    const float3 q = receiver - light.positionAndRadius.xyz;
    const float3 axis = light.normalAndArea.xyz;
    const float depth = dot(q, axis);
    // R_ComputeSpotLightProjectionMatrix, zero start, square orthogonal lens.
    const float z = (depth - 8.0f) / light.uvOrDoomParams.x;
    if (!(z >= 0.0f && z < 1.0f)) return float3(0);
    // The rotationally symmetric lens stores two rings instead of image
    // indices and a roll vector. Never issue a texture read for these words.
    if ((light.padding0 & 0x80000000u) != 0u)
    {
        const float radial = length(q - depth*axis) / (depth*light.uvOrDoomParams.y);
        const float gain = PtRadialProfile(radial, light.padding0, light.instanceId, light.primitiveIndex);
        return float3(gain * (1.0f - smoothstep(0.8f, 1.0f, z)));
    }
    const float3 right = Upt04DecodeLightOctahedral(light.primitiveIndex);
    const float3 down = cross(axis, right) * ((light.padding0 & 8u) != 0u ? -1.0f : 1.0f);
    const float2 st = float2(dot(q, right), dot(q, down)) / (depth * light.uvOrDoomParams.y);
    const float edge = float((light.padding0 >> 4u) & 1023u) / 1023.0f;
    const bool cookie = light.instanceId != 0xffffffffu;
    const float r = cookie ? max(abs(st.x), abs(st.y)) : length(st);
    if (!(r < 1.0f)) return float3(0);
    const float mask = edge > 0.0f ? smoothstep(0.0f, edge, 1.0f-r) : 1.0f;
    if (!cookie) return float3(mask * (1.0f - smoothstep(0.8f, 1.0f, z)));
    // Match the native PT weapon light. These descriptors expose encoded
    // UNORM, so linearize the product once before modulating radiance.
    const float3 encoded = saturate(Upt04ProjectorTexture(light.instanceId & 65535u, 0.5f + st * 0.5f)
        * Upt04ProjectorTexture(light.instanceId >> 16u, float2(z, 0.5f)));
    return mask * float3(Upt04SkySrgbToLinear(encoded.x), Upt04SkySrgbToLinear(encoded.y),
        Upt04SkySrgbToLinear(encoded.z));
}

// All analytic shapes replay from the two stored coordinates.
public Upt04LocalLightSample Upt04SampleAnalyticLight(
    Upt04UnifiedLightRecord light,
    float3 receiverPosition,
    float2 random)
{
    Upt04LocalLightSample result = (Upt04LocalLightSample)0;
    if (light.type != kUpt04LightDoomAnalytic
        || !Upt04UnifiedLightRecordStructurallyValid(light)
        || !all(isfinite(receiverPosition))
        || !all(isfinite(random)) || any(random < 0.0f) || any(random >= 1.0f))
        return result;

    if (Upt04IsRectangle(light))
        return Upt04SampleRectangle(light, receiverPosition, random);

    const float radius = light.positionAndRadius.w;
    const float3 toCenter = light.positionAndRadius.xyz - receiverPosition;
    const float centerDistanceSquared = dot(toCenter, toCenter);
    if (!isfinite(centerDistanceSquared) || centerDistanceSquared <= radius * radius + 1.0e-6f)
        return result;
    const float centerDistance = sqrt(centerDistanceSquared);
    const float3 centerDirection = toCenter / centerDistance;
    const float sinThetaMax = saturate(radius / centerDistance);
    const float cosThetaMax = sqrt(max(0.0f, 1.0f - sinThetaMax * sinThetaMax));
    const float cosTheta = 1.0f - random.x * (1.0f - cosThetaMax);
    const float sinTheta = sqrt(max(0.0f, 1.0f - cosTheta * cosTheta));
    const float phi = 6.283185307179586f * random.y;
    const float3 tangent = Upt04BuildPerpendicular(centerDirection);
    const float3 bitangent = cross(centerDirection, tangent);
    const float3 direction = normalize(
        tangent * (cos(phi) * sinTheta)
        + bitangent * (sin(phi) * sinTheta)
        + centerDirection * cosTheta);
    const float hitT = Upt04RaySphereNearT(
        receiverPosition,
        direction,
        light.positionAndRadius.xyz,
        radius);
    const float solidAngle = 6.283185307179586f * (1.0f - cosThetaMax);
    if (!isfinite(hitT) || hitT <= 0.01f || !Upt04FinitePositive(solidAngle))
        return result;

    result.position = receiverPosition + direction * hitT;
    result.normal = normalize(result.position - light.positionAndRadius.xyz);
    result.distance = hitT;
    result.direction = direction;
    result.solidAnglePdf = 1.0f / solidAngle;
    // Match the accepted legacy/RRX default: the authored Doom radius remains
    // proposal metadata, not a hard shading boundary.  Applying its quadratic
    // mask here produced rigid visible light volumes in the UPT output.
    result.radiance = max(light.radianceAndLuminance.xyz, float3(0.0f));
    if (Upt04IsProjector(light)) result.radiance *= Upt04ProjectorResponse(light, receiverPosition);
    result.status = any(result.radiance > 0.0f)
        ? kUpt04SampleValidPositive : kUpt04SampleValidZero;
    return result;
}