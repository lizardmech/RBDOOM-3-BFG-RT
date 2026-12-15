import upt04_random_contract;
#ifdef UPT04_CACHED_GI_BLUE_NOISE
import upt04_random_blue_noise;
#endif

public uint Upt04HashWord(uint value)
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    return value ^ (value >> 16u);
}

public float Upt04WhiteHash(Upt04RandomKey key)
{
#ifdef UPT04_CACHED_GI_BLUE_NOISE
    float blue;
    if (Upt04TryBlueNoise(key, blue)) return blue;
#endif
    uint value = 0x9e3779b9u;
    value = Upt04HashWord(value ^ key.pixelX);
    value = Upt04HashWord(value ^ key.pixelY);
    value = Upt04HashWord(value ^ key.frameSampleIndex);
    value = Upt04HashWord(value ^ key.passNamespace);
    value = Upt04HashWord(value ^ key.pathVertex);
    value = Upt04HashWord(value ^ key.streamNamespace);
    value = Upt04HashWord(value ^ key.dimension);
    value = Upt04HashWord(value ^ key.sampleOrdinal);
    value = Upt04HashWord(value ^ key.replayEpoch);
    return float(value >> 8u) * (1.0f / 16777216.0f);
}

public float2 Upt04ContinuationRandom2D(Upt04RandomKey key)
{
#ifdef UPT04_CACHED_GI_BLUE_NOISE
    float2 r2;
    if (Upt04TryR2Direction(key, r2)) return r2;
#endif
    float u = Upt04WhiteHash(key);
    key.dimension += 1u;
    return float2(u, Upt04WhiteHash(key));
}
