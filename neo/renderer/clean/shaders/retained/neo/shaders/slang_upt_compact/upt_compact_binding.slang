import upt_compact_raw;
public struct UptCompactPoolRecord {
    public UptCompactStream streams[8];
    public uint extent,previousExtent,bytes,flags;
    public uint generationLo,generationHi,reserved0,reserved1;
};
public struct UptCompactPublication {
    public uint abiVersion,generationLo,generationHi,sceneGeneration;
    public uint activePools,reserved0,reserved1,reserved2;
};
public [[vk::binding(566,3)]] ConstantBuffer<UptCompactPublication> gUptCompactPublication;
public [[vk::binding(567,3)]] StructuredBuffer<UptCompactPoolRecord> gUptCompactPools;
public [[vk::binding(568,3)]] ByteAddressBuffer gUptCompactStatic;
public [[vk::binding(569,3)]] ByteAddressBuffer gUptCompactDynamic;
public [[vk::binding(570,3)]] ByteAddressBuffer gUptCompactRigid;
public [[vk::binding(571,3)]] ByteAddressBuffer gUptCompactSkinned;
