// Narrow Vulkan storage conversion shared in form with local upt04_binary16.
// This emits GLSL.std.450 packing, not native 16-bit arithmetic capabilities.
public uint UptPrimaryPackUv(float2 uv){return packHalf2x16(uv);}
public float2 UptPrimaryUnpackUv(uint packed)
{
    return spirv_asm {result:$$vector<float,2> = OpExtInst glsl450 UnpackHalf2x16 $packed};
}
