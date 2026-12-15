/*
 * Copyright (c) 2023-2026, NVIDIA CORPORATION. All rights reserved.
 * Copyright (c) 2023, NVIDIA CORPORATION. All rights reserved.
 * Copyright (c) 2023-2024, NVIDIA CORPORATION. All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */

// Adapted from Remix nee_cache.h / nee_cache_data.h (0c9668865ef4).
// UPT adapter: one dense-light domain represents both analytical lights and
// actual emissive triangles. Store learned discrete weights, not cached geometry
// or evaluated radiance. A collision changes the proposal, never visibility.
public static const uint kNeeCells = 32768u;
public static const uint kNeeEntries = 16u; // header + 15 uint2 candidates
public static const uint kNeeTasks = 32u;
public static const uint kNeeInvalid = 0x00ffffffu;

public uint NeeHash(uint x)
{
    x = ((x >> 16) ^ x) * 0x45d9f3bu;
    x = ((x >> 16) ^ x) * 0x45d9f3bu;
    return (x >> 16) ^ x;
}
public float NeeRandom(uint x) { return float(NeeHash(x) >> 8u) * (1.0f / 16777216.0f); }
#ifdef UPT04_CACHED_GI_BLUE_NOISE
import upt04_random_blue_noise;
import upt04_random_contract;
#endif

// The old white sequence is retained exactly when the experiment is off.
// Cache discovery/ranking still calls NeeRandom directly and is unchanged.
public float NeeProposalRandom(uint seed, uint dimension)
{
#ifdef UPT04_CACHED_GI_BLUE_NOISE
    Upt04RandomKey key = (Upt04RandomKey)0;
    key.passNamespace = kUpt04PassInitial;
    key.streamNamespace = 0x0900u;
    key.dimension = dimension;
    float blue;
    if (Upt04TryBlueNoise(key, blue)) return blue;
#endif
    return NeeRandom(seed);
}

// Remix aligned logarithmic grid. Normal-dependent jitter is deliberately
// omitted here: one deterministic cell makes every conditional proposal PDF
// reproducible. Camera motion changes the LOD, but never freezes learning.
public uint NeeCell(float3 position, float3 camera)
{
    float distance = max(256.0f, length(position-camera));
    int level = int(floor(log(distance)));
    float voxelSize = exp(float(level)) / 8.0f;
    int3 grid = int3(floor((position + 1.6180339887f) / voxelSize));
    uint key0 = ((uint(grid.x)&0xffffu)<<16u) | (uint(grid.y)&0xffffu);
    uint key1 = ((uint(grid.z)&0xffffu)<<16u) | ((uint(level+127)&255u)<<8u);
    return (NeeHash(key0)^NeeHash(key1)) & (kNeeCells-1u);
}

public struct NeeSelection { public uint index; public float pdf; };

// Remix cache/fallback mixture, restricted to one UPT scheduled light class.
// The same mixture density is returned for BOTH branches, including a fallback
// light also present in the cache. Entries are unique after update/remapping.
public NeeSelection NeeSelect(StructuredBuffer<uint2> cache, uint cell,
    uint start, uint count, uint seed, uint dimensionBase = 0u)
{
    NeeSelection result = (NeeSelection)0;
    result.index = kNeeInvalid;
    if (count == 0u) return result;
    uint uniformIndex = start + min(uint(NeeProposalRandom(seed^0x3193u, dimensionBase)*float(count)),count-1u);
    uint chosen = uniformIndex;
    float total = 0.0f, chosenWeight = 0.0f, uniformWeight = 0.0f;
    uint base = cell*kNeeEntries;
    uint n = min(cache[base].x, kNeeEntries-1u);
    for (uint i=0u;i<n;++i)
    {
        uint2 entry = cache[base+i+1u];
        if (entry.x < start || entry.x-start >= count) continue;
        float weight = float(entry.y);
        total += weight;
        if (weight > NeeProposalRandom(seed ^ (0x9e3779b9u*(i+1u)), dimensionBase+2u+i) * total)
        { chosen = entry.x; chosenWeight = weight; }
        if (entry.x == uniformIndex) uniformWeight += weight;
    }
    const float fallback = total>0.0f ? 0.2f : 1.0f;
    if (NeeProposalRandom(seed^0x915f77f5u, dimensionBase+1u) < fallback)
    { chosen=uniformIndex; chosenWeight=uniformWeight; }
    result.index = chosen;
    result.pdf = (1.0f-fallback)*(total>0.0f ? chosenWeight/total : 0.0f) + fallback/float(count);
    return result;
}

// Remix task hashing/ranking and integer accumulation. The rank clamp limits
// firefly influence on discovery; radiance itself is not clamped by this cache.
// The per-event cap additionally prevents uint wrap even if every x2/x3 hit
// in the dispatch hashes to one slot. The caller declares its maximum events:
// the original secondary-only policy uses two; primary plus secondary uses three.
public void NeeLearn(RWByteAddressBuffer tasks, uint cell, uint light,
    float3 radiance, uint frame, uint pixelCount, uint maxObservations = 2u)
{
    if (light>=kNeeInvalid || !all(isfinite(radiance))) return;
    float value = max(dot(radiance,float3(0.2126f,0.7152f,0.0722f)),0.0f);
    uint cap = (0xffffffffu / max(pixelCount,1u)) / max(maxObservations,1u);
    uint amount = min(uint(min(value,1000.0f)*100.0f),cap);
    if (amount==0u) return;
    uint rank = uint(firstbithigh(max(uint(min(value,50.0f)*1000.0f),1u)));
    uint address = (cell*kNeeTasks+(NeeHash(light+frame)&31u))*8u;
    uint unused;
    tasks.InterlockedMax(address,light | (rank<<24u),unused);
    tasks.InterlockedAdd(address+4u,amount,unused);
}
