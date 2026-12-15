// Direct planes for the exact receiver ABI. No legacy 176-byte record is built.
#include "upt_receiver_flags.hlsli"

import upt_primary_surface;
import upt_skin_exit;
import upt_scene_contract;
import upt_receiver_images;
import upt_receiver_contract;
#ifdef UPT_COMPILED_DECALS
import upt_projected_decal_address;
import upt04_receiver_decals;
import upt_primary_texture;
#endif

public void UptPrimaryPublish(uint2 pixel,UptPrimarySurface surface,bool previousCameraValid,
    bool objectMotionValid,float3 previousPosition,uint objectMotionStatus
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
    ,uint witnessWord=0u
#endif
    ,bool reconstruction=false, bool viewmodel=false, uint2 weaponOwner=uint2(0),
    uint decalTextureCount=0u, bool liquidFront=false, bool skinFront=false
    )
{
    UptReceiverCommon common=(UptReceiverCommon)0;
    UptReceiverIdentity identity=(UptReceiverIdentity)0;
    uint4 motion=uint4(0),emission=uint4(0);uint flags=0u,status=1u;
    if(surface.valid!=0u) {
        flags=1u|(previousCameraValid?2u:0u)|(objectMotionValid?12u:0u);status=objectMotionStatus;
        common.position=asuint(float4(surface.worldPos,surface.linearDepth));
        uint receiverClass=surface.surfaceClass;
#ifdef UPT_COMPILED_DECALS
        if (receiverClass<=1u) {
            const uint permanent=receiverClass==0u
                ? UptStaticTriangleDecalChart(surface.flags)
                : UptFindBoundDecal(surface.instanceId,surface.primitiveIndex);
            const uint projected=UptFindProjectedDecal(surface.instanceId,surface.primitiveIndex);
            if (liquidFront && (permanent!=0u || projected!=0u)) {
                UptApplyLiquidPool(permanent,projected,surface.worldPos,surface.geometryNormal,
                    surface.viewDir,decalTextureCount,gUptPrimaryMaterialSampler,surface.material.diffuseAlbedo,
                    surface.material.specularF0,surface.material.roughness,surface.shadingNormal);
            }
            const uint chart=UptPrimaryReceiverChart(permanent,surface.instanceId,surface.primitiveIndex,
                surface.worldPos,surface.viewDir,gUptPrimaryMaterialSampler,decalTextureCount);
            receiverClass|=(chart<<16u)|UptPackProjectedDecal(projected);
        } else if (receiverClass==2u && !viewmodel) {
            receiverClass|=UptPackProjectedDecal(UptFindProjectedDecal(surface.instanceId,surface.primitiveIndex));
        }
#endif
        common.geometry=asuint(float4(surface.geometryNormal,surface.material.roughness));
        common.shading=asuint(float4(surface.shadingNormal,surface.material.opacity));
#if UPT_LEAN_IDENTITY
        common.shading.w=surface.materialId;
#endif
        common.viewControl=uint4(asuint(surface.viewDir),0u);
        common.diffuse=asuint(float4(surface.material.diffuseAlbedo,surface.material.alphaCutoff));
#if UPT_REDUCED_BUFFERS
        if (skinFront && !viewmodel && surface.surfaceClass==2u)
            common.diffuse.w=UptSkinExitKey(surface.instanceId,surface.primitiveIndex,surface.material.flags,common.diffuse.w);
#endif
        common.specularClass=uint4(asuint(surface.material.specularF0),receiverClass);
        identity.material=uint4(surface.materialId,surface.materialIndex,surface.material.flags,surface.flags);
        identity.instance=uint4(surface.instanceId,surface.primitiveIndex,0u,surface.material.emissiveTextureIndex);
        emission=asuint(float4(surface.material.emissiveRadiance,0.0));
        if(objectMotionValid)motion=asuint(float4(previousPosition,1.0));
    }
    common.viewControl.w=(UPT_REDUCED_BUFFERS?0x00010070u:0x000101f0u)|flags;
#if UPT_LEAN_IDENTITY
    common.viewControl.w=0x00020070u|flags
        |UptReceiverLiveFlags(identity.material.z,identity.material.w);
#endif
    if(viewmodel && surface.valid!=0u) {
        common.viewControl.w |= UPT_RECEIVER_DEPTH_HACK;
#ifdef UPT_COMPILED_DECALS
        if (weaponOwner.x!=0u)
            common.viewControl.w |= UptWeaponScreenOwnerTag(weaponOwner)<<UPT_RECEIVER_WEAPON_SCREEN_SHIFT;
#endif
    }
    if(reconstruction && (surface.material.flags & 0x40000u) != 0u)
        common.viewControl.w |= 0x4000u;
    gUptReceiverCommon[uint3(pixel,0)]=common.position;gUptReceiverCommon[uint3(pixel,1)]=common.geometry;
    gUptReceiverCommon[uint3(pixel,2)]=common.shading;gUptReceiverCommon[uint3(pixel,3)]=common.viewControl;
    gUptReceiverCommon[uint3(pixel,4)]=common.diffuse;gUptReceiverCommon[uint3(pixel,5)]=common.specularClass;
#if UPT_COMPILED_VISIBLE_SKY_WITNESS
    // The active reduced receiver shaders consume only emission RGB.
    emission.w=witnessWord;
#elif UPT_COMPILED_DECALS
    // The production emission consumer uses RGB. A one-pixel copy of this
    // lane can identify the accepted receiver without enabling full identity.
    emission.w=surface.editorMaterialKey;
#endif
    gUptReceiverMotion[pixel]=motion;gUptReceiverEmission[pixel]=emission;
#if !UPT_LEAN_IDENTITY
    gUptReceiverIdentity[uint3(pixel,0)]=identity.material;
#endif
#if !UPT_REDUCED_BUFFERS
    gUptReceiverIdentity[uint3(pixel,1)]=identity.instance;
    gUptReceiverStatus[pixel]=status;
#endif
}
