import upt_compact_access;
import upt_compact_binding;
import upt04_geometry_contract;
import upt04_hot48;
[[vk::binding(0,0)]] RWStructuredBuffer<Upt04HotVertex48> output0;
[[vk::binding(1,0)]] RWStructuredBuffer<Upt04HotVertex48> output1;
[[vk::binding(2,0)]] RWStructuredBuffer<Upt04HotVertex48> output2;
[[vk::binding(3,0)]] RWStructuredBuffer<Upt04HotVertex48> output3;
// Decode in each pool's original space. No transform or extra normalization.
Upt04HotVertex48 Expand(uint pool,uint i) {
    UptCompactVertexData raw=UptCompactLoadVertex(UptCompactResolveVertexLayout(pool),pool,i);
    Upt04HotVertex48 v=(Upt04HotVertex48)0;
    v.position=raw.position.xyz;v.normal=raw.normal.xyz;v.uv=raw.texCoord.xy;
    v.color=raw.color;return v;
}
[numthreads(64,1,1)] void main(uint3 id:SV_DispatchThreadID) {
    uint i=id.x;
    if(i<gUptCompactPools[0].extent)output0[i]=Expand(0u,i);
    if(i<gUptCompactPools[1].extent)output1[i]=Expand(1u,i);
    if(i<gUptCompactPools[2].extent)output2[i]=Expand(2u,i);
    if(i<gUptCompactPools[3].extent)output3[i]=Expand(3u,i);
}
