#ifndef RCP_EMITTER_CANONICAL
#define RCP_EMITTER_CANONICAL 0
#endif
#if defined(RCP_SPLIT_STAGE) && RCP_SPLIT_STAGE == 2
static const bool kRcpExplicitEndpointPosition=true;
#else
static const bool kRcpExplicitEndpointPosition=false;
#endif
import replica_emitter_trace;
// Native light boundary for the CachedPaths replica. No RTXDI bridge code.
// The existing Remix NEE cache remains its own MIT-noticed native service.
// Primary DI uses native fresh typed proposals plus the existing best identity.
// Only continuation vertices sample and train the world-space NEE cache.
import replica_types;
import upt04_light_contract;
import upt04_hit_contract;
import upt04_geometry_contract;
import upt04_primary_surface_live_contract;
import upt04_initial_bindings;
import upt04_initial_control;
import upt04_initial_light_selection;
import upt04_best_light_selection;
import upt04_emissive_lookup;
import upt04_emissive_replay;
import upt04_local_light_evaluation;
import upt04_local_light_proposal;
import upt04_geometry_bindings;
import upt04_material_contract;
import upt05_material_set_openpbr;
import upt_nee_cache_core;

// Views of the existing provider-owned allocation, with the established slots.
// Declaring these views does not allocate a replica cache or learning queue.
public [[vk::binding(63, 0)]] StructuredBuffer<uint2> gRcpNeeCandidates;
public [[vk::binding(64, 0)]] RWByteAddressBuffer gRcpNeeTasks;
#include "replica_global_proposal.hlsli"

public float3 RcpNeeCamera()
{
    return float3(gUpt04Control.primaryCameraOriginX,
        gUpt04Control.primaryCameraOriginY, gUpt04Control.primaryCameraOriginZ);
}

public [[vk::binding(108, 0)]] StructuredBuffer<Upt04UnifiedLightRecord>
    gRcpPreviousLights;

public struct RcpLightSample
{
    public float3 pos, n, Le;
    public float pdfArea;
    public uint id, prim;
    public bool delta, valid, transient;
};

public struct RcpLight
{
    public float3 n, Le;
    public float enabled;
};

public struct RcpLightProposalContext
{
    public uint first, count, cell, best;
    public bool primary;
    public Upt04InitialLightSchedule schedule;
};

// The native service returns the same mixture density on its fallback and
// cache branches. This read-only query exposes that density for an arbitrary
// emitter; it performs no proposal draws, endpoint shading or traversal.
public float RcpNeeIdentityPdf(uint cell, uint first, uint count, uint id)
{
    if (count == 0u || id < first || id - first >= count) return 0.0f;
    uint base = cell * kNeeEntries;
    uint size = min(gRcpNeeCandidates[base].x, kNeeEntries - 1u);
    float sum = 0.0f, selected = 0.0f;
    [loop]
    for (uint i = 0u; i < size; ++i)
    {
        uint2 entry = gRcpNeeCandidates[base + i + 1u];
        if (entry.x < first || entry.x - first >= count) continue;
        float weight = float(entry.y);
        sum += weight;
        if (entry.x == id) selected += weight;
    }
    float fallback = sum > 0.0f ? 0.2f : 1.0f;
    return (1.0f - fallback) * (sum > 0.0f ? selected / sum : 0.0f)
        + fallback / float(count);
}

// Read the native CDF mass for an identity, using the same quantized CDF
// difference as Upt04SelectInitialWeightedEmissive. Source indices retain the
// producer's ascending order even when zero-power entries are omitted.
float RcpPrimaryFreshIdentityPdf(RcpLightProposalContext c, uint id)
{
    Upt04LocalLightRanges ranges = c.schedule.ranges;
    if(RcpPrimaryNeeEnabled()) {
        bool analytic=id>=ranges.analyticStart && id-ranges.analyticStart<ranges.analyticCount;
        uint first=analytic?ranges.analyticStart:ranges.emissiveStart;
        uint count=analytic?ranges.analyticCount:ranges.emissiveCount;
        uint trials=analytic?c.schedule.analyticTrials:c.schedule.emissiveTrials;
        return RcpNeeIdentityPdf(c.cell,first,count,id)*float(trials)
            /float(max(c.schedule.candidateCount,1u));
    }
    if (id >= ranges.analyticStart && id - ranges.analyticStart < ranges.analyticCount)
        return Upt04InitialLightScheduleIdentityPdf(c.schedule, kUpt04LightDoomAnalytic);
    if (id < ranges.emissiveStart || id - ranges.emissiveStart >= ranges.emissiveCount)
        return 0.0f;
    if (c.schedule.proposalParity == 0u || !Upt04EmissiveDistributionValid(
            gUpt04Control.emissiveDistributionCountAndValid))
        return Upt04InitialLightScheduleIdentityPdf(c.schedule, kUpt04LightEmissiveTriangle);
    uint count = Upt04EmissiveDistributionCount(gUpt04Control.emissiveDistributionCountAndValid);
    uint capacity, stride;
    gUpt04EmissiveDistribution.GetDimensions(capacity, stride);
    if (count == 0u || count > capacity) return 0.0f;
    uint source = Upt04LoadCurrentLightRecord(id).sourceIndex;
    uint low = 0u, high = count;
    while (low < high)
    {
        uint mid = low + ((high - low) >> 1u);
        if (gUpt04EmissiveDistribution[mid].emissiveTriangleIndex < source) low = mid + 1u;
        else high = mid;
    }
    if (low >= count) return 0.0f;
    Upt04EmissiveDistributionEntry entry = gUpt04EmissiveDistribution[low];
    if (entry.emissiveTriangleIndex != source || entry.denseLightIndex != id) return 0.0f;
    float previous = low != 0u ? saturate(gUpt04EmissiveDistribution[low - 1u].cumulativePdf) : 0.0f;
    return max(saturate(entry.cumulativePdf) - previous, 0.0f)
        * float(c.schedule.emissiveTrials) / float(max(c.schedule.candidateCount, 1u));
}

public RcpLightProposalContext RcpLightContext(RcpSurface surface)
{
    RcpCount(6u);
    RcpLightProposalContext c = (RcpLightProposalContext)0;
    c.best = 0xffffffffu;
    c.count = gUpt04Control.currentLightCount;
    c.primary = surface.pixelIndex != 0xffffffffu;
    if (c.primary)
    {
        Upt04LocalLightRanges ranges;
        ranges.emissiveStart = gUpt04Control.emissiveRangeStart;
        ranges.emissiveCount = gUpt04Control.emissiveRangeCount;
        ranges.analyticStart = gUpt04Control.analyticRangeStart;
        ranges.analyticCount = gUpt04Control.analyticRangeCount;
        c.schedule = Upt04MakeInitialLightSchedule(ranges);
        if(RcpPrimaryNeeEnabled())c.cell=NeeCell(surface.pos,RcpNeeCamera());
    }
    else if(!RcpGlobalContinuation())c.cell = NeeCell(surface.pos, RcpNeeCamera());
    // A primary's prepared native motion payload is already resident in the
    // transient surface. Do not reload or reconstruct the primary here.
    if (!RcpPrimaryNeeEnabled() && surface.pixelIndex != 0xffffffffu && gUpt04Control.renderWidth != 0u)
    {
        Upt04PrimarySurfaceRecord receiver = (Upt04PrimarySurfaceRecord)0;
        receiver.worldPositionAndViewDepth = float4(surface.pos, surface.viewDepth);
        receiver.previousPositionOrMotion = float4(surface.previousPos,
            surface.previousPositionValid ? 1.0f : 0.0f);
        uint2 pixel = uint2(surface.pixelIndex % gUpt04Control.renderWidth,
            surface.pixelIndex / gUpt04Control.renderWidth);
        Upt04LocalLightSelection best = Upt04SelectBestTableLight(receiver,
            pixel, c.schedule, (gRcpSettings.options & 8192u) != 0u);
        if (best.valid != 0u) c.best = best.denseIndex;
    }
    return c;
}

public float RcpLightIdentityPdf(RcpLightProposalContext c, uint id)
{
#if RCP_GLOBAL_CONTINUATION
    if(!c.primary && RcpGlobalContinuation())return RcpGlobalIdentityPdf(c.count,id);
#endif
    float cachePdf = c.primary ? RcpPrimaryFreshIdentityPdf(c, id)
        : RcpNeeIdentityPdf(c.cell, c.first, c.count, id);
    return c.best != 0xffffffffu
        ? 0.5f * cachePdf + (id == c.best ? 0.5f : 0.0f) : cachePdf;
}

public bool RcpTwoSidedEmitters()
{
    return (gUpt04Control.availabilityFlags & kUpt04EmissiveReplayTwoSided) != 0u;
}

// Endpoint barycentrics come from the native emitter triangle, not from a
// traversal or an inverse BSDF map. Reconnection stores true world position.
public bool RcpEmitterBarycentrics(Upt04UnifiedLightRecord light,
    float3 endpoint, out float2 barycentrics, out float area, out float2 uv0)
{
    barycentrics = float2(0.0f);
    area = 0.0f;
    uv0 = float2(0.0f);
    if (light.type != kUpt04LightEmissiveTriangle
        || light.sourceIndex >= Upt04EmissiveGeometryCount()) return false;
    Upt04EmissiveGeometryRecord geometry = gUpt04EmissiveGeometry[light.sourceIndex];
    if (geometry.validity != kUpt04EmissiveGeometryValid
        || geometry.identityHashLo != light.identityA
        || geometry.identityHashHi != light.identityB) return false;
    uv0 = float2(geometry.position0AndUv0X.w, geometry.position1AndUv0Y.w);
    float3 e0 = geometry.position1AndUv0Y.xyz - geometry.position0AndUv0X.xyz;
    float3 e1 = geometry.position2AndUv1X.xyz - geometry.position0AndUv0X.xyz;
    float3 v = endpoint - geometry.position0AndUv0X.xyz;
    float a = dot(e0, e0), b = dot(e0, e1), d = dot(e1, e1);
    float determinant = a * d - b * b;
    if (!(determinant > 0.0f) || !isfinite(determinant)) return false;
    barycentrics = float2(d * dot(e0, v) - b * dot(e1, v),
        a * dot(e1, v) - b * dot(e0, v)) / determinant;
    // Stored full-precision positions can move by a few ulps during the
    // barycentric reconstruction. Clamp only the representational boundary.
    if (!all(isfinite(barycentrics)) || any(barycentrics < -1.0e-4f)
        || barycentrics.x + barycentrics.y > 1.0001f) return false;
    barycentrics = max(barycentrics, float2(0.0f));
    float sum = barycentrics.x + barycentrics.y;
    if (sum > 1.0f) barycentrics /= sum;
    area = 0.5f * length(cross(e0, e1));
    return Upt04FinitePositive(area);
}

public float RcpAnalyticConditionalAreaPdf(Upt04UnifiedLightRecord light,
    float3 viewer, float3 endpoint)
{
    if (Upt04IsRectangle(light))
        return Upt04RectangleAreaPdf(light, viewer, endpoint);
    float radius = light.positionAndRadius.w;
    float3 toCenter = light.positionAndRadius.xyz - viewer;
    float centerDistance2 = dot(toCenter, toCenter);
    if (!(radius > 0.0f) || centerDistance2 <= radius * radius + 1.0e-6f)
        return 0.0f;
    float cosMax = sqrt(max(0.0f, 1.0f - radius * radius / centerDistance2));
    float omega = 6.283185307179586f * (1.0f - cosMax);
    float3 segment = endpoint - viewer;
    float distance2 = dot(segment, segment);
    if (!Upt04FinitePositive(omega) || !Upt04FinitePositive(distance2)) return 0.0f;
    float3 normal = normalize(endpoint - light.positionAndRadius.xyz);
    float cosine = dot(normal, -segment * rsqrt(distance2));
    // Only the near visible sphere hemisphere has support in the native cone
    // proposal. Conversion is dOmega/dA = cosLight / distanceSquared.
    return cosine > 0.0f ? cosine / (distance2 * omega) : 0.0f;
}

#if RCP_EMITTER_PREPARED
public struct RcpPreparedEmitterWeights { public float4 sampleWeights; public float4 pdfWeights; };
public [[vk::binding(121,0)]] StructuredBuffer<RcpPreparedEmitterWeights> gRcpEmitterWeights;
#endif
public bool RcpResolveRegionWeights(uint id, bool pdfQuery, Upt04UnifiedLightRecord light,
    Upt04EmissiveGeometrySample geometry, out float4 weights)
{
#if RCP_EMITTER_PREPARED
    weights = pdfQuery ? gRcpEmitterWeights[id].pdfWeights : gRcpEmitterWeights[id].sampleWeights;
    bool valid=all(isfinite(weights)) && all(weights >= 0.0f);
#else
    bool valid=Upt04ResolveEmissiveRegionWeights<Upt05OpenPbrMaterialSet>(light, geometry, weights);
#endif
    RcpTraceBits(100u,uint3(id,pdfQuery?1u:0u,valid?1u:0u));
    RcpTraceValue(101u,weights.xyz);RcpTraceValue(102u,float3(weights.w,geometry.emissionTexCoord));
    RcpTraceValue(103u,float3(geometry.emissionUvGradient0,geometry.emissionUvGradient1.x));
    RcpTraceValue(104u,float3(geometry.emissionUvGradient1.y,geometry.barycentrics));
    return valid;
}

public RcpLightSample RcpSampleLight(RcpSurface surface, uint seed, uint vertex)
{
    RcpCount(0u);
    RcpLightSample result = (RcpLightSample)0;
    result.id = result.prim = 0xffffffffu;
    RcpLightProposalContext context = RcpLightContext(surface);
    if (context.count == 0u) return result;
    uint id;
    float identityPdf;
#if RCP_GLOBAL_CONTINUATION
    if(!context.primary && RcpGlobalContinuation())
    {
        id=RcpGlobalSelect(context.count,seed,vertex);
        identityPdf=RcpGlobalIdentityPdf(context.count,id);
    }
    else
#endif
    if (context.best != 0xffffffffu && RcpRandom(seed, vertex, 3u) < 0.5f)
    {
        id = context.best;
        identityPdf = RcpLightIdentityPdf(context, id);
    }
    else if (context.primary)
    {
        if (context.schedule.candidateCount == 0u) return result;
        uint ordinal = min(uint(RcpRandom(seed, vertex, 11u)
            * float(context.schedule.candidateCount)), context.schedule.candidateCount - 1u);
        Upt04LocalLightSelection selected = Upt04SelectInitialLightFromRandoms(
            context.schedule, ordinal, RcpRandom(seed, vertex, 12u), float2(0.5f));
        if (selected.valid == 0u) return result;
        id = selected.denseIndex;
        identityPdf = context.best != 0xffffffffu
            ? 0.5f * selected.selectionPdf + (id == context.best ? 0.5f : 0.0f)
            : selected.selectionPdf;
    }
    else
    {
        // These internal random streams are owned by the existing provider.
        // Their key is lineage-stable, including during pure prefix replay.
        uint providerSeed = RcpHash(seed ^ RcpHash(vertex * 4099u + 0x5243504eu));
        NeeSelection selected = NeeSelect(gRcpNeeCandidates, context.cell,
            context.first, context.count, providerSeed, vertex * 4099u);
        id = selected.index;
        identityPdf = context.best != 0xffffffffu
            ? 0.5f * selected.pdf + (id == context.best ? 0.5f : 0.0f)
            : selected.pdf;
    }
    if (id >= context.count || !Upt04FinitePositive(identityPdf)) return result;
    Upt04UnifiedLightRecord light = Upt04LoadCurrentLightRecord(id);
    if ((light.flags & kUpt04PanelArtwork) != 0u || !Upt04UnifiedLightRecordStructurallyValid(light)) return result;
    float2 uv = float2(RcpRandom(seed, vertex, 4u), RcpRandom(seed, vertex, 5u));
    Upt04LocalLightSample sample = (Upt04LocalLightSample)0;
    float conditionalAreaPdf = 0.0f;
    if (light.type == kUpt04LightDoomAnalytic)
    {
        if (!Upt04AnalyticLightCurrentPortalEligible(light,
            gUpt04Control.availabilityFlags)) return result;
        sample = Upt04SampleAnalyticLight(light, surface.pos, uv);
        conditionalAreaPdf = Upt04IsRectangle(light) ? asfloat(sample.reserved)
            : RcpAnalyticConditionalAreaPdf(light, surface.pos, sample.position);
    }
    else if (light.type == kUpt04LightEmissiveTriangle)
    {
        // Region probes are fixed in the native triangle UV basis. Recovering
        // UV0 by subtracting a random sampled point's barycentric gradients
        // changes those probe coordinates through float cancellation.
        Upt04EmissiveGeometrySample geometry = Upt04ReplayEmissiveTriangleBarycentrics(
            light, surface.pos, float2(0.0f), RcpTwoSidedEmitters(), false, RCP_EMITTER_CANONICAL != 0);
        if (geometry.status == kUpt04SampleInvalid) return result;
        float4 weights;
        if (!RcpResolveRegionWeights(id, false, light,
            geometry, weights)) return result;
        // Independent provider dimension, not a hash of endpoint coordinates.
        uint region = Upt04SelectEmissiveRegion(weights, RcpRandom(seed, vertex, 8u));
        float2 bary = Upt04SampleEmissiveRegionBarycentrics(region, uv);
        geometry = Upt04ReplayEmissiveTriangleBarycentrics(light,
            surface.pos, bary, RcpTwoSidedEmitters(), RCP_EMITTER_CANONICAL != 0 && kRcpExplicitEndpointPosition, RCP_EMITTER_CANONICAL != 0);
        if (geometry.status == kUpt04SampleInvalid) return result;
        Upt04MaterialEmissionEvaluation emission = Upt05OpenPbrMaterialSet.EvaluateEmissiveEndpoint(
            geometry.materialIndex, geometry.triangleClassAndFlags,
            geometry.emissionStageRow, light.radianceAndLuminance.xyz,
            geometry.emissionTexCoord, float2(0.0f), float2(0.0f));
        if (emission.valid == 0u) return result;
        Upt04EmissiveGeometryRecord nativeGeometry = gUpt04EmissiveGeometry[light.sourceIndex];
        float area = 0.5f * length(cross(
            nativeGeometry.position1AndUv0Y.xyz - nativeGeometry.position0AndUv0X.xyz,
            nativeGeometry.position2AndUv1X.xyz - nativeGeometry.position0AndUv0X.xyz));
        conditionalAreaPdf = 4.0f * Upt04EmissiveRegionSelectionPdf(weights, region) / area;
        sample.position = geometry.position;
        sample.normal = geometry.normal;
        sample.radiance = emission.radiance;
        sample.status = geometry.status;
        if (RcpTwoSidedEmitters() && dot(sample.normal, surface.pos - sample.position) < 0.0f)
            sample.normal = -sample.normal;
    }
    else return result;
    if (sample.status == kUpt04SampleInvalid || !Upt04FinitePositive(conditionalAreaPdf)
        || !all(isfinite(sample.radiance))) return result;
    result.pos = sample.position;
    result.n = sample.normal;
    result.Le = sample.radiance;
    result.pdfArea = identityPdf * conditionalAreaPdf;
    result.id = result.prim = id;
    // Reuse the already-loaded native record; no second light lookup.
    result.transient = light.type == kUpt04LightDoomAnalytic
        && ((light.flags & kUpt04LightUnstableDynamic) != 0u || (light.padding0 & 4u) == 0u);
    result.delta = false; // Finite, including NEE-only analytic sources.
    result.valid = Upt04FinitePositive(result.pdfArea);
    RcpTraceBits(110u,uint3(id,result.valid?1u:0u,result.transient?1u:0u));
    RcpTraceValue(111u,result.pos);RcpTraceValue(112u,result.n);RcpTraceValue(113u,result.Le);
    RcpTraceValue(114u,float3(result.pdfArea,identityPdf,conditionalAreaPdf));
    return result;
}

public float RcpLightPdfArea(RcpSurface surface, uint id, float3 endpoint)
{
    if (id >= gUpt04Control.currentLightCount) return 0.0f;
    Upt04UnifiedLightRecord light = Upt04LoadCurrentLightRecord(id);
    if ((light.flags & kUpt04PanelArtwork) != 0u) return 0.0f;
    float conditional = 0.0f;
    if (light.type == kUpt04LightDoomAnalytic)
    {
        if (!Upt04AnalyticLightCurrentPortalEligible(light,
            gUpt04Control.availabilityFlags)) return 0.0f;
        conditional = RcpAnalyticConditionalAreaPdf(light, surface.pos, endpoint);
    }
    else if (light.type == kUpt04LightEmissiveTriangle)
    {
        float2 bary, uv0; float area;
        if (!RcpEmitterBarycentrics(light, endpoint, bary, area, uv0)) return 0.0f;
        Upt04EmissiveGeometrySample geometry = Upt04ReplayEmissiveTriangleBarycentrics(
            light, surface.pos, bary, RcpTwoSidedEmitters(), false, RCP_EMITTER_CANONICAL != 0);
        if (geometry.status == kUpt04SampleInvalid) return 0.0f;
        geometry.emissionTexCoord = Upt04FlowEmitterOrigin(gUpt04EmissiveReplay[light.sourceIndex],uv0);
        geometry.barycentrics = float2(0.0f);
        float4 weights;
        if (!RcpResolveRegionWeights(id, true, light,
            geometry, weights)) return 0.0f;
        conditional = 4.0f * Upt04EmissiveRegionSelectionPdf(weights,
            Upt04EmissiveRegionFromBarycentrics(bary)) / area;
    }
    RcpLightProposalContext context = RcpLightContext(surface);
    // Match native primary RIS's multi-candidate NEE-vs-BSDF MIS. This PDF
    // belongs only to fresh direct BSDF hits, never the GI reservoir feedback.
    if (RcpNativeDirectEnabled() && context.primary)
        return float(context.schedule.candidateCount)
            * RcpPrimaryFreshIdentityPdf(context, id) * conditional;
    return RcpLightIdentityPdf(context, id) * conditional;
}

public RcpLight RcpGetLight(uint id, float3 viewer, float3 endpoint, bool exactMirror = false)
{
    RcpLight result = (RcpLight)0;
    if (id >= gUpt04Control.currentLightCount) return result;
    Upt04UnifiedLightRecord light = Upt04LoadCurrentLightRecord(id);
    // A singular mirror sees the real artwork with no continuous NEE
    // competitor. Other paths still need a finite geometric normal for
    // octahedral packing, even though this endpoint contributes no Le.
    if (!exactMirror && (light.flags & kUpt04PanelArtwork) != 0u)
    {
        result.n = light.normalAndArea.xyz;
        return result;
    }
    if (light.type == kUpt04LightDoomAnalytic)
    {
        if (Upt04IsRectangle(light))
        {
            // Reconnection keeps the front endpoint but changes the viewer.
            // The ray may now miss the recessed emitter through the aperture.
            if (!(Upt04RectangleAreaPdf(light, viewer, endpoint) > 0.0f)) return result;
            result.n = normalize(light.normalAndArea.xyz);
            const float cosine = dot(result.n, normalize(viewer - endpoint));
            result.Le = max(light.radianceAndLuminance.xyz, float3(0.0f))
                * Upt04RectangleBeam(light, cosine);
            if (!all(isfinite(result.Le))) return (RcpLight)0;
        }
        else
        {
            result.n = normalize(endpoint - light.positionAndRadius.xyz);
            result.Le = max(light.radianceAndLuminance.xyz, float3(0.0f));
            if (Upt04IsProjector(light)) result.Le *= Upt04ProjectorResponse(light, viewer);
        }
        result.enabled = Upt04AnalyticLightCurrentPortalEligible(light,
            gUpt04Control.availabilityFlags) ? 1.0f : 0.0f;
    }
    else if (light.type == kUpt04LightEmissiveTriangle)
    {
        float2 bary, uv0; float area;
        if (!RcpEmitterBarycentrics(light, endpoint, bary, area, uv0)) return result;
        Upt04EmissiveGeometrySample geometry = Upt04ReplayEmissiveTriangleBarycentrics(
            light, viewer, bary, RcpTwoSidedEmitters(), false, RCP_EMITTER_CANONICAL != 0);
        if (geometry.status == kUpt04SampleInvalid) return result;
        Upt04MaterialEmissionEvaluation emission = Upt05OpenPbrMaterialSet.EvaluateEmissiveEndpoint(
            geometry.materialIndex, geometry.triangleClassAndFlags,
            geometry.emissionStageRow, light.radianceAndLuminance.xyz,
            geometry.emissionTexCoord, float2(0.0f), float2(0.0f));
        result.n = geometry.normal;
        if (RcpTwoSidedEmitters() && dot(result.n, viewer - endpoint) < 0.0f)
            result.n = -result.n;
        result.Le = emission.radiance;
        result.enabled = emission.valid != 0u ? 1.0f : 0.0f;
    }
    return result;
}

public uint RcpHitLight(Upt04HitFacts hit, out bool noNeeSupport)
{
    uint id; float ignoredLegacyPdf;
    uint status = Upt04LookupEmissiveDenseLight(hit.instanceId, hit.primitiveId, id, ignoredLegacyPdf);
    // An unavailable lookup is not proof of absence: assigning full BSDF weight
    // there could double count an emitter still sampled by NEE.
    noNeeSupport = status == kUpt04EmissiveLookupAbsent || gUpt04Control.emissiveRangeCount == 0u;
    return status == kUpt04EmissiveLookupFound ? id : 0xffffffffu;
}

public bool RcpAnalytic(uint id)
{
    return id < gUpt04Control.currentLightCount
        && Upt04LoadCurrentLightRecord(id).type == kUpt04LightDoomAnalytic;
}

public bool RcpRemapHistoryLight(inout RcpReservoir reservoir, float previousEmissiveScale)
{
    // Separate native current/previous SRVs both start at dense origin zero.
    if (asuint(reservoir.ref.bary.w) != 0u) return false;
    if (RcpNativeEmissionPath(reservoir)) return RcpNativeEmissionEnabled();
    bool samePublication = (gRcpSettings.options & 8192u) != 0u;
    uint oldCount = samePublication ? gUpt04Control.currentLightCount
        : Upt04D0PreviousToCurrentLightCount(gUpt04Control.previousToCurrentLightCountAndHistory);
    uint capacity, stride;
    gRcpPreviousLights.GetDimensions(capacity, stride);
    if (reservoir.rcLightId >= min(oldCount, capacity)) return false;
    uint mapped = samePublication ? reservoir.rcLightId
        : gUpt04PreviousToCurrentLights[reservoir.rcLightId];
    if (mapped >= gUpt04Control.currentLightCount) return false;
    Upt04UnifiedLightRecord oldLight = gRcpPreviousLights[reservoir.rcLightId];
    Upt04UnifiedLightRecord light = Upt04LoadCurrentLightRecord(mapped);
    if (((oldLight.flags | light.flags) & kUpt04PanelArtwork) != 0u ||
        oldLight.type != light.type || oldLight.identityA != light.identityA
        || oldLight.identityB != light.identityB
        || oldLight.materialOrLightId != light.materialOrLightId
        || any(oldLight.positionAndRadius != light.positionAndRadius)
        || any(oldLight.normalAndArea != light.normalAndArea)) return false;
    // Portal depth is provider membership, not a change in emitter geometry.
    if (light.type == kUpt04LightEmissiveTriangle)
    {
        // Native producer compares every emitter point once at publication.
        // padding0: known=1, changed=2. Missing authoritative previous geometry
        // cannot certify this donor; fall back locally to the fresh sample.
        if ((light.padding0 & 3u) != 1u) return false;
    }
    if (light.type == kUpt04LightDoomAnalytic)
    {
        if (oldLight.uvOrDoomParams.x != light.uvOrDoomParams.x
            || Upt04IsProjector(oldLight) != Upt04IsProjector(light)
            || Upt04IsDisc(oldLight) != Upt04IsDisc(light)
            || Upt04IsRectangle(oldLight) != Upt04IsRectangle(light)) return false;
        // Equal area does not imply equal support. Width, twist and recess
        // are not part of the persistent native light identity.
        if ((Upt04IsRectangle(light) || Upt04IsProjector(light))
            && (oldLight.instanceId != light.instanceId
                || oldLight.primitiveIndex != light.primitiveIndex
                || (oldLight.padding0 >> 3u) != (light.padding0 >> 3u)
                || oldLight.uvOrDoomParams.y != light.uvOrDoomParams.y)) return false;
    }
    uint d = reservoir.header & 15u, k = (reservoir.header >> 4u) & 15u;
    if (k < d)
    {
        if (light.type == kUpt04LightEmissiveTriangle && (light.padding0 & 4u) != 0u) return false;
        float3 oldColor = oldLight.radianceAndLuminance.xyz;
        float3 newColor = light.radianceAndLuminance.xyz;
        if (light.type == kUpt04LightEmissiveTriangle)
        {
            // Native 112-byte mesh metadata stores unscaled emission; the
            // material endpoint applies the live provider scale exactly once.
            // Match that change for a captured interior suffix. The common
            // material factor 1.75 cancels in this old/current color ratio.
            oldColor *= max(previousEmissiveScale, 0.0f);
            newColor *= max(gUpt04Control.emissiveScale, 0.0f);
        }
        if (any((oldColor <= 0.0f) & (newColor > 0.0f))) return false;
        reservoir.rcRadiance *= select(oldColor > 0.0f,
            newColor / max(oldColor, float3(1.0e-30f)), float3(0.0f));
    }
    reservoir.rcLightId = mapped;
    return true;
}

public void RcpLearnLight(RcpSurface surface, RcpLightSample sample,
    float3 visibleNeeContribution, uint vertex)
{
    if(RcpGlobalContinuation())return;
    // Match the native cache ownership: continuation vertices only. No DI
    // observations overwrite the shared indirect proposal distribution.
    if (vertex < 2u || vertex > 3u || !sample.valid) return;
    NeeLearn(gRcpNeeTasks, NeeCell(surface.pos, RcpNeeCamera()), sample.id,
        visibleNeeContribution, gUpt04Control.frameSampleIndex,
        gUpt04Control.surfaceCount,RcpNeeObservationLimit());
}
