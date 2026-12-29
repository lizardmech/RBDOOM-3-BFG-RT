// Accepted primary surface reconstruction, after full geometry resolution.
// Pure evaluation takes an explicit response/frame and sampled sky radiance.
import upt_primary_material;
import upt_primary_geometry;
import upt_scene_contract;
import upt_scene_bindings;
#if UPT_COMPILED_DECALS
import upt_material_override;
#endif
#ifndef UPT_PRIMARY_NORMAL_DIAGNOSTIC
#define UPT_PRIMARY_NORMAL_DIAGNOSTIC 0
#endif

public struct UptPrimarySurface {
    public uint valid;
    public float3 worldPos;
    public float linearDepth;
    public float3 geometryNormal;
    public uint materialId;
    public float3 shadingNormal;
    public uint materialIndex;
    public uint editorMaterialKey;
    public float3 viewDir;
    public uint instanceId,primitiveIndex,surfaceClass,flags;
    public UptPrimaryMaterial material;
};
public struct UptPrimarySurfaceInput {
    public UptPrimaryFrame frame;
    public UptPrimaryShadingInput shading;
    public float hitT;
    public uint instanceId,primitiveIndex;
};
public float3 UptPrimaryConstrainMirrorNormal(float3 shadingNormal,float3 geometryNormal,float3 viewDirection)
{
    const float3 reflected=reflect(-viewDirection,shadingNormal);
    const float reflectedCosine=dot(reflected,geometryNormal);
    if(reflectedCosine>0.0f)return shadingNormal;
    const float3 tangent=reflected-geometryNormal*reflectedCosine;
    const float tangentLengthSquared=dot(tangent,tangent);
    if(tangentLengthSquared<=1.0e-12f)return geometryNormal;
    const float minimumCosine=min(0.01f,max(dot(viewDirection,geometryNormal),0.0f));
    const float3 correctedReflection=tangent*rsqrt(tangentLengthSquared)
        *sqrt(max(1.0f-minimumCosine*minimumCosine,0.0f))+geometryNormal*minimumCosine;
    const float3 halfVector=viewDirection+correctedReflection;
    const float halfLengthSquared=dot(halfVector,halfVector);
    return halfLengthSquared>1.0e-12f?halfVector*rsqrt(halfLengthSquared):geometryNormal;
}
public UptPrimarySurface UptPrimaryBuildSurface(UptPrimaryMaterialControls controls,UptSceneResponse response,
    UptPrimarySurfaceInput input,float3 rayOrigin,float3 rayDirection,float3 skyRadiance)
{
    UptPrimarySurface surface=(UptPrimarySurface)0;
    float3 baseNormal=UptPrimarySafeNormalize(input.frame.normal,input.frame.geometricNormal);
    const bool secondarySpecular=(response.flags&kUptMaterialSpecularSecondaryUv)!=0u;
    float2 bumpUv=secondarySpecular?input.frame.texCoord:input.frame.normalTexCoord;
    float2 specularUv=secondarySpecular?input.frame.normalTexCoord:input.shading.texCoord;
    float2 coverageUv = input.shading.texCoord;
#if UPT_COMPILED_MERGED_RIGID
    if (UptOpaqueFlow(response.flags)) {
        const UptSceneDynamicStage flow = UptAnimationStage(response.alphaTextureWidth);
        input.shading.texCoord = UptFlowUv(flow.color,input.shading.texCoord,input.frame.normalTexCoord);
        coverageUv = input.shading.texCoord;
        bumpUv = coverageUv + flow.texMatrix0.xy;
        specularUv = coverageUv + flow.texMatrix0.zw;
    } else if ((response.flags & kUptMaterialAnimatedUv) != 0u) {
        const float2 rawUv = input.shading.texCoord;
        const uint material = input.shading.materialIndex;
        if (!UptAnimatedAreaUv(material, 0u, rawUv, uint2(response.alphaTextureWidth, response.alphaTextureHeight), coverageUv) ||
            !UptAnimatedAreaUv(material, 1u, rawUv, uint2(response.textureWidth, response.textureHeight), input.shading.texCoord) ||
            !UptAnimatedAreaUv(material, 2u, rawUv, uint2(response.normalTextureWidth, response.normalTextureHeight), bumpUv) ||
            !UptAnimatedAreaUv(material, 3u, rawUv, uint2(response.specularTextureWidth, response.specularTextureHeight), specularUv))
            return surface;
    }
#endif
    float3 shadingNormal=UptPrimaryDecodeNormalTexture(controls,response,bumpUv,
        baseNormal,input.frame.tangent,input.frame.bitangent,input.frame.posedFrame);
    float3 hitPosition=rayOrigin+rayDirection*input.hitT;
    float3 viewDir=UptPrimarySafeNormalize(rayOrigin-hitPosition,-rayDirection);
    float3 geometryNormal=UptPrimarySafeNormalize(input.frame.geometricNormal,baseNormal);
    if(dot(geometryNormal,viewDir)<0.0)geometryNormal=-geometryNormal;
    if((uint(controls.textureInfo.w)&8192u)!=0u) {
        // Doom front = cross(ac,ab). A skinned vertex normal can pass through
        // the face horizon during animation without the surface changing sides.
        // Keep the normal constraints, but never invert a front hit for that.
        const bool posedFront=input.frame.posedFrame && dot(input.frame.geometricNormal,rayDirection)>0.0;
        shadingNormal=UptPrimaryConstrainShadingNormalToView(shadingNormal,
            posedFront ? geometryNormal : baseNormal,geometryNormal,viewDir);
    }
    else {
        if(dot(shadingNormal,viewDir)<0.0)shadingNormal=-shadingNormal;
        shadingNormal=UptPrimaryConstrainShadingNormal(shadingNormal,geometryNormal);
    }
    surface.valid=1u;surface.worldPos=hitPosition;surface.linearDepth=input.hitT;
    surface.geometryNormal=geometryNormal;surface.materialId=input.shading.materialId;
    surface.shadingNormal=shadingNormal;surface.materialIndex=input.shading.materialIndex;
    surface.viewDir=viewDir;surface.instanceId=input.instanceId;surface.primitiveIndex=input.primitiveIndex;
    surface.surfaceClass=input.shading.surfaceClass;surface.flags=input.shading.triangleClassAndFlags;
#if UPT_COMPILED_DECALS
    surface.editorMaterialKey = (response.flags & (0x40000u | kUptMaterialUnitAlphaLightBody)) == 0u
        ? (response.classification0 >> 16u) | (UptMaterialMapCompatible(response.flags) ? 0x10000u : 0u)
            | ((surface.flags & kUptCompiledCutoutShadow) != 0u ? 0x20000u : 0u)
        : 0u;
#endif
    surface.material=UptPrimaryBuildMaterial(controls,response,input.shading,specularUv,coverageUv);
    if(surface.material.roughness<=1.0e-3f)
        surface.shadingNormal=UptPrimaryConstrainMirrorNormal(surface.shadingNormal,surface.geometryNormal,surface.viewDir);
    if((surface.material.flags&0x40000u)!=0u) {
        if(dot(input.frame.geometricNormal,rayDirection)<=0.0f)surface.material.emissiveRadiance=float3(0);
        else surface.material.emissiveRadiance=max(skyRadiance*max(surface.material.emissiveRadiance,float3(0)),float3(0));
    }
#if UPT_PRIMARY_NORMAL_DIAGNOSTIC == 1
    // Private intermediate capture; absent from the production shader.
    surface.material.diffuseAlbedo=input.frame.normal;
    surface.material.specularF0=input.frame.tangent;
    surface.material.emissiveRadiance=input.frame.bitangent;
#elif UPT_PRIMARY_NORMAL_DIAGNOSTIC == 2
    surface.material.diffuseAlbedo=baseNormal;
    surface.material.specularF0=UptPrimaryDecodeNormalTexture(controls,response,bumpUv,
        baseNormal,input.frame.tangent,input.frame.bitangent,input.frame.posedFrame);
    surface.material.emissiveRadiance=geometryNormal;
#endif
    return surface;
}
public void UptPrimaryApplyFilter(inout UptPrimarySurface surface,UptPrimaryMaterialControls controls,
    UptSceneResponse response,UptPrimaryShadingInput input)
{
    if(surface.valid==0u||(response.flags&16u)==0u)return;
    float3 decalAlbedo=saturate(UptPrimarySampleSurfaceAlbedo(controls,response,input.texCoord,input.surfaceClass,
        input.translucentSubtype,input.vertexColor,input.vertexColorAdd).rgb);
    bool blackKey=(response.flags&32u)!=0u;
    float effect=blackKey?max(max(decalAlbedo.r,decalAlbedo.g),decalAlbedo.b):1.0-min(min(decalAlbedo.r,decalAlbedo.g),decalAlbedo.b);
    float coverage=saturate(effect);
    surface.material.diffuseAlbedo=lerp(surface.material.diffuseAlbedo,
        surface.material.diffuseAlbedo*max(decalAlbedo,float3(0.12)),coverage);
}
public void UptPrimaryApplySignage(inout UptPrimarySurface surface,UptPrimaryMaterialControls controls,
    UptSceneResponse response,float2 uv,float signageHitT,float3 rayDirection,float2 decalOffsets)
{
    if(surface.valid==0u)return;
    float offsetEnvelope=decalOffsets.x*decalOffsets.y*1.5+0.05;
    float normalCosine=abs(dot(rayDirection,surface.geometryNormal));
    float normalSeparation=abs(surface.linearDepth-signageHitT)*normalCosine;
    if(normalSeparation>offsetEnvelope||(response.flags&12u)!=12u)return;
    surface.material.emissiveRadiance+=UptPrimarySampleEmissive(controls,response,uv,3u,true)*max(controls.toyInfo.z,0.0);
}
