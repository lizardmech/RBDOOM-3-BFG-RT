import replica_types;
#ifndef RCP_REDUCED_BUFFERS
#define RCP_REDUCED_BUFFERS 0
#endif
public [[vk::binding(100,0)]] RWStructuredBuffer<RcpPackedRecord> gRcpFresh;
public [[vk::binding(101,0)]] StructuredBuffer<RcpPackedRecord> gRcpHistory;
#if !RCP_REDUCED_BUFFERS
public [[vk::binding(102,0)]] RWStructuredBuffer<RcpPackedRecord> gRcpResult;
#endif
public [[vk::binding(103,0)]] RWStructuredBuffer<float4> gRcpCanonical;
public [[vk::binding(104,0)]] RWStructuredBuffer<uint> gRcpDuplication;
public [[vk::binding(105,0)]] RWStructuredBuffer<uint> gRcpForward;
