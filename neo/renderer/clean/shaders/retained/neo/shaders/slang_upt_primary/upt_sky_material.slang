#if UPT_COMPILED_MERGED_RIGID
import upt_scene_bindings;
#endif
// Shared prepared-route B evaluation. 0=legacy policy, 1=unsupported replay,
// 2=an evaluated material sky, including a disabled black terminal.
public struct UptSkyMaterialRecord {
    public uint flags,cube,vertexMode,wobbleRow;
    public float4 color,row0,row1,row2,local0,local1,local2;
};
public [[vk::binding(160,0)]] StructuredBuffer<UptSkyMaterialRecord> gUptSkyMaterials;
public [[vk::binding(161,0)]] TextureCube<float4> gUptSkyCube0;
public [[vk::binding(162,0)]] TextureCube<float4> gUptSkyCube1;
public [[vk::binding(163,0)]] TextureCube<float4> gUptSkyCube2;
public [[vk::binding(164,0)]] TextureCube<float4> gUptSkyCube3;
public [[vk::binding(165,0)]] TextureCube<float4> gUptSkyCube4;
public [[vk::binding(166,0)]] TextureCube<float4> gUptSkyCube5;
public [[vk::binding(167,0)]] TextureCube<float4> gUptSkyCube6;
public [[vk::binding(168,0)]] TextureCube<float4> gUptSkyCube7;
public [[vk::binding(169,0)]] TextureCube<float4> gUptSkyCube8;
public [[vk::binding(170,0)]] TextureCube<float4> gUptSkyCube9;
public [[vk::binding(171,0)]] TextureCube<float4> gUptSkyCube10;
public [[vk::binding(172,0)]] TextureCube<float4> gUptSkyCube11;
public [[vk::binding(173,0)]] TextureCube<float4> gUptSkyCube12;
public [[vk::binding(174,0)]] TextureCube<float4> gUptSkyCube13;
public [[vk::binding(175,0)]] TextureCube<float4> gUptSkyCube14;
public [[vk::binding(176,0)]] TextureCube<float4> gUptSkyCube15;
float3 UptSkyCubeSample(uint cube,float3 direction,SamplerState sampler) {
    switch(cube) {
    case 0u:return gUptSkyCube0.SampleLevel(sampler,direction,0.0).rgb;
    case 1u:return gUptSkyCube1.SampleLevel(sampler,direction,0.0).rgb;
    case 2u:return gUptSkyCube2.SampleLevel(sampler,direction,0.0).rgb;
    case 3u:return gUptSkyCube3.SampleLevel(sampler,direction,0.0).rgb;
    case 4u:return gUptSkyCube4.SampleLevel(sampler,direction,0.0).rgb;
    case 5u:return gUptSkyCube5.SampleLevel(sampler,direction,0.0).rgb;
    case 6u:return gUptSkyCube6.SampleLevel(sampler,direction,0.0).rgb;
    case 7u:return gUptSkyCube7.SampleLevel(sampler,direction,0.0).rgb;
    case 8u:return gUptSkyCube8.SampleLevel(sampler,direction,0.0).rgb;
    case 9u:return gUptSkyCube9.SampleLevel(sampler,direction,0.0).rgb;
    case 10u:return gUptSkyCube10.SampleLevel(sampler,direction,0.0).rgb;
    case 11u:return gUptSkyCube11.SampleLevel(sampler,direction,0.0).rgb;
    case 12u:return gUptSkyCube12.SampleLevel(sampler,direction,0.0).rgb;
    case 13u:return gUptSkyCube13.SampleLevel(sampler,direction,0.0).rgb;
    case 14u:return gUptSkyCube14.SampleLevel(sampler,direction,0.0).rgb;
    case 15u:return gUptSkyCube15.SampleLevel(sampler,direction,0.0).rgb;
    default:return float3(0);
    }
}
float UptSkyDecode(float x){return x<=0.04045?x/12.92:pow((x+0.055)/1.055,2.4);}
public uint UptSkyEvaluate(uint materialIndex,float3 direction,uint transformPolicy,float4 vertexColor,
    float brightness,SamplerState sampler,out float3 radiance
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
    ,out uint recipe,out float3 sampled,out uint face
#endif
    )
{
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
    recipe=0u;sampled=float3(0);face=7u;
#endif
    radiance=float3(0);uint count,stride;gUptSkyMaterials.GetDimensions(count,stride);
    if(count==1u&&gUptSkyMaterials[0].flags==0u)return 0u;
    if(materialIndex>=count)return 1u;
    UptSkyMaterialRecord sky=gUptSkyMaterials[materialIndex];
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
    recipe=((sky.flags&3u)<<23u)|((sky.cube&15u)<<25u)|
        (brightness>0.0?1u<<29u:0u)|(any(sky.color.rgb>0)?1u<<30u:0u);
#endif
    if((sky.flags&1u)==0u)return 0u;
    if((sky.flags&2u)==0u)return 1u;
    // A disabled stage is black regardless of whether its instance has a
    // direction transform. Never revive it through the fallback environment.
    if(!any(sky.color.rgb>0))return 2u;
    if(transformPolicy==3u)return 1u;
    if(transformPolicy==2u) {
        if((sky.flags&4u)==0u)return 1u;
        direction=float3(dot(sky.local0.xyz,direction),dot(sky.local1.xyz,direction),dot(sky.local2.xyz,direction));
    }
#if UPT_COMPILED_MERGED_RIGID
    if (sky.wobbleRow != 0u) {
        const UptSceneDynamicStage axes = UptAnimationStage(sky.wobbleRow - 1u);
        sky.row0 = axes.color;
        sky.row1 = axes.texMatrix0;
        sky.row2 = axes.texMatrix1;
    }
#endif
    float3 local=float3(dot(sky.row0.xyz,direction),dot(sky.row1.xyz,direction),dot(sky.row2.xyz,direction));
    if(!all(isfinite(local))||dot(local,local)<=1.0e-12||sky.cube>=16u)return 1u;
    float3 color=sky.color.rgb;
    if(sky.vertexMode==1u)color*=vertexColor.rgb;
    else if(sky.vertexMode==2u)color*=1.0-vertexColor.rgb;
    if(!all(isfinite(color)))return 1u;
    if(!any(color>0))return 2u;
    float3 encoded=UptSkyCubeSample(sky.cube,normalize(local),sampler);
    const float3 decoded=float3(UptSkyDecode(encoded.r),UptSkyDecode(encoded.g),UptSkyDecode(encoded.b));
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
    const float3 extent=abs(local);
    const uint axis=extent.x>=max(extent.y,extent.z)?0u:extent.y>=extent.z?1u:2u;
    face=axis*2u+(local[axis]<0.0?1u:0u);
    sampled=decoded;
#endif
    radiance=decoded*max(color,float3(0))*max(brightness,0.0);
    if(!all(isfinite(radiance))) {radiance=0;return 1u;}
    return 2u;
}

