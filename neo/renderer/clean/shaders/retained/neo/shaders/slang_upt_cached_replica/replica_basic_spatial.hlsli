// Output-only one-neighbor filter for BT1's unoccluded target convention.
// Never writes Temporal history/canonical RGB or changes Initial certification.
float3 RcpBasicSpatialEstimate(uint2 pixel,uint index,Upt04PrimarySurfaceRecord native,
    RcpReservoir center,bool centerVisible,float3 fallback)
{
    uint2 size=RcpDimensions();
    if(!Upt04PrimarySurfaceRecordValid(native) || Upt04PrimarySurfaceRequiresObjectMotion(native))return fallback;
    bool positive=center.pHat>0 && center.W>0;
    // Unsupported positive paths keep the exact already-presented fresh output.
    if(positive && (!RcpLightCachePath(center) || !RcpLightCacheValid(center)))return fallback;
    if(!isfinite(center.pHat) || !isfinite(center.W) || !RcpFinite(center.F)
        || center.pHat<0 || center.W<0 || any(center.F<0))return fallback;
    // A black invalid/unsupported center is not a fresh zero observation.
    if(!positive && !RcpBasicZeroValid(center))return fallback;

    int2 neighborPixel=RcpPairedNeighbor(int2(pixel),0u);
    if(!RcpInside(neighborPixel) || all(neighborPixel==int2(pixel)))return fallback;
    Upt04PrimarySurfaceRecord neighborNative=RcpNativePrimary(uint2(neighborPixel),false);
    if(Upt04PrimarySurfaceRequiresObjectMotion(neighborNative)
        || !RcpSpatialPairEligible(native,neighborNative))return fallback;
    uint neighborIndex=uint(neighborPixel.y)*size.x+uint(neighborPixel.x);
    RcpReservoir neighbor=RcpUnpack(gRcpHistory[neighborIndex]);
    // Symmetric valid-zero admission: (L,0) becomes (L/2,L/2), not (L,L/2).
    // No anchor, mapping or visibility query is needed for its zero numerator.
    if(RcpBasicZeroValid(neighbor))return 0.5f*fallback;
    if(!RcpLightCachePath(neighbor) || !RcpLightCacheValid(neighbor)
        || !(neighbor.c>0) || !isfinite(neighbor.c)
        || !(neighbor.pHat>0) || !isfinite(neighbor.pHat)
        || !(neighbor.W>0) || !isfinite(neighbor.W))return fallback;
    RcpSurface receiver=RcpSurfaceFromPrimary(native,index);
    RcpShift mapped=RcpBasicLightMap(neighbor,receiver);
    float target=RcpLuminance(mapped.F);
    if(!mapped.defined || !(target>0) || !isfinite(target))return fallback;

    // Each admitted estimate has mass one; Temporal confidence is not counted
    // again. Conditional E[RGB]=(Vc*Fc*Wc + Vn*Fn*Wn*J)/2.
    // Correlated, selectively admitted estimates: approximate spatial filtering,
    // not strict pair MIS and not an unbiased original rendering estimator.
    float a=center.pHat*center.W;
    float b=target*neighbor.W*mapped.J;
    float sum=a+b;
    if(!(a>=0) || !isfinite(a) || !(b>0) || !isfinite(b)
        || !(sum>0) || !isfinite(sum))return fallback;
    bool weightedRgb=(gRcpSettings.options&0x04000000u)!=0u;
    RcpReservoir selected=center;
    // RGB mode needs the neighbor's visibility whenever it has positive mass.
    // Stochastic mode retains exactly its existing selection and query rule.
    bool selectedNeighbor=weightedRgb || RcpRandom(RcpHash(gRcpSettings.frame)^0x65a4b39du,index,11u)*sum<b;
    if(selectedNeighbor) {
        selected=neighbor;selected.F=mapped.F;selected.pHat=target;
    }
    if(!(selected.pHat>0))return fallback;
    float weight=weightedRgb?(0.5f*neighbor.W)*mapped.J:(0.5f*sum)/selected.pHat;
    if(!(weight>0) || !isfinite(weight))return fallback;
    // CENTER uses Temporal's exact same-frame root certificate, including a
    // failed certificate. RGB mode forces the positive neighbor contribution;
    // it still uses at most one new query and never re-queries the center.
    bool visible=centerVisible;
    if(selectedNeighbor)visible=RcpVisible(receiver.pos,receiver.ng,selected.rcPos,
        RcpUnpackOct(selected.rcNormalOct));
    float3 rgb=visible?selected.F*weight:float3(0);
    // Conditional expectation of the finite admitted stochastic estimator:
    // (Vc*Fc*Wc + Vn*Fn*Wn*J)/2. Temporal already certified the center, and
    // fallback contains precisely that visible center contribution.
    if(weightedRgb)rgb+=0.5f*fallback;
    return RcpFinite(rgb)?max(rgb,float3(0)):float3(0);
}

void RcpBasicSpatialCompute(uint2 pixel)
{
    uint2 size=RcpDimensions();
    if(any(pixel>=size))return;
    uint index=pixel.y*size.x+pixel.x;
    Upt04PrimarySurfaceRecord native=RcpNativePrimary(pixel,false);
    RcpReservoir center=RcpUnpack(gRcpHistory[index]);
    center.F=gRcpCanonical[index].xyz;
    bool centerVisible=gRcpOutput[pixel].w>0.5f;
    float3 fallback=centerVisible?center.F*center.W:float3(0);
    fallback=RcpFinite(fallback)?max(fallback,float3(0)):float3(0);
    float3 rgb=RcpBasicSpatialEstimate(pixel,index,native,center,centerVisible,fallback);
    // Output RGB still contains Direct. Add indirect and primary emission once,
    // including every unsupported/moving/invalid-neighbor fallback.
    RcpPresent(pixel,rgb,native);
}
