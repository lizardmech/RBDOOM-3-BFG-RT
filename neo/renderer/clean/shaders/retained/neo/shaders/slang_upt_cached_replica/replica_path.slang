import replica_emitter_trace;
#if RCP_CACHED_SKY
import upt05_material_openpbr;
#endif
// Selected CachedPaths estimator, independently implemented from the documented
// cache factorization and support rules. Native services own all scene work.
import replica_types;
#ifdef RCP_PRIMARY_RESIDUAL
import replica_buffers;
#endif
import replica_material;
import replica_scene;
import replica_light;

public struct RcpFootprint
{
    public float areaThreshold, pdfThreshold;
};
float RcpRelativeGaussian(uint seed,uint dimension,float mean,float relativeSigma)
{
    float radius=sqrt(-2.0f*log(max(RcpRandom(seed,900,dimension),1.0f/16777216.0f)));
    float angle=2.0f*RcpPi*RcpRandom(seed,900,dimension+1);
    float gaussian=radius*(RcpRandom(seed,900,dimension+2)<.5f?sin(angle):cos(angle));
    return mean*(1.0f+relativeSigma*gaussian);
}
public RcpFootprint RcpMakeFootprint(RcpSurface primary,uint seed,bool previous)
{
    float f=RcpRelativeGaussian(seed,0,gRcpSettings.footprint.z,gRcpSettings.footprint.w);
    float q=RcpRelativeGaussian(seed,3,gRcpSettings.footprint.x,gRcpSettings.footprint.y);
    float3 cameraSegment=primary.pos-RcpCamera(previous);
    float primaryArea=dot(cameraSegment,cameraSegment)*4.0f*RcpPi
        /max(1.e-8f,abs(dot(primary.ns,primary.wo)));
    RcpFootprint p;
    p.areaThreshold=primaryArea*f*f;
    p.pdfThreshold=1.0f/max(1.e-12f,q*q);
    return p;
}
public float RcpPolicyPdf(RcpSurface surface,float3 direction)
{
    return RcpPdfMarginal(surface,RcpUnpackOct(RcpPackOct(direction)));
}
public bool RcpFar(RcpFootprint p,float geometry,float pdf)
{
    return geometry*pdf*p.areaThreshold<1.0f;
}
#if RCP_LIGHT_TEMPORAL && RCP_LIGHT_INITIAL_DEFERRED
bool RcpInitialStream(RcpReservoir candidate,uint seed,inout uint eventIndex,
    inout float total,inout RcpReservoir selected)
{
    ++eventIndex;
    if(!(candidate.pHat>0)||!isfinite(candidate.pHat)) return false;
    total+=candidate.pHat;
    if(RcpRandom(seed,100u+eventIndex,6)*total<candidate.pHat) {selected=candidate;return true;}
    return false;
}
#else
void RcpInitialStream(RcpReservoir candidate,uint seed,inout uint eventIndex,
    inout float total,inout RcpReservoir selected)
{
    ++eventIndex;
    if(!(candidate.pHat>0)||!isfinite(candidate.pHat)) return;
    total+=candidate.pHat;
    if(RcpRandom(seed,100u+eventIndex,6)*total<candidate.pHat) selected=candidate;
}
#endif
RcpReservoir RcpInitialCandidate(uint seed,float3 integrand)
{
    RcpReservoir candidate=(RcpReservoir)0;
    candidate.seed=seed; candidate.c=1;
    candidate.F=integrand; candidate.pHat=RcpLuminance(integrand);RcpTraceValue(200u,integrand);RcpTraceValue(201u,float3(candidate.pHat,0,0));
    return candidate;
}
void RcpSetEndpoint(inout RcpReservoir candidate,float3 position,float3 normal,
    uint primitive,uint light,float areaPdf)
{
    candidate.rcPos=position; candidate.rcNormalOct=RcpPackOct(normal);
    candidate.rcPrim=primitive; candidate.rcLightId=light;
    candidate.rcRadiance=1; candidate.rcLightPdf=areaPdf;
}
void RcpSetAnchor(inout RcpReservoir candidate,RcpReservoir anchor)
{
    candidate.ref=anchor.ref; candidate.rcPos=anchor.rcPos;
    candidate.rcNormalOct=anchor.rcNormalOct; candidate.rcPrim=anchor.rcPrim;
    candidate.rcWiPacked=anchor.rcWiPacked;
    candidate.rcJacobianBase=anchor.rcJacobianBase;
}
RcpReservoir RcpAnchor(RcpSurface surface,float outgoingPolicy,float incomingGeometry)
{
    RcpReservoir anchor=(RcpReservoir)0;
    anchor.ref=surface.ref; anchor.ref.ids.w=RcpPackOct(surface.ns);
    anchor.ref.bary.z=outgoingPolicy;
    anchor.rcPos=surface.pos; anchor.rcNormalOct=surface.ngOct;
    anchor.rcPrim=surface.opaqueEmitter ? ~0u : surface.prim; anchor.rcJacobianBase=incomingGeometry;
    return anchor;
}

#if RCP_CACHED_SKY
#if RCP_CACHED_SKY_PROBE
static float4 rcpCachedSkyInitialProbe;
static float4 rcpCachedSkyEligibilityProbe;
public float4 RcpCachedSkyInitialProbe() { return rcpCachedSkyInitialProbe; }
public float4 RcpCachedSkyEligibilityProbe() { return rcpCachedSkyEligibilityProbe; }
#endif
float3 RcpCachedSkyResponse(RcpReservoir path,float3 incomingDirection)
{
    float3 normal=RcpUnpackOct(path.rcLightId);
    float3 outgoing=RcpUnpackOct(path.rcWiPacked);
    float cosine=dot(normal,outgoing);
    if(cosine<=0 || dot(normal,-incomingDirection)<=0
        || dot(RcpUnpackOct(path.rcNormalOct),outgoing)<=0) return 0;
    float4 material=asfloat(path.ref.ids);
    // Explicit radiance/BSDF approximation. Keep hemisphere/support guards,
    // but retain the source-evaluated downstream response under reconnection.
    if(RcpCachedSkySourceResponse()) return material.xyz;
    return Upt05OpenPbrEvaluateEonDiffuse(material.xyz,material.w,
        normal,outgoing,-incomingDirection)*saturate(cosine);
}
#endif

#include "replica_light_temporal.hlsli"
#include "replica_basic_zero.hlsli"

// GGX here has no delta flag. Reserve extra work for narrow, reflective
// lobes (alpha <= 0.1225), excluding ordinary dielectric F0 around 0.04.
bool RcpGlossyFace(RcpSurface s)
{
    return s.roughness<=0.35f && RcpMax3(s.F0)>=0.08f;
}

// Simplified paths still evaluate the first reflected hit and its emission.
// Only the fresh, non-resampled glossy extension goes beyond the normal depth.
public uint RcpPathVertexLimit(RcpSurface primary)
{
    return RcpFullReflections() && gRcpSettings.depth==2u && RcpNativeDirectEnabled()
        && RcpGlossyFace(primary) ? 4u : gRcpSettings.depth;
}

// RR consumes distance measured from the true primary point, never the
// biased trace origin or a resampled neighbor. Miss and sky have no endpoint.
public float RcpSpecularDistance(RcpSurface next, float distance)
{
    return !next.nativeTerminal && (next.valid || next.unlitSurface || next.prim != ~0u) &&
        distance > 0.0f && isfinite(distance) ? distance : 0.0f;
}

// This singular path has no continuous competitor at the first vertex.
// Its endpoint is shaded once, outside temporal reservoirs. Finite mesh
// emission and BSDF-only artwork are disjoint in RcpTraceScatter.
public float3 RcpExactReflection(RcpSurface primary, uint seed, out float hitDistance)
{
    hitDistance = 0.0f;
    float3 ray;
    const float3 weight = RcpMirrorWeight(primary,ray);
    if (!any(weight > 0.0f)) return 0;
    RcpSurface hit;
    float3 direction;
    float distance;
    if (!RcpTraceScatter(primary,ray,hit,direction,distance,true)) return 0;
    hitDistance = RcpSpecularDistance(hit,distance);
    float3 radiance = hit.nativeEmission;
#ifdef UPT_COMPILED_DECALS
    if (hit.decal.marked) radiance = radiance * hit.decal.multiplier + hit.decal.additive;
    radiance += hit.decal.irisEmission + hit.decal.screenEmission;
#endif
    if (hit.prim != ~0u) {
        RcpLight emitter = RcpGetLight(hit.prim,primary.pos,hit.pos,true);
        if (emitter.enabled > 0 && dot(emitter.n,-direction) > 0) {
            float3 emitted = emitter.Le;
#ifdef UPT_COMPILED_DECALS
            if (hit.decal.marked) emitted *= hit.decal.decalTransmission;
#endif
            radiance += emitted;
        }
    }
    if (hit.valid && !hit.nativeTerminal && !RcpFiniteLightTerminates(hit)) {
        // Last vertex uses just the finite-light proposal, so its MIS weight
        // is one. Preserve the existing light sampler and physical visibility.
        [loop]
        for (uint i=0; i<2u; ++i) {
            RcpLightSample light = RcpSampleLight(hit,RcpHash(seed ^ (0x51f1ab11u+i)),2u);
            if (!light.valid || !(light.pdfArea > 0.0f)) continue;
            float3 segment = light.pos - hit.pos;
            float d2 = dot(segment,segment);
            if (!(d2 > 0.0f)) continue;
            float3 wi = segment * rsqrt(d2);
            float cosine = dot(light.n,-wi);
            if (!(cosine > 0.0f)) continue;
            float3 value = RcpEvalAll(hit,wi) * light.Le * (0.5f*cosine/(d2*light.pdfArea));
            if (RcpFinite(value) && any(value > 0.0f) &&
                RcpVisible(hit.pos,hit.ng,light.pos,light.n,true)) radiance += value;
        }
    }
    return RcpFinite(radiance) ? radiance * weight : float3(0);
}

public RcpReservoir RcpProduce(RcpSurface surface,uint seed,out bool transientEnergy,
    out float3 directBsdf,out bool basicZeroObservation,out float specularDistance)
{
    specularDistance=0;
    basicZeroObservation=false;
#if RCP_BASIC_TEMPORAL
    bool zeroSupported=RcpBasicTemporalEnabled() && RcpLightTemporalEnabled()
        && RcpCachedSkyEnabled() && gRcpSettings.depth==2u;
    bool zeroCompleted=false;
#endif
#if RCP_CACHED_SKY_PROBE
    rcpCachedSkyInitialProbe=0;
    rcpCachedSkyEligibilityProbe=float4(0,0,0,RcpCachedSkyEnabled()?1:0);
#endif
    directBsdf=0;
    transientEnergy=false;
    RcpReservoir winner=RcpInitialCandidate(seed,0);
    RcpLWCount(0u);
    if(!surface.valid) {RcpLWCount(1u);return winner;}
    RcpLWCount(2u);
    if (surface.deltaPrimary) {
#ifdef RCP_PRIMARY_RESIDUAL
        // Simplified reflections cannot set deltaPrimary, so no scratch
        // read is possible when the host skips the mirror dispatch.
        const float4 mirror = asfloat(gRcpFresh[surface.pixelIndex].a);
        directBsdf = mirror.xyz;
        specularDistance = mirror.w;
#else
        directBsdf = RcpExactReflection(surface,seed,specularDistance);
#endif
        bool hasDiffuse = any(surface.albedo > 0) && RcpMax3(surface.F0) < 1.0f;
#ifdef UPT_COMPILED_DECALS
        hasDiffuse = hasDiffuse || (surface.decal.marked && any(surface.decal.diffuse > 0));
#endif
        if (!hasDiffuse) return winner;
    }
    RcpFootprint footprint=RcpMakeFootprint(surface,seed,false);
#if RCP_CACHED_SKY
    // Six extra transient floats for the rare candidate admission check; no
    // receiver/material reload and no extra work in reuse or ordinary replay.
    float3 skyRootPosition=surface.pos,skyRootNormal=surface.ng;
#endif
#if RCP_LIGHT_TEMPORAL
    RcpSurface lightRoot=surface;
    RcpReservoir lightAnchor=(RcpReservoir)0;
    float3 lightFirstResponse=0;
    bool lightAnchorEligible=false;
#if RCP_LIGHT_INITIAL_DEFERRED
    bool lightWinnerEligible=false;
    bool lightRootKnown=false,lightRootVisible=false;
#endif
#endif
    float3 prefix=1,tail=1;
    float mass=0,previousJoint=0,previousGeometry=0,reverseGeometry=0,anchorInvJoint=1;
    uint eventIndex=0,connection=0,previousLobe=0,anchorPredecessor=0,anchorOutgoing=0;
    bool previousAdmitted=false;
#if RCP_FRESH_SKY_PROBE
    uint skyHeader=0;
#endif
    RcpReservoir anchor=(RcpReservoir)0;

    // At depth two the second scatter tests emission but leaves a reflected
    // wall unlit. Only a glossy/glossy prefix earns fresh lighting there.
    // A third glossy face may scatter once more using the normal BSDF mixture.
    // Keep all extra terms out of reservoir mass, anchors and light feedback.
    const uint maxVertex=RcpPathVertexLimit(surface);
    for(uint vertex=1;vertex<=maxVertex;++vertex)
    {
        const bool freshTail=vertex>gRcpSettings.depth;
        const bool neeOnly=freshTail && (vertex==maxVertex || !RcpGlossyFace(surface));
#if RCP_LIGHT_TEMPORAL && !RCP_LIGHT_INITIAL_DEFERRED
        // One additional source-connection certificate for a prospective cache.
        // Original Initial sampling, visibility tests and BSDF rays are intact.
        if(vertex==2u && lightAnchorEligible)
            lightAnchorEligible=RcpVisible(lightRoot.pos,lightRoot.ng,lightAnchor.rcPos,
                RcpUnpackOct(lightAnchor.rcNormalOct));
#endif
        RcpGeometryWork(min(vertex-1u,3u)); // generated prefix visits, depth4+ tail bin
        uint lobe=RcpSelectLobe(surface,RcpRandom(seed,vertex,0));RcpTraceBits(10u,uint3(vertex,lobe,connection));RcpTraceValue(11u,prefix);RcpTraceValue(12u,tail);
        float3 sampled=RcpSampleLobe(surface,lobe,RcpRandom(seed,vertex,1),RcpRandom(seed,vertex,2));
#if RCP_BASIC_TEMPORAL
        zeroSupported=zeroSupported && lobe==RcpDiffuse && RcpFinite(sampled);
#endif
        RcpTraceValue(13u,sampled);
        bool mayAnchor=!freshTail && connection==0 && vertex>=2 && previousAdmitted && !surface.animatedSurface;
        bool anchorForContinuation=mayAnchor && RcpFar(footprint,reverseGeometry,RcpPolicyPdf(surface,sampled));

        RcpLightSample light=(RcpLightSample)0;
        if(!RcpNativeDirectEnabled() || vertex!=1u) light=RcpSampleLight(surface,seed,vertex);
#if RCP_BASIC_TEMPORAL
        // A missing/invalid light proposal is not evidence of a zero integral.
        // Conservative admission: the supported two-ray invocation must have
        // evaluated a finite second-vertex light proposal, even if occluded.
        if(vertex==2u) zeroSupported=zeroSupported && light.valid
            && light.pdfArea>0 && isfinite(light.pdfArea)
            && RcpFinite(light.pos) && RcpFinite(light.n) && RcpFinite(light.Le)
            && all(light.Le>=0);
#endif
        light.n=RcpUnpackOct(RcpPackOct(light.n));
        if(light.valid)
        {
            float3 segment=light.pos-surface.pos;
            float lengthToLight=length(segment);
            float3 direction=segment/lengthToLight;
            bool anchorForNee=mayAnchor && RcpFar(footprint,reverseGeometry,RcpPolicyPdf(surface,direction));
            float cosine=dot(light.n,-direction);
            float3 response=RcpEvalAll(surface,direction);
#if RCP_BASIC_TEMPORAL
            zeroSupported=zeroSupported && lengthToLight>0 && isfinite(lengthToLight)
                && RcpFinite(direction) && isfinite(cosine)
                && RcpFinite(response) && all(response>=0);
#endif
            if(cosine>0 && RcpMax3(response)>0 && RcpMax3(light.Le)>0
                && RcpVisible(surface.pos,surface.ng,light.pos,light.n,true))
            {
                float geometry=cosine/(lengthToLight*lengthToLight);
                float neePdf=light.pdfArea/geometry;
                float marginal=RcpPdfMarginal(surface,direction);
                // The final light-only estimate has no competing BSDF sample.
                float mis=neeOnly || RcpAnalytic(light.id)?1.0f:neePdf/(neePdf+marginal);
                RcpTraceValue(120u,response);RcpTraceValue(121u,float3(geometry,neePdf,marginal));RcpTraceValue(122u,float3(mis,light.pdfArea,0));
                float3 terminal=response*light.Le*(geometry/light.pdfArea*mis);RcpTraceValue(123u,terminal);
                if(freshTail)
                {
                    float3 value=prefix*terminal;
                    if(RcpFinite(value)) directBsdf+=value;
                }
                else
                {
                    RcpLearnLight(surface,light,terminal,vertex);
                    RcpReservoir candidate=RcpInitialCandidate(seed,prefix*terminal);
#if RCP_BASIC_TEMPORAL
                    zeroSupported=zeroSupported && RcpFinite(candidate.F)
                        && all(candidate.F>=0) && isfinite(candidate.pHat);
#endif
                    // RIS normalization includes every positive candidate, even
                    // when a background emitter ultimately wins selection.
                    transientEnergy=transientEnergy || ((gRcpSettings.options&1024u)!=0
                        && light.transient && candidate.pHat>0);
                    candidate.rcLightId=light.id;
                    if(connection!=0)
                    {
                        RcpSetAnchor(candidate,anchor);
                        candidate.rcRadiance=tail*terminal*anchorInvJoint;
                        candidate.header=RcpHeader(vertex+1,connection,RcpTechniqueNee,anchorPredecessor,anchorOutgoing,true);
                    }
                    else if(anchorForNee)
                    {
                        RcpReservoir currentAnchor=RcpAnchor(surface,RcpPolicyPdf(surface,direction),previousGeometry);
                        currentAnchor.rcWiPacked=RcpPackOct(direction);
                        RcpSetAnchor(candidate,currentAnchor);
                        // Keep the reference's multiplication order at this branch.
                        candidate.rcRadiance=light.Le/neePdf;
                        candidate.rcRadiance*=response*(mis/previousJoint);
                        candidate.rcLightPdf=neePdf;
                        candidate.header=RcpHeader(vertex+1,vertex,RcpTechniqueNee,previousLobe,RcpNee,false);
                    }
                    else
                    {
                        RcpSetEndpoint(candidate,light.pos,light.n,light.prim,light.id,light.pdfArea);
                        candidate.rcJacobianBase=light.delta?1.0f:light.pdfArea;
                        candidate.header=RcpHeader(vertex+1,vertex+(light.delta?2u:1u),RcpTechniqueNee,RcpNee,0,false);
                    }
#if RCP_LIGHT_TEMPORAL && RCP_LIGHT_INITIAL_DEFERRED
                    if(RcpInitialStream(candidate,seed,eventIndex,mass,winner))
                        lightWinnerEligible=lightAnchorEligible;
#else
#if RCP_LIGHT_TEMPORAL
                    candidate=RcpRetainLightCandidate(candidate,lightAnchor,lightFirstResponse,lightAnchorEligible);
#endif
                    RcpInitialStream(candidate,seed,eventIndex,mass,winner);
#endif
                }
            }
        }

        if(neeOnly) break;
        if(anchorForContinuation)
        {
#if RCP_CACHED_SKY_PROBE
            if(vertex==2u && lobe==RcpDiffuse && RcpStaticSkyAnchor(surface))
                rcpCachedSkyEligibilityProbe.z+=1;
#endif
            connection=vertex;
            anchor=RcpAnchor(surface,RcpPolicyPdf(surface,sampled),previousGeometry);
            anchorPredecessor=previousLobe; anchorOutgoing=lobe;
            anchorInvJoint=1.0f/previousJoint;
            tail=1;
        }
        if(!(RcpPdfJoint(surface,sampled,lobe)>0)) break;
        RcpSurface next; float3 direction; float distance;
        // Keep this in sync with the continuation checks below. The first
        // reflection, a reusable zero or another scatter needs full shading.
        bool terminalOnly=vertex>1u && vertex>=gRcpSettings.depth &&
            (vertex==maxVertex || (!freshTail && (previousLobe!=RcpSpecular ||
              lobe!=RcpSpecular || !RcpGlossyFace(surface))));
#if RCP_BASIC_TEMPORAL
        terminalOnly=terminalOnly && !zeroSupported;
#endif
        if(!RcpTraceScatter(surface,sampled,next,direction,distance,RcpNativeEmissionEnabled(),terminalOnly)) break;
        RcpTraceValue(150u,direction);RcpTraceValue(151u,next.pos);RcpTraceValue(152u,next.ns);RcpTraceValue(153u,next.albedo);RcpTraceValue(154u,next.F0);RcpTraceValue(155u,float3(next.roughness,next.pSpec,distance));
        float joint=RcpPdfJoint(surface,direction,lobe);
        float3 response=RcpEvalLobe(surface,direction,lobe);RcpTraceValue(160u,response);RcpTraceValue(161u,float3(joint,0,0));
        if(!(joint>0)||RcpMax3(response)<=0) break;
        if (vertex==1u && lobe==RcpSpecular)
            specularDistance = RcpSpecularDistance(next,distance);
#if RCP_BASIC_TEMPORAL
        zeroSupported=zeroSupported && isfinite(joint) && RcpFinite(response)
            && all(response>=0) && RcpFinite(prefix) && all(prefix>=0)
            && ((next.nativeTerminal && next.skyEndpoint!=~0u && !next.skyReplayOnly)
                || (next.valid && RcpStaticSkyAnchor(next)));
        zeroCompleted=vertex==2u;
#endif
#if RCP_LIGHT_WORK_PROBE
        if(vertex==1u) {
            RcpLWCount(16u);
            if(lobe==RcpDiffuse)RcpLWCount(17u);
            if(next.valid && !next.nativeTerminal && !RcpFiniteLightTerminates(next))RcpLWCount(18u);
            if(RcpStaticSkyAnchor(next))RcpLWCount(19u);
        }
#endif
#if RCP_LIGHT_TEMPORAL
        if(vertex==1u && RcpLightTemporalEnabled() && lobe==RcpDiffuse && next.valid
            && RcpStaticSkyAnchor(next) && !next.nativeTerminal && !RcpFiniteLightTerminates(next))
        {
            float geometry=dot(next.ng,-direction)/(distance*distance);
            lightAnchor=RcpAnchor(next,0,geometry);
            lightFirstResponse=response;
            lightAnchorEligible=geometry>0 && isfinite(geometry) && RcpFinite(response);
            if(lightAnchorEligible)RcpLWCount(21u);
            else RcpLWCount(20u);
#if RCP_LIGHT_INITIAL_DEFERRED
            // Root and first anchor are immutable after vertex1; no certificate
            // survives an assignment, another invocation or another anchor.
            lightRootKnown=false;lightRootVisible=false;
#endif
        }
#endif
        if(RcpNativeEmissionEnabled())
        {
            float3 emission=next.nativeEmission;
#ifdef UPT_COMPILED_DECALS
            if (next.decal.marked && RcpNativeDirectEnabled() && vertex==1u) {
                emission*=next.decal.multiplier;
                if (lobe!=RcpDiffuse) {
                    // The existing first glossy picture lives in the fresh bypass.
                    emission+=next.decal.additive;
                } else if (!next.freshDecalOwned && next.firstHitDecalFront) {
                    // No second proposal on this endpoint, including table overflow.
                    emission+=next.decal.physicalAdditive * RcpDecalPhysicalGain();
                }
            }
            emission+=next.decal.irisEmission;
            // This screen term has support in the fresh backing proposal.
            // Substitution depends on proposal support, never on its draw.
            if (vertex!=1u || lobe!=RcpDiffuse || next.decal.screenLightGeneration==0u ||
                !RcpScreenSpillEnabled())
                emission+=next.decal.screenEmission;
#endif
            RcpReservoir native=RcpInitialCandidate(seed,prefix*(response/joint)*emission);
#if RCP_BASIC_TEMPORAL
            zeroSupported=zeroSupported && RcpFinite(native.F)
                && all(native.F>=0) && isfinite(native.pHat);
#endif
            native.header=RcpHeader(vertex+1,vertex+2,RcpTechniqueBsdf,lobe,0,false)|RcpNativeEmissionFlag;
            native.rcLightId=~0u; native.rcPrim=~0u; native.rcJacobianBase=1;
#if RCP_FRESH_SKY_PROBE
            if(next.nativeTerminal && native.pHat>0)
            {
                RcpFreshSkyProbeCount(0u);
                skyHeader=native.header;
                if(RcpNativeDirectEnabled() && (vertex==1u || RcpFreshSkyEnabled()))
                    RcpFreshSkyProbeCount(1u);
                else RcpFreshSkyProbeCount(2u);
            }
#endif
#if RCP_CACHED_SKY_PROBE
            if(next.nativeTerminal && native.pHat>0)
            {
                if(vertex==2u) rcpCachedSkyEligibilityProbe.x+=1;
                if(vertex==3u) rcpCachedSkyEligibilityProbe.y+=1;
            }
#endif
#if RCP_CACHED_SKY
            // Reuse already-decoded producer data; never load an anchor again.
            // Keep unsupported events on the original native seed map.
            if(vertex==2u && connection==2u && lobe==RcpDiffuse
                && next.nativeTerminal && !next.skyReplayOnly && native.pHat>0 && RcpCachedSkyEnabled()
                && RcpStaticSkyAnchor(surface) && previousJoint>0
                && previousGeometry>0 && RcpFinite(next.nativeEmission))
            {
                uint packedOutgoing=RcpPackOct(direction);
                RcpSurface packedSurface=surface;
                packedSurface.ns=RcpUnpackOct(RcpPackOct(surface.ns));
                float3 packedResponse=RcpEvalLobe(packedSurface,RcpUnpackOct(packedOutgoing),lobe);
                // Quantization can cross a grazing hemisphere. Also, the
                // original scatter and offset reconnection have distinct
                // visibility predicates near edges. Keep these events on full
                // native replay instead of assigning a mismatched source F.
                bool sourceCompatible=RcpMax3(abs(packedResponse-response))
                    <= .001f*RcpMax3(response);
                if(sourceCompatible)RcpSkyPerfAt(1u,0u);
#if RCP_LIGHT_TEMPORAL && RCP_LIGHT_INITIAL_DEFERRED
                if(sourceCompatible) {
                    bool visible=RcpVisible(skyRootPosition,skyRootNormal,surface.pos,surface.ng);
                    // Share only the identical directed query and hit identity.
                    // Do not conflate this result with later suffix validity.
                    if(lightAnchorEligible
                        && all(asuint(skyRootPosition)==asuint(lightRoot.pos))
                        && all(asuint(skyRootNormal)==asuint(lightRoot.ng))
                        && all(asuint(surface.pos)==asuint(lightAnchor.rcPos))
                        && all(surface.ref.ids.xyz==lightAnchor.ref.ids.xyz)
                        && surface.ngOct==lightAnchor.rcNormalOct
                        && all(asuint(surface.ng)==asuint(RcpUnpackOct(lightAnchor.rcNormalOct)))) {
                        lightRootKnown=true;lightRootVisible=visible;
                    }
                    sourceCompatible=visible;
                }
#else
                sourceCompatible=sourceCompatible && RcpVisible(skyRootPosition,
                    skyRootNormal,surface.pos,surface.ng);
#endif
                if(sourceCompatible&&RcpCachedSkySelective()) {
                    sourceCompatible=next.skyEndpoint!=~0u;
                    // Explicit approximation: original scatter established the endpoint,
                    // but the packed outgoing direction is not independently certified.
                    if(sourceCompatible&&!RcpSkySkipFreshCertificate()) {
                        RcpSkyPerfAt(1u,1u);
                        sourceCompatible=RcpSkySuffixVisible(surface.pos,surface.ng,packedOutgoing,next.skyEndpoint);
                    }
                }
                if(sourceCompatible)
                {
                RcpSkyPerfAt(1u,2u);
                RcpSetAnchor(native,anchor);
                native.header=RcpHeader(3u,2u,RcpTechniqueBsdf,anchorPredecessor,
                    RcpDiffuse,true)|RcpNativeEmissionFlag|RcpCachedSkyFlag;
                native.rcPrim=RcpCachedSkyEpoch();
                native.rcWiPacked=packedOutgoing;
                native.rcLightId=RcpPackOct(surface.ns);
                native.rcLightPdf=anchor.ref.bary.z;
                native.ref.ids=asuint(float4(surface.albedo*saturate(1-RcpMax3(surface.F0)),surface.roughness));
                if(RcpCachedSkySourceResponse()) native.ref.ids=asuint(float4(response,0));
                if(RcpCachedSkySelective())native.ref.ids.w=next.skyEndpoint|(RcpSkyVisibilityEpoch()<<16u);
                native.rcRadiance=next.nativeEmission*(1.0f/joint)*anchorInvJoint;
#if RCP_CACHED_SKY_PROBE
                RcpReservoir decoded=RcpUnpack(RcpPack(native));
                float3 selfF=(prefix*previousJoint)*decoded.rcRadiance
                    *RcpCachedSkyResponse(decoded,-surface.wo);
                rcpCachedSkyInitialProbe.x+=1;
                rcpCachedSkyInitialProbe.y=max(rcpCachedSkyInitialProbe.y,
                    RcpMax3(abs(selfF-native.F))/max(1.e-7f,RcpMax3(native.F)));
                rcpCachedSkyInitialProbe.z+=!RcpCachedSkyPath(decoded)
                    || any(decoded.ref.ids!=native.ref.ids)
                    || decoded.rcPrim!=native.rcPrim
                    || decoded.rcWiPacked!=native.rcWiPacked
                    || any(asuint(decoded.rcRadiance)!=asuint(native.rcRadiance))
                    || !RcpFinite(selfF)?1.0f:0.0f;
                rcpCachedSkyInitialProbe.w=max(rcpCachedSkyInitialProbe.w,
                    RcpMax3(abs(RcpUnpackOct(native.rcWiPacked)-direction)));
#endif
                // Fresh F, random dimensions and native terminal traversal stay
                // unchanged. The packed outgoing direction is an explicit
                // approximation only in cached cross evaluations.
                }
            }
#endif
            // Added BSDF-only support has no competing finite-light proposal.
            // Seed replay defines this event; no anchor or suffix is cached.
#if RCP_FRESH_SKY
            if(freshTail || (RcpNativeDirectEnabled() && vertex==1u)) directBsdf+=native.F;
            else if(RcpFreshSkyEnabled() && next.nativeTerminal)
            {
                // Match the old stream's finite, positive target admission.
                // Invalid sky never contaminates the separate bypass RGB.
                if(native.pHat>0 && isfinite(native.pHat) && RcpFinite(native.F))
                    directBsdf+=native.F;
            }
#else
            if(freshTail || (RcpNativeDirectEnabled() && vertex==1u)) directBsdf+=native.F;
#endif
            else if(native.pHat>0) {
#if RCP_LIGHT_TEMPORAL && RCP_LIGHT_INITIAL_DEFERRED
                if(RcpInitialStream(native,seed,eventIndex,mass,winner))
                    lightWinnerEligible=lightAnchorEligible && lobe==RcpDiffuse && !next.skyReplayOnly && !next.opaqueEmitter && !next.unlitSurface;
#else
#if RCP_LIGHT_TEMPORAL
                // Unsupported sky provider/transform stays on native replay.
                native=RcpRetainLightCandidate(native,lightAnchor,lightFirstResponse,
                    lightAnchorEligible && lobe==RcpDiffuse && !next.skyReplayOnly && !next.opaqueEmitter && !next.unlitSurface);
#endif
                RcpInitialStream(native,seed,eventIndex,mass,winner);
#endif
            }
            if(next.nativeTerminal) break;
        }
        if(next.unlitSurface) break;
        if(connection==vertex) anchor.rcWiPacked=RcpPackOct(direction);
        float inverseSquare=1.0f/(distance*distance);
        float policy=RcpPolicyPdf(surface,direction);
        bool predecessorAdmitted=policy<=footprint.pdfThreshold
            && RcpFar(footprint,abs(dot(next.ns,direction))*inverseSquare,policy);
        float3 scatter=response/joint;

        if(next.prim!=~0u)
        {
            RcpLight emitter=RcpGetLight(next.prim,surface.pos,next.pos);
            float3 lightNormal=RcpUnpackOct(RcpPackOct(emitter.n));
            float cosine=dot(lightNormal,-direction);
#if RCP_BASIC_TEMPORAL
            zeroSupported=zeroSupported && RcpFinite(emitter.Le) && all(emitter.Le>=0)
                && RcpFinite(lightNormal) && isfinite(emitter.enabled) && isfinite(cosine);
#endif
            if(cosine>0 && emitter.enabled>0 && RcpMax3(emitter.Le)>0)
            {
                float geometry=cosine*inverseSquare;
                float areaPdf=RcpLightPdfArea(surface,next.prim,next.pos);
                float neePdf=areaPdf/geometry;
                float marginal=RcpPdfMarginal(surface,direction);
                float mis=marginal/(marginal+neePdf);RcpTraceValue(170u,float3(areaPdf,neePdf,marginal));RcpTraceValue(171u,emitter.Le);RcpTraceValue(172u,float3(mis,geometry,0));
                RcpReservoir candidate=RcpInitialCandidate(seed,prefix*scatter*emitter.Le*mis);
#if RCP_BASIC_TEMPORAL
                zeroSupported=zeroSupported && RcpFinite(candidate.F)
                    && all(candidate.F>=0) && isfinite(candidate.pHat);
#endif
                if(freshTail || (RcpNativeDirectEnabled() && vertex==1u))
                {
#ifdef UPT_COMPILED_DECALS
                    if (!freshTail && next.decal.marked)
                        candidate.F*=next.decal.decalTransmission;
#endif
                    directBsdf+=candidate.F;
                }
                else
                {
                    candidate.rcLightId=next.prim;
                    if(connection!=0)
                    {
                        RcpSetAnchor(candidate,anchor);
                        candidate.rcRadiance=tail*scatter*emitter.Le*mis*anchorInvJoint;
                        if(connection==vertex) candidate.rcLightPdf=neePdf;
                        candidate.header=RcpHeader(vertex+1,connection,RcpTechniqueBsdf,anchorPredecessor,anchorOutgoing,connection<vertex);
                    }
                    else
                    {
                        bool reconnect=RcpFar(footprint,abs(dot(lightNormal,direction))*inverseSquare,policy);
                        RcpSetEndpoint(candidate,next.pos,emitter.n,next.prim,next.prim,areaPdf);
                        candidate.rcJacobianBase=reconnect?joint*geometry:1.0f;
                        candidate.header=RcpHeader(vertex+1,vertex+(reconnect?1u:2u),RcpTechniqueBsdf,lobe,0,false);
                    }
#if RCP_LIGHT_TEMPORAL && RCP_LIGHT_INITIAL_DEFERRED
                    if(RcpInitialStream(candidate,seed,eventIndex,mass,winner))
                        lightWinnerEligible=lightAnchorEligible && lobe==RcpDiffuse;
#else
#if RCP_LIGHT_TEMPORAL
                    candidate=RcpRetainLightCandidate(candidate,lightAnchor,lightFirstResponse,lightAnchorEligible && lobe==RcpDiffuse);
#endif
                    RcpInitialStream(candidate,seed,eventIndex,mass,winner);
#endif
                }
            }
            if (RcpFiniteLightTerminates(next)) break;
        }
        if(vertex>=gRcpSettings.depth)
        {
            if(!next.valid || vertex==maxVertex) break;
            if(!freshTail && (previousLobe!=RcpSpecular || lobe!=RcpSpecular ||
                !RcpGlossyFace(surface))) break;
            prefix*=scatter;
            if(!RcpFinite(prefix) || RcpMax3(prefix)<=0.0f) break;
            surface=next;
            continue;
        }
        if(connection!=0) tail*=scatter;
        prefix*=scatter;
        previousJoint=joint;
        previousGeometry=abs(dot(next.ng,direction))*inverseSquare;
        reverseGeometry=abs(dot(surface.ns,direction))*inverseSquare;
        previousAdmitted=predecessorAdmitted; previousLobe=lobe;
        surface=next;
    }
#if RCP_LIGHT_TEMPORAL && RCP_LIGHT_INITIAL_DEFERRED
    winner=RcpRetainLightCandidate(winner,lightAnchor,lightFirstResponse,lightWinnerEligible,
        lightRoot,lightRootKnown,lightRootVisible);
#endif
    if(mass>0 && winner.pHat>0) winner.W=mass/winner.pHat;RcpTraceValue(240u,float3(mass,winner.pHat,winner.W));RcpTraceValue(241u,winner.F);
#if RCP_BASIC_TEMPORAL
    basicZeroObservation=zeroSupported && zeroCompleted && lightAnchorEligible
        && mass==0 && winner.pHat==0 && winner.W==0 && all(winner.F==0);
#endif
#if RCP_FRESH_SKY_PROBE
    if(skyHeader!=0u && winner.pHat>0 && winner.header==skyHeader)
        RcpFreshSkyProbeCount(3u);
#endif
    return winner;
}

public RcpReservoir RcpProduce(RcpSurface surface,uint seed)
{
    bool transientEnergy;
    float3 directBsdf;
    bool basicZeroObservation;
    float specularDistance;
    return RcpProduce(surface,seed,transientEnergy,directBsdf,basicZeroObservation,specularDistance);
}

// A supported visibility failure retains its determinant and zero integrand.
RcpShift RcpFinishShift(RcpShift result)
{
    result.defined=isfinite(result.J)&&result.J>0;
    if(!result.defined) result.J=0;
    if(!RcpFinite(result.F)) result.F=0;
    return result;
}
#if RCP_REUSE_WORK_PROBE || RCP_LIGHT_WORK_PROBE
#define RcpShiftPath RcpShiftPathUncounted
#endif
public RcpShift RcpShiftPath(RcpReservoir path,RcpSurface receiver,bool previous)
{
    RcpCount(3u);
#if !RCP_SKY_TERMINAL_COMPARE
    RcpSkyCount(0u);
#endif
    RcpShift result=(RcpShift)0;
    uint depth=RcpDepth(path),connection=RcpConnection(path),technique=RcpTechnique(path);
    if(depth==0 || !RcpPathWithinContinuationLimit(path) || !receiver.valid) return result;
#if RCP_LIGHT_TEMPORAL
    if(RcpLightCachePath(path))return RcpShiftLightCache(path,receiver);
#endif
    bool cachedSky=RcpCachedSkyPath(path);
    if(cachedSky) { RcpCachedSkyProbeCount(0u);RcpSkyPerfWork(2u); }
#if RCP_CACHED_SKY
    if(cachedSky && (!RcpCachedSkyValid(path) || depth!=3u || connection!=2u)) return result;
#endif
    if(RcpNativeEmissionPath(path) && !cachedSky)
    {
        RcpLWCount(20u);
        RcpSkyPerfWork(0u);
        RcpCachedSkyProbeCount(1u);
        RcpFreshSkyProbeCount(0u);
        if(!RcpNativeEmissionEnabled() || depth<2u || depth>gRcpSettings.depth+1u) return result;
        RcpSkyCount(1u);
#if !RCP_SKY_TERMINAL_COMPARE
        RcpSkyCount(2u,depth); RcpSkyCount(3u,previous?1u:0u);
#endif
        // Identity mapping of seed dimensions, reevaluated in the current scene.
        // Missing/blocked emission is supported zero, never a finite-light remap.
        result.J=1; result.newJacobianBase=1; result.defined=true;
        float3 nativeThroughput=1;
        for(uint vertex=1;vertex<depth;++vertex)
        {
            RcpReuseVertex();RcpLWVertex();
            uint lobe=RcpSelectLobe(receiver,RcpRandom(path.seed,vertex,0));
            float3 sampled=RcpSampleLobe(receiver,lobe,RcpRandom(path.seed,vertex,1),RcpRandom(path.seed,vertex,2));
            if(!(RcpPdfJoint(receiver,sampled,lobe)>0)) return result;
            RcpCount(7u);
            RcpSurface next; float3 direction; float distance;
            if(!RcpTraceScatter(receiver,sampled,next,direction,distance,true)) return result;
            RcpFreshSkyProbeCount(1u);
#if RCP_FRESH_SKY || RCP_FRESH_SKY_PROBE
            if(next.nativeTerminal)
            {
                RcpFreshSkyProbeCount(2u);
                // The reservoir estimates the non-sky complement in both
                // forward and inverse evaluations. Defined zero retains the
                // native seed map's unit Jacobian and original support rules.
                if(RcpFreshSkyEnabled())
                {
                    RcpFreshSkyProbeCount(3u);
                    return result;
                }
            }
#endif
#if RCP_NATIVE_REPLAY_ZERO_EXIT
            // Premature termination is a defined zero with unit Jacobian.
            // Keep final emission evaluation unchanged, including its finite
            // validation. Only skip BSDF/PDF work the old branch discards.
            if(vertex!=depth-1u && (next.nativeTerminal || RcpFiniteLightTerminates(next) || !next.valid)) return result;
#endif
            float joint=RcpPdfJoint(receiver,direction,lobe);
            float3 response=RcpEvalLobe(receiver,direction,lobe);
            if(!(joint>0)||RcpMax3(response)<=0) return result;
            nativeThroughput*=response/joint;
            if(vertex==depth-1u)
            {
                float3 emission=next.nativeEmission;
#ifdef UPT_COMPILED_DECALS
                emission+=next.decal.irisEmission;
                if (vertex!=1u || lobe!=RcpDiffuse || next.decal.screenLightGeneration==0u ||
                    !RcpScreenSpillEnabled())
                    emission+=next.decal.screenEmission;
#endif
                result.F=nativeThroughput*emission;
                return RcpFinishShift(result);
            }
            if(next.nativeTerminal || RcpFiniteLightTerminates(next) || !next.valid) return result;
            receiver=next;
        }
        return result;
    }
    RcpFootprint footprint=RcpMakeFootprint(receiver,path.seed,previous);
    uint prefixEnd=connection<=depth?connection-1:depth-1;
    float3 throughput=1;
    float reverseGeometry=0;
    bool previousAdmitted=false;

    for(uint vertex=1;vertex<prefixEnd;++vertex)
    {
        RcpReuseVertex();RcpLWVertex();
        uint lobe=RcpSelectLobe(receiver,RcpRandom(path.seed,vertex,0));
        float3 sampled=RcpSampleLobe(receiver,lobe,RcpRandom(path.seed,vertex,1),RcpRandom(path.seed,vertex,2));
        if(vertex>=2 && previousAdmitted && RcpFar(footprint,reverseGeometry,RcpPolicyPdf(receiver,sampled))) return result;
        if(!(RcpPdfJoint(receiver,sampled,lobe)>0)) return result;
        RcpCount(7u);
        RcpSurface next; float3 direction; float distance;
        if(!RcpTraceScatter(receiver,sampled,next,direction,distance)||RcpFiniteLightTerminates(next)) return result;
        float joint=RcpPdfJoint(receiver,direction,lobe);
        float3 response=RcpEvalLobe(receiver,direction,lobe);
        if(!(joint>0)||RcpMax3(response)<=0) return result;
        throughput*=response/joint;
        float policy=RcpPolicyPdf(receiver,direction);
        previousAdmitted=policy<=footprint.pdfThreshold
            && RcpFar(footprint,abs(dot(next.ns,direction))/(distance*distance),policy);
        reverseGeometry=abs(dot(receiver.ns,direction))/(distance*distance);
        receiver=next;
    }

    if(connection<=depth)
    {
        float3 direction=path.rcPos-receiver.pos;
        float distance=length(direction);
        if(distance<=1.e-8f) return result;
        direction/=distance;
        float policy=RcpPolicyPdf(receiver,direction);
        if(prefixEnd>=2 && previousAdmitted && RcpFar(footprint,reverseGeometry,policy)) return result;
        float3 endpointNormal=RcpUnpackOct(path.rcNormalOct);
        float invSquare=1.0f/(distance*distance);
        if(!(connection==depth && technique==RcpTechniqueNee))
        {
            if(connection==depth && !RcpFar(footprint,abs(dot(endpointNormal,direction))*invSquare,policy)) return result;
            if(connection<depth && policy>footprint.pdfThreshold) return result;
        }
        float cosine=dot(endpointNormal,-direction);
        if(dot(direction,receiver.ng)<=0 || cosine<=0) return result;
        uint lobe=RcpPredecessorLobe(path);
        float joint=1;
        float3 response;
        if(lobe==RcpNee) response=RcpEvalAll(receiver,direction);
        else
        {
            response=RcpEvalLobe(receiver,direction,lobe);
            joint=RcpPdfJoint(receiver,direction,lobe);
            if(!(joint>0)) return result;
        }
        if(RcpMax3(response)<=0) return result;
        if(connection<depth)
        {
            float3 anchorShadingNormal=RcpUnpackOct(cachedSky?path.rcLightId:path.ref.ids.w);
            float outgoingPolicy=cachedSky?path.rcLightPdf:path.ref.bary.z;
            if(!RcpFar(footprint,abs(dot(anchorShadingNormal,direction))*invSquare,policy)
                ||!RcpFar(footprint,abs(dot(receiver.ns,direction))*invSquare,outgoingPolicy)) return result;
        }
        if(cachedSky)RcpSkyPerfWork(3u);
        bool visible=RcpVisible(receiver.pos,receiver.ng,path.rcPos,endpointNormal,false,
            !cachedSky && connection==depth);
        float geometry=cosine*invSquare;
        if(connection<depth)
        {
            result.newJacobianBase=geometry;
            result.J=geometry/path.rcJacobianBase;
            result.F=throughput*response*path.rcRadiance;
#if RCP_CACHED_SKY
            if(cachedSky) result.F*=RcpCachedSkyResponse(path,direction);
#endif
        }
        else
        {
            RcpLight light=RcpGetLight(path.rcLightId,receiver.pos,path.rcPos);
            float3 emission=light.enabled>0?light.Le:float3(0);
            float areaPdf=RcpLightPdfArea(receiver,path.rcLightId,path.rcPos);
            // A shifted NEE endpoint outside the new aperture has no density.
            // Reject before dividing. A BSDF hit can still have no NEE support.
            if(technique==RcpTechniqueNee && (!(areaPdf>0) || !isfinite(areaPdf))) return result;
            float neePdf=areaPdf/geometry;
            float marginal=RcpPdfMarginal(receiver,direction);
            if(technique==RcpTechniqueNee)
            {
                float mis=RcpAnalytic(path.rcLightId)?1.0f:neePdf/(neePdf+marginal);
                result.newJacobianBase=areaPdf;
                result.J=areaPdf/path.rcJacobianBase;
                result.F=throughput*response*emission*(geometry/areaPdf*mis);
            }
            else
            {
                result.newJacobianBase=joint*geometry;
                result.J=result.newJacobianBase/path.rcJacobianBase;
                result.F=throughput*response*emission*(marginal/(marginal+neePdf)/joint);
            }
        }
        if(cachedSky)RcpReuseTerminal(0u);
        else if(any(result.F>0))RcpReuseTerminal(3u);
        if(!visible) result.F=0;
        if(cachedSky && result.J>0 && RcpFinite(result.F) && RcpMax3(result.F)>0)
            { RcpCachedSkyProbeCount(2u);RcpSkyPerfPositive(); }
        return RcpFinishShift(result);
    }

    RcpReuseVertex();RcpLWVertex();
    uint finalVertex=depth-1;
    if(technique==RcpTechniqueNee)
    {
        RcpLightSample light=RcpSampleLight(receiver,path.seed,finalVertex);
        if(!light.valid) return result;
        float3 segment=light.pos-receiver.pos;
        float distance=length(segment);
        float3 direction=segment/distance;
        if(prefixEnd>=2 && previousAdmitted && RcpFar(footprint,reverseGeometry,RcpPolicyPdf(receiver,direction))) return result;
        if(!light.delta) return result;
        light.n=RcpUnpackOct(RcpPackOct(light.n));
        result.J=1; result.newJacobianBase=1; result.defined=true;
        float cosine=dot(light.n,-direction);
        float3 response=RcpEvalAll(receiver,direction);
        if(cosine<=0 || RcpMax3(response)<=0 || RcpMax3(light.Le)<=0) return result;
        RcpReuseTerminal(3u);
        if(!RcpVisible(receiver.pos,receiver.ng,light.pos,light.n,true)) return result;
        float geometry=cosine/(distance*distance),neePdf=light.pdfArea/geometry;
        float marginal=RcpPdfMarginal(receiver,direction);
        result.F=throughput*response*light.Le*(geometry/light.pdfArea
            *(RcpAnalytic(light.id)?1.0f:neePdf/(neePdf+marginal)));
        return RcpFinishShift(result);
    }

    uint lobe=RcpSelectLobe(receiver,RcpRandom(path.seed,finalVertex,0));
    float3 sampled=RcpSampleLobe(receiver,lobe,RcpRandom(path.seed,finalVertex,1),RcpRandom(path.seed,finalVertex,2));
    if(prefixEnd>=2 && previousAdmitted && RcpFar(footprint,reverseGeometry,RcpPolicyPdf(receiver,sampled))) return result;
    if(!(RcpPdfJoint(receiver,sampled,lobe)>0)) return result;
    RcpSurface next; float3 direction; float distance;
    if(!RcpTraceScatter(receiver,sampled,next,direction,distance)) return result;
    float joint=RcpPdfJoint(receiver,direction,lobe);
    float3 response=RcpEvalLobe(receiver,direction,lobe);
    if(!(joint>0)||RcpMax3(response)<=0 || next.prim==~0u) return result;
    RcpLight light=RcpGetLight(next.prim,receiver.pos,next.pos);
    float cosine=dot(RcpUnpackOct(RcpPackOct(light.n)),-direction);
    if(RcpFar(footprint,abs(cosine)/(distance*distance),RcpPolicyPdf(receiver,direction))) return result;
    result.J=1; result.newJacobianBase=1; result.defined=true;
    if(cosine<=0 || light.enabled<=0) return result;
    if(any(light.Le>0))RcpReuseTerminal(3u);
    float geometry=cosine/(distance*distance);
    float neePdf=RcpLightPdfArea(receiver,next.prim,next.pos)/geometry;
    float marginal=RcpPdfMarginal(receiver,direction);
    result.F=throughput*(response/joint)*light.Le*(marginal/(marginal+neePdf));
    return RcpFinishShift(result);
}

#if RCP_REUSE_WORK_PROBE || RCP_LIGHT_WORK_PROBE
#undef RcpShiftPath
public RcpShift RcpShiftPath(RcpReservoir path,RcpSurface receiver,bool previous)
{
#if RCP_REUSE_WORK_PROBE
    RcpReuseMapBegin(path);
#endif
#if RCP_LIGHT_WORK_PROBE
    RcpLWMapBegin(path);
#endif
    RcpShift result=RcpShiftPathUncounted(path,receiver,previous);
#if RCP_REUSE_WORK_PROBE
    RcpReuseMapEnd(result);
#endif
#if RCP_LIGHT_WORK_PROBE
    RcpLWMapEnd(result);
#endif
    return result;
}
#endif

#if RCP_CACHED_SKY_PROBE
// An actual forward/inverse cycle over the production cached shift. The
// source target is scalar pHat because previous F is not a stored reservoir field.
public float4 RcpCachedSkyCycleProbe(RcpReservoir path,RcpShift forward,
    RcpSurface source,bool previous)
{
    if(!RcpCachedSkyPath(path) || !forward.defined || RcpMax3(forward.F)<=0) return 0;
    RcpReservoir mapped=RcpUnpack(RcpPack(path));
    mapped.rcJacobianBase=forward.newJacobianBase;
    RcpShift back=RcpShiftPath(mapped,source,previous);
    return float4(abs(forward.J*back.J-1.0f),
        abs(RcpLuminance(back.F)-path.pHat)/max(1.e-7f,path.pHat),
        !back.defined || !RcpFinite(back.F)?1.0f:0.0f,1.0f);
}
#endif
