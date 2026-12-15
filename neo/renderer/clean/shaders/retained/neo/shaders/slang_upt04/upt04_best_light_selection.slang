import upt04_initial_previous_best;
import upt04_initial_light_selection;
import upt04_local_light_evaluation;
import upt04_initial_bindings;
import upt04_initial_control;
import upt04_initial_random;
import upt04_light_contract;
import upt04_local_light_proposal;
import upt04_primary_surface_live_contract;
import upt04_random_contract;
import upt04_random_white_hash;

#ifdef RCP_BEST_PAIR
[[vk::binding(115, 0)]] Texture2D<uint2> gUpt04SecondBestLights;
#endif
// One identity per 3x3 block. No stored UV, visibility, material, or history M
// is transferred: this only proposes a new current-frame light sample.
[[vk::binding(62, 0)]] Texture2D<uint4> gUpt04BestLights;

public Upt04LocalLightSelection Upt04SelectBestTableLight(
    Upt04PrimarySurfaceRecord surface, uint2 pixel, Upt04InitialLightSchedule schedule,
    bool identityRemap = false)
{
    Upt04LocalLightSelection selection = (Upt04LocalLightSelection)0;
    if (!Upt04D0PreviousBestHistoryAvailable(gUpt04Control.availabilityFlags,
            gUpt04Control.previousToCurrentLightCountAndHistory)) return selection;
    const Upt04D0PreviousProjection projection = Upt04D0ProjectPrevious(surface,
        uint2(gUpt04Control.renderWidth, gUpt04Control.renderHeight));
    if (projection.valid == 0u) return selection;
    // A nearest-block lookup shares every missing/unsuitable identity across
    // nine pixels. Jitter independently per receiver/frame by one table cell
    // before quantization, so a bad entry cannot impose a fixed 3x3 hole.
    // This chooses only the identity partition; it does not reuse visibility
    // or condition selection on the current light sample being nonzero.
    // Keep this draw separate from emitter UVs and reservoir selection.
    const uint tap = uint(49.0f * Upt04WhiteHash(Upt04InitialRandomKeyAtVertex(
        pixel, schedule.candidateCount + 2u,
        kUpt04StreamInitialReservoirSelection, kUpt04DimensionInitialReservoirSelection)));
    const int2 offset = int2(tap % 7u, tap / 7u) - int2(3);
    const int2 lookupPixel = clamp(projection.pixel + offset, int2(0),
        int2(gUpt04Control.renderWidth, gUpt04Control.renderHeight) - int2(1));
    const uint4 entry = gUpt04BestLights.Load(int3(lookupPixel / 3, 0));
    const uint count = identityRemap ? gUpt04Control.currentLightCount
        : Upt04D0PreviousToCurrentLightCount(gUpt04Control.previousToCurrentLightCountAndHistory);
    if (entry.x == 0u || entry.x - 1u >= count) return selection;
    const uint index = identityRemap ? entry.x - 1u : gUpt04PreviousToCurrentLights[entry.x - 1u];
    if (index >= gUpt04Control.currentLightCount) return selection;
    const Upt04UnifiedLightRecord light = Upt04LoadCurrentLightRecord(index);
    if (Upt04StableLightIdentityFingerprint(light) != entry.y) return selection;
    const bool emissive = entry.z == 2u;
    const uint type = emissive ? kUpt04LightEmissiveTriangle : kUpt04LightDoomAnalytic;
    if ((entry.z != 1u && !emissive) || light.type != type) return selection;
    const uint start = emissive ? schedule.ranges.emissiveStart : schedule.ranges.analyticStart;
    const uint size = emissive ? schedule.ranges.emissiveCount : schedule.ranges.analyticCount;
    if (index < start || index - start >= size) return selection;

    // Keep the baseline NEE-vs-BSDF MIS evaluation and reservoir payload.
    // The caller removes this discrete identity PDF only from the best-light
    // streaming mass, since that identity is proposed deterministically.
    float pdf = Upt04InitialLightScheduleIdentityPdf(schedule, type);
    if (emissive && schedule.proposalParity != 0u && Upt04EmissiveDistributionValid(
            gUpt04Control.emissiveDistributionCountAndValid))
        pdf = light.sourcePdf * float(schedule.emissiveTrials) / float(max(schedule.candidateCount, 1u));
    if (!Upt04FinitePositive(pdf)) return selection;
    selection.valid = 1u;
    selection.denseIndex = index;
    selection.type = type;
    selection.requiresTriangleReplay = emissive ? 1u : 0u;
    selection.selectionPdf = pdf;
    selection.sampleCoordinates = float2(
        Upt04WhiteHash(Upt04InitialRandomKeyAtVertex(pixel, schedule.candidateCount,
            kUpt04StreamInitialLocalLightSurfaceU, kUpt04DimensionInitialLocalLightSurfaceU)),
        Upt04WhiteHash(Upt04InitialRandomKeyAtVertex(pixel, schedule.candidateCount,
            kUpt04StreamInitialLocalLightSurfaceV, kUpt04DimensionInitialLocalLightSurfaceV)));
    return selection;
}

#ifdef RCP_BEST_PAIR
public Upt04LocalLightSelection Upt04SelectSecondBestTableLight(
    Upt04PrimarySurfaceRecord surface, uint2 pixel, Upt04InitialLightSchedule schedule,
    bool identityRemap = false)
{
    Upt04LocalLightSelection selection = (Upt04LocalLightSelection)0;
    if (!Upt04D0PreviousBestHistoryAvailable(gUpt04Control.availabilityFlags,
            gUpt04Control.previousToCurrentLightCountAndHistory)) return selection;
    const Upt04D0PreviousProjection projection = Upt04D0ProjectPrevious(surface,
        uint2(gUpt04Control.renderWidth, gUpt04Control.renderHeight));
    if (projection.valid == 0u) return selection;
    // A nearest-block lookup shares every missing/unsuitable identity across
    // nine pixels. Jitter independently per receiver/frame by one table cell
    // before quantization, so a bad entry cannot impose a fixed 3x3 hole.
    // This chooses only the identity partition; it does not reuse visibility
    // or condition selection on the current light sample being nonzero.
    // Keep this draw separate from emitter UVs and reservoir selection.
    const uint tap = uint(49.0f * Upt04WhiteHash(Upt04InitialRandomKeyAtVertex(
        pixel, schedule.candidateCount + 2u,
        kUpt04StreamInitialReservoirSelection, kUpt04DimensionInitialReservoirSelection)));
    const int2 offset = int2(tap % 7u, tap / 7u) - int2(3);
    const int2 lookupPixel = clamp(projection.pixel + offset, int2(0),
        int2(gUpt04Control.renderWidth, gUpt04Control.renderHeight) - int2(1));
    const uint2 entry = gUpt04SecondBestLights.Load(int3(lookupPixel / 3, 0));
    const uint count = identityRemap ? gUpt04Control.currentLightCount
        : Upt04D0PreviousToCurrentLightCount(gUpt04Control.previousToCurrentLightCountAndHistory);
    if (entry.x == 0u || entry.x - 1u >= count) return selection;
    const uint index = identityRemap ? entry.x - 1u : gUpt04PreviousToCurrentLights[entry.x - 1u];
    if (index >= gUpt04Control.currentLightCount) return selection;
    const Upt04UnifiedLightRecord light = Upt04LoadCurrentLightRecord(index);
    if (Upt04StableLightIdentityFingerprint(light) != entry.y) return selection;
    const bool emissive = false;
    const uint type = emissive ? kUpt04LightEmissiveTriangle : kUpt04LightDoomAnalytic;
    if (light.type != type) return selection;
    const uint start = emissive ? schedule.ranges.emissiveStart : schedule.ranges.analyticStart;
    const uint size = emissive ? schedule.ranges.emissiveCount : schedule.ranges.analyticCount;
    if (index < start || index - start >= size) return selection;

    // Keep the baseline NEE-vs-BSDF MIS evaluation and reservoir payload.
    // The caller removes this discrete identity PDF only from the best-light
    // streaming mass, since that identity is proposed deterministically.
    float pdf = Upt04InitialLightScheduleIdentityPdf(schedule, type);
    if (emissive && schedule.proposalParity != 0u && Upt04EmissiveDistributionValid(
            gUpt04Control.emissiveDistributionCountAndValid))
        pdf = light.sourcePdf * float(schedule.emissiveTrials) / float(max(schedule.candidateCount, 1u));
    if (!Upt04FinitePositive(pdf)) return selection;
    selection.valid = 1u;
    selection.denseIndex = index;
    selection.type = type;
    selection.requiresTriangleReplay = emissive ? 1u : 0u;
    selection.selectionPdf = pdf;
    selection.sampleCoordinates = float2(
        Upt04WhiteHash(Upt04InitialRandomKeyAtVertex(pixel, schedule.candidateCount + 1u,
            kUpt04StreamInitialLocalLightSurfaceU, kUpt04DimensionInitialLocalLightSurfaceU)),
        Upt04WhiteHash(Upt04InitialRandomKeyAtVertex(pixel, schedule.candidateCount + 1u,
            kUpt04StreamInitialLocalLightSurfaceV, kUpt04DimensionInitialLocalLightSurfaceV)));
    return selection;
}

#endif
