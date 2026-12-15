// Primary object motion from the local accepted motion supplier. Reconstruct
// barycentrics from the true committed world position, never hardware barycentrics.
import upt_scene_contract;
import upt_scene_bindings;
import upt_scene_geometry;
#if UPT_COMPACT_GEOMETRY
import upt_compact_access;
#endif

public bool UptPrimaryMotionBarycentrics(float3 position,float3 p0,float3 p1,float3 p2,out float3 barycentrics)
{
    barycentrics=float3(1,0,0);
    float3 edge0=p1-p0,edge1=p2-p0,delta=position-p0;
    float d00=dot(edge0,edge0),d01=dot(edge0,edge1),d11=dot(edge1,edge1);
    float d20=dot(delta,edge0),d21=dot(delta,edge1);
    float denominator=d00*d11-d01*d01;
    if(abs(denominator)<=1.0e-10)return false;
    float inverse=1.0/denominator;
    float v=(d11*d20-d01*d21)*inverse,w=(d00*d21-d01*d20)*inverse;
    barycentrics=float3(1.0-v-w,v,w);return all(barycentrics==barycentrics);
}
public float3 UptPrimaryTransformPoint(UptSceneTransform transform,float3 point)
{
    return float3(dot(transform.row0,float4(point,1)),dot(transform.row1,float4(point,1)),dot(transform.row2,float4(point,1)));
}

// Requires an accepted full triangle receipt. CPU preparation enforces source
// continuity and full previous spans; invalid geometry uses the separate
// conservative fallback and must never enter motion reconstruction.
#if UPT_COMPACT_GEOMETRY
float4 CgMotionPrevious(uint i){return UptCompactAttribute(3,1,i);}
float4 CgMotionDynamicPrevious(uint i){return UptCompactAttribute(3,1,i);}
float4 CgMotionCurrent(uint i){return UptCompactAttribute(1,0,i);}
#else
float4 CgMotionPrevious(uint i){return gUptSkinnedPreviousPositions[i];}
float4 CgMotionDynamicPrevious(uint i){return gUptDynamicPreviousPositions[i];}
float4 CgMotionCurrent(uint i){return gUptDynamicPosition[i];}
#endif
public bool UptPrimaryObjectMotion(UptSceneTriangleAddress triangle,float3 worldPosition,
    out float3 previousWorldPosition,out uint status)
{
    previousWorldPosition=float3(0,0,0);status=7u;
    uint surfaceClass=triangle.fact.triangleClassAndFlags&kUptTriangleSurfaceClassMask;
    uint kind=triangle.instance.instanceKind;
    if(surfaceClass==2u) {
        status=8u;
        if(kind==3u) {
            UptSceneInstance instance=triangle.instance;
            if((instance.continuityFlags&12u)!=12u||instance.previousPositionPool!=3u||
                instance.previousPositionBase==0xffffffffu)return false;
            if(any(triangle.localVertices>=instance.previousPositionCount))return false;
            uint3 previous=instance.previousPositionBase+triangle.localVertices;
            if(any(previous<instance.previousPositionBase))return false;
            status=9u;
            if(any(previous>=gUptScene.skinnedPreviousPositionCount)){status=10u;return false;}
            float3 bary;
            if(!UptPrimaryMotionBarycentrics(worldPosition,UptScenePosition(triangle,0u).xyz,
                UptScenePosition(triangle,1u).xyz,UptScenePosition(triangle,2u).xyz,bary))return false;
            // Identical admitted world-space vertices imply identity motion.
            // Preserve the true hit, rather than reintroduce ray/triangle and
            // interpolation rounding into the moving-receiver test.
            float3 old0=CgMotionPrevious(previous.x).xyz,old1=CgMotionPrevious(previous.y).xyz,old2=CgMotionPrevious(previous.z).xyz;
            if(all(old0==UptScenePosition(triangle,0u).xyz)&&all(old1==UptScenePosition(triangle,1u).xyz)&&all(old2==UptScenePosition(triangle,2u).xyz)) {
                previousWorldPosition=worldPosition;status=0u;return all(previousWorldPosition==previousWorldPosition);
            }
            previousWorldPosition=old0*bary.x+old1*bary.y+old2*bary.z;
            status=0u;return all(previousWorldPosition==previousWorldPosition);
        }
        if(kind!=1u||triangle.instance.legacyCustomInstanceId!=1u){status=7u;return false;}
        uint primitive=triangle.legacyPrimitive;
        if(gUptScene.mergedMotionCount==0u||gUptScene.mergedMotionIndexCount==0u||gUptScene.dynamicPreviousPositionCount==0u||
            primitive>=gUptScene.mergedMotionIndexCount)return false;
        uint dispatchIndex=gUptSceneMergedMotionIndexes[primitive];
        if(dispatchIndex==0xffffffffu||dispatchIndex>=gUptScene.mergedMotionCount)return false;
        UptSceneMergedMotion dispatch=gUptSceneMergedMotion[dispatchIndex];
        if(primitive<dispatch.dynamicTriangleOffset||primitive>=dispatch.dynamicTriangleOffset+dispatch.triangleCount)return false;
        if((dispatch.flags&3u)!=3u||dispatch.previousPositionOffset==0xffffffffu)return false;
        status=9u;
        uint localTriangle=primitive-dispatch.dynamicTriangleOffset;
        uint indexOffset=dispatch.dynamicIndexOffset+localTriangle*3u;
        if(indexOffset+2u>=gUptScene.pools[1].y||dispatch.vertexCount==0u||dispatch.triangleCount==0u)return false;
        uint3 indexes=uint3(gUptDynamicIndices[indexOffset],gUptDynamicIndices[indexOffset+1u],gUptDynamicIndices[indexOffset+2u]);
        uint vertexEnd=dispatch.dynamicVertexOffset+dispatch.vertexCount;
        if(any(indexes<dispatch.dynamicVertexOffset)||any(indexes>=vertexEnd)||any(indexes>=gUptScene.pools[1].x))return false;
        float3 bary;
        if(!UptPrimaryMotionBarycentrics(worldPosition,CgMotionCurrent(indexes.x).xyz,
            CgMotionCurrent(indexes.y).xyz,CgMotionCurrent(indexes.z).xyz,bary))return false;
        status=10u;
        uint3 previous=dispatch.previousPositionOffset+(indexes-dispatch.dynamicVertexOffset);
        if(any(previous>=gUptScene.dynamicPreviousPositionCount))return false;
        previousWorldPosition=CgMotionDynamicPrevious(previous.x).xyz*bary.x+
            CgMotionDynamicPrevious(previous.y).xyz*bary.y+CgMotionDynamicPrevious(previous.z).xyz*bary.z;
        status=0u;return all(previousWorldPosition==previousWorldPosition);
    }
    if(kind!=2u||surfaceClass!=1u)return false;
    status=11u;
    if((triangle.instance.continuityFlags&3u)!=3u)return false;
    status=12u;
    if(triangle.instance.currentTransformIndex>=gUptScene.currentTransformCount||
        triangle.instance.previousTransformIndex>=gUptScene.previousTransformCount)return false;
    UptSceneTransform current=gUptSceneCurrentTransforms[triangle.instance.currentTransformIndex];
    UptSceneTransform previous=gUptScenePreviousTransforms[triangle.instance.previousTransformIndex];
    float3 local0=UptScenePosition(triangle,0u).xyz,local1=UptScenePosition(triangle,1u).xyz,local2=UptScenePosition(triangle,2u).xyz;
    float3 current0=UptPrimaryTransformPoint(current,local0),current1=UptPrimaryTransformPoint(current,local1),current2=UptPrimaryTransformPoint(current,local2);
    float3 bary;
    if(!UptPrimaryMotionBarycentrics(worldPosition,current0,current1,current2,bary))return false;
    // Rigid motion is the admitted current local triangle under the previous
    // transform. Equal transforms make that mapping exactly the identity.
    // Do this after the unchanged barycentric validity check.
    if(all(current.row0==previous.row0)&&all(current.row1==previous.row1)&&all(current.row2==previous.row2)) {
        previousWorldPosition=worldPosition;status=0u;return all(previousWorldPosition==previousWorldPosition);
    }
    float3 prev0=UptPrimaryTransformPoint(previous,local0),prev1=UptPrimaryTransformPoint(previous,local1),prev2=UptPrimaryTransformPoint(previous,local2);
    previousWorldPosition=prev0*bary.x+prev1*bary.y+prev2*bary.z;
    status=0u;return all(previousWorldPosition==previousWorldPosition);
}
