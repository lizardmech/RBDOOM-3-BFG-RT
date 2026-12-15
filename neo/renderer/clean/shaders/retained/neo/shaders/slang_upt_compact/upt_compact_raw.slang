// Explicit byte-addressed access; no descriptor binding or implicit fallback here.
import upt_compact_codec;
public struct UptCompactStream {public uint offset,stride,count;};
public bool UptCompactAddress(UptCompactStream stream,uint index,uint requiredStride,uint bytes,out uint address) {
    address=0u;
    if(requiredStride!=4u&&requiredStride!=8u&&requiredStride!=12u)return false;
    if(stream.stride!=requiredStride||(stream.offset&3u)!=0u||stream.offset>bytes||index>=stream.count||
        index>=(bytes-stream.offset)/requiredStride)return false;
    address=stream.offset+index*requiredStride;return true;
}
public bool UptCompactLoadPosition(ByteAddressBuffer data,UptCompactStream stream,uint index,uint bytes,out float3 value) {
    value=float3(0);uint address;if(!UptCompactAddress(stream,index,12u,bytes,address))return false;
    value=asfloat(data.Load3(address));return true;
}
public bool UptCompactLoadUv(ByteAddressBuffer data,UptCompactStream stream,uint index,uint bytes,out float2 value) {
    value=float2(0);uint address;if(!UptCompactAddress(stream,index,8u,bytes,address))return false;
    value=asfloat(data.Load2(address));return true;
}
public bool UptCompactLoadDirection(ByteAddressBuffer data,UptCompactStream stream,uint index,uint bytes,out float3 value) {
    value=float3(0);uint address;if(!UptCompactAddress(stream,index,4u,bytes,address))return false;
    value=UptCompactDecodeDirection(data.Load(address));return true;
}
public bool UptCompactLoadTangent(ByteAddressBuffer data,UptCompactStream stream,uint index,uint bytes,out float4 value) {
    value=float4(0);uint address;if(!UptCompactAddress(stream,index,4u,bytes,address))return false;
    uint word=data.Load(address);value=float4(UptCompactDecodeDirection(word),UptCompactDecodeSnorm(word,3));return true;
}
public bool UptCompactLoadColor(ByteAddressBuffer data,UptCompactStream stream,uint index,uint bytes,out float4 value) {
    value=float4(0);uint address;if(!UptCompactAddress(stream,index,4u,bytes,address))return false;
    value=UptCompactDecodeColor(data.Load(address));return true;
}
