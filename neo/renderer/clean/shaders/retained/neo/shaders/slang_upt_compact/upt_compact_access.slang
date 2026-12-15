import upt_compact_binding;
import upt_compact_raw;
import upt_compact_codec;
#ifndef UPT_COMPACT_DYNAMIC_HOT32
#define UPT_COMPACT_DYNAMIC_HOT32 0
#endif
#ifndef UPT_COMPACT_DYNAMIC_SIGN_EXTEND
#define UPT_COMPACT_DYNAMIC_SIGN_EXTEND 0
#endif
#if UPT_COMPACT_DYNAMIC_SIGN_EXTEND
// Private committed-dynamic experiment. Preserve -128 and the exact scale;
// hardware snorm unpacking would clamp the otherwise representable -128 byte.
float3 UptCompactDynamicNormal(uint word) {
    int3 bytes=int3(asint(word<<24u)>>24,asint(word<<16u)>>24,asint(word<<8u)>>24);
    return float3(bytes)*(1.0f/127.0f);
}
#endif
// ABI2. Metadata and topology admission precede these attribute-only accesses.
uint CgWord(uint p,uint a) {switch(p){case 0:return gUptCompactStatic.Load(a);case 1:return gUptCompactDynamic.Load(a);case 2:return gUptCompactRigid.Load(a);default:return gUptCompactSkinned.Load(a);}}
float4 CgFloat4(uint p,uint a){return asfloat(uint4(CgWord(p,a),CgWord(p,a+4),CgWord(p,a+8),CgWord(p,a+12)));}
public float4 UptCompactAttribute(uint pool,uint attribute,uint index) {
    UptCompactPoolRecord r=gUptCompactPools[pool];UptCompactStream s=r.streams[attribute];
    if(attribute==6u&&s.count==0u)return float4(1);
    if(attribute==7u&&s.count==0u)s=r.streams[2];
    if(attribute>=3u&&attribute<=6u&&(r.flags&8u)!=0u) {
        uint marker=CgWord(pool,r.streams[3].offset+index*4u);
        if((marker&0x80000000u)!=0u) {
            uint field=attribute==3u?0u:attribute==4u?1u:attribute==5u?2u:3u;
            return CgFloat4(pool,r.reserved0+index*r.reserved1+field*16u);
        }
    }
    uint address=s.offset+index*s.stride;
    if(attribute<=1u)return float4(asfloat(uint3(CgWord(pool,address),CgWord(pool,address+4),CgWord(pool,address+8))),1);
    if(attribute==2u||attribute==7u)return float4(asfloat(uint2(CgWord(pool,address),CgWord(pool,address+4))),0,0);
    uint word=CgWord(pool,address);
    if(attribute==6u)return UptCompactDecodeColor(word);
    return float4(UptCompactDecodeDirection(word),attribute==4u?UptCompactDecodeSnorm(word,3):0.0f);
}
public float4 UptCompactUvPair(uint pool,uint index){return float4(UptCompactAttribute(pool,2,index).xy,UptCompactAttribute(pool,7,index).xy);}

// Reconstruction-local layout. CPU preparation fixes these strides and rejects
// exceptional frames. Only pool3 can publish the GPU exception sidecar.
public struct UptCompactVertexLayout {
    public uint position,uv,normalUv,normal,tangent,bitangent,color,exceptionBase;
    public bool hasColor,hasExceptions;
};
public struct UptCompactVertexData {
    public float4 position,normal,texCoord,color,tangent,bitangent;
};
public UptCompactVertexLayout UptCompactResolveVertexLayout(uint pool) {
    UptCompactPoolRecord r=gUptCompactPools[pool];
    UptCompactVertexLayout s;
    s.position=r.streams[0].offset;s.uv=r.streams[2].offset;
    s.normalUv=r.streams[7].count==0u?s.uv:r.streams[7].offset;
    s.normal=r.streams[3].offset;s.tangent=r.streams[4].offset;s.bitangent=r.streams[5].offset;
    s.color=r.streams[6].offset;s.hasColor=r.streams[6].count!=0u;
    s.hasExceptions=pool==3u&&(r.flags&8u)!=0u;s.exceptionBase=r.reserved0;
    return s;
}
#if UPT_COMPACT_DYNAMIC_HOT32
// Temporary dynamic committed-reader sidecar. Its words are copied verbatim
// from the ordinary planes; AS and alpha candidate accesses retain those planes.
struct UptCompactHotVertex32 { uint4 positionNormal; uint4 uvColorAddress; };
[[vk::binding(573,3)]] StructuredBuffer<UptCompactHotVertex32> gUptCompactDynamicHot32;
UptCompactVertexData UptCompactLoadDynamicHotVertex(UptCompactVertexLayout cold,uint i) {
    UptCompactHotVertex32 h=gUptCompactDynamicHot32[i];
    UptCompactVertexData v;
    v.position=float4(asfloat(h.positionNormal.xyz),1);
    v.normal=float4(UptCompactDecodeDirection(h.positionNormal.w),0);
    float2 uv=asfloat(h.uvColorAddress.xy);
    float2 nuv=h.uvColorAddress.w==0xffffffffu?uv:asfloat(gUptCompactDynamic.Load2(h.uvColorAddress.w));
    v.texCoord=float4(uv,nuv);v.color=UptCompactDecodeColor(h.uvColorAddress.z);
    // Full-interface cold values. Initial already eliminates these; no claimed
    // tangent/bitangent saving. Common-hit probes retain their exact outputs.
    uint t=gUptCompactDynamic.Load(cold.tangent+i*4u);
    uint b=gUptCompactDynamic.Load(cold.bitangent+i*4u);
    v.tangent=float4(UptCompactDecodeDirection(t),UptCompactDecodeSnorm(t,3));
    v.bitangent=float4(UptCompactDecodeDirection(b),0);return v;
}
#endif
public UptCompactVertexData UptCompactLoadVertex(UptCompactVertexLayout s,uint pool,uint i) {
#if UPT_COMPACT_DYNAMIC_HOT32
    if(pool==1u)return UptCompactLoadDynamicHotVertex(s,i);
#endif
    UptCompactVertexData v;
    uint p=s.position+i*12u,u=s.uv+i*8u,nuv=s.normalUv+i*8u;
    v.position=float4(asfloat(uint3(CgWord(pool,p),CgWord(pool,p+4u),CgWord(pool,p+8u))),1);
    v.texCoord=asfloat(uint4(CgWord(pool,u),CgWord(pool,u+4u),CgWord(pool,nuv),CgWord(pool,nuv+4u)));
    uint n=CgWord(pool,s.normal+i*4u);
    if(pool==3u&&s.hasExceptions&&(n&0x80000000u)!=0u) {
        uint e=s.exceptionBase+i*64u;
        v.normal=CgFloat4(pool,e);v.tangent=CgFloat4(pool,e+16u);v.bitangent=CgFloat4(pool,e+32u);
        v.color=s.hasColor?CgFloat4(pool,e+48u):float4(1);
    } else {
        uint t=CgWord(pool,s.tangent+i*4u),b=CgWord(pool,s.bitangent+i*4u);
#if UPT_COMPACT_DYNAMIC_SIGN_EXTEND
        v.normal=float4(pool==1u?UptCompactDynamicNormal(n):UptCompactDecodeDirection(n),0);
#else
        v.normal=float4(UptCompactDecodeDirection(n),0);
#endif
        v.tangent=float4(UptCompactDecodeDirection(t),UptCompactDecodeSnorm(t,3));
        v.bitangent=float4(UptCompactDecodeDirection(b),0);
        v.color=s.hasColor?UptCompactDecodeColor(CgWord(pool,s.color+i*4u)):float4(1);
    }
    return v;
}
