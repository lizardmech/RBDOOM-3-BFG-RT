// SPDX-License-Identifier: GPL-3.0-or-later
struct GlassVertex {
    float3 position;
    float2 uv;
    float3 normal;
    float3 tangent;
    float handedness;
};
struct GlassDraw {
    float4 row0, row1, row2;
    uint4 mesh; // first vertex, mask, normal map, filter
    uint4 coverageControl; // alpha cutoff and scale bits, reserved, draw flags
};
static const uint kGlassDrawBytes = 216;
static const float kGlassDistortionLimit = 12.0;
static const float kGlassCoverageNear = 0.1;
struct GlassView {
    float4 origin, forward, left, up;
    uint4 source; // receiver width, height, dispatch x, y
    float4 jitter; // receiver xy, coverage xy, in their respective pixels
    float4 extent; // output width, height, viewmodel near, reflection lighting tier
    uint4 snapshot; // display origin and copied extent
    uint4 screens; // phase (0 optics, 1 behind glass, 2 in front), optical coverage present
};

float3 GlassTransform(GlassDraw d, float3 p, float w)
{
    float4 v = float4(p, w);
    return float3(dot(d.row0,v),dot(d.row1,v),dot(d.row2,v));
}

bool LateSameReceiverPlane(float3 point, float3 normal, float3 samplePoint, float3 sampleNormal)
{
    // Allow for the rounding of published world positions, not physical gaps between surfaces.
    const float3 magnitude = max(abs(point), abs(samplePoint));
    const float roundoff = 4.0 * 1.1920929e-7 * max(1.0, max(magnitude.x, max(magnitude.y, magnitude.z)));
    return dot(normal, sampleNormal) >= 0.99999 &&
        abs(dot(samplePoint - point, normal)) <= roundoff &&
        abs(dot(samplePoint - point, sampleNormal)) <= roundoff;
}
