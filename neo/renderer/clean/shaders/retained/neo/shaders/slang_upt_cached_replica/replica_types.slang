// Native implementation of the frozen CachedPaths data and integer contracts.
// Behavioral authority/provenance: docs/upt_cached_replica/ORIGIN.md.
#ifndef RCP_REUSE_WORK_PROBE
#define RCP_REUSE_WORK_PROBE 0
#endif
#ifndef RCP_LIGHT_WORK_PROBE
#define RCP_LIGHT_WORK_PROBE 0
#endif
#ifndef RCP_LIGHT_TEMPORAL
#define RCP_LIGHT_TEMPORAL 0
#endif
#ifndef RCP_LIGHT_INITIAL_DEFERRED
#define RCP_LIGHT_INITIAL_DEFERRED 0
#endif
#ifndef RCP_BASIC_TEMPORAL
#define RCP_BASIC_TEMPORAL 0
#endif
#ifndef RCP_PRIMARY_NEE
#define RCP_PRIMARY_NEE 0
#endif
#ifndef RCP_COMPACT_RESERVOIR
#define RCP_COMPACT_RESERVOIR 0
#endif
#ifndef RCP_SKY_CENSUS
#define RCP_SKY_CENSUS 0
#endif
#ifndef RCP_SKY_STALE_TEST
#define RCP_SKY_STALE_TEST 0
#endif
#ifndef RCP_SKY_VISIBILITY_ZERO_DONORS
#define RCP_SKY_VISIBILITY_ZERO_DONORS 0
#endif
#ifndef RCP_SKY_VISIBILITY_PROBE
#define RCP_SKY_VISIBILITY_PROBE 0
#endif
public struct RcpRef { public uint4 ids; public float4 bary; };
#ifdef UPT_COMPILED_DECALS
import upt04_receiver_decals;
#endif
public struct RcpSurface
{
    public float3 pos, ng, ns, wo, albedo, F0;
    public float roughness, pSpec;
    public bool deltaPrimary; // Local transport state only. Never packed into a reservoir.
    public RcpRef ref;
    public uint prim, ngOct;
    public bool valid;
    public float viewDepth;
    public uint pixelIndex;
    public float3 previousPos;
    public bool previousPositionValid;
    // Transient native terminal state; never part of the 96-byte reservoir.
    public float3 nativeEmission;
    public bool nativeTerminal;
    public bool unlitSurface;
    public bool opaqueEmitter;
    public bool animatedSurface;
#ifdef UPT_COMPILED_DECALS
    public UptReceiverDecal decal;
    public bool freshDecalOwned;
    public bool freshDecalReceiver;
    public bool firstHitDecalFront;
#endif
#if RCP_CACHED_SKY
    // Transient source facts already established by the scatter decoder.
    public bool cachedSkyAnchor;
    public bool skyReplayOnly;
    public uint skyEndpoint;
#endif
};
public bool RcpFiniteLightTerminates(RcpSurface surface)
{
    return surface.prim != ~0u && !surface.opaqueEmitter;
}
public struct RcpReservoir
{
    public uint seed, header, age;
    public float W, c;
    public float3 rcPos;
    public uint rcPrim;
    public float3 rcRadiance;
    public float pHat;
    public float3 F; // Transient: supplied by the separate canonical RGB buffer.
    public float rcJacobianBase;
    public uint rcNormalOct, rcWiPacked, rcLightId;
    public float rcLightPdf;
    public RcpRef ref;
};
public struct RcpPackedRecord
{
    public uint4 a, b, c, d;
#if RCP_COMPACT_RESERVOIR
    // Native cached reconnection reads only instance, primitive, shading-normal
    // code and outgoing policy. Keep the policy's exact float32 bits.
    public uint4 anchor;
#else
    public RcpRef ref;
#endif
};
public struct RcpDirectedRecord { public float4 value; public float2 state; };
public struct RcpShift
{
    public float3 F;
    public float J, newJacobianBase;
    public bool defined;
};
public struct RcpSettings
{
    public uint history, depth, options, frame;
    public float4 footprint;
    public uint spatialSamples;
    public float spatialRadius;
    public uint spatialBoostSamples, spatialFlags;
};
public [[vk::binding(90,0)]] ConstantBuffer<RcpSettings> gRcpSettings;
public bool RcpFullReflections() {
    return (gRcpSettings.options & 0x00800000u) == 0u;
}
public bool RcpFixedCutoutDirectEnabled() {
    return (gRcpSettings.options & 0x40000000u) != 0u;
}
public bool RcpPrimaryNeeEnabled() {
#if RCP_PRIMARY_NEE
    return (gRcpSettings.options&0x08000000u)!=0u;
#else
    return false;
#endif
}
public bool RcpBasicTemporalEnabled() {
#if RCP_BASIC_TEMPORAL
    return (gRcpSettings.options&0x01000000u)!=0u;
#else
    return false;
#endif
}
public bool RcpPrimaryNeeFeedbackEnabled() {
    return RcpPrimaryNeeEnabled() && (gRcpSettings.options&0x10000000u)!=0u;
}
public bool RcpPrimaryNeeFeedbackLevelsEnabled() {
    return RcpPrimaryNeeFeedbackEnabled() && (gRcpSettings.options&0x20000000u)!=0u;
}
public uint RcpNeeObservationLimit() {
    return RcpPrimaryNeeEnabled()?(RcpPrimaryNeeFeedbackEnabled()?4u:3u):2u;
}
// Untimed, invocation-local counters; production compiles these calls away.
#if RCP_SKY_VISIBILITY_PROBE && !RCP_REUSE_WORK_PROBE
static float4 rcpSkyPerf;
static uint rcpSkyPerfStage;
public float4 RcpSkyPerfValues() { return rcpSkyPerf; }
public void RcpSkyPerfBegin(uint stage) { rcpSkyPerf=0;rcpSkyPerfStage=stage; }
public void RcpSkyPerfAt(uint group,uint column) {
    if((gRcpSettings.frame&7u)==group)rcpSkyPerf[column]+=1;
}
public void RcpSkyPerfWork(uint column) {
    if(rcpSkyPerfStage>0u)RcpSkyPerfAt(rcpSkyPerfStage==1u?3u:rcpSkyPerfStage==2u?5u:6u,column);
}
public void RcpSkyPerfScatter() {
    if(rcpSkyPerfStage==0u)RcpSkyPerfAt(0u,0u);else RcpSkyPerfWork(1u);
}
public void RcpSkyPerfTerminal(uint column) { if(rcpSkyPerfStage==0u)RcpSkyPerfAt(0u,column); }
public void RcpSkyPerfPositive() {
    if(rcpSkyPerfStage==1u)RcpSkyPerfAt(4u,1u);
    else if(rcpSkyPerfStage>1u)RcpSkyPerfAt(7u,rcpSkyPerfStage-2u);
}
#else
public void RcpSkyPerfBegin(uint stage) {}
public void RcpSkyPerfAt(uint group,uint column) {}
public void RcpSkyPerfWork(uint column) {}
public void RcpSkyPerfScatter() {}
public void RcpSkyPerfTerminal(uint column) {}
public void RcpSkyPerfPositive() {}
#endif
public static const uint RcpNee = 0, RcpDiffuse = 1, RcpSpecular = 2;
public static const uint RcpTechniqueNee = 0, RcpTechniqueBsdf = 1;
public static const uint RcpNativeEmissionFlag = 0x8000u;
// Native events never used the finite-cache folded bit13. Bit14 is already
// the temporal disocclusion marker and must remain independent.
public static const uint RcpCachedSkyFlag = 0x2000u;
// Outgoing-lobe code3 is not emitted by ordinary Nee/Diffuse/Specular paths.
// The private package uses it for an explicit, biased first-anchor RGB cache.
public bool RcpLightTemporalEnabled() {
#if RCP_LIGHT_TEMPORAL
    return (gRcpSettings.options&4096u)!=0u;
#else
    return false;
#endif
}
public bool RcpLightCachePath(RcpReservoir path) {
#if RCP_LIGHT_TEMPORAL
    return ((path.header>>11u)&3u)==3u;
#else
    return false;
#endif
}
public bool RcpCachedSkyPath(RcpReservoir path)
{
#if RCP_CACHED_SKY
    return (path.header & (RcpCachedSkyFlag | RcpNativeEmissionFlag))
        == (RcpCachedSkyFlag | RcpNativeEmissionFlag);
#else
    return false;
#endif
}
public bool RcpNativeEmissionEnabled() { return (gRcpSettings.options & 512u) != 0u; }
public bool RcpNativeDirectEnabled() { return (gRcpSettings.options & 16384u) != 0u; }
public bool RcpFreshSkyEnabled()
{
#if RCP_FRESH_SKY
    return (gRcpSettings.options&32768u)!=0u && RcpNativeDirectEnabled()
        && RcpNativeEmissionEnabled();
#else
    return false;
#endif
}
#if RCP_FRESH_SKY_PROBE
static uint4 rcpFreshSkyProbe;
static float4 rcpFreshSkySafety;
public void RcpFreshSkyProbeReset() { rcpFreshSkyProbe=0; rcpFreshSkySafety=0; }
public void RcpFreshSkyProbeCount(uint axis) { rcpFreshSkyProbe[axis]+=1u; }
public float4 RcpFreshSkyProbeValues() { return float4(rcpFreshSkyProbe); }
public void RcpFreshSkySafetySet(float4 value) { rcpFreshSkySafety=value; }
public float4 RcpFreshSkySafetyValues() { return rcpFreshSkySafety; }
#else
public void RcpFreshSkyProbeReset() {}
public void RcpFreshSkyProbeCount(uint axis) {}
#endif
// Transient alpha in the existing half-float output, consumed before presentation.
// All encoded values are finite normal halves, avoiding NaNs and denormal flush.
public float RcpEncodeBestHint(uint id)
{
    return id < 61440u ? f16tof32(0x0400u + id % 30720u
        + (id >= 30720u ? 0x8000u : 0u)) : 0.0f;
}
public uint RcpDecodeBestHint(float value)
{
    uint bits = f32tof16(value);
    uint magnitude = bits & 0x7fffu;
    return magnitude >= 0x0400u && magnitude < 0x7c00u
        ? magnitude - 0x0400u + ((bits & 0x8000u) != 0u ? 30720u : 0u) : ~0u;
}
public bool RcpNativeEmissionPath(RcpReservoir path) { return (path.header & RcpNativeEmissionFlag) != 0u; }
#include "replica_reuse_probe.hlsli"
#include "replica_light_work.hlsli"
#if RCP_CACHED_SKY_PROBE
static uint4 rcpCachedSkyProbeCounts;
static uint4 rcpCachedSkyValidityProbeCounts;
static float4 rcpCachedSkyCycleProbeValues;
public void RcpCachedSkyProbeReset()
{ rcpCachedSkyProbeCounts=0; rcpCachedSkyValidityProbeCounts=0; rcpCachedSkyCycleProbeValues=0; }
public void RcpCachedSkyProbeCount(uint item) { rcpCachedSkyProbeCounts[item]++; }
public float4 RcpCachedSkyProbeCounts() { return float4(rcpCachedSkyProbeCounts); }
public void RcpCachedSkyValidityProbeCount(uint item) { rcpCachedSkyValidityProbeCounts[item]++; }
public float4 RcpCachedSkyValidityProbeCounts() { return float4(rcpCachedSkyValidityProbeCounts); }
public void RcpCachedSkyCycleProbeAccumulate(float4 value)
{ rcpCachedSkyCycleProbeValues.xyz=max(rcpCachedSkyCycleProbeValues.xyz,value.xyz); rcpCachedSkyCycleProbeValues.w+=value.w; }
public float4 RcpCachedSkyCycleProbeValues() { return rcpCachedSkyCycleProbeValues; }
#else
public void RcpCachedSkyProbeReset() {}
public void RcpCachedSkyProbeCount(uint item) {}
public void RcpCachedSkyValidityProbeCount(uint item) {}
#endif
public static const float RcpPi = 3.14159265358979f;

// Separate diagnostic builds only. Ordinary shaders contain neither this UAV
// nor counter operations. Rows retain each stage independently, including each
// directed base layer. The entry initializes its own invocation-private row.
#ifdef RCP_CANDIDATE_WORK
import upt_candidate_work;
public void RcpWorkBegin(uint row) { UptCandidateWorkBegin(row); }
public void RcpCount(uint item) { UptCandidateCountLegacy(item); }
#ifdef RCP_INITIAL_ROUTE_COUNTS
// This private Initial specialization owns words56-63 for committed routes.
public void RcpGeometryWork(uint item) {}
#else
public void RcpGeometryWork(uint item) { UptCandidateWorkWord(56u+item); }
#endif
#elif defined(RCP_WORK_DIAGNOSTICS)
public struct RcpWorkRecord { public uint4 rays; public uint4 services; };
public void RcpGeometryWork(uint item) {}
public [[vk::binding(109,0)]] RWStructuredBuffer<RcpWorkRecord> gRcpWork;
static uint rcpWorkRow;
public void RcpWorkBegin(uint row) { rcpWorkRow=row; gRcpWork[row]=(RcpWorkRecord)0; }
public void RcpCount(uint item)
{
#ifndef RCP_SKY_WORK
    uint index=rcpWorkRow;
    if(item<4u) InterlockedAdd(gRcpWork[index].rays[item],1u);
    else InterlockedAdd(gRcpWork[index].services[item-4u],1u);
#endif
}
#else
public void RcpWorkBegin(uint row) {}
public void RcpGeometryWork(uint item) {}
public void RcpCount(uint item) {}
#endif

// Private diagnostic specialization of the existing 32-byte work record.
// Its manifest names the eight counters; ordinary modules have no counters.
// This is not enabled for the reduced layout, whose legacy raw ABI is rejected.
public void RcpSkyCount(uint item, uint value=1u)
{
#if defined(RCP_SKY_WORK) && defined(RCP_WORK_DIAGNOSTICS) && !RCP_SKY_TERMINAL_COMPARE_DETAIL
    if(item<4u) InterlockedAdd(gRcpWork[rcpWorkRow].rays[item],value);
    else InterlockedAdd(gRcpWork[rcpWorkRow].services[item-4u],value);
#endif
}

public void RcpSkyDetailCount(uint item)
{
#if RCP_SKY_TERMINAL_COMPARE_DETAIL && defined(RCP_WORK_DIAGNOSTICS)
    if(item<4u) InterlockedAdd(gRcpWork[rcpWorkRow].rays[item],1u);
    else InterlockedAdd(gRcpWork[rcpWorkRow].services[item-4u],1u);
#endif
}

public uint RcpHash(uint value)
{
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    return value ^ (value >> 16);
}
public float RcpRandom(uint seed, uint vertex, uint dimension)
{
    uint key = vertex * 0x9e3779b9u + dimension * 0x85ebca6bu + 0x1234567u;
    return float(RcpHash(seed ^ RcpHash(key)) >> 8) / 16777216.0f;
}
public float RcpLuminance(float3 value) { return dot(value,float3(.2126f,.7152f,.0722f)); }
public float RcpMax3(float3 value) { return max(value.x,max(value.y,value.z)); }
public bool RcpFinite(float3 value) { return all(isfinite(value)); }
public uint RcpPackOct(float3 normal)
{
    float2 oct = normal.xy / (abs(normal.x)+abs(normal.y)+abs(normal.z));
    if(normal.z < 0)
        oct = (1.0f-abs(oct.yx))*float2(oct.x>=0?1:-1,oct.y>=0?1:-1);
    uint2 fixed = uint2(floor((oct*.5f+.5f)*65535.0f+.5f));
    return fixed.x | (fixed.y<<16);
}
public float3 RcpUnpackOct(uint packed)
{
    float2 oct = float2(packed&65535u,packed>>16)/65535.0f*2.0f-1.0f;
    float3 normal = float3(oct,1.0f-abs(oct.x)-abs(oct.y));
    if(normal.z < 0)
        normal.xy = (1.0f-abs(oct.yx))*float2(oct.x>=0?1:-1,oct.y>=0?1:-1);
    return normalize(normal);
}
public uint RcpHeader(uint depth,uint connection,uint technique,uint predecessor,uint outgoing,bool folded)
{
    return (depth&15u)|((connection&15u)<<4)|((technique&1u)<<8)
        |((predecessor&3u)<<9)|((outgoing&3u)<<11)|(folded?8192u:0u);
}
public uint RcpDepth(RcpReservoir r) { return r.header&15u; }
// Stored depth includes the terminal endpoint; settings.depth counts outgoing
// BSDF rays after the primary hit. Header zero is an empty, zero-energy proposal.
public bool RcpPathWithinContinuationLimit(RcpReservoir r) { return RcpDepth(r)<=gRcpSettings.depth+1u; }
public uint RcpConnection(RcpReservoir r) { return (r.header>>4)&15u; }
public uint RcpTechnique(RcpReservoir r) { return (r.header>>8)&1u; }
public uint RcpPredecessorLobe(RcpReservoir r) { return (r.header>>9)&3u; }
public RcpPackedRecord RcpPack(RcpReservoir r)
{
    RcpPackedRecord packed;
    uint policy = (r.header&65535u)|(uint(min(255.0f,r.c))<<16)|(min(255u,r.age)<<24);
    packed.a=uint4(r.seed,policy,asuint(r.W),asuint(r.pHat));
    packed.b=uint4(asuint(r.rcPos),r.rcPrim);
    packed.c=uint4(r.rcNormalOct,r.rcWiPacked,r.rcLightId,asuint(r.rcJacobianBase));
    packed.d=uint4(asuint(r.rcRadiance),asuint(r.rcLightPdf));
#if RCP_COMPACT_RESERVOIR
    // Native producers canonicalize geometryId to zero. If that contract ever
    // fails, retain rejection by publishing an invalid instance, never a valid
    // locator with the wrong geometry. Barycentric xy has no cached reader.
    packed.anchor=uint4(r.ref.ids.y==0u?r.ref.ids.x:~0u,
        r.ref.ids.z,r.ref.ids.w,asuint(r.ref.bary.z));
#if RCP_CACHED_SKY
    // Tagged sky anchors store FP32 diffuse material, not a hit locator.
    if(RcpCachedSkyPath(r)) packed.anchor=r.ref.ids;
#endif
#else
    packed.ref=r.ref;
    // Doom uses separate current/previous SRVs, each addressed from local zero.
    packed.ref.bary.w=asfloat(0u);
#endif
    return packed;
}
public RcpReservoir RcpUnpack(RcpPackedRecord packed)
{
    RcpReservoir r=(RcpReservoir)0;
    r.seed=packed.a.x; r.header=packed.a.y&65535u;
    r.c=float((packed.a.y>>16)&255u); r.age=packed.a.y>>24;
    r.W=asfloat(packed.a.z); r.pHat=asfloat(packed.a.w);
    r.rcPos=asfloat(packed.b.xyz); r.rcPrim=packed.b.w;
    r.rcNormalOct=packed.c.x; r.rcWiPacked=packed.c.y; r.rcLightId=packed.c.z;
    r.rcJacobianBase=asfloat(packed.c.w);
    r.rcRadiance=asfloat(packed.d.xyz); r.rcLightPdf=asfloat(packed.d.w);
#if RCP_COMPACT_RESERVOIR
    r.ref.ids=uint4(packed.anchor.x,0u,packed.anchor.y,packed.anchor.z);
    r.ref.bary=float4(0.0f,0.0f,asfloat(packed.anchor.w),asfloat(0u));
#if RCP_CACHED_SKY
    if(RcpCachedSkyPath(r)) { r.ref.ids=packed.anchor; r.ref.bary=0; }
#endif
#else
    r.ref=packed.ref;
#endif
    return r;
}
public RcpDirectedRecord RcpPackShift(RcpShift shift)
{
    RcpDirectedRecord packed;
    packed.value=float4(shift.F,shift.J);
    packed.state=float2(shift.newJacobianBase,shift.defined?1.0f:0.0f);
    return packed;
}
public RcpShift RcpUnpackShift(RcpDirectedRecord packed)
{
    RcpShift shift;
    shift.F=packed.value.xyz; shift.J=packed.value.w;
    shift.newJacobianBase=packed.state.x; shift.defined=packed.state.y!=0;
    return shift;
}

public void RcpWorkResume(uint row) {
#ifdef RCP_CANDIDATE_WORK
    UptCandidateWorkResume(row);
#elif defined(RCP_WORK_DIAGNOSTICS)
    rcpWorkRow=row;
#endif
}
