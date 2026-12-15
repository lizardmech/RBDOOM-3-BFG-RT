// Adapted from NVIDIA Remix update_nee_cache.comp.slang (0c9668865ef4).
// Copyright (c) 2023-2024, NVIDIA CORPORATION. All rights reserved.
// MIT permission and warranty terms are included in upt_nee_cache_core.slang
// and THIRD_PARTY_NOTICES.md. Keep the notice with this module.
import upt_nee_cache_core;

[[vk::binding(0,0)]] RWStructuredBuffer<uint2> gCandidates;
[[vk::binding(1,0)]] RWByteAddressBuffer gTasks;
[[vk::binding(2,0)]] StructuredBuffer<uint> gRemap;
struct Control { uint cellCount; uint reset; uint remapCount; uint lightCount; };
[[vk::push_constant]] ConstantBuffer<Control> control;

// 15 retained candidates + all 32 hash tasks. Unlike the original bounded
// atomic insertion, the 48 slots cannot overflow or discard a concurrent write.
groupshared uint2 candidateList[48][4];

uint Remap(uint id)
{
    // The replica can render a retained native scene more than once. Its
    // cache/tasks already name this publication; do not apply an old map twice.
    if((control.reset&2u)!=0u) return id<control.lightCount ? id:kNeeInvalid;
    if (id>=control.remapCount) return kNeeInvalid;
    uint result=gRemap[id];
    return result<control.lightCount && result<kNeeInvalid ? result:kNeeInvalid;
}

[numthreads(16,4,1)]
void main(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID)
{
    uint cell=group.x*4u+local.y;
    // Dispatch rounds up by four; all lanes in each row take the same branch.
    bool active=cell<control.cellCount;
    uint base=cell*kNeeEntries;
    uint count=active && (control.reset&1u)==0u ? min(gCandidates[base].x,15u):0u;
    uint2 old=uint2(kNeeInvalid,0u);
    if(local.x<count)
    {
        old=gCandidates[base+local.x+1u];
        old.x=Remap(old.x);
        uint decay=max(old.y/10u,1u);
        old.y=old.y>decay ? min(old.y-decay,1u<<25u):0u;
    }
    candidateList[local.x][local.y]=old;
    for(uint i=local.x;i<32u;i+=16u)
    {
        uint2 task=uint2(kNeeInvalid,0u);
        if(active)
        {
            uint address=(cell*kNeeTasks+i)*8u;
            if((control.reset&1u)==0u) task=gTasks.Load2(address);
            gTasks.Store2(address,uint2(0u));
        }
        task.x=task.y!=0u ? Remap(task.x&0xffffffu):kNeeInvalid;
        candidateList[16u+i][local.y]=task;
    }
    GroupMemoryBarrierWithGroupSync();
    if(active && local.x==0u)
    {
        // Remix decay, bounded new evidence, duplicate merge and strongest-15
        // retention. Serial per cell, parallel across cells; no cross-cell atomics.
        uint maxDelta=100u;
        for(uint i=0u;i<16u;++i) maxDelta=max(maxDelta,candidateList[i][local.y].y);
        uint size=0u;
        for(uint i=0u;i<48u;++i)
        {
            uint2 v=candidateList[i][local.y];
            if(i>=16u) v.y=min(v.y,maxDelta);
            if(v.x==kNeeInvalid || v.y==0u) continue;
            uint j=0u;
            for(;j<size;++j)
                if(candidateList[j][local.y].x==v.x) break;
            if(j<size) candidateList[j][local.y].y=min(candidateList[j][local.y].y+v.y,1u<<25u);
            else candidateList[size++][local.y]=v;
        }
        count=min(size,15u);
        for(uint i=0u;i<count;++i)
            for(uint j=i+1u;j<size;++j)
                if(candidateList[j][local.y].y>candidateList[i][local.y].y)
                {
                    uint2 v=candidateList[i][local.y];
                    candidateList[i][local.y]=candidateList[j][local.y];
                    candidateList[j][local.y]=v;
                }
        gCandidates[base]=uint2(count,0u);
        for(uint i=0u;i<15u;++i)
            gCandidates[base+i+1u]=i<count?candidateList[i][local.y]:uint2(0u);
    }
}
