// Private approximate Temporal filter. No inverse map or visibility in RIS
// importance. Strict LT2 is a separate runtime branch and keeps its equations.
#if RCP_BASIC_TEMPORAL
RcpShift RcpBasicLightMap(RcpReservoir path,RcpSurface receiver)
{
    RcpShift result=(RcpShift)0;
    if(!receiver.valid)return result;
    float3 segment=path.rcPos-receiver.pos;
    float distance=length(segment);
    if(!(distance>1.e-8f) || !isfinite(distance))return result;
    float3 direction=segment/distance;
    float cosine=dot(RcpUnpackOct(path.rcNormalOct),-direction);
    if(dot(receiver.ng,direction)<=0 || cosine<=0)return result;
    float3 response=RcpEvalLobe(receiver,direction,RcpDiffuse);
    if(!(RcpPdfJoint(receiver,direction,RcpDiffuse)>0) || RcpMax3(response)<=0)return result;
    result.newJacobianBase=cosine/(distance*distance);
    result.J=result.newJacobianBase/path.rcJacobianBase;
    result.F=response*path.rcRadiance;
    result.defined=result.J>0 && isfinite(result.J) && RcpFinite(result.F) && all(result.F>=0);
    return result;
}

RcpReservoir RcpBasicBlend(RcpReservoir fresh,RcpReservoir history,RcpShift mapped,
    float random,out bool selectedHistory)
{
    selectedHistory=false;
    // Caller admitted an actual fresh observation, including certified zero. History
    // has at most three effective observations; lifetime is separately <=4.
    // a=Y(Uf)*Wf, b=m*Y(Uh)*Wh*J. Choose with a:b, W=(a+b)/((1+m)*Y(Uchosen)).
    // Conditional E[output]=(Vf*Uf*Wf+m*Vh*Uh*Wh*J)/(1+m).
    // This is a bounded correlated-history filter, not the strict pair MIS.
    float m=min(history.c,3.0f);
    float target=RcpLuminance(mapped.F);
    float a=fresh.pHat*fresh.W;
    float b=m*target*history.W*mapped.J;
    float sum=a+b;
    if(!mapped.defined || !(m>0) || !isfinite(m) || !(target>=0) || !isfinite(target)
        || !(a>=0) || !isfinite(a) || !(b>=0) || !isfinite(b) || !(sum>=0) || !isfinite(sum))return fresh;
    if(sum==0) {
        if(RcpBasicZeroValid(fresh) && RcpBasicZeroValid(history))
            return RcpBasicMakeZero(fresh.seed,1.0f+m,history.age);
        return fresh;
    }
    RcpReservoir selected=fresh;
    bool chooseHistory=b>0 && random*sum<b;
    if(chooseHistory) {
        selected=history;selected.F=mapped.F;selected.pHat=target;
        selected.rcJacobianBase=mapped.newJacobianBase;
    }
    if(!(selected.pHat>0))return fresh;
    selected.W=(sum/(1.0f+m))/selected.pHat;
    if(!(selected.W>0) || !isfinite(selected.W))return fresh;
    selected.c=1.0f+m;
    // Age the aggregate lineage even when fresh wins: its new weight includes
    // history mass. Force a fresh reset after four accepted blend generations.
    selected.age=history.age;
    selectedHistory=chooseHistory;
    return selected;
}

void RcpBasicTemporalRayGen(uint2 pixel,uint2 size,uint index)
{
    Upt04PrimarySurfaceRecord native=RcpNativePrimary(pixel,false);
    RcpReservoir fresh=RcpUnpack(gRcpFresh[index]);fresh.F=gRcpCanonical[index].xyz;
    bool freshZero=RcpBasicZeroValid(fresh);
    if(!freshZero && (!(fresh.pHat>0) || !(fresh.W>0) || !isfinite(fresh.pHat) || !isfinite(fresh.W)
        || !RcpFinite(fresh.F) || any(fresh.F<0))) fresh=(RcpReservoir)0;
    RcpReservoir selected=fresh;
    bool selectedHistory=false;
    RcpSurface receiver=(RcpSurface)0;
    // Positive unsupported/specular fresh winners stay entirely fresh. A zero
    // fresh observation may be filled; an absent/invalid zero may not.
    bool supportedFresh=freshZero || (fresh.pHat>0 && RcpLightCachePath(fresh));
    if(supportedFresh && gRcpSettings.history!=0 && Upt04PrimarySurfaceRecordValid(native)
        && !Upt04PrimarySurfaceRequiresObjectMotion(native)) {
        int2 donorPixel;float expectedDepth;
        if(RcpHistoryProjection(native,donorPixel,expectedDepth) && RcpInside(donorPixel)) {
            Upt04PrimarySurfaceRecord donorNative=RcpNativePrimary(uint2(donorPixel),true);
            if(RcpNativeEligible(native,donorNative,expectedDepth)) {
                uint donorIndex=uint(donorPixel.y)*size.x+uint(donorPixel.x);
                RcpReservoir history=RcpUnpack(gRcpHistory[donorIndex]);
                bool historyZero=RcpBasicZeroValid(history);
                bool historyPositive=RcpLightCachePath(history) && history.W>0 && isfinite(history.W)
                    && history.pHat>0 && isfinite(history.pHat) && RcpLightCacheValid(history);
                if((historyZero || historyPositive) && history.c>0 && isfinite(history.c)
                    && history.age<4u) {
                    receiver=RcpSurfaceFromPrimary(native,index);
                    RcpShift mapped=(RcpShift)0;
                    if(historyZero) {mapped.defined=receiver.valid;mapped.J=1.0f;}
                    else mapped=RcpBasicLightMap(history,receiver);
                    ++history.age;
                    selected=RcpBasicBlend(fresh,history,mapped,
                        RcpRandom(RcpHash(gRcpSettings.frame),index,7),selectedHistory);
                }
            }
        }
    }
    // Current Initial certified every fresh lightweight root; other positive
    // fresh paths retain their original visible F. Only selected history needs
    // a current root query. Visibility NEVER edits stored F/pHat/W/confidence.
    bool visible=true;
    if(selectedHistory)visible=RcpVisible(receiver.pos,receiver.ng,selected.rcPos,
        RcpUnpackOct(selected.rcNormalOct));
    gRcpFresh[index]=RcpPack(selected);
    gRcpCanonical[index]=float4(selected.F,abs(gRcpCanonical[index].w));
    float3 output=visible?selected.F*selected.W:float3(0);
#if RCP_BASIC_SPATIAL
    if((gRcpSettings.options&0x02000000u)!=0u) {
        // Best-light publication already consumed Direct's encoded alpha.
        // Leave its RGB intact for exactly one final composition in Spatial;
        // pass the same-frame center visibility certificate in spare alpha.
        gRcpOutput[pixel].w=visible?1.0f:0.0f;
        return;
    }
#endif
    RcpPresent(pixel,RcpFinite(output)?max(output,float3(0)):float3(0),native);
}
#endif
