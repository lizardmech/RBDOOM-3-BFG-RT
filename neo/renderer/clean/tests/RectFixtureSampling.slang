// SPDX-License-Identifier: GPL-3.0-or-later
// CPU execution of the actual renderer modules via slangc -target cpp.
import "../shaders/retained/neo/shaders/slang_upt04/upt04_light_contract.slang";
import "../shaders/retained/neo/shaders/slang_upt04/upt04_local_light_proposal.slang";

RWStructuredBuffer<uint> failureCount;
[shader("compute")]
[numthreads(1,1,1)]
void testSampling()
{
    Upt04UnifiedLightRecord l = (Upt04UnifiedLightRecord)0;
    l.type = kUpt04LightDoomAnalytic;
    l.flags = kUpt04AnalyticRectangle | kUpt04LightCurrentSampleable;
    l.positionAndRadius = float4(-1302,-1088,320,2.256758f);
    l.normalAndArea = float4(0,0,-1,64);
    l.instanceId = asuint(16.0f);
    l.primitiveIndex = asuint(0.0f);
    l.uvOrDoomParams = float4(300,0,0,1);
    l.radianceAndLuminance = float4(1,2,3,2);
    int failures = 0;
    float3 p = l.positionAndRadius.xyz;
    const float2 uv = float2(0.5f);
    Upt04LocalLightSample s = Upt04SampleAnalyticLight(l,p+float3(0,0,-8),uv);
    if (s.status != kUpt04SampleValidPositive || abs(s.solidAnglePdf - 1) > 1e-5f) ++failures;
    if (any(s.position != p) || any(s.normal != l.normalAndArea.xyz)) ++failures;
    // A flush disk, a wholly contained projection and a partial lens.
    Upt04UnifiedLightRecord disc = l;
    disc.flags |= kUpt04AnalyticDisc;
    disc.normalAndArea.w = 201.06192983f;
    Upt04LocalLightSample ds = Upt04SampleAnalyticLight(disc,p+float3(0,0,-8),uv);
    if (ds.status != kUpt04SampleValidPositive || any(ds.position!=p) ||
        abs(ds.solidAnglePdf - 0.318309886f)>1e-5f) ++failures;
    if (Upt04RectangleAreaPdf(disc,p+float3(0,0,-8),p+float3(6,6,0))!=0) ++failures;
    disc.uvOrDoomParams.y = 8.0f;
    if (abs(Upt04RectangleAreaPdf(disc,p+float3(0,0,-8),p)-1.0f/50.26548246f)>1e-6f) ++failures;
    if (Upt04SampleAnalyticLight(disc,p+float3(24,0,-8),uv).status != kUpt04SampleInvalid) ++failures;
    const float3 side = p+float3(16,0,-8);
    float2 mean = 0.0f;
    for (int i=0; i<1024; ++i)
    {
        const float2 xi = (float2(i%32,i/32)+0.5f)/32.0f;
        ds = Upt04SampleAnalyticLight(disc,side,xi);
        const float2 q = (ds.position-p).xy;
        if (ds.status!=kUpt04SampleValidPositive || length(q)>8.0002f ||
            length(q-float2(8,0))>4.0002f ||
            abs(asfloat(ds.reserved)*22.449063f-1.0f)>0.0001f ||
            Upt04RectangleAreaPdf(disc,side,ds.position)!=asfloat(ds.reserved)) ++failures;
        mean+=q/1024.0f;
    }
    if (abs(mean.y)>.001f || mean.x<5.5f || mean.x>6.7f) ++failures;
    // Same endpoint and PDF. Angular radiance changes on a shifted ray.
    l.padding0 = (647u << 17u) | 7u; // native 60-degree record with a predecessor
    const float g = 1.0f + 647.0f / 512.0f;
    s = Upt04SampleAnalyticLight(l,p+float3(0,0,-8),uv);
    if (s.solidAnglePdf != 1 || any(s.radiance != g*float3(1,2,3))) ++failures;
    const float mu = cos(0.5235987756f);
    if (abs(mu*Upt04RectangleBeam(l,mu)/g - .5f) > .001f) ++failures;
    s = Upt04SampleAnalyticLight(l,p+float3(8,0,-8),uv);
    const float den = 1.0f+.5f*(g-1.0f);
    if (abs(s.radiance.x-g/(den*den))>1e-5f || abs(s.solidAnglePdf-2.8284271f)>1e-5f) ++failures;
    l.padding0 |= 256u << 3u;
    if (Upt04RectangleBeam(l,1)!=2*g || Upt04RectangleBeam(l,-1)!=0) ++failures;
    // A 60/70 manual beam with a 2x packed gain. A wider field changes
    // spill without moving the 50% direction or changing the proposal.
    l.padding0 = 0x80000000u | (120u << 23u) | (140u << 14u) | (192u << 3u) | 7u;
    const float edge = cos(0.6108652382f);
    if (abs(mu*Upt04RectangleBeam(l,mu)-1.0f) > 1e-5f ||
        abs(edge*Upt04RectangleBeam(l,edge)-0.2f) > 1e-5f ||
        !isfinite(Upt04RectangleBeam(l,1e-7f)) || Upt04RectangleBeam(l,0)!=0) ++failures;
    s = Upt04SampleAnalyticLight(l,p+float3(0,0,-8),uv);
    if (s.status != kUpt04SampleValidPositive || s.solidAnglePdf != 1 ||
        any(s.radiance != float3(2,4,6))) ++failures;
    const float tight = Upt04RectangleBeam(l,0.70710678f);
    l.padding0 += 80u << 14u;
    if (Upt04RectangleBeam(l,0.70710678f) <= tight ||
        abs(mu*Upt04RectangleBeam(l,mu)-1.0f) > 1e-5f) ++failures;
    l.padding0 -= 100u << 14u;
    if (Upt04SampleAnalyticLight(l,p+float3(0,0,-8),uv).status!=kUpt04SampleInvalid) ++failures;
    l.padding0 = 16383u << 3u;
    if (Upt04SampleAnalyticLight(l,p+float3(0,0,-8),uv).status!=kUpt04SampleInvalid) ++failures;
    l.padding0 = 7u;
    if (Upt04RectangleBeam(l,.1f)!=1) ++failures;
    l.uvOrDoomParams.y = 8;
    float3 viewer = p+float3(0,0,-8);
    s = Upt04SampleAnalyticLight(l,viewer,uv);
    if (s.status != kUpt04SampleValidPositive || abs(s.solidAnglePdf - 4) > 1e-5f) ++failures;
    if (abs(asfloat(s.reserved) - 0.0625f) > 1e-6f) ++failures;
    if (Upt04RectangleAreaPdf(l,viewer,p) != asfloat(s.reserved)) ++failures;
    if (Upt04RectangleAreaPdf(l,p+float3(0,5,-8),p) != 0) ++failures;
    if (Upt04RectangleAreaPdf(l,viewer,p+float3(0,0,1)) != 0) ++failures;
    // h = d. A lateral displacement of 4 clips half the short axis.
    s = Upt04SampleAnalyticLight(l,p+float3(0,4,-8),uv);
    if (s.status != kUpt04SampleValidPositive || abs(asfloat(s.reserved)-0.125f)>1e-6f) ++failures;
    if (Upt04SampleAnalyticLight(l,p+float3(0,6,-8),uv).status != kUpt04SampleInvalid) ++failures;
    if (Upt04SampleAnalyticLight(l,p+float3(0,0,1),uv).status != kUpt04SampleInvalid) ++failures;
    if (Upt04SampleAnalyticLight(l,p,uv).status != kUpt04SampleInvalid) ++failures;
    l.primitiveIndex = asuint(1.5707963267948966f);
    if (Upt04SampleAnalyticLight(l,p+float3(0,6,-8),uv).status != kUpt04SampleValidPositive) ++failures;
    // Local (1,0) is inside (2,.5), outside (.5,2). Center, normal,
    // total area and viewer do not change across the edit.
    l.primitiveIndex = asuint(0.0f);
    l.uvOrDoomParams.y = 0;
    l.normalAndArea.w = 4;
    l.instanceId = asuint(4.0f);
    float3 savedEndpoint = p + float3(-1,0,0);
    if (Upt04RectangleAreaPdf(l,viewer,savedEndpoint) != 0.25f) ++failures;
    l.instanceId = asuint(1.0f);
    if (Upt04RectangleAreaPdf(l,viewer,savedEndpoint) != 0) ++failures;
    l.instanceId = 0;
    if (Upt04SampleAnalyticLight(l,viewer,uv).status != kUpt04SampleInvalid) ++failures;
    l.flags = kUpt04LightCurrentSampleable;
    if (Upt04SampleAnalyticLight(l,viewer,uv).status != kUpt04SampleValidPositive) ++failures;
    failureCount[0] = uint(failures);
}
