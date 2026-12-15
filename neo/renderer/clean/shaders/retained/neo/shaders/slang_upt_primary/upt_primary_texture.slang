// Primary texture semantics from the accepted local HLSL producer. Preserve
// explicit Load filtering, wrapped LOD0 sampling and invalid-input fallbacks.
// Physical bindings match the accepted pass: t14, shifted s0=128, set1/t0.
public [[vk::binding(14,0)]] Texture2D<float4> gUptPrimaryFallbackTexture;
public [[vk::binding(128,0)]] SamplerState gUptPrimaryMaterialSampler;
public [[vk::binding(0,1)]] Texture2D<float4> gUptPrimaryTextures[];

float4 UptPrimaryLoadTexel(uint textureIndex,uint2 texel,bool bindless)
{
    return bindless?gUptPrimaryTextures[NonUniformResourceIndex(textureIndex)].Load(int3(texel,0)):
        gUptPrimaryFallbackTexture.Load(int3(0,0,0));
}
float4 UptPrimarySampleLoad(uint textureIndex,uint textureWidth,uint textureHeight,float2 wrapped,bool bindless,bool bilinear)
{
    uint width=max(textureWidth,1u),height=max(textureHeight,1u);
    if(!bilinear||width==1u||height==1u) {
        uint2 texel=min(uint2(wrapped*float2(width,height)),uint2(width-1u,height-1u));
        return UptPrimaryLoadTexel(textureIndex,texel,bindless);
    }
    float2 texelPosition=wrapped*float2(width,height)-0.5;
    float2 basePosition=floor(texelPosition),fraction=frac(texelPosition);
    int2 baseTexel=int2(basePosition);uint2 textureSize=uint2(width,height);
    uint2 texel00=uint2((baseTexel+int2(0,0)+int2(width,height))%int2(textureSize));
    uint2 texel10=uint2((baseTexel+int2(1,0)+int2(width,height))%int2(textureSize));
    uint2 texel01=uint2((baseTexel+int2(0,1)+int2(width,height))%int2(textureSize));
    uint2 texel11=uint2((baseTexel+int2(1,1)+int2(width,height))%int2(textureSize));
    float4 c00=UptPrimaryLoadTexel(textureIndex,texel00,bindless),c10=UptPrimaryLoadTexel(textureIndex,texel10,bindless);
    float4 c01=UptPrimaryLoadTexel(textureIndex,texel01,bindless),c11=UptPrimaryLoadTexel(textureIndex,texel11,bindless);
    return lerp(lerp(c00,c10,fraction.x),lerp(c01,c11,fraction.x),fraction.y);
}
public float4 UptPrimarySampleTexture(uint textureIndex,uint width,uint height,float2 uv,float4 fallback,float4 textureInfo)
{
    uint count=(uint)textureInfo.x,method=(uint)textureInfo.y,flags=(uint)textureInfo.w;
    bool bindless=(flags&1u)!=0u,bilinear=(flags&2u)!=0u;
    if(method==0u||textureIndex==0xffffffffu||textureIndex>=count)return fallback;
    if(!all(uv==uv)||any(abs(uv)>65536.0))return fallback;
    float2 wrapped=frac(uv);
    float4 sampled=method==2u?UptPrimarySampleLoad(textureIndex,width,height,wrapped,bindless,bilinear):
        (bindless?gUptPrimaryTextures[NonUniformResourceIndex(textureIndex)].SampleLevel(gUptPrimaryMaterialSampler,wrapped,0.0):
         gUptPrimaryFallbackTexture.SampleLevel(gUptPrimaryMaterialSampler,wrapped,0.0));
    return (!all(sampled==sampled)||any(abs(sampled)>65504.0))?fallback:sampled;
}
public float3 UptPrimaryYCoCgToRgb(float4 ycocg)
{
    ycocg.z=(ycocg.z*31.875)+1.0;ycocg.z=1.0/ycocg.z;ycocg.xy*=ycocg.z;
    return saturate(float3(dot(ycocg,float4(1,-1,0,1)),
        dot(ycocg,float4(0,1,-0.50196078,1)),dot(ycocg,float4(-1,-1,1.00392156,1))));
}
