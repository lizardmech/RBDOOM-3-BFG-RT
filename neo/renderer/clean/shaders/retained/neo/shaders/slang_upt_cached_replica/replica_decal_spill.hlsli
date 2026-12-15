// SPDX-License-Identifier: GPL-3.0-or-later

public float3 RcpDirectBackingTransmission(Upt04InitialTraceWork work,float3 receiver)
{
    if (work.lightType!=kUpt04LightEmissiveTriangle ||
        work.lightIndex>=gUpt04Control.currentLightCount) return 1.0;
    const uint4 directory=gUptDecalRows[0];
    if (directory.w<=1u && (directory.x==0u || gUptDecalRows[directory.x].x==0u))
        return 1.0;
    const Upt04UnifiedLightRecord light=Upt04LoadCurrentLightVisibilityRecord(work.lightIndex);
    if (light.instanceId==1u) return 1.0;
    const uint2 key=RcpDecalCanonicalKey(light.instanceId,light.primitiveIndex);

    // The Direct proposal retains the endpoint position. Only the static chart
    // selector is missing from the light record; no endpoint geometry reload.
    uint flags=1u;
    if (key.x==0u) {
        uint count,stride;
        gUpt04StaticTriangleClasses.GetDimensions(count,stride);
        if (key.y>=count) return 1.0;
        flags=gUpt04StaticTriangleClasses[key.y];
    }
    const UptReceiverDecal decal=RcpDecalAtEndpoint(light.instanceId,light.primitiveIndex,
        flags,work.directSamplePosition,receiver-work.directSamplePosition);
    return decal.decalTransmission;
}

void RcpExpandDecalSpillBounds(uint row,float3 a,float3 b,float3 c,
    inout float2 low,inout float2 high)
{
    const float3 ab=b-a, ac=c-a;
    const float3 normal=cross(ab,ac);
    const float area2=dot(normal,normal);
    if (!(area2>1e-12) || !isfinite(area2)) return;
    const float3 baryU=cross(ac,normal)/area2;
    const float3 baryV=cross(normal,ab)/area2;
    const float3 from=asfloat(gUptDecalRows[row].xyz);
    const float3 to=asfloat(gUptDecalRows[row+1u].xyz);
    [unroll]
    for (uint i=0u;i<8u;++i) {
        const float3 point=float3((i&1u)!=0u ? to.x : from.x,
            (i&2u)!=0u ? to.y : from.y,(i&4u)!=0u ? to.z : from.z)-a;
        const float2 uv=float2(dot(point,baryU),dot(point,baryV));
        low=min(low,uv);
        high=max(high,uv);
    }
}

float3 RcpDecalLocalPoint(uint transform,float3 point)
{
    const float4 p=float4(point,1.0);
    return float3(dot(p,asfloat(gUptDecalRows[transform])),dot(p,asfloat(gUptDecalRows[transform+1u])),
        dot(p,asfloat(gUptDecalRows[transform+2u])));
}

float3 RcpFreshDecalSpill(uint2 pixel,Upt04PrimarySurfaceRecord primary)
{
    if (!RcpFreshDecalEnabled() || !(gUpt04Control.emissiveScale>0.0)) return 0.0;
    const uint2 table=RcpDecalSpillDirectory();
    if (table.y==0u || (primary.materialAndSurface.z&0x40000u)!=0u) return 0.0;
    const uint index=pixel.y*RcpDimensions().x+pixel.x;
    const RcpSurface receiver=RcpSurfaceFromPrimary(primary,index);
    if (!receiver.valid) return 0.0;
    const uint seed=RcpHash(index ^ RcpHash(gRcpSettings.frame) ^ 0x6c8e9709u);
    const uint draw=min(uint(RcpRandom(seed,0u,0u)*float(table.y)),table.y-1u);
    const uint row=table.x+5u*draw;
    const uint4 record=gUptDecalRows[row];
    Upt04ResolvedTriangle triangle;
    if (!RcpResolveTransportTriangle(record.x,record.y,triangle)) return 0.0;
    if ((Upt04LoadMaterialRecord(triangle.materialIndex).flags&kUpt04MaterialAlphaTest)!=0u)
        return 0.0;

    const float3 a=triangle.vertex0.position.xyz, b=triangle.vertex1.position.xyz,
        c=triangle.vertex2.position.xyz;
    const float3 ab=b-a, ac=c-a;
    const float3 face=cross(ac,ab);
    const float doubleArea=length(face);
    if (!(doubleArea>1e-6) || !isfinite(doubleArea)) return 0.0;
    const float3 normal=face/doubleArea;
    float2 low=1.0, high=0.0;
    if (record.z!=0u) {
        const uint transform=gUptDecalRows[record.z].w>>1u;
        if (transform!=0u) {
            RcpExpandDecalSpillBounds(row+1u,RcpDecalLocalPoint(transform,a),
                RcpDecalLocalPoint(transform,b),RcpDecalLocalPoint(transform,c),low,high);
        } else {
            RcpExpandDecalSpillBounds(row+1u,a,b,c,low,high);
        }
    }
    if (record.w!=0u) RcpExpandDecalSpillBounds(row+3u,a,b,c,low,high);
    low=saturate(low-0.0001);
    high=saturate(high+0.0001);
    const float2 extent=high-low;
    if (!all(extent>0.0)) return 0.0;
    const float2 bary=low+extent*float2(RcpRandom(seed,0u,1u),RcpRandom(seed,0u,2u));
    if (bary.x+bary.y>1.0) return 0.0; // Preserve this null draw in the area density.
    const float3 position=a+ab*bary.x+ac*bary.y;
    const float3 segment=position-receiver.pos;
    const float distance2=dot(segment,segment);
    if (!(distance2>1e-8) || !isfinite(distance2)) return 0.0;
    const float3 wi=segment*rsqrt(distance2);
    const float cosine=dot(normal,-wi);
    if (!(cosine>0.0)) return 0.0;
    const float3 diffuse=RcpEvalLobe(receiver,wi,RcpDiffuse);
    if (!any(diffuse>0.0)) return 0.0;

    const UptReceiverDecal decal=RcpDecalAtEndpoint(record.x,record.y,triangle.triangleClassAndFlags,
        position,-wi);
    const float inversePdf=float(table.y)*doubleArea*extent.x*extent.y;
    const float3 value=diffuse*decal.physicalAdditive*
        (gUpt04Control.emissiveScale*inversePdf*cosine/distance2);
    if (!RcpFinite(value) || !any(value>0.0)) return 0.0;
    return RcpVisible(receiver.pos,receiver.ng,position,normal,true,true) ? value : float3(0.0);
}
