// Primary response lookup only. Preserve the accepted producer's raw 112-byte
// response, fallback and dynamic-emissive policy. Secondary policy is separate.
// Source: pathtrace_primary_surface_producer.rt.hlsl LoadSmokeMaterial and
// ApplyPathTraceDynamicMaterialRecord; see before-primary-response-service.
import upt_scene_contract;
import upt_scene_bindings;

static const uint kMaterialEmissive=0x8u;
static const uint kDynamicValid=0x1u,kDynamicStageEnabled=0x2u,kDynamicSelectedEmissive=0x4u;
static const uint kDynamicReplaceEmissive=0x200u,kMaterialDynamicEmissiveRegisters=0x3cu;

public UptSceneResponse UptPrimaryFallbackResponse()
{
    UptSceneResponse material=(UptSceneResponse)0;
    material.debugAlbedo=float4(1.0,0.0,1.0,1.0);
    material.diffuseTextureIndex=0xffffffffu;
    material.alphaTextureIndex=0xffffffffu;
    material.normalTextureIndex=0xffffffffu;
    material.specularTextureIndex=0xffffffffu;
    material.emissiveTextureIndex=0xffffffffu;
    material.textureWidth=material.textureHeight=1u;
    material.alphaTextureWidth=material.alphaTextureHeight=1u;
    material.normalTextureWidth=material.normalTextureHeight=1u;
    material.specularTextureWidth=material.specularTextureHeight=1u;
    material.emissiveTextureWidth=material.emissiveTextureHeight=1u;
    return material;
}

// overlayRecordCount is the primary pass's accepted DecalInfo2.y policy:
// zero when the response table already contains evaluated stage values.
// The scene's full record count remains available to other modifier consumers.
public void UptPrimaryApplyDynamicResponse(uint materialIndex,uint overlayRecordCount,inout UptSceneResponse material)
{
    if(materialIndex>=overlayRecordCount||materialIndex>=gUptScene.dynamicStageCount)return;
    UptSceneDynamicStage record=gUptSceneDynamicStages[materialIndex];
    if((record.flags&kDynamicValid)==0u||record.materialIndex!=materialIndex||(record.flags&kDynamicSelectedEmissive)==0u)return;
    if((material.flags&kMaterialEmissive)==0u||(material.classification0&kMaterialDynamicEmissiveRegisters)==0u)return;
    // Accepted DXC uses OpFOrdNotEqual for this HLSL predicate; Slang's !=
    // is unordered. Retain disabled NaN conditions without excluding infinity.
    bool stageEnabled=(record.flags&kDynamicStageEnabled)!=0u&&!isnan(record.texMatrix0.w)&&record.texMatrix0.w!=0.0&&
        max(max(record.color.r,record.color.g),record.color.b)>1.0e-5;
    if(!stageEnabled) {
        material.emissiveColor=float4(0.0,0.0,0.0,1.0);
        material.flags&=~kMaterialEmissive;return;
    }
    float stageAlpha=saturate(record.color.a);
    float3 stageScale=max(record.color.rgb,float3(0.0,0.0,0.0))*stageAlpha;
    if((record.flags&kDynamicReplaceEmissive)!=0u)material.emissiveColor.rgb=stageScale;
    else material.emissiveColor.rgb*=stageScale;
    material.emissiveColor.a=stageAlpha;
    if(max(max(material.emissiveColor.r,material.emissiveColor.g),material.emissiveColor.b)<=1.0e-5)
        material.flags&=~kMaterialEmissive;
    else material.flags|=kMaterialEmissive;
}

public uint UptPrimaryRawMaterialFlags(uint materialIndex)
{
    return materialIndex<gUptScene.responseCount?gUptSceneResponses[materialIndex].flags:0u;
}
public UptSceneResponse UptPrimaryLoadResponse(uint materialIndex,uint overlayRecordCount)
{
    if(materialIndex>=gUptScene.responseCount)return UptPrimaryFallbackResponse();
    UptSceneResponse material=gUptSceneResponses[materialIndex];
    UptPrimaryApplyDynamicResponse(materialIndex,overlayRecordCount,material);
    return material;
}
