// Private untimed counters. Header word gates capture; 256 shards avoid one
// global hot counter. No RNG, material query, ray or estimator writes here.
#if RCP_LIGHT_WORK_PROBE
public [[vk::binding(140,0)]] RWStructuredBuffer<uint> gRcpLightWork;
static bool rcpLwActive=false,rcpLwLight=false,rcpLwSky=false;
static uint rcpLwStream=0,rcpLwShard=0;
public void RcpLWBegin(uint stream,uint pixel) {
    rcpLwActive=gRcpLightWork[0]!=0u;rcpLwStream=stream;rcpLwShard=pixel&255u;rcpLwLight=false;
}
public void RcpLWStream(uint stream) {rcpLwStream=stream;}
public void RcpLWCount(uint item) {
    if(rcpLwActive)InterlockedAdd(gRcpLightWork[1u+rcpLwShard*128u+rcpLwStream*32u+item],1u);
}
public void RcpLWScatter() {if(rcpLwStream==0u)RcpLWCount(24u);else if(rcpLwStream>=2u)RcpLWCount(12u);}
public void RcpLWVisibility() {if(rcpLwStream==0u)RcpLWCount(25u);else if(rcpLwStream>=2u) {RcpLWCount(13u);if(rcpLwLight)RcpLWCount(14u);else if(rcpLwSky)RcpLWCount(15u);}}
public void RcpLWSuffix() {RcpLWCount(rcpLwStream==0u?29u:rcpLwStream==1u?18u:16u);}
public void RcpLWDecode(uint kind) {if(rcpLwStream==0u)RcpLWCount(26u+kind);else if(rcpLwStream>=2u)RcpLWCount(kind==0u?18u:kind==1u?17u:19u);}
public void RcpLWVertex() {if(rcpLwStream>=2u)RcpLWCount(21u);}
public void RcpLWMapBegin(RcpReservoir path) {
    rcpLwLight=RcpLightCachePath(path);rcpLwSky=RcpCachedSkyPath(path);RcpLWCount(0u);
    RcpLWCount(rcpLwLight?1u:rcpLwSky?2u:RcpNativeEmissionPath(path)?3u:4u);
}
public void RcpLWMapEnd(RcpShift result) {
    bool finite=isfinite(result.J)&&all(isfinite(result.F))&&all(result.F>=0)&&result.J>=0;
    bool positive=result.defined&&finite&&result.J>0&&any(result.F>0);
    RcpLWCount(!finite?8u:!result.defined?7u:positive?5u:6u);
    if(rcpLwLight)RcpLWCount(positive?9u:result.defined&&finite?10u:11u);
}
#else
public void RcpLWBegin(uint stream,uint pixel) {}
public void RcpLWStream(uint stream) {}
public void RcpLWCount(uint item) {}
public void RcpLWScatter() {}
public void RcpLWVisibility() {}
public void RcpLWSuffix() {}
public void RcpLWDecode(uint kind) {}
public void RcpLWVertex() {}
#endif
