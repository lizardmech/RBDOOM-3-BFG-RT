// Exact, integer-only representation adapter. Temporary legacy compatibility
// is transient; no new persistent 176-byte receiver allocation is introduced.
#ifndef RB_UPT_RECEIVER_CODEC
#define RB_UPT_RECEIVER_CODEC
#include "upt_receiver_flags.hlsli"
#ifndef UPT_LEAN_IDENTITY
#define UPT_LEAN_IDENTITY 0
#endif
#ifndef UPT_RECEIVER_PUBLIC
#define UPT_RECEIVER_PUBLIC
#endif
UPT_RECEIVER_PUBLIC struct UptLegacyReceiverWords
{
    UPT_RECEIVER_PUBLIC uint4 header;
    UPT_RECEIVER_PUBLIC uint4 position;
    UPT_RECEIVER_PUBLIC uint4 geometry;
    UPT_RECEIVER_PUBLIC uint4 shading;
    UPT_RECEIVER_PUBLIC uint4 view;
    UPT_RECEIVER_PUBLIC uint4 diffuse;
    UPT_RECEIVER_PUBLIC uint4 specular;
    UPT_RECEIVER_PUBLIC uint4 emission;
    UPT_RECEIVER_PUBLIC uint4 motion;
    UPT_RECEIVER_PUBLIC uint4 material;
    UPT_RECEIVER_PUBLIC uint4 instance;
};

UPT_RECEIVER_PUBLIC bool UptReceiverSourceContract(UptLegacyReceiverWords source)
{
    return source.header.x == 2u && (source.header.y & ~15u) == 0u
        && source.view.w == 0u && source.specular.w == 0u;
}

// Version 2 relocates only ordinary live identity fields; it cannot provide a
// complete diagnostic receiver. Raw normals/view/alpha cutoff stay unchanged.
UPT_RECEIVER_PUBLIC uint UptReceiverLiveFlags(uint materialFlags, uint surfaceFlags)
{
    return ((materialFlags & 1u) << 9u)
        | ((surfaceFlags & 0x10000000u) >> 18u)
        | ((surfaceFlags & 0x00100000u) >> 9u)
        | ((materialFlags & 0x04000000u) >> 14u)
        | ((materialFlags & 0x08000000u) >> 14u);
}

UPT_RECEIVER_PUBLIC UptReceiverCommon UptReceiverEncodeCommon(
    UptLegacyReceiverWords source, uint writtenAttributes)
{
    UptReceiverCommon result;
    result.position = source.position;
    result.geometry = source.geometry;
    result.shading = source.shading;
    result.viewControl = source.view;
    // An unknown source flag is not silently admitted under a truncated mask.
    uint accepted = source.header.x == 2u && (source.header.y & ~15u) == 0u ? 16u : 0u;
    result.viewControl.w = 0x00010000u | (source.header.y & 15u) | accepted
        | (writtenAttributes & 0x000001e0u);
#if UPT_LEAN_IDENTITY
    result.shading.w = source.material.x;
    result.viewControl.w = 0x00020000u | (result.viewControl.w & 0x1ffu)
        | UptReceiverLiveFlags(source.material.z, source.header.w);
#endif
    result.diffuse = source.diffuse;
    result.specularClass = uint4(source.specular.xyz, source.material.w);
    return result;
}

UPT_RECEIVER_PUBLIC UptReceiverIdentity UptReceiverEncodeIdentity(UptLegacyReceiverWords source)
{
    UptReceiverIdentity result;
    result.material = uint4(source.material.xyz, source.header.w);
    result.instance = source.instance;
    return result;
}

UPT_RECEIVER_PUBLIC bool UptReceiverCommonValid(UptReceiverCommon receiver)
{
    uint control = receiver.viewControl.w;
    return ((control & UPT_RECEIVER_VERSION_MASK) >> 16u) == (UPT_LEAN_IDENTITY ? 2u : 1u) && (control & 17u) == 17u
        && all(isfinite(asfloat(receiver.position.xyz)))
        && all(isfinite(asfloat(receiver.geometry.xyz)))
        && all(isfinite(asfloat(receiver.shading.xyz)))
        && all(isfinite(asfloat(receiver.viewControl.xyz)));
}

// This complete compatibility operation requires actual optional inputs.
// Callers lacking an attribute must use a narrow accessor, not invent an ID.
UPT_RECEIVER_PUBLIC UptLegacyReceiverWords UptReceiverDecodeComplete(
    UptReceiverCommon receiver, uint4 motion, uint4 emission,
    UptReceiverIdentity identity, uint status)
{
    UptLegacyReceiverWords result;
    uint control = receiver.viewControl.w;
    uint version = ((control & UPT_RECEIVER_VERSION_MASK) >> 16u) == 1u && (control & 0x1f0u) == 0x1f0u ? 2u : 0u;
    result.header = uint4(version, control & 15u, status, identity.material.w);
    result.position = receiver.position;
    result.geometry = receiver.geometry;
    result.shading = receiver.shading;
    result.view = uint4(receiver.viewControl.xyz, 0u);
    result.diffuse = receiver.diffuse;
    result.specular = uint4(receiver.specularClass.xyz, 0u);
    result.emission = emission;
    result.motion = motion;
    result.material = uint4(identity.material.xyz, receiver.specularClass.w);
    result.instance = identity.instance;
    return result;
}
#undef UPT_RECEIVER_PUBLIC
#endif
