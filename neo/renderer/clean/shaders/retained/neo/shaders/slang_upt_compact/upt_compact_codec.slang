// Original dedicated UPT codec. Does not alter the accepted route.
public uint UptCompactNearest(float magnitude,uint scale) {
    uint bits=asuint(magnitude),exponent=(bits>>23)&255u;
    if(exponent<118u)return 0u;
    uint product=((bits&0x7fffffu)|0x800000u)*scale;
    uint shift=150u-exponent;
    if(shift==32u)return product>=0x80000000u?1u:0u;
    return (product>>shift)+((product&((1u<<shift)-1u))>=(1u<<(shift-1u))?1u:0u);
}
public bool UptCompactSnorm(float value,out uint byte) {
    byte=0u;
    if(!isfinite(value)||value< -1.0f||value>1.0f)return false;
    int magnitude=int(UptCompactNearest(abs(value),127u));
    byte=uint(value<0.0f?-magnitude:magnitude)&255u;return true;
}
public bool UptCompactPackDirection(float3 value,out uint word) {
    word=0u;uint x,y,z;
    if(!UptCompactSnorm(value.x,x)||!UptCompactSnorm(value.y,y)||!UptCompactSnorm(value.z,z))return false;
    word=x|(y<<8)|(z<<16);return true;
}
public bool UptCompactPackTangent(float4 value,out uint word) {
    word=0u;
    if(value.w!= -1.0f&&value.w!=0.0f&&value.w!=1.0f)return false;
    uint w;if(!UptCompactPackDirection(value.xyz,word)||!UptCompactSnorm(value.w,w)){word=0u;return false;}
    word|=w<<24;return true;
}
public float UptCompactDecodeSnorm(uint word,uint component) {
    uint byte=(word>>(component*8u))&255u;
    int signedByte=byte>=128u?int(byte)-256:int(byte);
    return float(signedByte)*(1.0f/127.0f);
}
public float3 UptCompactDecodeDirection(uint word) {
    return float3(UptCompactDecodeSnorm(word,0),UptCompactDecodeSnorm(word,1),UptCompactDecodeSnorm(word,2));
}
public bool UptCompactPackColor(float4 value,out uint word) {
    word=0u;if(!all(isfinite(value)))return false;
    float4 v=clamp(value,0.0f,1.0f);
    word=UptCompactNearest(v.x,255u)|(UptCompactNearest(v.y,255u)<<8)|
        (UptCompactNearest(v.z,255u)<<16)|(UptCompactNearest(v.w,255u)<<24);return true;
}
public float4 UptCompactDecodeColor(uint word) {
    return float4(word&255u,(word>>8)&255u,(word>>16)&255u,word>>24)/255.0f;
}
