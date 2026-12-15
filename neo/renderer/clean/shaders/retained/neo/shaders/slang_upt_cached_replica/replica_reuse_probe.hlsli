// Private untimed production80 counter transport. No resources or estimator state.
#ifndef RCP_REUSE_WORK_PROBE
#define RCP_REUSE_WORK_PROBE 0
#endif
#if RCP_REUSE_WORK_PROBE
static bool rcpReuseEnabled, rcpReuseMapping;
static uint rcpReuseStream, rcpReuseTerminal;
static float4 rcpReuseValues;
public uint RcpReusePhaseCount() { return 1u+4u*(2u+gRcpSettings.spatialSamples); }
public uint RcpReusePhase() { return gRcpSettings.frame%RcpReusePhaseCount(); }
public void RcpReuseBegin(bool enabled,uint stream) {
    rcpReuseEnabled=enabled;rcpReuseMapping=false;rcpReuseStream=stream;
    rcpReuseTerminal=4u;rcpReuseValues=0;
}
public void RcpReuseInput(uint column) {
    if(rcpReuseEnabled && RcpReusePhase()==0u)rcpReuseValues[column]+=1;
}
public void RcpReuseCount(uint item) {
    if(rcpReuseEnabled && RcpReusePhase()==1u+4u*rcpReuseStream+item/4u)
        rcpReuseValues[item%4u]+=1;
}
public void RcpReuseSetStream(uint stream) { rcpReuseStream=stream; }
public void RcpReuseMapBegin(RcpReservoir path) {
    rcpReuseMapping=true;rcpReuseTerminal=4u;
    RcpReuseCount(0u);
    RcpReuseCount(RcpCachedSkyPath(path)?5u:RcpNativeEmissionPath(path)?6u:7u);
}
public void RcpReuseVertex() { if(rcpReuseMapping)RcpReuseCount(2u); }
public void RcpReuseScatter() {
    if(rcpReuseMapping) { RcpReuseCount(3u);rcpReuseTerminal=4u; }
}
public void RcpReuseVisibility() { if(rcpReuseMapping)RcpReuseCount(4u); }
public void RcpReuseTerminal(uint category) { if(rcpReuseMapping)rcpReuseTerminal=category; }
public void RcpReuseMapEnd(RcpShift result) {
    if(rcpReuseEnabled) {
        RcpReuseCount(8u+rcpReuseTerminal);
        bool finite=isfinite(result.J)&&all(isfinite(result.F));
        bool positive=result.defined&&finite&&result.J>0&&all(result.F>=0)&&any(result.F>0);
        if(positive)RcpReuseCount(1u);
        else RcpReuseCount(!result.defined?14u:!finite||result.J<0||any(result.F<0)?15u:13u);
    }
    rcpReuseMapping=false;
}
public float4 RcpReuseValues() { return rcpReuseValues; }
public bool RcpReuseLayerSelected(uint layer) {
    uint phase=RcpReusePhase();return phase>=9u && (phase-9u)/4u==layer;
}
#else
public void RcpReuseBegin(bool enabled,uint stream) {}
public void RcpReuseInput(uint column) {}
public void RcpReuseSetStream(uint stream) {}
public void RcpReuseVertex() {}
public void RcpReuseScatter() {}
public void RcpReuseVisibility() {}
public void RcpReuseTerminal(uint category) {}
#endif
