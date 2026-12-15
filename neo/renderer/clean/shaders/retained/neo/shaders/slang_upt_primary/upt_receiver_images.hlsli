#ifndef RB_UPT_RECEIVER_IMAGES
#define RB_UPT_RECEIVER_IMAGES
#include "upt_receiver_flags.hlsli"
#ifndef UPT_REDUCED_BUFFERS
#define UPT_REDUCED_BUFFERS 0
#endif
#ifndef UPT_LEAN_IDENTITY
#define UPT_LEAN_IDENTITY 0
#endif
#ifndef UPT_RECEIVER_PUBLIC
#define UPT_RECEIVER_PUBLIC
#endif
// Physical set 2, positional layouts. Producer and read-only consumer views
// share images and slot numbers; each pipeline uses its matching descriptor type.
#ifndef UPT_RECEIVER_READ_ONLY
#define UPT_RECEIVER_READ_ONLY 0
#endif
#if UPT_RECEIVER_READ_ONLY
#define UPT_CURRENT_ARRAY Texture2DArray
#define UPT_CURRENT_IMAGE Texture2D
#else
#define UPT_CURRENT_ARRAY RWTexture2DArray
#define UPT_CURRENT_IMAGE RWTexture2D
#endif
UPT_RECEIVER_PUBLIC [[vk::binding(256, 2)]] UPT_CURRENT_ARRAY<uint4> gUptReceiverCommon;
UPT_RECEIVER_PUBLIC [[vk::binding(257, 2)]] Texture2DArray<uint4> gUptPreviousReceiverCommon;
UPT_RECEIVER_PUBLIC [[vk::binding(258, 2)]] UPT_CURRENT_IMAGE<uint4> gUptReceiverMotion;
UPT_RECEIVER_PUBLIC [[vk::binding(259, 2)]] Texture2D<uint4> gUptPreviousReceiverMotion;
UPT_RECEIVER_PUBLIC [[vk::binding(260, 2)]] UPT_CURRENT_IMAGE<uint4> gUptReceiverEmission;
#if UPT_RECEIVER_FULL_ATTRIBUTES && !UPT_LEAN_IDENTITY
UPT_RECEIVER_PUBLIC [[vk::binding(261, 2)]] UPT_CURRENT_ARRAY<uint4> gUptReceiverIdentity;
UPT_RECEIVER_PUBLIC [[vk::binding(262, 2)]] Texture2DArray<uint4> gUptPreviousReceiverIdentity;
#if !UPT_REDUCED_BUFFERS
UPT_RECEIVER_PUBLIC [[vk::binding(263, 2)]] UPT_CURRENT_IMAGE<uint> gUptReceiverStatus;
UPT_RECEIVER_PUBLIC [[vk::binding(264, 2)]] Texture2D<uint> gUptPreviousReceiverStatus;
UPT_RECEIVER_PUBLIC [[vk::binding(265, 2)]] Texture2D<uint4> gUptPreviousReceiverEmission;
#endif
#endif

UPT_RECEIVER_PUBLIC UptReceiverCommon UptReceiverLoadCommon(uint2 pixel, bool previous)
{
    UptReceiverCommon r;
    r.position = previous ? gUptPreviousReceiverCommon[uint3(pixel,0)] : gUptReceiverCommon[uint3(pixel,0)];
    r.geometry = previous ? gUptPreviousReceiverCommon[uint3(pixel,1)] : gUptReceiverCommon[uint3(pixel,1)];
    r.shading = previous ? gUptPreviousReceiverCommon[uint3(pixel,2)] : gUptReceiverCommon[uint3(pixel,2)];
    r.viewControl = previous ? gUptPreviousReceiverCommon[uint3(pixel,3)] : gUptReceiverCommon[uint3(pixel,3)];
    r.diffuse = previous ? gUptPreviousReceiverCommon[uint3(pixel,4)] : gUptReceiverCommon[uint3(pixel,4)];
    r.specularClass = previous ? gUptPreviousReceiverCommon[uint3(pixel,5)] : gUptReceiverCommon[uint3(pixel,5)];
    return r;
}
UPT_RECEIVER_PUBLIC uint4 UptReceiverLoadMotion(uint2 pixel, bool previous)
{
    return previous ? gUptPreviousReceiverMotion[pixel] : gUptReceiverMotion[pixel];
}
UPT_RECEIVER_PUBLIC uint4 UptReceiverLoadEmission(uint2 pixel)
{
    return gUptReceiverEmission[pixel];
}
#if !UPT_RECEIVER_READ_ONLY
UPT_RECEIVER_PUBLIC void UptReceiverStore(uint2 pixel, UptLegacyReceiverWords source)
{
    uint attributes = 0x60u;
#if UPT_RECEIVER_FULL_ATTRIBUTES
#if !UPT_REDUCED_BUFFERS
    attributes |= 0x180u;
#endif
#endif
    UptReceiverCommon r = UptReceiverEncodeCommon(source, attributes);
    gUptReceiverCommon[uint3(pixel,0)] = r.position;
    gUptReceiverCommon[uint3(pixel,1)] = r.geometry;
    gUptReceiverCommon[uint3(pixel,2)] = r.shading;
    gUptReceiverCommon[uint3(pixel,3)] = r.viewControl;
    gUptReceiverCommon[uint3(pixel,4)] = r.diffuse;
    gUptReceiverCommon[uint3(pixel,5)] = r.specularClass;
    gUptReceiverMotion[pixel] = source.motion;
    gUptReceiverEmission[pixel] = source.emission;
#if UPT_RECEIVER_FULL_ATTRIBUTES && !UPT_LEAN_IDENTITY
    UptReceiverIdentity identity = UptReceiverEncodeIdentity(source);
    gUptReceiverIdentity[uint3(pixel,0)] = identity.material;
#if !UPT_REDUCED_BUFFERS
    gUptReceiverIdentity[uint3(pixel,1)] = identity.instance;
    gUptReceiverStatus[pixel] = source.header.z;
#endif
#endif
}
#endif
#if UPT_RECEIVER_FULL_ATTRIBUTES && !UPT_REDUCED_BUFFERS
UPT_RECEIVER_PUBLIC UptLegacyReceiverWords UptReceiverLoadComplete(uint2 pixel, bool previous)
{
    UptReceiverIdentity identity;
    identity.material = previous ? gUptPreviousReceiverIdentity[uint3(pixel,0)] : gUptReceiverIdentity[uint3(pixel,0)];
    identity.instance = previous ? gUptPreviousReceiverIdentity[uint3(pixel,1)] : gUptReceiverIdentity[uint3(pixel,1)];
    uint status = previous ? gUptPreviousReceiverStatus[pixel] : gUptReceiverStatus[pixel];
    uint4 emission = previous ? gUptPreviousReceiverEmission[pixel] : gUptReceiverEmission[pixel];
    return UptReceiverDecodeComplete(UptReceiverLoadCommon(pixel,previous),
        UptReceiverLoadMotion(pixel,previous),emission,identity,status);
}
#endif
#if UPT_RECEIVER_FULL_ATTRIBUTES && UPT_REDUCED_BUFFERS
// Explicit production-only compatibility carrier, not a complete decoder.
// Instance/status and previous emission are unavailable. Lean identity also
// omits unconsumed opacity/index/flag bits. The existing transient
// helper argument is retained as the cheapest stopgap for the overload migration.
// Live alpha/wet flags and stable material IDs remain exact. Full diagnostic
// routes are rejected in the reduced host; this operation cannot serve them.
UPT_RECEIVER_PUBLIC UptLegacyReceiverWords UptReceiverLoadProduction(uint2 pixel, bool previous)
{
    UptReceiverCommon receiver=UptReceiverLoadCommon(pixel,previous);
    uint control=receiver.viewControl.w;
    UptLegacyReceiverWords result=(UptLegacyReceiverWords)0;
#if UPT_LEAN_IDENTITY
    // Stable ID has all 32 bits. Retain the receiver's live material policy bits.
    uint4 material=uint4(receiver.shading.w,0u,((control>>9u)&1u)|((control&0x3000u)<<14u),
        ((control&0x400u)<<18u)|((control&0x800u)<<9u));
#else
    uint4 material=previous?gUptPreviousReceiverIdentity[uint3(pixel,0)]:gUptReceiverIdentity[uint3(pixel,0)];
#endif
    uint version=((control & UPT_RECEIVER_VERSION_MASK) >> 16u)==(UPT_LEAN_IDENTITY?2u:1u) && (control&0x70u)==0x70u?2u:0u;
    result.header=uint4(version,control&15u,0u,material.w);
    result.position=receiver.position;result.geometry=receiver.geometry;result.shading=receiver.shading;
#if UPT_LEAN_IDENTITY
    result.shading.w=0u;
#endif
    result.view=uint4(receiver.viewControl.xyz,0u);result.diffuse=receiver.diffuse;
    // A packed key is legal only in the otherwise zero, opaque cutoff.
    // Restore the cutoff for every consumer. Never expose a previous draw ID.
    if ((receiver.specularClass.w&15u)==2u && (material.z&1u)==0u &&
            (result.diffuse.w&0x80000000u)!=0u) {
        uint key=result.diffuse.w;
        result.diffuse.w=0u;
        if (!previous) result.instance=uint4((key>>16u)&0x7fffu,key&65535u,1u,0u);
    }
    result.specular=uint4(receiver.specularClass.xyz,0u);
    result.motion=UptReceiverLoadMotion(pixel,previous);
    result.material=uint4(material.xyz,receiver.specularClass.w);
    if(!previous) result.emission=gUptReceiverEmission[pixel];
    return result;
}
#endif
#undef UPT_RECEIVER_PUBLIC
#undef UPT_CURRENT_ARRAY
#undef UPT_CURRENT_IMAGE
#endif
