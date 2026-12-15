#ifdef RCP_EMITTER_TRACE
public [[vk::binding(122,0)]] RWStructuredBuffer<uint4> gEmitterTrace;
static uint tracePixel;static uint traceCursor;
public void RcpTraceBegin(uint pixel) {tracePixel=pixel;traceCursor=1u;if(pixel<16u){for(uint i=0;i<256u;++i)gEmitterTrace[pixel*256u+i]=uint4(0);}}
public void RcpTraceBits(uint tag,uint3 value) {if(tracePixel<16u){if(traceCursor<256u)gEmitterTrace[tracePixel*256u+traceCursor++]=uint4(tag,value);else gEmitterTrace[tracePixel*256u].y=1u;gEmitterTrace[tracePixel*256u].x=traceCursor;}}
public void RcpTraceValue(uint tag,float3 value){RcpTraceBits(tag,asuint(value));}
#else
public void RcpTraceBegin(uint pixel){}
public void RcpTraceBits(uint tag,uint3 value){}
public void RcpTraceValue(uint tag,float3 value){}
#endif
