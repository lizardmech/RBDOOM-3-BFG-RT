// Primary extension of the approved native NEE proposal service. No radiance
// history: evaluate fresh endpoints/materials and one current visibility ray.
import replica_types;
#ifdef UPT_COMPILED_DECALS
import replica_scene;
#endif
import replica_light;
import upt_nee_cache_core;
import upt04_initial_direct;
import upt04_initial_light_selection;
import upt04_local_light_proposal;
import upt04_light_contract;
import upt04_material_contract;
import upt04_primary_surface_live_contract;
import upt04_initial_work_contract;
import upt04_hit_contract;
import upt04_random_contract;
import upt04_initial_random;
import upt04_initial_bindings;
import upt04_random_white_hash;
import upt04_backend_rayquery;
import upt_secondary_candidate;
import upt_skin_exit;
import upt05_material_set_openpbr;

// Feedback only: do not use this address for sampling or PDF evaluation.
// Keep deterministic reads. Optionally spread this one feedback destination
// across adjacent levels; each selected level defines its own spatial width.
uint RcpPrimaryFeedbackCell(float3 position,uint2 pixel,uint ownCell)
{
    float distance=length(position-RcpNeeCamera());
    if(!RcpFinite(position) || !RcpFinite(RcpNeeCamera()) || !isfinite(distance))return ownCell;
    // Use the continuous logarithm BEFORE integer quantization. Jittering an
    // already floored level would favor the lower level everywhere.
    float levelCoordinate=log(max(256.0f,distance));
    if(!isfinite(levelCoordinate))return ownCell;
    // A separate white-hash namespace; no proposal/UV/RIS dimension is reused.
    uint seed=NeeHash(pixel.y*gUpt04Control.renderWidth+pixel.x)
        ^NeeHash(gUpt04Control.frameSampleIndex)^0x6e666231u;
    if(RcpPrimaryNeeFeedbackLevelsEnabled())
        levelCoordinate+=NeeRandom(seed^0x243f6a88u)-0.5f;
    // Level 5 is the existing minimum-distance grid. exp(88) is finite in
    // float32; level 89 can overflow. This range also fits the level hash key.
    int level=int(clamp(floor(levelCoordinate),5.0f,88.0f));
    float width=exp(float(level))/8.0f;
    if(!(width>0) || !isfinite(width))return ownCell;
    float3 offset=float3(NeeRandom(seed^0xb7e15163u),NeeRandom(seed^0x8aed2a6bu),
        NeeRandom(seed^0x9e3779b9u))-float3(0.5f);
    float3 gridPosition=(position+1.6180339887f)/width+offset;
    // Avoid undefined float-to-int conversion for pathological scene inputs.
    if(!RcpFinite(gridPosition) || any(abs(gridPosition)>2147483520.0f))return ownCell;
    int3 grid=int3(floor(gridPosition));
    uint key0=((uint(grid.x)&0xffffu)<<16u)|(uint(grid.y)&0xffffu);
    uint key1=((uint(grid.z)&0xffffu)<<16u)|((uint(level+127)&255u)<<8u);
    return (NeeHash(key0)^NeeHash(key1))&(kNeeCells-1u);
}

Upt04LocalLightSelection RcpPrimaryNeeSelect(Upt04InitialLightSchedule schedule,
    float3 position,uint2 pixel,uint ordinal)
{
    Upt04LocalLightSelection result=(Upt04LocalLightSelection)0;
    bool emissive=ordinal<schedule.emissiveTrials;
    uint first=emissive?schedule.ranges.emissiveStart:schedule.ranges.analyticStart;
    uint count=emissive?schedule.ranges.emissiveCount:schedule.ranges.analyticCount;
    uint trials=emissive?schedule.emissiveTrials:schedule.analyticTrials;
    if(count==0u || trials==0u || schedule.candidateCount==0u)return result;
    uint seed=NeeHash(pixel.y*gUpt04Control.renderWidth+pixel.x)
        ^NeeHash(gUpt04Control.frameSampleIndex)^NeeHash(4099u+ordinal);
    uint dimensions=4099u+ordinal*64u;
    NeeSelection selected=NeeSelect(gRcpNeeCandidates,NeeCell(position,RcpNeeCamera()),
        first,count,seed,dimensions);
    if(selected.index<first || selected.index-first>=count
        || !(selected.pdf>0) || !isfinite(selected.pdf))return result;
    result.valid=1u;result.denseIndex=selected.index;
    result.type=emissive?kUpt04LightEmissiveTriangle:kUpt04LightDoomAnalytic;
    result.requiresTriangleReplay=emissive?1u:0u;
    // Deterministic typed trial schedule: include domain frequency in q.
    // The same q is used for primary BSDF-emitter MIS in replica_light.
    result.selectionPdf=selected.pdf*float(trials)/float(schedule.candidateCount);
    result.sampleCoordinates=float2(NeeProposalRandom(seed^0x7398211u,dimensions+32u),
        NeeProposalRandom(seed^0x3a967a1u,dimensions+33u));
    return result;
}

// One current-frame analytic shadow segment. Defer topology and the smooth
// test until we know the only intervening caster is a possible local exit.
// The source is a planar triangle, so excluding exactly it needs no offset.
float RcpSkinExitVisibility(Upt04TraceRequest ray, uint2 source)
{
    RayDesc desc;
    desc.Origin=ray.origin; desc.Direction=ray.direction;
    desc.TMin=ray.tMin; desc.TMax=ray.tMax;
    RayQuery<0> q=RayQuery<0>();
    q.TraceRayInline(gUpt04Scene,RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
        RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH,0x02u,desc);
    UptSkinCrossing crossing=(UptSkinCrossing)0;
    while(q.Proceed()) {
        if(q.CandidateType()!=CANDIDATE_NON_OPAQUE_TRIANGLE) return 0.0;
        uint owner=q.CandidateInstanceID(), ordinal=q.CandidateInstanceIndex();
        uint geom=q.CandidateGeometryIndex(), local=q.CandidatePrimitiveIndex(), canonical;
        if(!Upt04PublishedPrimitive(ordinal,owner,geom,local,canonical)) return 0.0;
        if(owner==source.x && canonical==source.y) continue;
        Upt04HitFacts hit=(Upt04HitFacts)0;
        hit.status=kUpt04HitTriangle; hit.instanceId=owner; hit.primitiveId=canonical;
        hit.barycentrics=q.CandidateTriangleBarycentrics();
        hit.hitT=q.CandidateTriangleRayT(); hit.frontFace=q.CandidateTriangleFrontFace()?1u:0u;
        if(UptCandidateIgnores(ordinal,geom,local,hit,true,RcpFixedCutoutDirectEnabled(),true,true))
            continue;
        if(!UptSkinCollectExit(crossing,source.x,owner,ordinal,geom,canonical,
                hit.frontFace!=0u,hit.hitT)) return 0.0;
    }
    if(q.CommittedStatus()!=COMMITTED_NOTHING || crossing.distance==0.0) return 0.0;
    return UptCandidateSkinExit(crossing.ordinal,source.x,source.y,crossing.primitive,ray,crossing.distance);
}

public float4 RcpPrimaryNeeDirect(Upt04PrimarySurfaceRecord primary,
    Upt04PreparedDirectMaterial material,uint2 pixel)
{
    if(!Upt04PrimarySurfaceRecordValid(primary) || material.valid==0u)return float4(0);
    RcpCount(0u);RcpCount(6u);
    Upt04InitialLightSchedule schedule=Upt04MakeInitialLightSchedule(Upt04InitialDirectLightRanges());
    Upt04DirectRisProposal winner=(Upt04DirectRisProposal)0;
    const bool canExit=primary.instancePrimitiveObject.z==1u;
    float sum=0;
    [loop]
    for(uint i=0u;i<schedule.candidateCount;++i) {
        Upt04LocalLightSelection selection=RcpPrimaryNeeSelect(schedule,
            primary.worldPositionAndViewDepth.xyz,pixel,i);
        Upt04DirectRisProposal candidate=Upt04EvaluateSelectedDirectRisProposal<Upt05OpenPbrMaterialSet>(
            primary,material,schedule,pixel,i,selection,canExit);
        if(candidate.valid==0u)continue;
        float weight=candidate.target/candidate.sourceProposalPdf;
        if(!(weight>0) || !isfinite(weight) || !isfinite(sum+weight))continue;
        sum+=weight;
        float u=Upt04WhiteHash(Upt04InitialRandomKeyAtVertex(pixel,i,
            kUpt04StreamInitialReservoirSelection,kUpt04DimensionInitialReservoirSelection));
        if(winner.valid==0u || u*sum<weight)winner=candidate;
    }
    // The entire finite-light domain is estimated once. No best-light domain
    // or duplicate exclusion here. All fixed trials, including zeros, stay in M.
    if(schedule.candidateCount==0u || !(sum>0) || !isfinite(sum))return float4(0);
    Upt04InitialTraceWork work=(Upt04InitialTraceWork)0;work.valid=1u;
    // With an exact current skin identity, the source triangle alone can
    // be excluded. Do not move the origin across the chin or a nearby layer.
    bool exactSkin=canExit && winner.lightType==kUpt04LightDoomAnalytic;
    bool exitRay=exactSkin &&
        dot(primary.geometricNormalAndRoughness.xyz,winner.sampleDirection)<0.0;
    work=Upt04BuildDirectProposalTraceWork(work,primary,winner,
        sum/float(schedule.candidateCount),0u,exactSkin);
    if(work.valid==0u || work.traceRequired==0u)return float4(0);
    RcpCount(2u);
    Upt04HitFacts hit;
    if (exitRay) {
        float visibility=RcpSkinExitVisibility(work.ray,primary.instancePrimitiveObject.xy);
        if (!(visibility>0.0)) return float4(0);
        work.contribution*=visibility;
        hit=Upt04MissFacts(work.ray.tMax);
    } else {
        Upt04VisibilityIgnore ignore=Upt04DirectVisibilityIgnore(work);
        if (exactSkin)
            ignore=Upt04MakeVisibilityIgnore(primary.instancePrimitiveObject.x,primary.instancePrimitiveObject.y);
        hit=Upt04TraceVisibilityRayQuery(work.ray,ignore,RcpFixedCutoutDirectEnabled());
    }
    work=Upt04CompleteDirectVisibility(work,hit);
    if(work.valid==0u || work.candidateStatus!=kUpt04SampleValidPositive
        || !(work.proposalPdf>0) || !isfinite(work.proposalPdf))return float4(0);
    float3 rgb=work.contribution/work.proposalPdf;
    if(!RcpFinite(rgb) || any(rgb<0))return float4(0);
    // Train only after current visibility. Update consumes these tasks next
    // frame, keeping proposal probabilities immutable throughout this frame.
    uint ownCell=NeeCell(primary.worldPositionAndViewDepth.xyz,RcpNeeCamera());
    uint observationLimit=RcpNeeObservationLimit();
    NeeLearn(gRcpNeeTasks,ownCell,work.lightIndex,rgb,gUpt04Control.frameSampleIndex,
        gUpt04Control.surfaceCount,observationLimit);
    if(RcpPrimaryNeeFeedbackEnabled()) {
        uint feedbackCell=RcpPrimaryFeedbackCell(primary.worldPositionAndViewDepth.xyz,pixel,ownCell);
        // Also suppress a hash collision with the own cell: never double-train
        // the same address. Native bounded task collisions remain proposal-only.
        if(feedbackCell!=ownCell && feedbackCell<kNeeCells)
            NeeLearn(gRcpNeeTasks,feedbackCell,work.lightIndex,rgb,gUpt04Control.frameSampleIndex,
                gUpt04Control.surfaceCount,observationLimit);
    }
    // The provider observes the original estimate. Chart attenuation is presentation only.
#ifdef UPT_COMPILED_DECALS
    rgb*=RcpDirectBackingTransmission(work,primary.worldPositionAndViewDepth.xyz);
#endif
    return float4(rgb,RcpEncodeBestHint(work.lightIndex));
}
