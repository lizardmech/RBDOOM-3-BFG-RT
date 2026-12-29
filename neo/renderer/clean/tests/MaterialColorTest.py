# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise native and legacy PT base color, material editor and reflected-hit classification on Slang CPU."""
import ctypes
from _ctypes import FreeLibrary
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile

PROBE = r"""
import upt_primary_material;
import upt_scene_contract;
import upt_material_response;
import upt04_material_classifier;
import upt04_material_live_contract;
import upt04_material_texture_decode;

RWStructuredBuffer<float4> samples;

[shader("compute")]
[numthreads(1, 1, 1)]
void checkColor()
{
    // Texture method zero injects a constant YCoCg texel through the normal
    // primary material builder without requiring a GPU texture binding.
    UptPrimaryMaterialControls ctl = (UptPrimaryMaterialControls)0;
    ctl.textureInfo.w = 4 + 16;
    UptPrimaryShadingInput hit = (UptPrimaryShadingInput)0;
    UptSceneResponse m = (UptSceneResponse)0;
    m.flags = 2u;
    for (uint i = 0; i < 256; ++i) {
        m.classification1 = 1u << 10;
        m.debugAlbedo = float4(128.0f/255, 128.0f/255, 0, float(i)/255);
        UptPrimaryMaterial p = UptPrimaryBuildMaterial(ctl, m, hit, float2(0), float2(0));
        // Secondary classifier with the same decoded input, a partial metal
        // and roughness that must remain in its original numeric domain.
        Upt04SmokeMaterialRecord secondary = (Upt04SmokeMaterialRecord)0;
        secondary.padding1 = m.classification1;
        float3 base = UptBsdfBaseColor(Upt04MaterialYCoCgToRgb(m.debugAlbedo), true);
        float3 spec = float3(0);
        float r = 0;
        Upt04ApplyMaterialClassifier(secondary, base, float3(.5, .25, 1), true, spec, r);
        samples[i] = float4(p.diffuseAlbedo.r, p.specularF0.r, base.r, spec.r);
        samples[256+i] = float4(r, UptBsdfBaseColor(float3(.5), false));

        m.classification1 = 2u << 10;
        p = UptPrimaryBuildMaterial(ctl, m, hit, float2(0), float2(0));
        secondary.padding1 = m.classification1;
        base = UptBsdfBaseColor(Upt04MaterialYCoCgToRgb(m.debugAlbedo), true);
        spec = float3(.06);
        r = .37;
        Upt04ApplyMaterialClassifier(secondary, base, float3(.5, .25, 1), true, spec, r);
        samples[512+i] = float4(p.diffuseAlbedo.r, base.r, spec.r, r);
    }
    m.debugAlbedo = float4(.5, .25, .75, 1);
    m.flags = 0;
    for (uint key = 0; key < 8; ++key) {
        m.classification0 = (key % 4) << 16;
        m.classification1 = (key >= 4 ? 2u : 1u) << 10;
        UptPrimaryMaterial p = UptPrimaryBuildMaterial(ctl, m, hit, float2(0), float2(0));
        samples[768+key*2] = float4(p.diffuseAlbedo, p.roughness);
        samples[769+key*2] = float4(p.specularF0, p.opacity);
    }
    m.classification0 = 0;
    m.specularTextureIndex = 0xffffffffu;
    ctl.textureInfo.w = 4 + 32;
    ctl.emissiveViewScale = 1;
    m.emissiveTextureIndex = 0xffffffffu;
    m.emissiveColor = float4(.8, .25, .1, 1);
    // Regular diffuse plus an independent emission stage and a luma cutout.
    m.flags = 8u | 1u | 64u;
    hit.surfaceClass = 1u;
    UptPrimaryMaterial lit = UptPrimaryBuildMaterial(ctl, m, hit, float2(0), float2(0));
    samples[784] = float4(lit.diffuseAlbedo, lit.opacity);
    samples[785] = float4(lit.emissiveRadiance, lit.roughness);
    for (uint j = 0; j < 7; ++j) {
        m.flags = j == 0 ? 128u : j == 1 ? kUptMaterialAdditiveArtwork :
                  j == 2 ? kUptMaterialAnimatedUv : j == 3 ? 257u : 0u;
        m.diffuseTextureIndex = j == 5 ? 0xffffffffu : 0u;
        hit.surfaceClass = j == 4 ? 3u : 2u;
        hit.translucentSubtype = j == 4 ? 5u : 0u;
        hit.vertexColor = float4(.5, 1, 1, 1);
        UptPrimaryMaterial p = UptPrimaryBuildMaterial(ctl, m, hit, float2(0), float2(0));
        samples[786+j] = float4(p.diffuseAlbedo, p.opacity);
    }
    // A non-gray packed sample with Co = 32/255, Cg = -16/255.
    m.flags = 2u;
    m.debugAlbedo = float4(160, 112, 0, 128) / 255.0f;
    m.classification1 = 3u << 10;
    UptPrimaryMaterial packed = UptPrimaryBuildMaterial(ctl, m, hit, float2(0), float2(0));
    samples[793] = float4(packed.diffuseAlbedo, packed.opacity);
    samples[794] = float4(UptBsdfBaseColor(Upt04MaterialYCoCgToRgb(m.debugAlbedo), true), 1);
}
"""


def linear(x):
    return x / 12.92 if x <= .04045 else ((x + .055) / 1.055) ** 2.4


def check(actual, expected, name):
    if not all(math.isclose(a, e, abs_tol=2e-6) for a, e in zip(actual, expected, strict=True)):
        raise AssertionError((name, actual, expected))


def main():
    shaders = Path(__file__).resolve().parents[1] / "shaders/retained/neo/shaders"
    compiler = Path(os.environ["VULKAN_SDK"]) / "Bin/slangc.exe"
    with tempfile.TemporaryDirectory(prefix="pt-color-") as directory:
        src, dll, info = (Path(directory) / n for n in ("color.slang", "color.dll", "params.json"))
        src.write_text(PROBE, encoding="utf-8")
        subprocess.run([str(compiler), str(src), "-target", "shader-sharedlib",
                        "-entry", "checkColor", "-DUPT_COMPILED_DECALS=1",
                        "-I", str(shaders / "slang_upt_primary"), "-I", str(shaders / "slang_upt04"),
                        "-reflection-json", str(info), "-o", str(dll)], check=True)
        bindings = {p["name"]: p["binding"] for p in json.loads(info.read_bytes())["parameters"]}
        args = ctypes.create_string_buffer(max(b["offset"] + b["size"] for b in bindings.values()))
        results = ((ctypes.c_float * 4) * 795)()
        edits = ctypes.create_string_buffer(264)
        # Keys 1..3 use metalness override, half-strength tint and a pair
        # of 1x1 albedo/response maps. Repeat the edits on a legacy material.
        struct.pack_into("I", edits, 0, 3)
        struct.pack_into("I", edits, 64, 2 | (32767 << 17))
        struct.pack_into("III", edits, 112, 0, 0x0000ff, 32768)
        struct.pack_into("4I", edits, 160+16, 260, 1, 1, 3)
        struct.pack_into("4I", edits, 160+32, 256, 1, 1, 0)
        struct.pack_into("8B", edits, 256, 10, 128, 180, 255, 7, 255, 200, 255)
        for name, buf, count in (("samples", results, len(results)),
                                  ("gUptMaterialOverrides", edits, len(edits))):
            struct.pack_into("PP", args, bindings[name]["offset"], ctypes.addressof(buf), count)
        library = ctypes.CDLL(str(dll))
        try:
            library.checkColor_Thread((ctypes.c_uint32 * 6)(), None, ctypes.byref(args))
        finally:
            FreeLibrary(library._handle)

    for i in range(256):
        x = linear(i/255)
        check(results[i], (x, .04, .75*x, .03+.25*x), i)
        check(results[256+i], (.5, .5, .5, .5), i)
        check(results[512+i], (x, x, .06, .37), i)
    source = (.5, .25, .75)
    rgb = tuple(map(linear, source))
    dielectric = (.04,)*3
    black = (0.,)*3
    weight = 32768 / 65535
    tinted = tuple(linear(c + weight*(t-c)) for c, t in zip(source, (1, 0, 0)))
    bitmap = tuple(linear(c/255) for c in (10, 128, 180))
    for key, (base, spec, rough) in enumerate(((rgb, dielectric, 0), (black, rgb, 0),
                                               (tinted, dielectric, 0), (black, bitmap, 7/255),
                                               (rgb, black, 1), (black, rgb, 1),
                                               (tinted, black, 1), (black, bitmap, 7/255))):
        check(results[768+2*key], (*base, rough), key)
        check(results[769+2*key], (*spec, 1), key)
    check(results[784], (*rgb, .75), "luma coverage")
    check(results[785], (1.4, .4375, .175, 1), "emission")
    modulated = tuple(c*c for c in source)
    for j, (name, base, alpha) in enumerate((
            ("debug", source, 1), ("additive", rgb, 1), ("flow", modulated, 1),
            ("iris", modulated, .25), ("GUI", (.25, .25, .75), 1),
            ("untextured", source, 1), ("skinned", rgb, 1))):
        check(results[786+j], (*base, alpha), name)
    packed = tuple(linear(c/255) for c in (176, 112, 112))
    check(results[793], (*packed, 1), "packed camera fallback")
    check(results[794], (*packed, 1), "packed secondary")
    print("Native and legacy 256-level camera and secondary classification passed. "
          "YCoCg, RGB, metal, tint, bitmap, emission, cutout and effect controls passed.")


if __name__ == "__main__":
    main()
