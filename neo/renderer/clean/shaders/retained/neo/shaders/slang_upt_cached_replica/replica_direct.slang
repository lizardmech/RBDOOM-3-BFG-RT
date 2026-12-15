// Approved fast policy: native primary RIS is presented separately from GI.
// Reuse the provider's candidate evaluation, best/complement normalization and
// visibility request. Its RIS weight never enters CachedPaths PDF/Jacobians.
import replica_types;
#ifdef UPT_COMPILED_DECALS
import replica_scene;
#endif
import upt04_primary_surface_live_contract;
import upt04_material_contract;
import upt04_light_contract;
import upt04_hit_contract;
import upt04_initial_work_contract;
import upt04_backend_rayquery;
import upt04_initial_direct;
import upt05_material_set_openpbr;
#if RCP_PRIMARY_NEE
import replica_primary_nee;
#endif
#ifdef RCP_RECEIVER_INITIAL_DIAGNOSTICS
import replica_receiver_diagnostics;
import upt04_initial_bindings;
#endif

#ifdef RCP_DIRECT_SEPARATE_SHADOWS
// Both disjoint domains retain their existing mass/PDF. Visibility does not
// change candidate counts, trigger a retry or renormalize either domain.
bool RcpCompleteSeparateShadow(inout Upt04InitialTraceWork work)
{
    if (work.valid == 0u || work.traceRequired == 0u) return false;
    RcpCount(2u);
    Upt04HitFacts hit = Upt04TraceVisibilityRayQuery(work.ray,
        Upt04DirectVisibilityIgnore(work),RcpFixedCutoutDirectEnabled());
    work = Upt04CompleteDirectVisibility(work, hit);
    return work.valid != 0u && work.candidateStatus == kUpt04SampleValidPositive
        && Upt04FinitePositive(work.proposalPdf);
}
public float4 RcpNativeDirect(Upt04PrimarySurfaceRecord primary,
    Upt04PreparedDirectMaterial material, uint2 pixel)
{
#if RCP_PRIMARY_NEE
    if(RcpPrimaryNeeEnabled())return RcpPrimaryNeeDirect(primary,material,pixel);
#endif
    if (!Upt04PrimarySurfaceRecordValid(primary) || material.valid == 0u) return float4(0);
    RcpCount(0u); RcpCount(6u);
    Upt04InitialTraceWork work = (Upt04InitialTraceWork)0;
    work.valid = 1u;
    Upt04DirectShadowPair pair = Upt04PrepareSeparateBestLightTrials<Upt05OpenPbrMaterialSet>(
        work, primary, pixel, material, (gRcpSettings.options & 8192u) != 0u);
    bool bestVisible = RcpCompleteSeparateShadow(pair.best);
    bool freshVisible = RcpCompleteSeparateShadow(pair.fresh);
    bool oldVisible = pair.oldSelectedBest != 0u ? bestVisible : freshVisible;
#ifdef RCP_SEPARATE_REPLAY_CONTROL
    if (!oldVisible || pair.oldSelected.valid == 0u || pair.oldSelected.traceRequired == 0u
        || !Upt04FinitePositive(pair.oldSelected.proposalPdf)) return float4(0);
    float3 oldRadiance = pair.oldSelected.contribution / pair.oldSelected.proposalPdf;
#ifdef UPT_COMPILED_DECALS
    oldRadiance*=RcpDirectBackingTransmission(pair.oldSelected,primary.worldPositionAndViewDepth.xyz);
#endif
    return float4(RcpFinite(oldRadiance) ? max(oldRadiance,float3(0)) : float3(0),
        RcpEncodeBestHint(pair.oldSelected.lightIndex));
#else
    float3 bestRadiance = bestVisible ? pair.best.contribution / pair.best.proposalPdf : float3(0);
    float3 freshRadiance = freshVisible ? pair.fresh.contribution / pair.fresh.proposalPdf : float3(0);
#ifdef UPT_COMPILED_DECALS
    if (bestVisible)
        bestRadiance*=RcpDirectBackingTransmission(pair.best,primary.worldPositionAndViewDepth.xyz);
    if (freshVisible)
        freshRadiance*=RcpDirectBackingTransmission(pair.fresh,primary.worldPositionAndViewDepth.xyz);
#endif
    bestRadiance = RcpFinite(bestRadiance) ? max(bestRadiance,float3(0)) : float3(0);
    freshRadiance = RcpFinite(freshRadiance) ? max(freshRadiance,float3(0)) : float3(0);
    // Preserve the old roulette identity/visibility rule. Subsequent publisher
    // scores see the new RGB sum and can change hints, as documented.
    float hint = oldVisible && pair.oldSelected.valid != 0u && pair.oldSelected.traceRequired != 0u
        ? RcpEncodeBestHint(pair.oldSelected.lightIndex) : 0.0f;
    return float4(bestRadiance + freshRadiance,hint);
#endif
}
#else
public float4 RcpNativeDirect(Upt04PrimarySurfaceRecord primary,
    Upt04PreparedDirectMaterial material, uint2 pixel)
{
#if RCP_PRIMARY_NEE
    if(RcpPrimaryNeeEnabled())return RcpPrimaryNeeDirect(primary,material,pixel);
#endif
    if (!Upt04PrimarySurfaceRecordValid(primary) || material.valid == 0u)
        return float4(0);
    RcpCount(0u);
    RcpCount(6u);
    Upt04InitialTraceWork work = (Upt04InitialTraceWork)0;
    work.valid = 1u;
    work = Upt04PrepareBestLightTrial<Upt05OpenPbrMaterialSet>(work, primary,
        pixel, material, (gRcpSettings.options & 8192u) != 0u);
#ifdef RCP_RECEIVER_INITIAL_DIAGNOSTICS
    uint diagnosticIndex=pixel.y*gUpt04Control.renderWidth+pixel.x;
    gRcpReceiverInitialValues[diagnosticIndex].workMeta=uint4(work.familyKind,work.eventKind,work.lobeMask,work.candidateFlags);
    gRcpReceiverInitialValues[diagnosticIndex].workIdentity=uint4(work.identity0,work.identity1,work.replayKey,work.replayIndex);
    gRcpReceiverInitialValues[diagnosticIndex].sample=uint4(asuint(work.sampleCoordinates),work.lightType,0);
    gRcpReceiverInitialValues[diagnosticIndex].preStatus=uint4(work.valid,work.traceRequired,work.candidateStatus,work.directDiagnostics);
    gRcpReceiverInitialValues[diagnosticIndex].contributionAndPdf=float4(work.contribution,work.proposalPdf);
    gRcpReceiverInitialValues[diagnosticIndex].lightAndStatus=uint4(work.lightIndex,work.valid,work.traceRequired,work.candidateStatus);
#endif
    if (work.valid == 0u || work.traceRequired == 0u) return float4(0);
    RcpCount(2u);
    Upt04HitFacts hit = Upt04TraceVisibilityRayQuery(work.ray,
        Upt04DirectVisibilityIgnore(work),RcpFixedCutoutDirectEnabled());
#ifdef RCP_RECEIVER_INITIAL_DIAGNOSTICS
    gRcpReceiverInitialValues[diagnosticIndex].visibility=uint4(hit.status,hit.instanceId,hit.geometryId,hit.primitiveId);
#endif
    work = Upt04CompleteDirectVisibility(work, hit);
#ifdef RCP_RECEIVER_INITIAL_DIAGNOSTICS
    gRcpReceiverInitialValues[diagnosticIndex].contributionAndPdf=float4(work.contribution,work.proposalPdf);
    gRcpReceiverInitialValues[diagnosticIndex].lightAndStatus=uint4(work.lightIndex,work.valid,work.traceRequired,work.candidateStatus);
#endif
    if (work.valid == 0u || work.candidateStatus != kUpt04SampleValidPositive
        || !Upt04FinitePositive(work.proposalPdf)) return float4(0);
    float3 radiance = work.contribution / work.proposalPdf;
#ifdef UPT_COMPILED_DECALS
    radiance*=RcpDirectBackingTransmission(work,primary.worldPositionAndViewDepth.xyz);
#endif
    return float4(RcpFinite(radiance) ? max(radiance, float3(0)) : float3(0),
        RcpEncodeBestHint(work.lightIndex));
}

#endif
