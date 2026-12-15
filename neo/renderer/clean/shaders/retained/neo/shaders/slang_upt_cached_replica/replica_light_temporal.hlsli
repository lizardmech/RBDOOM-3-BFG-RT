// Destination-owned optional first-anchor lighting approximation. Retained RGB
// comes from an actual Initial path, including off-screen sources. It is not a
// visibility certificate for the downstream suffix.
#if RCP_LIGHT_TEMPORAL
public bool RcpLightCacheValid(RcpReservoir path)
{
#if RCP_LIGHT_WORK_PROBE
    if(!RcpLightTemporalEnabled() || !RcpCachedSkyEnabled()) {RcpLWCount(22u);return false;}
    if(RcpDepth(path)!=3u || RcpConnection(path)!=2u || !RcpPathWithinContinuationLimit(path)) {RcpLWCount(23u);return false;}
    if(path.age>4u) {RcpLWCount(24u);return false;}
    if(path.rcPrim!=RcpCachedSkyEpoch()) {RcpLWCount(25u);return false;}
    if(!RcpAnchorValid(path.ref)) {RcpLWCount(26u);return false;}
    if(!(path.rcJacobianBase>0) || !isfinite(path.rcJacobianBase)) {RcpLWCount(27u);return false;}
    if(!RcpFinite(path.rcRadiance) || !all(path.rcRadiance>=0)) {RcpLWCount(28u);return false;}
    return true;
#else
    return RcpLightTemporalEnabled() && RcpCachedSkyEnabled()
        && RcpDepth(path)==3u && RcpConnection(path)==2u
        && RcpPathWithinContinuationLimit(path) && path.age<=4u
        && path.rcPrim==RcpCachedSkyEpoch() && RcpAnchorValid(path.ref)
        && path.rcJacobianBase>0 && isfinite(path.rcJacobianBase)
        && RcpFinite(path.rcRadiance) && all(path.rcRadiance>=0);
#endif
}
RcpReservoir RcpRetainLightCandidate(RcpReservoir candidate,RcpReservoir firstAnchor,
    float3 firstResponse,bool eligible
#if RCP_LIGHT_INITIAL_DEFERRED
    ,RcpSurface root,bool rootKnown,bool rootVisible
#endif
    )
{
#if RCP_LIGHT_WORK_PROBE
    RcpLWCount(3u);
    if(candidate.pHat>0)RcpLWCount(22u);
    if(!RcpLightTemporalEnabled()) {RcpLWCount(4u);return candidate;}
    if(!eligible) {RcpLWCount(5u);return candidate;}
    if(RcpDepth(candidate)!=3u) {RcpLWCount(6u);return candidate;}
    if(!(candidate.pHat>0) || !isfinite(candidate.pHat)) {RcpLWCount(7u);return candidate;}
    if(!RcpFinite(candidate.F) || any(candidate.F<0)) {RcpLWCount(8u);return candidate;}
    if(any((candidate.F>0)&(firstResponse<=1.e-20f))) {RcpLWCount(9u);return candidate;}
#else
    if(!RcpLightTemporalEnabled() || !eligible || RcpDepth(candidate)!=3u
        || !(candidate.pHat>0) || !isfinite(candidate.pHat) || !RcpFinite(candidate.F)
        || any(candidate.F<0) || any((candidate.F>0)&(firstResponse<=1.e-20f)))return candidate;
#endif
    float3 retained=candidate.F/max(firstResponse,float3(1.e-20f));
#if RCP_LIGHT_WORK_PROBE
    if(!RcpFinite(retained)) {RcpLWCount(10u);return candidate;}
#else
    if(!RcpFinite(retained))return candidate;
#endif
#if RCP_LIGHT_INITIAL_DEFERRED
    // Only the final winner reaches this point. A known certificate was keyed
    // to this invocation's immutable root/first anchor, including decoded ng.
    // False is a certificate too: never retry or promote its failed candidate.
    if(!rootKnown)rootVisible=RcpVisible(root.pos,root.ng,firstAnchor.rcPos,
        RcpUnpackOct(firstAnchor.rcNormalOct));
    RcpLWCount(rootKnown?(rootVisible?11u:12u):(rootVisible?13u:14u));
    if(!rootVisible)return candidate;
#endif
    // Preserve the sampled fresh F, pHat, RIS weight and random selection.
    // Only its retained representation changes. Reconnection retains the full
    // source suffix response; this is explicitly biased for changing direction,
    // moving suffix occluders and changing finite illumination.
    candidate.header=RcpHeader(3u,2u,RcpTechniqueBsdf,RcpDiffuse,3u,false);
    candidate.rcPos=firstAnchor.rcPos;candidate.rcNormalOct=firstAnchor.rcNormalOct;
    candidate.ref=firstAnchor.ref;candidate.rcJacobianBase=firstAnchor.rcJacobianBase;
    candidate.rcPrim=RcpCachedSkyEpoch();candidate.rcWiPacked=0u;
    candidate.rcRadiance=retained;
    RcpLWCount(15u);
    return candidate;
}
public RcpShift RcpShiftLightCache(RcpReservoir path,RcpSurface receiver)
{
    RcpShift result=(RcpShift)0;
#if RCP_LIGHT_WORK_PROBE
    if(!receiver.valid) {RcpLWCount(31u);return result;}
    if(!RcpLightCacheValid(path))return result;
#else
    if(!receiver.valid || !RcpLightCacheValid(path))return result;
#endif
    float3 segment=path.rcPos-receiver.pos;
    float distance=length(segment);
    if(!(distance>1.e-8f) || !isfinite(distance)) {RcpLWCount(29u);return result;}
    float3 direction=segment/distance;
    float3 normal=RcpUnpackOct(path.rcNormalOct);
    float cosine=dot(normal,-direction);
    if(dot(receiver.ng,direction)<=0 || cosine<=0) {RcpLWCount(29u);return result;}
    float3 response=RcpEvalLobe(receiver,direction,RcpDiffuse);
    if(!(RcpPdfJoint(receiver,direction,RcpDiffuse)>0) || RcpMax3(response)<=0) {RcpLWCount(29u);return result;}
    float geometry=cosine/(distance*distance);
    result.J=geometry/path.rcJacobianBase;result.newJacobianBase=geometry;
    result.defined=result.J>0 && isfinite(result.J);
    if(!result.defined) {RcpLWCount(29u);result.J=0;return result;}
    // Always query current receiver-to-anchor occlusion. Suffix replay is the
    // explicit approximation; zero visibility keeps a defined zero integrand.
    bool visible=RcpVisible(receiver.pos,receiver.ng,path.rcPos,normal);
    if(!visible)RcpLWCount(30u);
    if(visible)result.F=response*path.rcRadiance;
    if(!RcpFinite(result.F)) {result=(RcpShift)0;}
    return result;
}
#endif
