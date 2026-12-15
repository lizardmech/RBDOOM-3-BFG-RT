// Explicit zero-observation receipt, using otherwise-unused fields of an empty
// record. Header 0x0100 (BSDF technique, depth/connection zero) is never emitted
// by an ordinary positive path. No layout change or additional allocation.
#if RCP_BASIC_TEMPORAL
public RcpReservoir RcpBasicMakeZero(uint seed,float confidence,uint age)
{
    RcpReservoir zero=(RcpReservoir)0;
    zero.seed=seed;zero.header=0x0100u;zero.rcLightId=0x425a3031u;
    zero.c=confidence;zero.age=age;
    zero.rcPrim=RcpCachedSkyEpoch();zero.rcWiPacked=RcpSkyVisibilityEpoch();
    return zero;
}
public bool RcpBasicZeroValid(RcpReservoir zero)
{
    // A zero has no reconnectable anchor. Reject it across either radiance or
    // visibility revisions rather than pretending its old visibility is live.
    return RcpBasicTemporalEnabled() && RcpLightTemporalEnabled() && RcpCachedSkyEnabled()
        && zero.header==0x0100u && zero.rcLightId==0x425a3031u
        && zero.pHat==0 && zero.W==0 && all(zero.F==0) && all(zero.rcRadiance==0)
        && zero.c>0 && zero.c<=4 && isfinite(zero.c) && zero.age<=4u
        && zero.rcPrim==RcpCachedSkyEpoch() && zero.rcWiPacked==RcpSkyVisibilityEpoch();
}
#endif
