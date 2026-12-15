import upt04_hit_contract;
import upt04_geometry_contract;
import upt04_initial_bindings;
import upt04_material_alpha_clip;
#ifdef RCP_CANDIDATE_WORK
import upt_candidate_work;
import upt04_geometry_decode;
import upt04_geometry_bindings;
#endif
#if defined(UPT04_PREPARED_CANDIDATE_SERVICE) && UPT04_PREPARED_CANDIDATE_SERVICE
import upt_secondary_candidate;
#endif
#if defined(UPT04_PREPARED_CANDIDATE_METADATA) && UPT04_PREPARED_CANDIDATE_METADATA
import upt_secondary_metadata;
#endif

public bool Upt04PublishedPrimitive(uint ordinal,uint custom,uint geometry,uint primitive,out uint canonical)
{
    if(Upt04CanonicalizeHardwarePrimitive(custom,geometry,primitive,canonical))return true;
#if defined(UPT04_PREPARED_CANDIDATE_SERVICE) && UPT04_PREPARED_CANDIDATE_SERVICE
    return UptCandidateSkinSecondPrimitive(ordinal,custom,geometry,primitive,canonical);
#else
    return false;
#endif
}

#if RCP_PREPARED_COMMITTED || UPT_ORDINARY_GLASS
public Upt04HitFacts Upt04TraceRayQueryProofWithLocation(
#else
public Upt04HitFacts Upt04TraceRayQueryProof(
#endif
    Upt04TraceRequest request,
    bool readCommittedMetadata,
    bool visibilityTraversal,
    Upt04VisibilityIgnore ignore,
    bool alphaClipTraversal
#if RCP_PREPARED_COMMITTED || UPT_ORDINARY_GLASS
    ,out uint3 committedLocation
#endif
    ,bool emitterShadow = false, bool finiteLightSegment = false, bool viewmodelVisibility = false)
{
#if RCP_PREPARED_COMMITTED || UPT_ORDINARY_GLASS
    committedLocation=uint3(0xffffffffu);
#endif
    Upt04HitFacts result = Upt04MissFacts(request.tMax);
#ifdef RCP_CANDIDATE_WORK
    UptCandidateWorkRay(visibilityTraversal,alphaClipTraversal);
#endif
    RayDesc ray;
    ray.Origin = request.origin;
    ray.TMin = request.tMin;
    ray.Direction = request.direction;
    ray.TMax = request.tMax;

    // Match the known-working Vulkan compute RayQuery source contract: keep the
    // type flags empty and provide the traversal flags at initialization.
    RayQuery<0> query = RayQuery<0>();
    uint rayFlags = visibilityTraversal
        ? RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH
        : RAY_FLAG_NONE;
#if defined(UPT04_SKIP_PROCEDURAL_PRIMITIVES) && UPT04_SKIP_PROCEDURAL_PRIMITIVES
    // The compact CachedPaths route uses triangle-only inline traversal.
    // Existing callers retain their original flags unless explicitly selected.
    rayFlags |= RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES;
#endif
    // Only the glass resolve's terminal reflection can see the viewer's
    // world pose. Even there, shadow queries must retain the world mask.
    uint worldMask = 0x3fu;
#if UPT_ORDINARY_GLASS
    if (!visibilityTraversal) worldMask |= 0x40u;
#endif
    query.TraceRayInline(
        gUpt04Scene,
        rayFlags,
        viewmodelVisibility ? 0x80u : ((visibilityTraversal && emitterShadow) ? 0x02u : worldMask),
        ray);
    while (query.Proceed())
    {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
            continue;
        uint candidatePrimitiveId;
#ifdef RCP_CANDIDATE_WORK
        const uint workInstance=query.CandidateInstanceID();
        uint workSkin;
        const bool workBucket=Upt04StaticBucketRouteAvailable()
            && (workInstance&~kUpt04ShaderInstanceMask)==0u
            && (workInstance&kUpt04StaticBucketInstanceBit)!=0u;
        const uint workPool=(workInstance==0u||workBucket)?0u:workInstance==1u?1u:
            Upt04SkinnedInstanceInRange(workInstance,workSkin)?3u:
            (workInstance>=2u&&workInstance-2u<Upt04RigidInstanceCount())?2u:4u;
        UptCandidateWorkEvent(workPool);
#endif
        if (!Upt04PublishedPrimitive(
                query.CandidateInstanceIndex(),query.CandidateInstanceID(),
                query.CandidateGeometryIndex(),
                query.CandidatePrimitiveIndex(),
                candidatePrimitiveId)) {
#ifdef RCP_CANDIDATE_WORK
            UptCandidateWorkEvent(5u);
#endif
            continue;
        }
        if (visibilityTraversal && Upt04VisibilityIgnoresCandidate(
                ignore,
                query.CandidateInstanceID(),
                candidatePrimitiveId)) {
#ifdef RCP_CANDIDATE_WORK
            UptCandidateWorkEvent(6u);
#endif
            continue;
        }
        Upt04HitFacts candidate = (Upt04HitFacts)0;
        candidate.status = kUpt04HitTriangle;
        candidate.instanceId = query.CandidateInstanceID();
        candidate.geometryId = 0u;
        candidate.primitiveId = candidatePrimitiveId;
        candidate.barycentrics = query.CandidateTriangleBarycentrics();
        candidate.hitT = query.CandidateTriangleRayT();
        candidate.frontFace = query.CandidateTriangleFrontFace() ? 1u : 0u;
#if defined(UPT04_PREPARED_CANDIDATE_SERVICE) && UPT04_PREPARED_CANDIDATE_SERVICE
        if(UptCandidateIgnores(query.CandidateInstanceIndex(),query.CandidateGeometryIndex(),
                query.CandidatePrimitiveIndex(),candidate,visibilityTraversal,alphaClipTraversal,emitterShadow,
                emitterShadow || finiteLightSegment))
            continue;
#else
#if defined(UPT04_PREPARED_CANDIDATE_METADATA) && UPT04_PREPARED_CANDIDATE_METADATA
        const bool materialTransmits = UptSecondaryCandidateTransmits(
            query.CandidateInstanceIndex(),query.CandidateGeometryIndex(),
            query.CandidatePrimitiveIndex(),candidate.instanceId,candidate.primitiveId,
            gUpt04Control.materialCount,visibilityTraversal);
#else
        const bool materialTransmits = visibilityTraversal
            ? Upt04MaterialDoesNotOccludeVisibilityCandidate(candidate)
            : Upt04MaterialAlwaysTransmitsCandidate(candidate);
#endif
#ifdef RCP_CANDIDATE_WORK
        if(materialTransmits) { UptCandidateWorkEvent(7u); continue; }
        if(alphaClipTraversal&&Upt04MaterialRejectsAlphaClipCandidate(candidate)) {
            UptCandidateWorkEvent(10u); continue;
        }
#else
        if (materialTransmits
            || (alphaClipTraversal
                && Upt04MaterialRejectsAlphaClipCandidate(candidate)))
            continue;
#endif
#endif
#ifdef RCP_CANDIDATE_WORK
        UptCandidateWorkEvent(11u);
#endif
        query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
#ifdef RCP_CANDIDATE_WORK
        UptCandidateWorkEvent(12u);
#endif
        result.status = kUpt04HitTriangle;
        if (readCommittedMetadata)
        {
            result.instanceId = query.CommittedInstanceID();
            result.geometryId = 0u;
            if (!Upt04PublishedPrimitive(
                    query.CommittedInstanceIndex(),result.instanceId,
                    query.CommittedGeometryIndex(),
                    query.CommittedPrimitiveIndex(),
                    result.primitiveId))
                return Upt04MissFacts(request.tMax);
#if RCP_PREPARED_COMMITTED || UPT_ORDINARY_GLASS
            committedLocation=uint3(query.CommittedInstanceIndex(),query.CommittedGeometryIndex(),query.CommittedPrimitiveIndex());
#endif
            result.barycentrics = query.CommittedTriangleBarycentrics();
            result.hitT = query.CommittedRayT();
            result.frontFace = query.CommittedTriangleFrontFace() ? 1u : 0u;
        }
    }
    return result;
}

#if RCP_PREPARED_COMMITTED || UPT_ORDINARY_GLASS
// Existing callers discard the transient addressing tuple; HitFacts stays32B.
public Upt04HitFacts Upt04TraceRayQueryProof(Upt04TraceRequest request,
    bool readCommittedMetadata,bool visibilityTraversal,Upt04VisibilityIgnore ignore,bool alphaClipTraversal,
    bool emitterShadow = false, bool finiteLightSegment = false, bool viewmodelVisibility = false)
{
    uint3 unusedLocation;
    return Upt04TraceRayQueryProofWithLocation(request,readCommittedMetadata,visibilityTraversal,ignore,
        alphaClipTraversal,unusedLocation,emitterShadow,finiteLightSegment,viewmodelVisibility);
}
#endif

public Upt04HitFacts Upt04TraceRayQueryProof(
    Upt04TraceRequest request,
    bool readCommittedMetadata)
{
    return Upt04TraceRayQueryProof(
        request,
        readCommittedMetadata,
        false,
        Upt04NoVisibilityIgnore(),
        false);
}

public Upt04HitFacts Upt04TraceRayQuery(Upt04TraceRequest request)
{
    return Upt04TraceRayQueryProof(
        request, true, false, Upt04NoVisibilityIgnore(), true);
}

// Finite mesh-light visibility stops at the offset endpoint.
// Candidate identity remains a redundant self-ignore for
// programmable geometry only; proven opaque geometry commits in fixed-function
// traversal. The first accepted programmable triangle is committed and
// ACCEPT_FIRST ends the search.
public Upt04HitFacts Upt04TraceVisibilityRayQuery(
    Upt04TraceRequest request,
    Upt04VisibilityIgnore ignore,
    bool alphaClipTraversal = false)
{
    return Upt04TraceRayQueryProof(request, true, true, ignore, alphaClipTraversal, true);
}

public Upt04HitFacts Upt04TraceIndirectVisibilityRayQuery(
    Upt04TraceRequest request,
    Upt04VisibilityIgnore ignore)
{
    return Upt04TraceRayQueryProof(request, true, true, ignore, true);
}
