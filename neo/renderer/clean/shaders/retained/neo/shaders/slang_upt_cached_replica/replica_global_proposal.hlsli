// Uses slot63's private global CDF view only while option bit11 is enabled.
// All secondary identity queries share this PDF, including shifted MIS queries.
#ifndef RCP_GLOBAL_CONTINUATION
#define RCP_GLOBAL_CONTINUATION 0
#endif
public bool RcpGlobalContinuation()
{
#if RCP_GLOBAL_CONTINUATION
    return (gRcpSettings.options&2048u)!=0u;
#else
    return false;
#endif
}
#if RCP_GLOBAL_CONTINUATION
public float RcpGlobalTotal(uint count)
{
    uint2 header=gRcpNeeCandidates[0];
    float total=asfloat(header.y);
    return header.x==count && isfinite(total) && total>0?total:0;
}
public float RcpGlobalIdentityPdf(uint count,uint id)
{
    if(count==0u || id>=count)return 0;
    float total=RcpGlobalTotal(count);
    if(!(total>0))return 1.0f/float(count);
    float upper=asfloat(gRcpNeeCandidates[id+1u].x);
    float lower=id>0u?asfloat(gRcpNeeCandidates[id].x):0;
    return 0.2f/float(count)+0.8f*max(upper-lower,0.0f)/total;
}
public uint RcpGlobalSelect(uint count,uint seed,uint vertex)
{
    float u=RcpRandom(seed,vertex,11u);
    float total=RcpGlobalTotal(count);
    if(!(total>0) || RcpRandom(seed,vertex,3u)<0.2f)
        return min(uint(u*float(count)),count-1u);
    // Prevent rounded u*total from reaching the excluded upper endpoint.
    float target=min(u*total,asfloat(asuint(total)-1u));
    uint low=0u,high=count;
    while(low<high) {
        uint mid=low+(high-low)/2u;
        if(target<asfloat(gRcpNeeCandidates[mid+1u].x))high=mid;
        else low=mid+1u;
    }
    return min(low,count-1u);
}
#endif
