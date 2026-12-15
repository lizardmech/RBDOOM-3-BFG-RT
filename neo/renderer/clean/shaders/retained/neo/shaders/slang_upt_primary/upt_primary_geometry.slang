// Primary accepted-hit arithmetic ported from the local accepted HLSL producer.
// Keep interpolation-before-rigid-transform; secondary evaluation is different.
import upt_scene_contract;
import upt_scene_geometry;
import upt_scene_bindings;

public struct UptPrimaryVertex
{
    public float4 position,normal,texCoord,color,color2,tangent,bitangent;
};
public struct UptPrimaryFrame
{
    public float3 geometricNormal,normal,tangent,bitangent;
    public float2 texCoord,normalTexCoord;
    public float4 vertexColor,vertexColorAdd;
    public bool posedFrame;
};
public float3 UptPrimarySafeNormalize(float3 value,float3 fallback)
{
    float lengthSquared=dot(value,value);
    return lengthSquared>1.0e-8?value*rsqrt(lengthSquared):fallback;
}
public float3 UptPrimaryPerpendicular(float3 normal)
{
    float3 axis=abs(normal.z)<0.999?float3(0,0,1):float3(0,1,0);
    return UptPrimarySafeNormalize(cross(axis,normal),float3(1,0,0));
}
float3 UptPrimaryTransformVector(UptSceneTransform transform,float3 value)
{
    return float3(dot(transform.row0.xyz,value),dot(transform.row1.xyz,value),dot(transform.row2.xyz,value));
}
float UptPrimaryHandedness(UptSceneTransform transform)
{
    return dot(cross(transform.row0.xyz,transform.row1.xyz),transform.row2.xyz)<0.0?-1.0:1.0;
}
bool UptPrimaryCapturedFrame(float3 normal,float4 capturedTangent,float4 capturedBitangent,
    float handedness,out float3 tangent,out float3 bitangent)
{
    float3 tangentFallback=UptPrimaryPerpendicular(normal);
    float3 bitangentFallback=UptPrimarySafeNormalize(cross(normal,tangentFallback),float3(0,1,0));
    float3 rawTangent=capturedTangent.xyz;
    float3 projectedTangent=rawTangent-normal*dot(normal,rawTangent);
    float tangentLengthSquared=dot(projectedTangent,projectedTangent);
    if(tangentLengthSquared<=1.0e-8||abs(capturedTangent.w)<0.5) {
        tangent=tangentFallback;bitangent=bitangentFallback;return false;
    }
    tangent=projectedTangent*rsqrt(tangentLengthSquared);
    float3 rawBitangent=capturedBitangent.xyz;
    float3 projectedBitangent=rawBitangent-normal*dot(normal,rawBitangent)-tangent*dot(tangent,rawBitangent);
    float bitangentLengthSquared=dot(projectedBitangent,projectedBitangent);
    if(bitangentLengthSquared>1.0e-8)bitangent=projectedBitangent*rsqrt(bitangentLengthSquared);
    else {
        float sign=(capturedTangent.w<0.0?-1.0:1.0)*handedness;
        bitangent=UptPrimarySafeNormalize(cross(normal,tangent)*sign,bitangentFallback);
    }
    return true;
}

public UptPrimaryFrame UptPrimaryInterpolateFrame(UptPrimaryVertex v0,UptPrimaryVertex v1,UptPrimaryVertex v2,
    uint instanceKind,uint triangleFlags,UptSceneTransform transform,float2 hitBarycentrics,float3 rayDirection)
{
    UptPrimaryFrame result=(UptPrimaryFrame)0;
    bool rigid=instanceKind==2u;
    bool routed=instanceKind>=2u;
    float3 barycentrics=float3(1.0-hitBarycentrics.x-hitBarycentrics.y,hitBarycentrics.x,hitBarycentrics.y);
    float3 p0=v0.position.xyz,p1=v1.position.xyz,p2=v2.position.xyz;
    float3 worldRayFallback=routed?UptPrimarySafeNormalize(-rayDirection,float3(0,0,1)):float3(0,0,1);
    float3 objectGeometricNormal=UptPrimarySafeNormalize(cross(p1-p0,p2-p0),worldRayFallback);
    result.geometricNormal=rigid?UptPrimarySafeNormalize(UptPrimaryTransformVector(transform,objectGeometricNormal),worldRayFallback):objectGeometricNormal;
    float3 rawNormal=v0.normal.xyz*barycentrics.x+v1.normal.xyz*barycentrics.y+v2.normal.xyz*barycentrics.z;
    float3 objectInterpolatedNormal=UptPrimarySafeNormalize(rawNormal,objectGeometricNormal);
    result.normal=rigid?UptPrimarySafeNormalize(UptPrimaryTransformVector(transform,objectInterpolatedNormal),result.geometricNormal):objectInterpolatedNormal;
    // Accepted routed geometry ignores the world-only force-geometric flag.
    if(!routed&&(triangleFlags&0x10000u)!=0u)result.normal=result.geometricNormal;
    result.texCoord=v0.texCoord.xy*barycentrics.x+v1.texCoord.xy*barycentrics.y+v2.texCoord.xy*barycentrics.z;
    result.normalTexCoord=v0.texCoord.zw*barycentrics.x+v1.texCoord.zw*barycentrics.y+v2.texCoord.zw*barycentrics.z;
    result.vertexColor=saturate(v0.color*barycentrics.x+v1.color*barycentrics.y+v2.color*barycentrics.z);
    result.vertexColorAdd=saturate(v0.color2*barycentrics.x+v1.color2*barycentrics.y+v2.color2*barycentrics.z);
    float3 tangentFallback=UptPrimaryPerpendicular(result.normal);
    float3 bitangentFallback=UptPrimarySafeNormalize(cross(result.normal,tangentFallback),float3(0,1,0));
    float4 capturedTangent=v0.tangent*barycentrics.x+v1.tangent*barycentrics.y+v2.tangent*barycentrics.z;
    float4 capturedBitangent=v0.bitangent*barycentrics.x+v1.bitangent*barycentrics.y+v2.bitangent*barycentrics.z;
    if(rigid) {
        capturedTangent.xyz=UptPrimaryTransformVector(transform,capturedTangent.xyz);
        capturedBitangent.xyz=UptPrimaryTransformVector(transform,capturedBitangent.xyz);
    }
    // MD5 interaction.vs skins N, T and signed B independently. Preserve their
    // relative lengths and skew after interpolation, including across mirrors.
    // Divide all three by |N| so the unperturbed frame still has a unit normal.
    if(instanceKind==3u && dot(rawNormal,rawNormal)>1.0e-8 &&
        abs(dot(cross(capturedTangent.xyz,capturedBitangent.xyz),result.normal))>1.0e-5) {
        const float scale=rsqrt(dot(rawNormal,rawNormal));
        result.tangent=capturedTangent.xyz*scale;
        result.bitangent=capturedBitangent.xyz*scale;
        result.posedFrame=true;
    } else if(!UptPrimaryCapturedFrame(result.normal,capturedTangent,capturedBitangent,
        rigid?UptPrimaryHandedness(transform):1.0,result.tangent,result.bitangent)) {
        float3 dp1=p1-p0,dp2=p2-p0;
        float2 duv1=v1.texCoord.xy-v0.texCoord.xy,duv2=v2.texCoord.xy-v0.texCoord.xy;
        float determinant=duv1.x*duv2.y-duv1.y*duv2.x;
        if(abs(determinant)>1.0e-8) {
            float inverseDeterminant=1.0/determinant;
            float3 rawTangent=(dp1*duv2.y-dp2*duv1.y)*inverseDeterminant;
            float3 rawBitangent=(dp2*duv1.x-dp1*duv2.x)*inverseDeterminant;
            if(rigid) {
                rawTangent=UptPrimaryTransformVector(transform,rawTangent);
                rawBitangent=UptPrimaryTransformVector(transform,rawBitangent);
            }
            result.tangent=UptPrimarySafeNormalize(rawTangent-result.normal*dot(result.normal,rawTangent),tangentFallback);
            result.bitangent=UptPrimarySafeNormalize(rawBitangent-result.normal*dot(result.normal,rawBitangent)-result.tangent*dot(result.tangent,rawBitangent),bitangentFallback);
            if(dot(cross(result.tangent,result.bitangent),result.normal)<0.0)result.bitangent=-result.bitangent;
        } else {
            result.tangent=tangentFallback;result.bitangent=bitangentFallback;
        }
    }
    return result;
}

UptPrimaryVertex UptPrimaryLoadVertex(UptSceneTriangleAddress triangle,uint corner)
{
    UptPrimaryVertex v;
    v.position=UptScenePosition(triangle,corner);v.normal=UptSceneNormal(triangle,corner);
    v.texCoord=UptSceneUv(triangle,corner);v.color=UptSceneColor(triangle,corner);
    v.color2=UptSceneColorAdd(triangle,corner);v.tangent=UptSceneTangent(triangle,corner);
    v.bitangent=UptSceneBitangent(triangle,corner);return v;
}
// Caller must have a successful primary ResolveTriangle receipt. Never invoke
// this function on conservative invalid-metadata hits.
public UptPrimaryFrame UptPrimaryLoadFrame(UptSceneTriangleAddress triangle,float2 barycentrics,float3 rayDirection)
{
    UptSceneTransform transform=(UptSceneTransform)0;
    if(triangle.instance.instanceKind==2u)transform=gUptSceneCurrentTransforms[triangle.instance.currentTransformIndex];
    return UptPrimaryInterpolateFrame(UptPrimaryLoadVertex(triangle,0u),UptPrimaryLoadVertex(triangle,1u),
        UptPrimaryLoadVertex(triangle,2u),triangle.instance.instanceKind,triangle.fact.triangleClassAndFlags,transform,barycentrics,rayDirection);
}
