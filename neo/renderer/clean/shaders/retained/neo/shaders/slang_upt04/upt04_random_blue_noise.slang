import upt04_random_contract;

// Cached-GI initial proposals and explicitly opted-in spatial sampling.
// Research replay retains its persisted white-hash provider. Initialize from
// the original screen pixel, including compacted X3 work, never queue position.
public [[vk::binding(80, 0)]] Texture2DArray<float> gUptInitialBlueNoise;
public [[vk::binding(81, 0)]] Texture2DArray<float2> gUptR2Offsets;
static uint2 bluePixel;
static uint blueFrame;
static uint blueMode;

public void Upt04InitializeBlueNoise(uint2 pixel, uint frame, uint mode)
{
    bluePixel = pixel;
    blueFrame = frame;
    blueMode = mode;
}

uint BlueHash(uint v)
{
    v ^= v >> 16u; v *= 0x7feb352du;
    v ^= v >> 15u; v *= 0x846ca68bu;
    return v ^ (v >> 16u);
}

public float Upt04BlueNoiseValue(Upt04RandomKey key)
{
    uint dimension = key.dimension + key.pathVertex * 17u
        + key.sampleOrdinal * 131u;
    uint stream = BlueHash(key.streamNamespace ^ (key.passNamespace * 0x9e3779b9u));
    uint tile = blueMode == 2u
        ? BlueHash((bluePixel.x >> 7u) ^ BlueHash(bluePixel.y >> 7u)) : 0u;
    uint2 shift = uint2(0xC13FA9A9u * dimension, 0x91E10DA5u * dimension) >> 25u;
    uint scramble = BlueHash(stream ^ tile);
    shift += uint2(scramble, scramble >> 7u) & 127u;
    uint2 texel = (bluePixel + shift) & 127u;
    float mask = gUptInitialBlueNoise.Load(int4(int2(texel), int(blueFrame & 63u), 0));
    // R8_UNORM includes both 0 and 1. Use 256 distinct bin centers.
    mask = (round(mask * 255.0f) + 0.5f) * (1.0f / 256.0f);
    uint rotation = BlueHash(scramble ^ BlueHash(dimension) ^ BlueHash(blueFrame >> 6u));
    return frac(mask + float(rotation >> 8u) * (1.0f / 16777216.0f));
}

public bool Upt04TryBlueNoise(Upt04RandomKey key, out float value)
{
    value = 0.0f;
    // Do not blue-noise reservoir replacement, roulette, or reuse decisions.
    bool proposal = key.streamNamespace == kUpt04StreamMaterialLobeSelection
        || key.streamNamespace == kUpt04StreamInitialLocalLightIdentity
        || key.streamNamespace == kUpt04StreamAnalyticLightSelection
        || key.streamNamespace == kUpt04StreamEmissiveLightSelection
        || key.streamNamespace == kUpt04StreamEnvironmentDirectionU
        || key.streamNamespace == 0x0900u // Fresh Remix NEE cache proposals.
        || key.streamNamespace == kUpt04StreamIndirectContinuationU;
    // Mode 3 changes paired GI directions only, never these scalar proposals.
    if (blueMode == 0u || blueMode == 3u || !proposal) return false;

    value = Upt04BlueNoiseValue(key);
    return true;
}

public bool Upt04TryR2Direction(Upt04RandomKey key, out float2 value)
{
    value = float2(0.0f);
    // The cached-GI producer has exactly two continuation slots, addressed by
    // path vertex, independent of branches/roulette/compacted queue position.
    if (blueMode != 3u || key.streamNamespace != kUpt04StreamIndirectContinuationU
        || key.pathVertex >= 2u || key.sampleOrdinal != 0u) return false;
    float2 mask = gUptR2Offsets.Load(int4(int2(bluePixel & 127u), 0, 0));
    uint2 offset = (uint2(round(mask * 255.0f)) << 24u) + 0x00800000u;
    uint n = blueFrame + key.pathVertex * 0x9e3779b9u;
    // Fixed-point R2 increments: floor(2^32/g), floor(2^32/g^2), plastic g.
    // Unsigned wrap keeps fractional precision during long sessions. No short
    // frame-modulo reset and no per-frame rehash of the spatial offsets.
    uint2 phase = offset + n * uint2(0xC13FA9A9u, 0x91E10DA5u);
    value = float2(phase >> 8u) * (1.0f / 16777216.0f);
    return true;
}
