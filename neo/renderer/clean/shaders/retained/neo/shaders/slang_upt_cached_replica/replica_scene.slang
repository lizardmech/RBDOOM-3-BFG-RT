#ifdef RCP_COMMITTED_COMPARE
import upt_committed_compare;
#endif
#ifndef RCP_PREPARED_COMMITTED
#define RCP_PREPARED_COMMITTED 0
#endif
#ifndef RCP_COMMITTED_INTERFACE
#define RCP_COMMITTED_INTERFACE 0
#endif
#if RCP_COMMITTED_INTERFACE
import upt_committed_interface;
#if RCP_PREPARED_COMMITTED
#error The failed committed route and corrected interface are mutually exclusive.
#endif
#endif
#if RCP_PREPARED_COMMITTED
import upt_secondary_geometry;
import upt_secondary_material;
#endif
#if UPT_ORDINARY_GLASS || UPT_COMPILED_MERGED_RIGID
import upt_secondary_candidate;
#endif
import upt04_material_live_contract;
import upt04_material_set_live_probe;
// Thin CachedPaths adapter over Doom's prepared primary, material, geometry,
// alpha and inline-traversal services. No primary reconstruction or suffix load.
#ifndef RCP_RECEIVER_V1
#define RCP_RECEIVER_V1 0
#endif
import replica_types;
import upt_scene_contract;
import upt_scene_bindings;
import upt04_geometry_bindings;
import upt_sky_material;
import upt04_material_alpha_clip;
import replica_material;
#ifdef UPT_COMPILED_DECALS
import replica_weapon_gui_light;
#include "../../../../WorldScreenWeaponLayout.hlsli"
#endif
import replica_light;
import upt04_primary_surface_live_contract;
import upt04_initial_control;
import upt04_initial_work_contract;
import upt04_light_contract;
import upt04_initial_bindings;
import upt04_hit_contract;
import upt04_backend_rayquery;
import upt04_geometry_contract;
import upt04_geometry_decode;
import upt04_geometry_bindings;
import upt04_material_contract;
import upt04_material_primary_live;
#ifdef UPT_COMPILED_DECALS
import upt04_receiver_decals;
import upt_projected_decal_address;
#endif
import upt04_material_emission;
import upt05_material_set_openpbr;
import upt05_material_openpbr;
#if RCP_SKY_TERMINAL_FAST
import replica_sky_terminal;
#endif
#if RCP_RECEIVER_V1
import upt_receiver_contract;
import upt_receiver_images;
#include "../slang_upt_primary/upt_receiver_flags.hlsli"
#define UPT_ADAPTER_PUBLIC public
#define UPT_LEGACY_RECORD Upt04PrimarySurfaceRecord
#include "../slang_upt_primary/upt_receiver_legacy_adapter.hlsli"
#endif

// Native control extension, separate from the mandated 48-byte estimator
// settings and 96-byte persistent record. CPU counterpart asserts this layout.
public struct RcpNativeControls
{
    public float4 previousPreviousCameraAndHistoryCap;
    public uint4 policy; // max age, previous-light count, reflection domain, prior emissive-scale bits
    public float4 currentForwardTanX;
    public float4 currentLeftTanY;
    public float4 currentUp; // w is the banked spectrum spill row address (as bits)
    public float4 currentJitter;
#ifdef UPT_COMPILED_DECALS
    public RcpWeaponGuiLight weaponGuiLight;
    public uint4 effectCards;
#endif
};
public [[vk::binding(91, 0)]] ConstantBuffer<RcpNativeControls> gRcpNative;
#if RCP_CACHED_SKY
public uint RcpCachedSkyEpoch() { return asuint(gRcpNative.currentJitter.z); }
public bool RcpCachedSkyEnabled() { return (asuint(gRcpNative.currentJitter.w)&1u)!=0u; }
public bool RcpCachedSkySourceResponse() { return (asuint(gRcpNative.currentJitter.w)&2u)!=0u; }
public bool RcpCachedSkySelective() { return (asuint(gRcpNative.currentJitter.w)&4u)!=0u; }
public bool RcpSkySkipFreshCertificate() { return RcpCachedSkySelective()&&(asuint(gRcpNative.currentJitter.w)&8u)!=0u; }
public bool RcpSkySkipRevisionRecheck() { return RcpCachedSkySelective()&&(asuint(gRcpNative.currentJitter.w)&16u)!=0u; }
public bool RcpSkyActivitySnapshot() { return (asuint(gRcpNative.currentJitter.w)&32u)!=0u; }
public uint RcpSkyVisibilityEpoch() { return (asuint(gRcpNative.currentJitter.w)>>8u)&65535u; }
public bool RcpCachedSkyRadianceValid(RcpReservoir path)
{
    // Admission checks the donor before increment; age4 is its final valid
    // current-frame shift. It must not fail immediately after age3 admission.
    return RcpCachedSkyEnabled() && RcpPathWithinContinuationLimit(path)
        && path.rcPrim==RcpCachedSkyEpoch() && path.age<=4u;
}
public bool RcpCachedSkyValid(RcpReservoir path)
{
    return RcpCachedSkyRadianceValid(path) && (!RcpCachedSkySelective()
        || (path.ref.ids.w>>16u)==RcpSkyVisibilityEpoch());
}
public bool RcpStaticSkyAnchor(RcpSurface surface)
{
    // Profile4 publishes level geometry in the dynamic stream. Eligibility
    // follows decoded opaque/alpha non-skinned facts plus the CPU's unchanged
    // whole-scene certification, rather than requiring an empty static bank.
    return surface.valid && surface.ref.ids.y==0u && surface.cachedSkyAnchor;
}
#endif
public [[vk::binding(93, 0)]] StructuredBuffer<Upt04PrimarySurfaceRecord> gRcpPreviousPrimary;
public [[vk::binding(94, 0)]] Texture2DArray<uint4> gRcpPrimaryImage;
public [[vk::binding(95, 0)]] Texture2DArray<uint4> gRcpPreviousPrimaryImage;

public Upt04PrimarySurfaceRecord RcpLoadPrimaryImage(uint2 pixel, bool previous)
{
    Upt04PrimarySurfaceRecord record;
    record.header = (previous ? gRcpPreviousPrimaryImage[uint3(pixel, 0)] : gRcpPrimaryImage[uint3(pixel, 0)]);
    record.worldPositionAndViewDepth = asfloat(previous ? gRcpPreviousPrimaryImage[uint3(pixel, 1)] : gRcpPrimaryImage[uint3(pixel, 1)]);
    record.geometricNormalAndRoughness = asfloat(previous ? gRcpPreviousPrimaryImage[uint3(pixel, 2)] : gRcpPrimaryImage[uint3(pixel, 2)]);
    record.shadingNormalAndOpacity = asfloat(previous ? gRcpPreviousPrimaryImage[uint3(pixel, 3)] : gRcpPrimaryImage[uint3(pixel, 3)]);
    record.viewDirectionAndReserved = asfloat(previous ? gRcpPreviousPrimaryImage[uint3(pixel, 4)] : gRcpPrimaryImage[uint3(pixel, 4)]);
    record.albedoAndAlphaCutoff = asfloat(previous ? gRcpPreviousPrimaryImage[uint3(pixel, 5)] : gRcpPrimaryImage[uint3(pixel, 5)]);
    record.specularF0AndReserved = asfloat(previous ? gRcpPreviousPrimaryImage[uint3(pixel, 6)] : gRcpPrimaryImage[uint3(pixel, 6)]);
    record.emissiveAndHeight = asfloat(previous ? gRcpPreviousPrimaryImage[uint3(pixel, 7)] : gRcpPrimaryImage[uint3(pixel, 7)]);
    record.previousPositionOrMotion = asfloat(previous ? gRcpPreviousPrimaryImage[uint3(pixel, 8)] : gRcpPrimaryImage[uint3(pixel, 8)]);
    record.materialAndSurface = (previous ? gRcpPreviousPrimaryImage[uint3(pixel, 9)] : gRcpPrimaryImage[uint3(pixel, 9)]);
    record.instancePrimitiveObject = (previous ? gRcpPreviousPrimaryImage[uint3(pixel, 10)] : gRcpPrimaryImage[uint3(pixel, 10)]);
    return record;
}

public [[vk::binding(96, 0)]] RWTexture2D<float4> gRcpOutput;

public uint2 RcpDimensions()
{
    return uint2(gUpt04Control.renderWidth, gUpt04Control.renderHeight);
}

public bool RcpInside(int2 pixel)
{
    return all(pixel >= 0) && all(pixel < int2(RcpDimensions()));
}

public float3 RcpCamera(bool previous)
{
    if (previous)
        return 2.0f * float3(gUpt04Control.previousCameraOriginX,
            gUpt04Control.previousCameraOriginY, gUpt04Control.previousCameraOriginZ)
            - gRcpNative.previousPreviousCameraAndHistoryCap.xyz;
    return float3(gUpt04Control.primaryCameraOriginX,
        gUpt04Control.primaryCameraOriginY, gUpt04Control.primaryCameraOriginZ);
}
public float RcpHistoryCap() { return gRcpNative.previousPreviousCameraAndHistoryCap.w; }
public uint RcpMaxAge() { return gRcpNative.policy.x; }
public bool RcpReflectionDomain() { return (gRcpNative.policy.z & 1u) != 0u; }

#ifdef UPT_COMPILED_DECALS
public float RcpDecalPhysicalGain() { return max(gUpt04Control.emissiveScale,0.0); }

bool RcpFreshDecalEnabled()
{
    return RcpNativeEmissionEnabled() && RcpNativeDirectEnabled() &&
        gRcpSettings.depth!=0u && !RcpReflectionDomain();
}

uint2 RcpDecalSpillDirectory()
{
    const uint root=gUptDecalRows[0].x;
    if (root==0u) return 0u;
    const uint2 directory=gUptDecalRows[root].yz;
    return directory.y!=0u ? uint2(root+directory.x,directory.y) : uint2(0u);
}

uint2 RcpDecalCanonicalKey(uint instance,uint primitive)
{
    return (instance&0x800000u)!=0u ? uint2(0u,(instance&0x7fffffu)+primitive) :
        uint2(instance,primitive);
}

bool RcpDecalHasSpillRecord(uint instance,uint primitive)
{
    const uint2 table=RcpDecalSpillDirectory();
    const uint2 key=RcpDecalCanonicalKey(instance,primitive);
    uint lo=0u,hi=table.y;
    while (lo<hi) {
        const uint mid=(lo+hi)/2u;
        const uint2 other=gUptDecalRows[table.x+5u*mid].xy;
        if (other.x<key.x || (other.x==key.x && other.y<key.y)) lo=mid+1u;
        else hi=mid;
    }
    return lo<table.y && all(gUptDecalRows[table.x+5u*lo].xy==key);
}

uint2 RcpDecalCharts(uint instance,uint primitive,uint flags)
{
    if ((flags&15u)==2u) return uint2(0u,UptFindProjectedDecal(instance,primitive));
    const uint permanent=(flags&15u)==0u ? UptStaticTriangleDecalChart(flags) :
        UptFindBoundDecal(instance,primitive);
    const uint chartInstance=instance==0u ? 0x800000u : instance;
    return uint2(permanent,UptFindProjectedDecal(chartInstance,primitive));
}

UptReceiverDecal RcpDecalFromCharts(uint instance,uint primitive,uint flags,uint2 charts,
    float3 position,float3 towardViewer)
{
    UptReceiverDecal decal=(UptReceiverDecal)0;
    decal.multiplier=1.0;
    decal.decalTransmission=1.0;
    if ((flags&15u)==2u) return UptApplyProjectedDecal(decal,charts.y,position,towardViewer);
    if ((flags&15u)>1u) return decal;
    if (charts.x!=0u) decal=UptLoadReceiverDecal(charts.x,position);
    if (!decal.marked) {
        const uint screen=UptFindWorldScreen(instance,primitive,position,towardViewer);
        if (screen!=0u) decal=UptLoadReceiverDecal(screen,position,towardViewer);
    }
    return UptApplyProjectedDecal(decal,charts.y,position);
}

UptReceiverDecal RcpDecalAtEndpoint(uint instance,uint primitive,uint flags,
    float3 position,float3 towardViewer)
{
    const uint2 charts=(flags&15u)<=2u ? RcpDecalCharts(instance,primitive,flags) : uint2(0u);
    return RcpDecalFromCharts(instance,primitive,flags,charts,position,towardViewer);
}

UptReceiverDecal RcpWetDecalAtEndpoint(uint instance,uint primitive,uint flags,
    float3 position,float3 towardViewer,float3 normal,bool front,
    inout Upt04PreparedDirectMaterial material,out bool wet,bool onlyProjectedOrWet=false,
    bool terminalOnly=false)
{
    const uint2 charts=(flags&15u)<=2u ? RcpDecalCharts(instance,primitive,flags) : uint2(0u);
    wet=false;
    if (front && (flags&15u)<=1u && material.valid!=0u && (gUpt04Control.availabilityFlags&kUpt04LiquidPools)!=0u &&
        any(charts!=0u) && (material.reserved0&kUpt04MaterialAlphaTest)==0u) {
        wet=UptApplyLiquidPool(charts.x,charts.y,position,normal,towardViewer,
            gUpt04Control.logicalTextureCount,gUpt04MaterialSampler,material.baseColor,
            material.specularF0,material.roughness,material.normal);
        // Reflected and terminal hits evaluate ordinary GGX. Applying the
        // film follows material preparation, so restore its sampling floor.
        if (wet) material.roughness=max(material.roughness,0.02f);
    }
    // Permanent pigment only affects the first reflection or later scattering.
    // At a terminal hit still resolve projected artwork (including irises) and
    // any screen backing, where point coverage decides which layer is visible.
    if (terminalOnly && !wet && charts.x!=0u && charts.y==0u && !UptHasWorldScreen(instance,primitive))
        return (UptReceiverDecal)0;
    if (onlyProjectedOrWet && !wet && charts.y==0u) return (UptReceiverDecal)0;
    return RcpDecalFromCharts(instance,primitive,flags,charts,position,towardViewer);
}
#endif

public Upt04PrimarySurfaceRecord RcpNativePrimary(uint2 pixel, bool previous)
{
    RcpCount(4u);
#if RCP_RECEIVER_V1
#if UPT_REDUCED_BUFFERS
    return UptReceiverLegacy(UptReceiverLoadProduction(pixel, previous));
#else
    return UptReceiverLegacy(UptReceiverLoadComplete(pixel, previous));
#endif
#else
    if ((gRcpNative.policy.z & 2u) != 0u) return RcpLoadPrimaryImage(pixel, previous);
    uint index = pixel.y * gUpt04Control.renderWidth + pixel.x;
    return previous ? gRcpPreviousPrimary[index]
        : Upt04LoadPrimarySurfaceRecordFromBuffer(index);
#endif
}

public bool RcpPreviousPosition(Upt04PrimarySurfaceRecord primary, out float3 position)
{
    position = primary.worldPositionAndViewDepth.xyz;
    if (!Upt04PrimarySurfaceRecordValid(primary)) return false;
    if (RcpReflectionDomain())
    {
        position = primary.previousPositionOrMotion.xyz;
        return primary.previousPositionOrMotion.w >= 0.5f && all(isfinite(position));
    }
    if (Upt04PrimarySurfaceRequiresObjectMotion(primary))
    {
        if (!Upt04PrimarySurfaceHasValidObjectMotion(primary)) return false;
        position = primary.previousPositionOrMotion.xyz;
    }
    return all(isfinite(position));
}

public RcpSurface RcpSurfaceFromPrimary(Upt04PrimarySurfaceRecord primary, uint pixelIndex,
    out Upt04PreparedDirectMaterial material)
{
    material = (Upt04PreparedDirectMaterial)0;
    RcpSurface surface = (RcpSurface)0;
    surface.pixelIndex = pixelIndex;
    surface.prim = ~0u;
    if (!Upt04PrimarySurfaceRecordValid(primary)) return surface;
    material = Upt04PreparePrimaryDirectProbe(primary);
    surface.pos = primary.worldPositionAndViewDepth.xyz;
    surface.ngOct = RcpPackOct(primary.geometricNormalAndRoughness.xyz);
    surface.ng = RcpUnpackOct(surface.ngOct);
    surface.ns = RcpUnpackOct(RcpPackOct(primary.shadingNormalAndOpacity.xyz));
    surface.wo = primary.viewDirectionAndReserved.xyz;
#ifdef UPT_COMPILED_DECALS
    surface.decal = material.decal;
    surface.freshDecalReceiver = (primary.materialAndSurface.z&0x40000u)==0u;
#endif
    surface.albedo = material.baseColor;
    surface.F0 = material.specularF0;
    surface.roughness = sqrt(material.roughness * material.roughness);
    surface.deltaPrimary = material.valid != 0u && RcpNativeDirectEnabled() &&
        RcpNativeEmissionEnabled() && gRcpSettings.depth != 0u && !RcpReflectionDomain() &&
        RcpMirrorEligible(primary.geometricNormalAndRoughness.w, primary.materialAndSurface.z, surface.F0);
    material.deltaPrimary = uint(surface.deltaPrimary);
    surface.pSpec = surface.deltaPrimary ? 0.0f : Upt05OpenPbrSpecularProbability(surface.F0, material.roughness);
    surface.viewDepth = primary.worldPositionAndViewDepth.w;
    surface.valid = material.valid != 0u;
    surface.previousPositionValid = RcpPreviousPosition(primary, surface.previousPos);
    return surface;
}

public RcpSurface RcpSurfaceFromPrimary(Upt04PrimarySurfaceRecord primary, uint pixelIndex)
{
    Upt04PreparedDirectMaterial material;
    return RcpSurfaceFromPrimary(primary, pixelIndex, material);
}

public RcpSurface RcpPrimary(uint2 pixel, bool previous)
{
    return RcpSurfaceFromPrimary(RcpNativePrimary(pixel, previous),
        pixel.y * gUpt04Control.renderWidth + pixel.x);
}

// Normal-directed scale-aware launch from document 02, section 7. Transport
// positions remain the unmodified true surface positions in the caller.
public float3 RcpOffset(float3 position, float3 normal, float3 direction)
{
    return Upt04OffsetRayEndpoint(position, normal, direction);
}

#if RCP_CACHED_SKY
uint RcpWorldSkyEndpoint(Upt04GeometryHitSurface geometry)
{
    uint count,stride;gUptSkyMaterials.GetDimensions(count,stride);
    if(geometry.valid==0u||(geometry.triangleClassAndFlags&0xffu)!=0u
        ||geometry.materialIndex>=min(count,65535u))return ~0u;
    UptSkyMaterialRecord sky=gUptSkyMaterials[geometry.materialIndex];
    // A material identity suffices only for direction-only world emission.
    if((sky.flags&3u)!=3u||sky.vertexMode!=0u)return ~0u;
    return geometry.materialIndex+1u;
}
public bool RcpSkySuffixVisible(float3 position,float3 normal,uint directionCode,uint endpoint)
{
    RcpLWSuffix();
    float3 direction=RcpUnpackOct(directionCode);
    Upt04TraceRequest ray;
    ray.origin=RcpOffset(position,normal,direction);ray.direction=direction;
    ray.tMin=1.e-5f;ray.tMax=1.e30f;
    // Full nearest-hit alpha-aware query: accept-first cannot identify sky.
    RcpReuseInput(3u); // Temporal admission only; Initial has no active counter context.
    Upt04HitFacts hit=Upt04TraceRayQuery(ray);
    if(endpoint==0u)return hit.status==kUpt04HitMiss;
    if(hit.status!=kUpt04HitTriangle||!Upt04SkyHitEmits(hit.frontFace))return false;
#if RCP_COMMITTED_INTERFACE
    Upt04GeometryHitSurface geometry=UptCommittedDecode(hit);
#else
    Upt04GeometryHitSurface geometry=Upt04DecodeGeometryHit(hit);
#endif
    return RcpWorldSkyEndpoint(geometry)==endpoint;
}
public bool RcpRevalidateSkyHistory(inout RcpReservoir path)
{
    if(!RcpCachedSkySelective()||(path.ref.ids.w>>16u)==RcpSkyVisibilityEpoch())return true;
    // Explicit approximation: accept historical suffix occlusion across revisions.
    // Temporal admission already checked radiance/age; root visibility is unchanged.
    if(RcpSkySkipRevisionRecheck()) {
        path.ref.ids.w=(path.ref.ids.w&65535u)|(RcpSkyVisibilityEpoch()<<16u);
        return true;
    }
    RcpSkyPerfAt(2u,2u);
    if(!RcpSkySuffixVisible(path.rcPos,RcpUnpackOct(path.rcNormalOct),path.rcWiPacked,path.ref.ids.w&65535u)) { RcpSkyPerfAt(2u,3u);return false; }
    path.ref.ids.w=(path.ref.ids.w&65535u)|(RcpSkyVisibilityEpoch()<<16u);
    return true;
}
#endif

uint RcpLayeredStage(uint instanceId, uint materialIndex)
{
#if UPT_COMPILED_MERGED_RIGID
    if (UptLayeredStaticInstance(instanceId)) return UptAreaLayeredStage(materialIndex);
    if (instanceId >= 2u && instanceId - 2u < Upt04RigidInstanceCount()) {
        const uint offset = (instanceId - 2u) * kUpt04RigidRouteUint4Stride;
        const uint encoded = gUpt04RigidInstanceWords[offset + 2u].w;
        if (encoded != 0u && encoded - 1u < gUptScene.instanceCount) {
            const UptSceneInstance instance = gUptSceneInstances[encoded - 1u];
            if (instance.legacyCustomInstanceId == instanceId && instance.geometryCount != 0u)
                return UptRigidLayeredStage(instance, materialIndex);
        }
    }
#endif
    return kUptSceneAbsent;
}

bool RcpSuppressArtworkDiffuse(uint instanceId, uint materialIndex, Upt04SmokeMaterialRecord response)
{
    if ((response.flags & kUptMaterialAdditiveArtwork) == 0u || !(gUpt04Control.emissiveScale > 0.0f))
        return false;
#if UPT_COMPILED_MERGED_RIGID
    if ((response.padding1 & kUptArtworkBoundPower) != 0u)
        return UptArtworkStagePowered(RcpLayeredStage(instanceId, materialIndex), materialIndex);
#endif
    return (response.padding1 & kUptArtworkConstantPower) != 0u;
}

float3 RcpEntityEmitterTint(uint instanceId, uint materialIndex, uint flags)
{
    uint index = kUptSceneAbsent;
    uint expectedKind = 0u;
    uint skinIndex = 0u;
    if (Upt04SkinnedInstanceInRange(instanceId, skinIndex))
    {
        const uint wordBase = skinIndex * kUpt04SkinnedRouteUint4Stride;
        const uint encoded = gUpt04SkinnedRouteWords[wordBase + 2u].w;
        if (encoded == 0u) return float3(0.0f);
        index = encoded - 1u;
        expectedKind = 3u;
    }
    else if (instanceId >= 2u && instanceId - 2u < Upt04RigidInstanceCount())
    {
        const uint wordBase = (instanceId - 2u) * kUpt04RigidRouteUint4Stride;
        const uint encoded = gUpt04RigidInstanceWords[wordBase + 2u].w;
        if (encoded == 0u) return float3(0.0f);
        index = encoded - 1u;
        expectedKind = 2u;
    }
    else
    {
        return float3(0.0f);
    }
    if (index >= gUptScene.instanceCount)
        return float3(0.0f);
    const UptSceneInstance instance = gUptSceneInstances[index];
    if(instance.legacyCustomInstanceId != instanceId || instance.instanceKind != expectedKind ||
        instance.geometryCount == 0u) return float3(0.0f);
#if UPT_COMPILED_MERGED_RIGID
    if ((flags & kUptMaterialRigidConditionalEmitter) != 0u) {
        float3 rgb;
        UptRigidConditionalRgb(instance, materialIndex, rgb);
        return rgb;
    }
#endif
    return UptSceneRigidEmitterTint(instance);
}

public bool RcpResolveTransportTriangle(uint instance, uint primitive, out Upt04ResolvedTriangle triangle)
{
#if UPT_COMPILED_MERGED_RIGID
    if (instance >= 2u && instance - 2u < Upt04RigidInstanceCount()) {
        const uint slot = instance - 2u;
        if (Upt04LoadRigidMaterialAndTriangleCount(slot).x == kUpt04InvalidIdentity) {
            // The rigid route stores the accepted draw ordinal plus one. Merged
            // primitive materials are in the candidate table, outside the static
            // material-index stream used by the generic triangle resolver.
            triangle = (Upt04ResolvedTriangle)0;
            const uint wordBase = slot * kUpt04RigidRouteUint4Stride;
            const uint encoded = gUpt04RigidInstanceWords[wordBase + 2u].w;
            UptCandidateReceipt receipt;
            if (encoded == 0u ||
                !UptCandidateResolveCommitted(encoded - 1u, 0u, primitive, instance,
                    primitive, gUpt04Control.materialCount, receipt) ||
                receipt.pool != 2u || receipt.materialIndex >= gUpt04Control.materialCount)
                return false;
            if (!Upt04LoadRigidTriangle(instance, primitive, triangle, receipt.materialIndex))
                return false;
            triangle.triangleClassAndFlags = receipt.triangleClass;
            return true;
        }
    }
#endif
    Upt04HitFacts address = (Upt04HitFacts)0;
    address.status = kUpt04HitTriangle;
    address.instanceId = instance;
    address.primitiveId = primitive;
    return Upt04ResolveTriangle(address, triangle);
}

// The same canonical primitive and bank must drive the initial ray and
// every seed replay. Screen backing uses this contract for the same reason.
public Upt04GeometryHitSurface RcpDecodeScatter(Upt04HitFacts hit)
{
    Upt04ResolvedTriangle triangle;
    if (hit.status != kUpt04HitTriangle || hit.geometryId != 0u ||
        !RcpResolveTransportTriangle(hit.instanceId, hit.primitiveId, triangle))
        return (Upt04GeometryHitSurface)0;
    return Upt04BuildGeometryHitSurface(triangle, hit.barycentrics, hit.frontFace);
}

public bool RcpTraceScatter(RcpSurface source, float3 sampledDirection,
    out RcpSurface next, out float3 trueDirection, out float distance, bool nativeEvents = false,
    bool terminalOnly = false)
{
    next = (RcpSurface)0;
    next.prim = ~0u;
    next.pixelIndex = ~0u;
#if RCP_CACHED_SKY
    next.skyEndpoint=~0u;
#endif
    trueDirection = sampledDirection;
    distance = 0.0f;
    Upt04TraceRequest ray;
    ray.origin = RcpOffset(source.pos, source.ng, sampledDirection);
    ray.direction = sampledDirection;
    ray.tMin = 1.0e-5f;
    ray.tMax = 1.0e30f;
    RcpSkyPerfScatter();
    RcpReuseScatter();
    RcpLWScatter();
    RcpCount(1u);
    RcpSkyCount(4u);
#if RCP_PREPARED_COMMITTED
    uint3 committedLocation;
    Upt04HitFacts hit=Upt04TraceRayQueryProofWithLocation(ray,true,false,Upt04NoVisibilityIgnore(),true,committedLocation);
#else
    Upt04HitFacts hit = Upt04TraceRayQuery(ray);
#endif
    if (nativeEvents && hit.status == kUpt04HitMiss)
    {
        RcpSkyPerfTerminal(2u);
        RcpReuseTerminal(1u);
        RcpSkyCount(6u);
        next.nativeTerminal = true;
#if RCP_CACHED_SKY
        next.skyEndpoint=0u;
#endif
        next.nativeEmission = Upt04SampleSkyEnvironment(sampledDirection);
        return true;
    }
    if (hit.status != kUpt04HitTriangle) return false;
    RcpLWDecode(1u);
#if !RCP_SKY_TERMINAL_COMPARE
    RcpSkyCount(5u);
#endif
#ifdef RCP_INITIAL_ROUTE_COUNTS
    // Count full scatter reconstruction, separately from programmable candidates.
    // Same route precedence as Upt04ResolveTriangle; never changes hit facts.
    uint workSkin;
    bool workBucket = Upt04StaticBucketRouteAvailable()
        && (hit.instanceId & ~kUpt04ShaderInstanceMask) == 0u
        && (hit.instanceId & kUpt04StaticBucketInstanceBit) != 0u;
    uint workRoute = workBucket ? 1u : hit.instanceId == 0u ? 0u
        : hit.instanceId == 1u ? 2u
        : Upt04SkinnedInstanceInRange(hit.instanceId, workSkin) ? 4u
        : (hit.instanceId >= 2u && hit.instanceId - 2u < Upt04RigidInstanceCount()) ? 3u : 5u;
    UptCandidateWorkWord(56u + workRoute);
#endif
#ifdef RCP_CANDIDATE_WORK
    UptCandidateWorkReconstruct();
#endif
#if RCP_COMMITTED_INTERFACE
    Upt04GeometryHitSurface geometry=UptCommittedDecode(hit);
#elif RCP_PREPARED_COMMITTED
    Upt04GeometryHitSurface geometry=UptSecondaryDecode(hit,committedLocation);
#else
    Upt04GeometryHitSurface geometry = RcpDecodeScatter(hit);
#endif
#ifdef RCP_COMMITTED_COMPARE
    UptCommittedGeometryCompare(Upt04DecodeGeometryHit(hit),geometry);
#endif
#ifdef RCP_INITIAL_ROUTE_COUNTS
    UptCandidateWorkWord(geometry.valid != 0u ? 62u : 63u);
#endif
    if (geometry.valid == 0u) return false;
    RcpLWDecode(2u);
    // The native preparation consumes the traced direction first. Only then
    // replace the transport view by the direction between true positions.
    RcpCount(5u);
    RcpLWDecode(0u);
#if RCP_COMMITTED_INTERFACE
    Upt04PreparedDirectMaterial material=UptCommittedPrepare(geometry,-sampledDirection);
#elif RCP_PREPARED_COMMITTED
    Upt04SmokeMaterialRecord response=UptSecondaryLoadResponse(geometry.materialIndex);
    Upt04PreparedDirectMaterial material=UptSecondaryPrepare(geometry,-sampledDirection,response);
#else
    if (geometry.materialIndex >= gUpt04Control.materialCount) return false;
    uint responseIndex = geometry.materialIndex;
    Upt04SmokeMaterialRecord response = Upt04LoadMaterialRecord(responseIndex);
#if UPT_COMPILED_MERGED_RIGID
    if (UptOpaqueFlow(response.flags)) {
        if (responseIndex >= gUptScene.responseCount) return false;
        geometry.texCoord = UptFlowUv(UptFlowRecord(gUptSceneResponses[responseIndex].alphaTextureWidth),
            geometry.texCoord,geometry.normalTexCoord);
    }
    if ((response.flags & kUptMaterialUnitAlphaLightBody) != 0u) {
        // This is a front-facing, unlit native picture. The current bank
        // certifies unit alpha. It has no scatter or finite emitter proposal.
        if (!nativeEvents || hit.instanceId < 2u || hit.instanceId - 2u >= Upt04RigidInstanceCount())
            return false;
        const uint slot = hit.instanceId - 2u;
        const uint encoded = gUpt04RigidInstanceWords[slot * kUpt04RigidRouteUint4Stride + 2u].w;
        float4 color;
        if (encoded == 0u || !UptCandidateBodyColor(encoded - 1u, hit.instanceId,
                geometry.materialIndex, hit.frontFace != 0u, color)) return false;
        bool absent;
        if (RcpHitLight(hit, absent) != ~0u || !absent) return false;
        const uint image = response.emissiveTextureIndex;
        if (image >= gUpt04Control.logicalTextureCount) return false;
        uint w, h;
        gUpt04MaterialTextures[NonUniformResourceIndex(image)].GetDimensions(w,h);
        if (w == 0u || h == 0u) return false;
        const float2 inset = 0.5f / float2(w,h);
        float4 texel;
        const float2 pictureUv = response.padding0 == 2u ? geometry.texCoord
            : clamp(geometry.texCoord, inset, 1.0f-inset);
        if (!Upt04AlphaClipSampleTexture(image, pictureUv, texel))
            return false;
        const float3 delta = geometry.position - source.pos;
        distance = length(delta);
        if (!(distance > 0.0f) || !isfinite(distance)) return false;
        trueDirection = delta / distance;
        next.pos = geometry.position;
        next.unlitSurface = true;
        next.nativeEmission = response.padding0 != 0u ? UptUnlitPictureLinear(texel.rgb)
            : color.rgb * texel.rgb;
        return true;
    }
    if ((response.flags & kUptMaterialRigidInteractionSwitch) != 0u) {
        UptSceneDynamicStage row;
        if (UptLoadLayeredStage(RcpLayeredStage(hit.instanceId, geometry.materialIndex),
                                geometry.materialIndex, row)) {
            const uint activeResponse = UptLayeredInteractionResponse(row, geometry.materialIndex);
            if (activeResponse < gUpt04Control.materialCount && activeResponse != geometry.materialIndex) {
                responseIndex = activeResponse;
                response = Upt04LoadMaterialRecord(responseIndex);
            }
        }
    }
#endif
    // This later hit cannot scatter again or certify a reusable zero.
    // Keep emission, dissolve and light lookup on the original hit.
    Upt04PreparedDirectMaterial material = (Upt04PreparedDirectMaterial)0;
    if (terminalOnly) {
        material.reserved0 = response.flags;
        material.normal = geometry.geometricNormal;
    } else {
        material = Upt04PrepareSecondaryResponse(geometry, -sampledDirection, response, responseIndex,
            RcpSuppressArtworkDiffuse(hit.instanceId, geometry.materialIndex, response));
    }
#endif
#ifdef RCP_COMMITTED_COMPARE
#if RCP_COMMITTED_INTERFACE
    Upt04SmokeMaterialRecord response=UptSecondaryLoadResponse(geometry.materialIndex);
#endif
    UptCommittedMaterialCompare(geometry,-sampledDirection,response,material);
#endif
    float3 segment = geometry.position - source.pos;
    distance = length(segment);
    if (!(distance > 0.0f) || !isfinite(distance)) return false;
    trueDirection = segment / distance;
    next.pos = geometry.position;
#if RCP_SKY_TERMINAL_FAST
    // The focused revision shares the original geometry/material/true-direction
    // path. It only skips transient attributes unused after a native sky
    // terminal. No committed receipt, metadata retry or geometry fallback exists.
    bool skyTerminal=RcpIsSkyTerminal(nativeEvents,material.reserved0);
    if(!skyTerminal)
    {
#endif
    next.ngOct = RcpPackOct(geometry.geometricNormal);
    next.ng = RcpUnpackOct(next.ngOct);
    next.wo = -trueDirection;
#ifdef UPT_COMPILED_DECALS
    // The Doom-authored front is cross(ac,ab). Undo the hardware-side
    // normal flip before testing it for the physical decal endpoint.
    const float3 authoredNormal=hit.frontFace!=0u ? -geometry.geometricNormal : geometry.geometricNormal;
    next.firstHitDecalFront=dot(authoredNormal,next.wo)>0.0;
    bool wet;
    next.decal=RcpWetDecalAtEndpoint(hit.instanceId,hit.primitiveId,geometry.triangleClassAndFlags,
        next.pos,next.wo,geometry.geometricNormal,next.firstHitDecalFront,material,wet,false,terminalOnly);
    next.freshDecalOwned=nativeEvents && source.freshDecalReceiver && next.firstHitDecalFront &&
        (material.reserved0&kUpt04MaterialAlphaTest)==0u &&
        any(next.decal.physicalAdditive>0.0) && RcpFreshDecalEnabled() &&
        RcpDecalHasSpillRecord(hit.instanceId,hit.primitiveId);
#endif
    next.ns = RcpUnpackOct(RcpPackOct(material.normal));
    next.albedo = material.baseColor;
    next.F0 = material.specularF0;
    next.roughness = sqrt(material.roughness * material.roughness);
    next.pSpec = Upt05OpenPbrSpecularProbability(next.F0, material.roughness);
    next.valid = material.valid != 0u;
#if RCP_SKY_TERMINAL_FAST
    }
    if(skyTerminal) next.wo=-trueDirection;
#endif
    next.viewDepth = 1.0f;
    next.ref.ids = uint4(hit.instanceId, hit.geometryId, hit.primitiveId, 0u);
#if RCP_CACHED_SKY
    uint skySkin;
    bool skyNonSkinned=!Upt04SkinnedInstanceInRange(hit.instanceId,skySkin);
    uint skyClass=geometry.triangleClassAndFlags & 0xffu;
    next.cachedSkyAnchor=skyNonSkinned
        && (skyClass==0u || skyClass==kUpt04SurfaceClassRigidEntity)
        // Only view-independent destination normals have a retained mapping.
        // A future material provider that bends its normal must use replay.
        && dot(material.normal,Upt05OpenPbrSafeNormalize(geometry.shadingNormal,
            geometry.geometricNormal))>0.999999f;
    if(RcpCachedSkySelective()) {
        uint count,stride;gUptSkyMaterials.GetDimensions(count,stride);
        next.cachedSkyAnchor=next.cachedSkyAnchor&&skyClass==0u
            &&geometry.materialIndex<count&&(gUptSkyMaterials[geometry.materialIndex].flags&8u)!=0u;
    }
#endif
    next.ref.bary = float4(hit.barycentrics, 0.0f, 0.0f);
    bool noNeeSupport;
    next.prim = RcpHitLight(hit, noNeeSupport);
    // Keep the light endpoint at the art hit and also permit its BSDF to scatter.
    next.opaqueEmitter = (material.reserved0 & (kUptMaterialOpaqueEmitter | kUptMaterialAdditiveArtwork)) != 0u;
    next.animatedSurface = (material.reserved0 & kUptMaterialAnimatedUv) != 0u;
#ifdef UPT_COMPILED_DECALS
    // Compact reconnection anchors retain a single shading normal and response.
    next.animatedSurface = next.animatedSurface || next.decal.marked || wet;
#endif
    next.cachedSkyAnchor = next.cachedSkyAnchor && !next.animatedSurface;
#if UPT_COMPILED_MERGED_RIGID
    if ((material.reserved0 & kUptMaterialSkinnedDissolve) != 0u) {
        uint skinIndex;
        if (Upt04SkinnedInstanceInRange(hit.instanceId, skinIndex)) {
            const uint encoded = gUpt04SkinnedRouteWords[skinIndex * kUpt04SkinnedRouteUint4Stride + 2u].w;
            if (encoded != 0u && encoded - 1u < gUptScene.instanceCount) {
                const UptSceneInstance instance = gUptSceneInstances[encoded - 1u];
                UptDissolve burn;
                if (instance.legacyCustomInstanceId == hit.instanceId &&
                    UptSkinnedDissolveState(instance, geometry.materialIndex, burn)) {
                    next.animatedSurface = true;
                    next.cachedSkyAnchor = false;
                    float4 texel;
                    if (Upt04AlphaClipSampleTexture(burn.image, UptDissolveUv(geometry.texCoord, burn), texel) &&
                        UptSkinnedDissolvePart(texel.a, burn.cutoffs) == 2u) {
                        // This replacement color is a terminal hit, never a
                        // light-table emitter or a retained scattering anchor.
                        next.valid = false;
                        next.unlitSurface = true;
                        if (nativeEvents) next.nativeEmission = UptUnlitPictureLinear(texel.rgb);
                        return true;
                    }
                }
            }
        }
    }
#endif
    if(next.prim!=~0u)RcpReuseTerminal(3u); // A finite emitter can also be a scattering surface.
    if (nativeEvents)
    {
        next.nativeTerminal = (material.reserved0 & kUpt04MaterialSkyEnvironment) != 0u;
        if(next.nativeTerminal) { RcpSkyCount(7u);RcpSkyPerfTerminal(1u);RcpReuseTerminal(2u); }
        // Finite light-table emitters retain their existing MIS/endpoint class.
        // Only additional native support evaluates physical emission here.
        if (next.nativeTerminal || (noNeeSupport && next.prim == ~0u && (material.reserved0 & kUpt04MaterialEmissive) != 0u))
        {
#if RCP_COMMITTED_INTERFACE
            Upt04MaterialEmissionEvaluation emission=UptCommittedEmission(geometry.materialIndex,geometry.triangleClassAndFlags,geometry.texCoord);
#elif RCP_PREPARED_COMMITTED
            Upt04MaterialEmissionEvaluation emission=UptSecondaryEmission(geometry.materialIndex,
                geometry.triangleClassAndFlags,geometry.texCoord,float2(0),float2(0),response);
#else
            Upt04MaterialEmissionEvaluation emission = Upt05OpenPbrMaterialSet.EvaluateEmissiveEndpoint(
                geometry.materialIndex, geometry.triangleClassAndFlags,
                (material.reserved0 & kUptMaterialLayeredEmitter) != 0u
                    ? RcpLayeredStage(hit.instanceId, geometry.materialIndex) : kUptSceneAbsent,
                (material.reserved0 & (kUptMaterialRigidEmitterTint | kUptMaterialRigidConditionalEmitter)) != 0u
                    ? RcpEntityEmitterTint(hit.instanceId, geometry.materialIndex, material.reserved0) : float3(0.0f),
                geometry.texCoord, float2(0), float2(0));
#endif
            if (emission.valid != 0u) next.nativeEmission = emission.radiance;
            if(!next.nativeTerminal && any(next.nativeEmission>0))RcpReuseTerminal(3u);
            if (next.nativeTerminal) {
                float3 evaluated;
                float3 skyDirection=sampledDirection;
                uint skyTransform=(geometry.triangleClassAndFlags&0xffu)==0u?0u:2u;
#if RCP_COMMITTED_INTERFACE
                if(hit.instanceId>=gUptCommitted.firstSkinID&&hit.instanceId-gUptCommitted.firstSkinID<gUptCommitted.skinCount)skyTransform=3u;
                else if(hit.instanceId>=2u&&hit.instanceId-2u<gUptCommitted.rigidCount) {
                    UptCommittedRigid transform=gUptCommittedRigid[hit.instanceId-2u];
                    if(transform.sourceCustomID==hit.instanceId) {
                        skyDirection=transform.row0.xyz*sampledDirection.x+transform.row1.xyz*sampledDirection.y+transform.row2.xyz*sampledDirection.z;
                        skyTransform=1u;
                    } else skyTransform=3u;
                }
#else
                // The alternate ABI has no certified material-instance receipt.
                if(skyTransform!=0u)skyTransform=3u;
#endif
                uint status=UptSkyEvaluate(geometry.materialIndex,skyDirection,skyTransform,geometry.vertexColor,
                    gUpt04Control.skyBrightness,gUpt04MaterialSampler,evaluated);
                next.skyReplayOnly=status==1u;
                if(status==1u)RcpSkyPerfTerminal(3u);
#if RCP_CACHED_SKY
                if(status==2u)next.skyEndpoint=RcpWorldSkyEndpoint(geometry);
#endif
                if(status==2u)next.nativeEmission=evaluated;
                else next.nativeEmission*=Upt04SampleSkyEnvironment(sampledDirection);
                if(!Upt04SkyHitEmits(hit.frontFace))next.nativeEmission=float3(0);
            }
        }
    }
    return true;
}

public bool RcpVisible(float3 from, float3 fromNormal, float3 to, float3 toNormal,
    bool emitterShadow = false, bool finiteLightSegment = false, bool offsetTarget = true,
    bool viewmodelVisibility = false)
{
    float3 start = RcpOffset(from, fromNormal, to - from);
    float3 end = offsetTarget ? RcpOffset(to, toNormal, from - to) : to;
    float3 segment = end - start;
    float distance = length(segment);
    if (distance < 1.0e-5f) return false;
    Upt04TraceRequest ray;
    ray.origin = start;
    ray.direction = segment / distance;
    ray.tMin = 1.0e-5f;
    ray.tMax = max(1.0e-5f, distance - 1.0e-5f);
    // Single accept-first traversal, native alpha handling, no endpoint retry
    // or triangle reconstruction in an ordinary visibility query.
    RcpCount(2u);
    RcpReuseVisibility();
    RcpLWVisibility();
    return Upt04TraceRayQueryProof(ray, false, true,
        Upt04NoVisibilityIgnore(), true, emitterShadow, finiteLightSegment, viewmodelVisibility).status != kUpt04HitTriangle;
}

public bool RcpNativeEligible(Upt04PrimarySurfaceRecord current,
    Upt04PrimarySurfaceRecord previous, float expectedDepth)
{
    // The supplied native similarity helper has an extra 1e-4 roughness
    // denominator floor. The selected reference has none, so perform this
    // small comparison on the same prepared native material values here.
    float currentRoughness = current.geometricNormalAndRoughness.w;
    float previousRoughness = previous.geometricNormalAndRoughness.w;
    bool materialMatch = abs(currentRoughness - previousRoughness)
            <= 0.5f * max(currentRoughness, previousRoughness)
        && abs(RcpLuminance(current.specularF0AndReserved.xyz)
            - RcpLuminance(previous.specularF0AndReserved.xyz)) <= 0.25f
        && abs(RcpLuminance(current.albedoAndAlphaCutoff.xyz)
            - RcpLuminance(previous.albedoAndAlphaCutoff.xyz)) <= 0.25f;
    return ((current.materialAndSurface.z | previous.materialAndSurface.z) & kUptMaterialAnimatedUv) == 0u
#ifdef UPT_COMPILED_DECALS
        && ((current.materialAndSurface.w | previous.materialAndSurface.w)&kUptProjectedDecalMask)==0u
#endif
        && ((current.materialAndSurface.w ^ previous.materialAndSurface.w)&kUptOpaqueDecalChartMask)==0u
#ifdef UPT_COMPILED_DECALS
        && ((current.materialAndSurface.w&kUptOpaqueDecalChartMask)>>16u)<kUptScreenFirstChart
        && ((previous.materialAndSurface.w&kUptOpaqueDecalChartMask)>>16u)<kUptScreenFirstChart
#endif
        && Upt04PrimarySurfaceRecordValid(current)
        && Upt04PrimarySurfaceRecordValid(previous)
        && abs(previous.worldPositionAndViewDepth.w - expectedDepth)
            <= 0.1f * max(abs(expectedDepth), 1.0e-4f)
        && dot(current.geometricNormalAndRoughness.xyz,
            previous.geometricNormalAndRoughness.xyz) > 0.5f
        && materialMatch;
}

public bool RcpEligible(RcpSurface current, RcpSurface previous, float expectedDepth)
{
    float roughnessScale = max(current.roughness, previous.roughness);
    return current.valid && previous.valid
        && abs(previous.viewDepth - expectedDepth) <= 0.1f * max(abs(expectedDepth), 1.0e-4f)
        && dot(current.ng, previous.ng) > 0.5f
        && abs(current.roughness - previous.roughness) <= 0.5f * roughnessScale
        && abs(RcpLuminance(current.F0) - RcpLuminance(previous.F0)) <= 0.25f
        && abs(RcpLuminance(current.albedo) - RcpLuminance(previous.albedo)) <= 0.25f;
}

public bool RcpHistoryProjection(Upt04PrimarySurfaceRecord primary,
    out int2 pixel, out float expectedDepth)
{
    pixel = int2(-1, -1);
    expectedDepth = 0.0f;
    float3 previousPosition;
    if (!RcpPreviousPosition(primary, previousPosition)) return false;
    float3 previousCamera = float3(gUpt04Control.previousCameraOriginX,
        gUpt04Control.previousCameraOriginY, gUpt04Control.previousCameraOriginZ);
    float3 delta = previousPosition - previousCamera;
    float3 forward = float3(gUpt04Control.previousCameraForwardX,
        gUpt04Control.previousCameraForwardY, gUpt04Control.previousCameraForwardZ);
    float3 left = float3(gUpt04Control.previousCameraLeftX,
        gUpt04Control.previousCameraLeftY, gUpt04Control.previousCameraLeftZ);
    float3 up = float3(gUpt04Control.previousCameraUpX,
        gUpt04Control.previousCameraUpY, gUpt04Control.previousCameraUpZ);
    float forwardDistance = dot(delta, forward);
    if (!(forwardDistance > 0.0f) || !(gUpt04Control.previousCameraTanX > 0.0f)
        || !(gUpt04Control.previousCameraTanY > 0.0f)) return false;
    float2 projected = float2(dot(delta, left) / (forwardDistance * gUpt04Control.previousCameraTanX),
        dot(delta, up) / (forwardDistance * gUpt04Control.previousCameraTanY));
    projected = (1.0f - projected) * 0.5f * float2(RcpDimensions())
        + gUpt04Control.previousCameraJitterPixels;
    expectedDepth = length(delta); // native prepared primary stores ray distance
    if (!all(isfinite(projected)) || !isfinite(expectedDepth)) return false;
    pixel = int2(floor(projected));
    return true;
}

public bool RcpHistoryProjection(uint2 pixel, out int2 previousPixel, out float expectedDepth)
{
    return RcpHistoryProjection(RcpNativePrimary(pixel, false), previousPixel, expectedDepth);
}

public int2 RcpPermuteFallback(int2 pixel, uint uniformHash)
{
    // Existing native permutation behavior, expressed as reflection inside
    // shifted four-pixel blocks. This is an involution for negative indices too.
    int2 shift = int2(uniformHash & 3u, (uniformHash >> 2u) & 3u);
    int2 shifted = pixel + shift;
    int2 local = shifted & int2(3, 3);
    return shifted + int2(3, 3) - 2 * local - shift;
}

public bool RcpAnchorValid(RcpRef reference)
{
    // Address checks use metadata only. The cached interior branch never loads
    // the anchor triangle/material or recomputes its retained response.
    uint instance = reference.ids.x;
    uint primitive = reference.ids.z;
    if (reference.ids.y != 0u) return false;
#ifdef UPT_COMPILED_DECALS
    // Check the stored receiver against the current bank before reusing its
    // response. A mark can have appeared since the anchor was cached.
    if (UptFindProjectedDecal(instance, primitive) != 0u ||
        UptFindBoundDecal(instance, primitive) != 0u ||
        UptHasWorldScreen(instance,primitive)) return false;
#endif
    if (instance == 0u) return primitive < Upt04StaticTriangleCount();
    if ((instance & kUpt04StaticBucketInstanceBit) != 0u
        && (instance & ~kUpt04ShaderInstanceMask) == 0u)
        return (instance & kUpt04StaticBucketTriangleMask) < Upt04StaticTriangleCount()
            && primitive < Upt04StaticTriangleCount() - (instance & kUpt04StaticBucketTriangleMask);
    if (instance == 1u)
        return primitive < Upt04DynamicTriangleCount()
            && (gUpt04DynamicTriangleClasses[primitive] & 0xffu) == 0u;
    uint skinned;
    if (Upt04SkinnedInstanceInRange(instance, skinned)) return false;
    if (instance < 2u || instance - 2u >= Upt04RigidInstanceCount()) return false;
    uint word = (instance - 2u) * kUpt04RigidRouteUint4Stride;
    if (primitive >= gUpt04RigidInstanceWords[word + 1u].w) return false;
    return all(asfloat(gUpt04RigidInstanceWords[word + 3u]) == asfloat(gUpt04RigidInstanceWords[word + 6u]))
        && all(asfloat(gUpt04RigidInstanceWords[word + 4u]) == asfloat(gUpt04RigidInstanceWords[word + 7u]))
        && all(asfloat(gUpt04RigidInstanceWords[word + 5u]) == asfloat(gUpt04RigidInstanceWords[word + 8u]));
}

#ifdef UPT_COMPILED_DECALS
uint RcpWorldScreenLightBase()
{
    const uint projected=gUptDecalRows[0].x;
    return projected!=0u ? projected+65536u : 0u;
}

// Light records are sorted by accepted instance and then generation. A modeled
// receiver only tests its own panels, independently of the picture directory.
bool RcpScreenWins(uint base, uint count, uint selected, uint primitive,
    float3 position, float3 towardReceiver)
{
    const uint instance=gUptDecalRows[selected].x;
    // Compiled-area standalone video spans use disjoint primitive ranges.
    if (instance==0u) return true;
    uint lo=0u, hi=count;
    while (lo<hi) {
        const uint mid=(lo+hi)/2u;
        if (gUptDecalRows[base+1u+mid*kUptScreenRowsPerTile].x<instance) lo=mid+1u;
        else hi=mid;
    }
    for (uint row=base+1u+lo*kUptScreenRowsPerTile;row<selected;row+=kUptScreenRowsPerTile) {
        const uint3 entry=gUptDecalRows[row].xyz;
        if (entry.x!=instance) break;
        float2 uv;
        if (entry.z!=0u && primitive>=entry.y && primitive-entry.y<entry.z &&
            UptWorldScreenPrimitive(row,primitive) &&
            UptProjectWorldScreen(gUptDecalRows,row,position,towardReceiver,uv)) return false;
    }
    return true;
}

public bool RcpScreenSpillEnabled()
{
    return RcpNativeDirectEnabled() && RcpNativeEmissionEnabled()
        && gRcpSettings.depth!=0u && !RcpReflectionDomain();
}

uint RcpScreenBackingPrimitive(uint row, uint ordinal)
{
    const uint ranges=gUptDecalRows[row+5u].x;
    if (ranges==0u)
        return gUptDecalRows[row].y+ordinal;
    for (uint i=0u; i<ranges; i+=2u) {
        const uint4 rangesPair=gUptDecalRows[row+6u+i/2u];
        if (ordinal<rangesPair.y)
            return rangesPair.x+ordinal;
        ordinal-=rangesPair.y;
        if (ordinal<rangesPair.w)
            return rangesPair.z+ordinal;
        ordinal-=rangesPair.w;
    }
    return ~0u;
}

struct RcpScreenPoint
{
    float3 position;
    float3 normal;
    float inverseAreaPdf;
    uint primitive;
    uint triangleFlags;
};

float RcpScreenCross(float2 a, float2 b)
{
    return a.x*b.y-a.y*b.x;
}

RcpScreenPoint RcpSampleFreeScreen(uint row, float4 plane, float2 random)
{
    RcpScreenPoint sample=(RcpScreenPoint)0;
    const float4 u=asfloat(gUptDecalRows[row+1u]);
    const float4 v=asfloat(gUptDecalRows[row+2u]);
    const float4 bounds=asfloat(gUptDecalRows[row+4u]);
    const float3 crossUv=cross(u.xyz,v.xyz);
    const float determinant=dot(crossUv,plane.xyz);
    if (abs(determinant)<1e-12) return sample;
    const float2 uv=lerp(bounds.xy,bounds.zw,random);
    sample.position=(cross(v.xyz,plane.xyz)*(uv.x-u.w)
        +cross(plane.xyz,u.xyz)*(uv.y-v.w)-crossUv*plane.w)/determinant;
    sample.normal=plane.xyz;
    sample.inverseAreaPdf=(bounds.z-bounds.x)*(bounds.w-bounds.y)/abs(determinant);
    return sample;
}



RcpScreenPoint RcpSampleScreenBacking(uint row, uint seed)
{
    RcpScreenPoint sample=(RcpScreenPoint)0;
    const uint count=gUptDecalRows[row+5u].z;
    if (count==0u) return sample;
    const uint ordinal=min(uint(RcpRandom(seed,0u,1u)*float(count)),count-1u);
    sample.primitive=RcpScreenBackingPrimitive(row,ordinal);
    Upt04ResolvedTriangle triangle;
    if (!RcpResolveTransportTriangle(gUptDecalRows[row].x,sample.primitive,triangle)) return sample;
    sample.triangleFlags=triangle.triangleClassAndFlags;

    const float3 a=triangle.vertex0.position.xyz;
    const float3 ab=triangle.vertex1.position.xyz-a;
    const float3 ac=triangle.vertex2.position.xyz-a;
    const float3 crossEdges=cross(ab,ac);
    const float doubleArea=length(crossEdges);
    if (!(doubleArea>0.0) || !isfinite(doubleArea)) return sample;
    sample.normal=crossEdges/doubleArea;

    const float2 random=float2(RcpRandom(seed,0u,2u),RcpRandom(seed,0u,3u));
    const float root=sqrt(random.x);
    float2 bary=root*float2(random.y,1.0-random.y);
    // A standalone movie already covers its accepted native primitives.
    // For a backed GUI, fit a proposal to this triangle's overlap with
    // the marker rectangle in UV space. Keep full support for oblique rays.
    float relativeDensity=1.0;
    if (gUptDecalRows[row+5u].x!=0u) {
        const float2 uv0=UptWorldScreenUv(gUptDecalRows,row,a);
        const float2 uv1=UptWorldScreenUv(gUptDecalRows,row,triangle.vertex1.position.xyz);
        const float2 uv2=UptWorldScreenUv(gUptDecalRows,row,triangle.vertex2.position.xyz);
        const float2 abUv=uv1-uv0, acUv=uv2-uv0;
        const float det=RcpScreenCross(abUv,acUv);
        const float4 bounds=asfloat(gUptDecalRows[row+4u]);
        const float2 lo=max(bounds.xy,min(uv0,min(uv1,uv2)));
        const float2 hi=min(bounds.zw,max(uv0,max(uv1,uv2)));
        const float2 extent=max(hi-lo,0.0);
        const float area=extent.x*extent.y;
        if (area>1e-10 && area<0.5*abs(det)) {
            if (RcpRandom(seed,0u,4u)<0.5) {
                const float2 local=lerp(lo,hi,random)-uv0;
                bary=float2(RcpScreenCross(local,acUv),RcpScreenCross(abUv,local))/det;
                // This draw landed in the rectangle but outside the triangle.
                // Keep its probability as a null sample.
                if (any(bary<0.0) || bary.x+bary.y>1.0) return sample;
            }
            const float2 uv=uv0+abUv*bary.x+acUv*bary.y;
            const bool inRectangle=all(uv>=lo) && all(uv<=hi);
            relativeDensity=0.5+(inRectangle ? 0.25*abs(det)/area : 0.0);
        }
    }
    sample.position=a+ab*bary.x+ac*bary.y;
    sample.inverseAreaPdf=(0.5*doubleArea*float(count))/relativeDensity;
    return sample;
}

float3 RcpFreshScreenSpill(uint2 pixel, Upt04PrimarySurfaceRecord primary, RcpSurface receiver)
{
    if (!RcpScreenSpillEnabled()) return 0.0;
    const uint base=RcpWorldScreenLightBase();
    if (base==0u) return 0.0;
    const uint count=gUptDecalRows[base].x;
    const float brightness=asfloat(gUptDecalRows[base].y);
    if (count==0u || brightness<=0.0) return 0.0;

    const uint index=pixel.y*RcpDimensions().x+pixel.x;
    if (!receiver.valid) return 0.0;
    const uint seed=RcpHash(index^RcpHash(gRcpSettings.frame)^0x95be49adu);
    // A fresh importance-resampled proposal, independent of the stock
    // reservoirs. Only the selected screen requires geometry and visibility.
    const uint proposals=min(count, 4u);
    uint row=0u;
    float weightSum=0.0, selectedWeight=0.0;
    float3 mean=0.0;
    for (uint i=0u;i<proposals;++i) {
        const uint candidate=min(uint(RcpRandom(seed,i,10u)*float(count)),count-1u);
        const uint r=base+1u+candidate*kUptScreenRowsPerTile;
        const uint4 header=gUptDecalRows[r];
        const float3 c=UptWorldScreenLightMean(header.w,gUptDecalRows[r+5u].w);
        if (!any(c>0.0)) continue;
        const RcpScreenPoint center=RcpSampleFreeScreen(r,asfloat(gUptDecalRows[r+3u]),float2(0.5));
        const float3 delta=center.position-receiver.pos;
        const float weight=RcpLuminance(c)*center.inverseAreaPdf/max(dot(delta,delta),1.0);
        if (!(weight>0.0) || !isfinite(weight)) continue;
        weightSum+=weight;
        if (RcpRandom(seed,i,11u)*weightSum<weight) {
            row=r;
            selectedWeight=weight;
            mean=c;
        }
    }
    if (row==0u) return 0.0;
    const float inverseSelectionPdf=float(count)*weightSum/(float(proposals)*selectedWeight);
    const bool freestanding=gUptDecalRows[row].z==0u;
    const float4 plane=asfloat(gUptDecalRows[row+3u]);
    const float side=dot(float4(receiver.pos,1.0),plane);
    if (side<=(freestanding ? 0.0 : -asfloat(gUptDecalRows[row+5u].y)-0.004))
        return 0.0;

    RcpScreenPoint sample;
    if (freestanding) {
        sample=RcpSampleFreeScreen(row,plane,float2(RcpRandom(seed,0u,2u),RcpRandom(seed,0u,3u)));
    } else {
        sample=RcpSampleScreenBacking(row,seed);
    }
    if (!(sample.inverseAreaPdf>0.0)) return 0.0;
    const float3 segment=sample.position-receiver.pos;
    const float distance2=dot(segment,segment);
    if (!(distance2>0.0) || !isfinite(distance2)) return 0.0;
    const float3 wi=segment*rsqrt(distance2);
    const float3 diffuse=RcpEvalLobe(receiver,wi,RcpDiffuse);
    if (!any(diffuse>0.0)) return 0.0;

    float3 emission=mean*brightness;
    if (!freestanding) {
        const uint instance=gUptDecalRows[row].x;
        const uint priorChart=instance==0u
            ? UptStaticTriangleDecalChart(sample.triangleFlags)
            : UptFindBoundDecal(instance,sample.primitive);
        if (priorChart!=0u && UptLoadReceiverDecal(priorChart,sample.position).marked)
            return 0.0;
        float2 uv;
        if (!UptProjectWorldScreen(gUptDecalRows,row,sample.position,-wi,uv) ||
            !RcpScreenWins(base,count,row,sample.primitive,sample.position,-wi)) return 0.0;
        const uint projected=UptFindProjectedDecal(instance,sample.primitive);
        UptReceiverDecal decal=(UptReceiverDecal)0;
        decal.screenEmission=emission;
        emission=UptApplyProjectedDecal(decal,projected,sample.position).screenEmission;
    }
    if (!any(emission>0.0)) return 0.0;

    const float cosine=dot(sample.normal,-wi);
    const float3 normal=cosine>=0.0 ? sample.normal : -sample.normal;
    const float jacobian=abs(cosine)/distance2;
    const float3 result=diffuse*emission*(inverseSelectionPdf*sample.inverseAreaPdf*jacobian);
    if (!RcpFinite(result) || !any(result>0.0)) return 0.0;
    return RcpVisible(receiver.pos,receiver.ng,sample.position,normal,true,true) ? result : float3(0.0);
}
#endif

#ifdef UPT_COMPILED_DECALS
#include "replica_spectrum_spill.hlsli"
#include "replica_decal_spill.hlsli"
#include "replica_effect_card_light.hlsli"

#if RCP_RECEIVER_V1
float3 RcpFreshWeaponScreenSpill(uint2 pixel, Upt04PrimarySurfaceRecord primary, RcpSurface receiver)
{
    if (RcpReflectionDomain() || (primary.materialAndSurface.w&15u)!=kUpt04SurfaceClassSkinnedDeformed)
        return 0.0;
    const uint base=gUptDecalRows[0].w;
    if (base==0u || gUptDecalRows[base].w==0u) return 0.0;
    const uint control=gUptReceiverCommon[uint3(pixel,3)].w;
    const uint tag=(control&UPT_RECEIVER_WEAPON_SCREEN_MASK)>>UPT_RECEIVER_WEAPON_SCREEN_SHIFT;
    if (tag==0u || tag>kUptScreenTileCount || (control&UPT_RECEIVER_DEPTH_HACK)==0u) return 0.0;
    const uint ownerRow=base+1u+(tag-1u)*kUptScreenRowsPerTile;
    const uint2 owner=gUptDecalRows[ownerRow].xy;
    if (!receiver.valid) return 0.0;

    float3 result=0.0;
    uint queries=0u;
    uint tiles=gUptDecalRows[base].w;
    while (tiles!=0u && queries<4u) {
        const uint tile=firstbitlow(tiles);
        tiles &= tiles-1u;
        const uint row=base+1u+tile*kUptScreenRowsPerTile;
        const uint4 header=gUptDecalRows[row];
        const float brightness=asfloat(header.w);
        if (any(header.xy!=owner) || gUptDecalRows[row+5u].w==0u || !(brightness>0.0)) continue;
        const float4 plane=asfloat(gUptDecalRows[row+3u]);
        if (dot(float4(receiver.pos,1.0),plane)<=0.0) continue;
        const float4 u=asfloat(gUptDecalRows[row+1u]);
        const float4 v=asfloat(gUptDecalRows[row+2u]);
        const float3 crossUv=cross(u.xyz,v.xyz);
        const float determinant=dot(crossUv,plane.xyz);
        if (!isfinite(determinant) || abs(determinant)<1e-12) continue;
        const float3 du=cross(v.xyz,plane.xyz)/determinant;
        const float3 dv=cross(plane.xyz,u.xyz)/determinant;
        const float3 origin=-crossUv*plane.w/determinant-du*u.w-dv*v.w;
        const float area=0.25/abs(determinant);

        for (uint q=0u; q<4u && queries<4u; ++q) {
            const uint2 address=WeaponScreenSummaryAddress(tile,q);
            const float3 mean=gUpt04MaterialTextures[kUptScreenAtlasTexture].Load(int3(address,0)).rgb;
            if (!any(mean>0.0) || !RcpFinite(mean)) continue;
            const float2 uv=gUpt04MaterialTextures[kUptScreenAtlasTexture].Load(int3(address+uint2(1,0),0)).rg;
            const float3 source=origin+du*uv.x+dv*uv.y;
            const float3 segment=source-receiver.pos;
            const float distance2=dot(segment,segment);
            if (!(distance2>1e-8) || !isfinite(distance2)) continue;
            const float3 wi=segment*rsqrt(distance2);
            const float cosine=dot(plane.xyz,-wi);
            if (!(cosine>0.0)) continue;
            const float3 response=RcpEvalAll(receiver,wi);
            if (!any(response>0.0)) continue;
            // A centroid quadrature for each lit patch. A one-sided patch
            // cannot subtend more than a hemisphere at very short distances.
            const float patchSolidAngle=min(area*cosine/distance2,6.2831853);
            const float3 light=response*mean*(brightness*patchSolidAngle);
            if (!RcpFinite(light)) continue;
            ++queries;
            if (RcpVisible(receiver.pos,receiver.ng,source,plane.xyz,false,false,true,true))
                result+=light;
        }
    }
    return result;
}
#endif

float3 RcpWeaponGuiLightTexel(uint index, float2 uv)
{
    uint width, height;
    gUpt04MaterialTextures[NonUniformResourceIndex(index)].GetDimensions(width, height);
    // The bindless material sampler wraps. Preserve the light texture's clamped
    // edge by keeping the sample footprint inside the encoded border texels.
    const float2 halfTexel = 0.5 / float2(width, height);
    return gUpt04MaterialTextures[NonUniformResourceIndex(index)].SampleLevel(
        gUpt04MaterialSampler, clamp(uv, halfTexel, 1.0 - halfTexel), 0.0).rgb;
}

float3 RcpFreshWeaponGuiLight(uint2 pixel, Upt04PrimarySurfaceRecord primary, RcpSurface receiver)
{
    const RcpWeaponGuiLight light = gRcpNative.weaponGuiLight;
    float3 uvw, direction;
    if (!RcpWeaponGuiLightCoordinates(light, primary.worldPositionAndViewDepth.xyz, uvw, direction) ||
        (primary.materialAndSurface.w & 15u) > kUpt04SurfaceClassSkinnedDeformed ||
        (primary.materialAndSurface.z & 0x40000u) != 0u) return 0.0;
    if (!receiver.valid || dot(receiver.ng, direction) <= 0.0) return 0.0;
    const float3 projection = RcpWeaponGuiLightTexel(light.projectionTexture, uvw.xy);
    const float3 falloff = RcpWeaponGuiLightTexel(light.falloffTexture, float2(uvw.z, 0.5));
    return RcpWeaponGuiLightResponse(receiver, direction,
        RcpWeaponGuiLightIncident(projection, falloff, light.rgb));
}
#endif

public void RcpPresent(uint2 pixel, float3 reflected, Upt04PrimarySurfaceRecord primary)
{
    float3 value = reflected;
    if (RcpNativeDirectEnabled()) value += gRcpOutput[pixel].xyz;
    if (Upt04PrimarySurfaceRecordValid(primary)) {
        float3 emission=primary.emissiveAndHeight.xyz;
#ifdef UPT_COMPILED_DECALS
        const uint permanent=(primary.materialAndSurface.w&kUptOpaqueDecalChartMask)>>16u;
        const uint projected=UptUnpackProjectedDecal(primary.materialAndSurface.w);
        if (projected!=0u || (permanent!=0u && (any(emission!=0.0) || UptPermanentDecalAddsRadiance(permanent)))) {
            const float3 position=primary.worldPositionAndViewDepth.xyz;
            const UptReceiverDecal layer=UptLoadReceiverDecal(permanent,position,
                primary.viewDirectionAndReserved.xyz,!RcpReflectionDomain());
            const UptReceiverDecal decal=UptApplyProjectedDecal(layer,projected,position,
                primary.viewDirectionAndReserved.xyz,!RcpReflectionDomain());
            emission=emission*decal.multiplier+(decal.additive+decal.screenEmission)+decal.irisEmission;
        }
        // All fresh proposals use the same scattering material. Keep view emission
        // separate above for screen/iris gain and non-scattering light bodies.
        const RcpSurface receiver = RcpSurfaceFromPrimary(primary, pixel.y * RcpDimensions().x + pixel.x);
        value += RcpFreshScreenSpill(pixel, primary, receiver);
        value += RcpFreshSpectrumSpill(pixel, primary, receiver);
        value += RcpFreshDecalSpill(pixel, primary, receiver);
        value += RcpFreshEffectCardLight(pixel, primary, receiver);
        value += RcpFreshWeaponGuiLight(pixel, primary, receiver);
#if RCP_RECEIVER_V1
        value += RcpFreshWeaponScreenSpill(pixel, primary, receiver);
#endif
#endif
        value += emission;
    }
    else if (RcpReflectionDomain())
    {
        gRcpOutput[pixel] = float4(0.0f);
        return;
    }
    else
    {
        float2 uv = (float2(pixel) + 0.5f - gRcpNative.currentJitter.xy)
            / float2(RcpDimensions());
        float3 direction = normalize(gRcpNative.currentForwardTanX.xyz
            + (1.0f - 2.0f * uv.x) * gRcpNative.currentForwardTanX.w * gRcpNative.currentLeftTanY.xyz
            + (1.0f - 2.0f * uv.y) * gRcpNative.currentLeftTanY.w * gRcpNative.currentUp.xyz);
        value = Upt04SampleSkyEnvironment(direction);
    }
    gRcpOutput[pixel] = float4(all(isfinite(value)) ? max(value, float3(0.0f)) : float3(0.0f), 1.0f);
}

// Dual-motion variants require an already validated current record. Keep the
// public implementations above unchanged: Slang preserves extra wrapper exit
// blocks even after inlining, which would otherwise add work to other stages.
// These repeat only the adapter expressions, never native service calls.
public bool RcpPreviousPositionValidatedCurrent(Upt04PrimarySurfaceRecord primary, out float3 position)
{
    position = primary.worldPositionAndViewDepth.xyz;
    if (RcpReflectionDomain())
    {
        position = primary.previousPositionOrMotion.xyz;
        return primary.previousPositionOrMotion.w >= 0.5f && all(isfinite(position));
    }
    if (Upt04PrimarySurfaceRequiresObjectMotion(primary))
    {
        if (!Upt04PrimarySurfaceHasValidObjectMotion(primary)) return false;
        position = primary.previousPositionOrMotion.xyz;
    }
    return all(isfinite(position));
}

public bool RcpHistoryProjectionValidatedCurrent(Upt04PrimarySurfaceRecord primary,
    out int2 pixel, out float expectedDepth)
{
    pixel = int2(-1, -1);
    expectedDepth = 0.0f;
    float3 previousPosition;
    if (!RcpPreviousPositionValidatedCurrent(primary, previousPosition)) return false;
    float3 previousCamera = float3(gUpt04Control.previousCameraOriginX,
        gUpt04Control.previousCameraOriginY, gUpt04Control.previousCameraOriginZ);
    float3 delta = previousPosition - previousCamera;
    float3 forward = float3(gUpt04Control.previousCameraForwardX,
        gUpt04Control.previousCameraForwardY, gUpt04Control.previousCameraForwardZ);
    float3 left = float3(gUpt04Control.previousCameraLeftX,
        gUpt04Control.previousCameraLeftY, gUpt04Control.previousCameraLeftZ);
    float3 up = float3(gUpt04Control.previousCameraUpX,
        gUpt04Control.previousCameraUpY, gUpt04Control.previousCameraUpZ);
    float forwardDistance = dot(delta, forward);
    if (!(forwardDistance > 0.0f) || !(gUpt04Control.previousCameraTanX > 0.0f)
        || !(gUpt04Control.previousCameraTanY > 0.0f)) return false;
    float2 projected = float2(dot(delta, left) / (forwardDistance * gUpt04Control.previousCameraTanX),
        dot(delta, up) / (forwardDistance * gUpt04Control.previousCameraTanY));
    projected = (1.0f - projected) * 0.5f * float2(RcpDimensions())
        + gUpt04Control.previousCameraJitterPixels;
    expectedDepth = length(delta); // native prepared primary stores ray distance
    if (!all(isfinite(projected)) || !isfinite(expectedDepth)) return false;
    pixel = int2(floor(projected));
    return true;
}

public bool RcpNativeEligibleValidatedCurrent(Upt04PrimarySurfaceRecord current,
    Upt04PrimarySurfaceRecord previous, float expectedDepth)
{
    // The supplied native similarity helper has an extra 1e-4 roughness
    // denominator floor. The selected reference has none, so perform this
    // small comparison on the same prepared native material values here.
    float currentRoughness = current.geometricNormalAndRoughness.w;
    float previousRoughness = previous.geometricNormalAndRoughness.w;
    bool materialMatch = abs(currentRoughness - previousRoughness)
            <= 0.5f * max(currentRoughness, previousRoughness)
        && abs(RcpLuminance(current.specularF0AndReserved.xyz)
            - RcpLuminance(previous.specularF0AndReserved.xyz)) <= 0.25f
        && abs(RcpLuminance(current.albedoAndAlphaCutoff.xyz)
            - RcpLuminance(previous.albedoAndAlphaCutoff.xyz)) <= 0.25f;
    return ((current.materialAndSurface.z | previous.materialAndSurface.z) & kUptMaterialAnimatedUv) == 0u
#ifdef UPT_COMPILED_DECALS
        && ((current.materialAndSurface.w | previous.materialAndSurface.w)&kUptProjectedDecalMask)==0u
#endif
#ifdef UPT_COMPILED_DECALS
        && ((current.materialAndSurface.w&kUptOpaqueDecalChartMask)>>16u)<kUptScreenFirstChart
        && ((previous.materialAndSurface.w&kUptOpaqueDecalChartMask)>>16u)<kUptScreenFirstChart
#endif
        && Upt04PrimarySurfaceRecordValid(previous)
        && abs(previous.worldPositionAndViewDepth.w - expectedDepth)
            <= 0.1f * max(abs(expectedDepth), 1.0e-4f)
        && dot(current.geometricNormalAndRoughness.xyz,
            previous.geometricNormalAndRoughness.xyz) > 0.5f
        && materialMatch;
}
#ifdef RCP_CANDIDATE_WORK
import upt_candidate_work;
#endif

#ifdef UPT_ORDINARY_GLASS
import upt_nee_cache_core;
import upt04_local_light_proposal;
import upt04_light_contract;

// Read current candidate identities only. All radiance and material terms
// belong to the actual reflected point; cache weights are never used as energy.
float3 RcpGlassDirectAtHit(float3 position, float3 geometricNormal,
    Upt04PreparedDirectMaterial material, uint tier)
{
    if (material.valid == 0u) return 0.0;
    const uint base = NeeCell(position, RcpNeeCamera()) * kNeeEntries;
    const uint count = min(gRcpNeeCandidates[base].x, kNeeEntries - 1u);
    uint2 best = uint2(kUpt04InvalidLightIndex);
    float2 score = float2(0.0);
    for (uint i = 0u; i < count; ++i) {
        const uint id = gRcpNeeCandidates[base + i + 1u].x;
        if (id >= gUpt04Control.currentLightCount) continue;
        const Upt04UnifiedLightRecord light = Upt04LoadCurrentLightRecord(id);
        if (light.type != kUpt04LightDoomAnalytic || light.uvOrDoomParams.z < 0.0) continue;
        float rank;
        if (Upt04IsRectangle(light) || Upt04IsProjector(light)) {
            const Upt04LocalLightSample probe = Upt04SampleAnalyticLight(light, position, float2(0.5));
            if (probe.status != kUpt04SampleValidPositive) continue;
            // Compare against the stock far-field sphere score (solid angle / pi).
            rank = dot(probe.radiance, float3(0.2126f,0.7152f,0.0722f))
                * saturate(dot(material.normal, probe.direction))
                * (0.31830988618f / probe.solidAnglePdf);
        } else {
            const float3 toLight = light.positionAndRadius.xyz - position;
            const float d2 = dot(toLight, toLight);
            const float radius2 = light.positionAndRadius.w * light.positionAndRadius.w;
            const float range2 = light.uvOrDoomParams.x * light.uvOrDoomParams.x;
            if (!(d2 > radius2 + 1e-6 && d2 < range2)) continue;
            const float fade = saturate(1.0 - d2 / range2);
            rank = light.radianceAndLuminance.w * (radius2 / d2) *
                fade * fade * saturate(dot(material.normal, toLight * rsqrt(d2)));
        }
        if (rank > score.x || (rank > 0.0 && rank == score.x && id < best.x)) {
            best.y = best.x;
            score.y = score.x;
            best.x = id;
            score.x = rank;
        } else if (rank > score.y || (rank > 0.0 && rank == score.y && id < best.y)) {
            best.y = id;
            score.y = rank;
        }
    }

    float3 sum = 0.0;
    bool traced = false;
    for (uint i = 0u; i < 2u; ++i) {
        if (best[i] == kUpt04InvalidLightIndex) break;
        const Upt04UnifiedLightRecord light = Upt04LoadCurrentLightRecord(best[i]);
        // Deterministic cone centre or clipped aperture midpoint. This
        // bounded two-light glass approximation is not the path RIS sampler.
        const bool rectangle = Upt04IsRectangle(light);
        const Upt04LocalLightSample sample = Upt04SampleAnalyticLight(light, position,
            rectangle ? float2(0.5) : float2(0.0));
        if (sample.status != kUpt04SampleValidPositive) continue;
        const float3 delta = light.positionAndRadius.xyz - position;
        const float range = light.uvOrDoomParams.x;
        const float fade = (rectangle || Upt04IsProjector(light)) ? 1.0f : saturate(1.0 - dot(delta, delta) / (range * range));
        const Upt04MaterialEvaluation value = Upt04EvaluatePreparedDirectProbe(
            material, sample.direction, sample.radiance);
        if (value.valid == 0u || !any(value.weightedContribution > 0.0)) continue;
        if (tier == 2u && !traced) {
            traced = true;
            if (!RcpVisible(position, geometricNormal, sample.position, sample.normal, true, true))
                continue;
        }
        sum += value.weightedContribution * (fade * fade / sample.solidAnglePdf);
    }
    return sum;
}

float3 RcpGlassBackground(Upt04HitFacts hit, uint3 committed, float3 direction, uint lighting)
{
    if (hit.status != kUpt04HitTriangle) return 0.0;
    Upt04GeometryHitSurface g;
    if (hit.instanceId >= 2u && hit.instanceId - 2u < Upt04RigidInstanceCount()) {
        // Merged rigid models publish per-triangle materials in the bank's
        // candidate table. The legacy static material stream has no such rows.
        UptCandidateReceipt receipt;
        if (!UptCandidateResolveCommitted(committed.x, committed.y, committed.z, hit.instanceId,
                hit.primitiveId, gUpt04Control.materialCount, receipt) ||
            receipt.pool != 2u || receipt.materialIndex >= gUpt04Control.materialCount)
            return 0.0;
        Upt04ResolvedTriangle triangle;
        if (!Upt04LoadRigidTriangle(hit.instanceId, hit.primitiveId, triangle, receipt.materialIndex))
            return 0.0;
        triangle.triangleClassAndFlags = receipt.triangleClass;
        g = Upt04BuildGeometryHitSurface(triangle, hit.barycentrics, hit.frontFace);
    } else {
        g = Upt04DecodeGeometryHit(hit);
    }
    if (g.valid == 0u || g.materialIndex >= gUpt04Control.materialCount) return 0.0;
    uint responseIndex = g.materialIndex;
    Upt04SmokeMaterialRecord response = Upt04LoadMaterialRecord(responseIndex);
#if UPT_COMPILED_MERGED_RIGID
    if (UptOpaqueFlow(response.flags)) {
        if (responseIndex >= gUptScene.responseCount) return 0.0;
        g.texCoord = UptFlowUv(UptFlowRecord(gUptSceneResponses[responseIndex].alphaTextureWidth),
            g.texCoord,g.normalTexCoord);
    }
#endif
    const uint layered = (response.flags & kUptMaterialLayeredEmitter) != 0u
        ? RcpLayeredStage(hit.instanceId, g.materialIndex) : kUptSceneAbsent;
    if ((response.flags & kUptMaterialRigidInteractionSwitch) != 0u) {
        UptSceneDynamicStage row;
        if (UptLoadLayeredStage(RcpLayeredStage(hit.instanceId,g.materialIndex),g.materialIndex,row)) {
            const uint selected = UptLayeredInteractionResponse(row,g.materialIndex);
            if (selected < gUpt04Control.materialCount) {
                responseIndex = selected;
                response = Upt04LoadMaterialRecord(selected);
            }
        }
    }
    if ((response.flags & kUpt04MaterialSkyEnvironment) != 0u) {
        float3 evaluated;
        if (!Upt04SkyHitEmits(hit.frontFace) || (g.triangleClassAndFlags & 15u) != 0u) return 0.0;
        return UptSkyEvaluate(g.materialIndex,direction,0u,g.vertexColor,gUpt04Control.skyBrightness,
            gUpt04MaterialSampler,evaluated) == 2u ? evaluated : float3(0.0);
    }
    Upt04PreparedDirectMaterial m = Upt04PrepareSecondaryResponse(g, -direction, response, responseIndex,
        RcpSuppressArtworkDiffuse(hit.instanceId, g.materialIndex, response));
    const uint tintFlags = kUptMaterialRigidEmitterTint | kUptMaterialRigidConditionalEmitter;
    const float3 tint = (response.flags & tintFlags) != 0u
        ? RcpEntityEmitterTint(hit.instanceId,g.materialIndex,response.flags) : float3(0.0);
    const Upt04MaterialEmissionEvaluation e = Upt05OpenPbrMaterialSet.EvaluateEmissiveEndpoint(
        g.materialIndex,g.triangleClassAndFlags,layered,tint,g.texCoord,float2(0),float2(0));
#ifdef UPT_COMPILED_DECALS
    bool wet=false;
    // A dry native impact or wound attenuates both the fallback and the
    // terminal light estimate. The projected layer already includes any
    // screen underneath it, so do not apply that screen again below.
    const float3 authoredNormal=hit.frontFace!=0u ? -g.geometricNormal : g.geometricNormal;
    const UptReceiverDecal coatedDecal=RcpWetDecalAtEndpoint(hit.instanceId,hit.primitiveId,g.triangleClassAndFlags,
        g.position,-direction,g.geometricNormal,dot(authoredNormal,-direction)>0.0,m,wet,true);
#endif
    float3 rgb = 0.2 * m.baseColor + (e.valid != 0u ? e.radiance : float3(0.0));
#ifdef UPT_COMPILED_DECALS
    if (wet || coatedDecal.marked) {
        m.decal=coatedDecal;
        m.geometricNormal=g.geometricNormal;
        rgb=rgb*coatedDecal.multiplier+coatedDecal.additive+coatedDecal.screenEmission+coatedDecal.irisEmission;
    }
#endif
    if (lighting != 0u) {
        const float3 geometricNormal = dot(g.geometricNormal, direction) <= 0.0 ?
            g.geometricNormal : -g.geometricNormal;
        rgb += RcpGlassDirectAtHit(g.position, geometricNormal, m, lighting);
    }
#ifdef UPT_COMPILED_DECALS
    if (wet || coatedDecal.marked) return rgb;
    const uint screen = UptFindWorldScreen(hit.instanceId,hit.primitiveId,g.position,-direction);
    if (screen != 0u) {
        const UptReceiverDecal layer = UptLoadReceiverDecal(screen,g.position,-direction);
        rgb = rgb * layer.multiplier + (layer.additive + layer.screenEmission);
    }
#endif
    return rgb;
}

// Terminal optical ray. A free screen attenuates this ray's existing background,
// including its ordinary miss value, and never creates another bounce.
public float3 RcpGlassRadiance(float3 p, float3 normal, float3 direction, uint lighting)
{
    Upt04TraceRequest ray;
    ray.origin = RcpOffset(p, normal, direction);
    ray.direction = direction;
    ray.tMin = 1.0e-5;
    ray.tMax = 1.0e30;
    uint3 committed;
    const Upt04HitFacts hit = Upt04TraceRayQueryProofWithLocation(
        ray, true, false, Upt04NoVisibilityIgnore(), true, committed);
    const float3 background = RcpGlassBackground(hit, committed, direction, lighting);
#ifdef UPT_COMPILED_DECALS
    float3 contribution;
    float3 transmission;
    const float end = hit.status == kUpt04HitTriangle ? hit.hitT : ray.tMax;
    if (UptFreeScreenLayers(ray.origin, direction, ray.tMin, end,
            gUpt04MaterialSampler, contribution, transmission))
        return contribution + transmission * background;
#endif
    return background;
}
#endif
