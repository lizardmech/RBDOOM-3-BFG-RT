import upt04_emitter_canonical;
import upt04_light_contract;
import upt04_geometry_contract;
import upt04_initial_bindings;
import upt04_initial_control;
import upt04_geometry_bindings;
import upt04_emissive_replay;
import upt04_local_light_evaluation;
import upt05_material_set_openpbr;
struct PreparedWeights { float4 sampleWeights; float4 pdfWeights; };
[[vk::binding(121,0)]] RWStructuredBuffer<PreparedWeights> gPrepared;
[shader("compute")]
[numthreads(64,1,1)]
void PrepareEmitterWeights(uint3 tid:SV_DispatchThreadID)
{
    uint id=tid.x;
    if(id>=gUpt04Control.currentLightCount)return;
    PreparedWeights result=(PreparedWeights)0;
    gPrepared[id]=result;
    Upt04UnifiedLightRecord light=Upt04LoadCurrentLightRecord(id);
    if(light.type!=kUpt04LightEmissiveTriangle || light.sourceIndex>=Upt04EmissiveReplayCount()
        || light.sourceIndex>=Upt04EmissiveGeometryCount())return;
    Upt04EmissiveReplayRecord replay=gUpt04EmissiveReplay[light.sourceIndex];
    Upt04EmissiveGeometryRecord geometry=gUpt04EmissiveGeometry[light.sourceIndex];
    if(replay.instanceId!=light.instanceId || replay.primitiveIndex!=light.primitiveIndex
        || replay.materialIndex!=light.materialOrLightId || replay.identityHashLo!=light.identityA
        || replay.identityHashHi!=light.identityB || geometry.validity!=kUpt04EmissiveGeometryValid
        || geometry.identityHashLo!=light.identityA || geometry.identityHashHi!=light.identityB)return;
    float2 uv0=float2(geometry.position0AndUv0X.w,geometry.position1AndUv0Y.w);
    float2 uv1=float2(geometry.position2AndUv1X.w,geometry.uv1Y);
    float2 uv2,g0,g1;
    float2 centroid = replay.centroidUvAndWeight.xy;
    Upt04ApplyEmitterFlow(replay,uv0,uv1,centroid);
    Upt04CanonicalEmitterBasis(uv0,uv1,centroid,uv2,g0,g1);
    // Reproduce both original UV-origin constructions, including signed zeros.
    // No receiver-dependent validity is hoisted; consumers keep their full replay.
    float2 sampledOrigin=Upt04CanonicalEmitterEndpoint(uv0,uv1,uv2,float2(0));
    Upt04EmissiveGeometrySample sample=(Upt04EmissiveGeometrySample)0;
    sample.materialIndex=replay.materialIndex;sample.triangleClassAndFlags=replay.padding0;
    sample.emissionStageRow = replay.emissionStageRow;
    sample.emissionUvGradient0=g0;sample.emissionUvGradient1=g1;
    if(!all(isfinite(sample.emissionUvGradient0)) || !all(isfinite(sample.emissionUvGradient1))) {
        sample.emissionUvGradient0=float2(0);sample.emissionUvGradient1=float2(0);
    }
    sample.emissionTexCoord=sampledOrigin;
    result.sampleWeights=Upt04EmissiveRegionWeights<Upt05OpenPbrMaterialSet>(sample,light.radianceAndLuminance.xyz);
    result.pdfWeights=result.sampleWeights;
    if(any(asuint(sampledOrigin)!=asuint(uv0))) {
        sample.emissionTexCoord=uv0;
        result.pdfWeights=Upt04EmissiveRegionWeights<Upt05OpenPbrMaterialSet>(sample,light.radianceAndLuminance.xyz);
    }
    gPrepared[id]=result;
}
