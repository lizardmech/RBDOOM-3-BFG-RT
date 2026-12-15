// Chosen emitter-only FP32 contract; see EMITTER_CANONICAL_CONTRACT.md.
// Inline SPIR-V attaches NoContraction to explicit rounding boundaries only.
public float2 Upt04EmitterAdd(float2 a,float2 b) {
    return spirv_asm { %v:$$vector<float,2> = OpFAdd $a $b;
        OpDecorate %v NoContraction;
        result:$$vector<float,2> = OpCopyObject %v; };
}
public float2 Upt04EmitterSub(float2 a,float2 b) {
    return spirv_asm { %v:$$vector<float,2> = OpFSub $a $b;
        OpDecorate %v NoContraction;
        result:$$vector<float,2> = OpCopyObject %v; };
}
public float2 Upt04EmitterMul(float2 a,float2 b) {
    return spirv_asm { %v:$$vector<float,2> = OpFMul $a $b;
        OpDecorate %v NoContraction;
        result:$$vector<float,2> = OpCopyObject %v; };
}
public void Upt04CanonicalEmitterBasis(float2 uv0,float2 uv1,float2 centroid,
    out float2 uv2,out float2 gradient0,out float2 gradient1) {
    float2 sum=Upt04EmitterAdd(uv0,uv1);
    uv2=fma(float2(3),centroid,-sum);
    gradient0=Upt04EmitterSub(uv1,uv0);
    gradient1=fma(float2(3),centroid,-Upt04EmitterAdd(sum,uv0));
}
public float2 Upt04CanonicalEmitterEndpoint(float2 uv0,float2 uv1,float2 uv2,float2 bary) {
    float2 barySum=Upt04EmitterAdd(float2(bary.x),float2(bary.y));
    float2 b0=Upt04EmitterSub(float2(1),barySum);
    return fma(uv2,float2(bary.y),fma(uv1,float2(bary.x),Upt04EmitterMul(uv0,b0)));
}
public float2 Upt04CanonicalEmitterProbe(float2 endpoint,float2 sampleBary,
    float2 g0,float2 g1,float2 probeBary) {
    float2 origin=Upt04EmitterSub(Upt04EmitterSub(endpoint,
        Upt04EmitterMul(float2(sampleBary.x),g0)),Upt04EmitterMul(float2(sampleBary.y),g1));
    return fma(g1,float2(probeBary.y),fma(g0,float2(probeBary.x),origin));
}
