# SPDX-License-Identifier: GPL-3.0-or-later
"""Check GGX on Slang's CPU target, before reconstruction or tone mapping."""
import ctypes
from _ctypes import FreeLibrary
import os
from pathlib import Path
import subprocess
import tempfile

TEST = r"""
import upt05_material_openpbr;
import upt_material_response;
RWStructuredBuffer<float4> results;

bool checkGloss(float roughness, float metalness)
{
    const float3 n = float3(0, 0, 1);
    // Drive the same material response used at camera and continuation hits.
    float3 base = float3(0.5f), spec;
    float authored;
    UptApplyRmao(float2(roughness, metalness), base, spec, authored);
    const float f0 = lerp(0.04f, 0.5f, metalness);
    if (authored != roughness || any(abs(spec - f0) > 1.e-6f) ||
        any(abs(base - 0.5f * (1.0f - metalness)) > 1.e-6f)) return false;
    // Zero qualifies for the separate mirror route before GGX regularization.
    // Check the finite-lobe fallback below as well.
    roughness = authored;
    const float alpha = max(roughness * roughness, 0.001f);
    const float a2 = alpha * alpha;
    const float peak = Upt05OpenPbrEvaluateGgx(float3(f0), roughness, n, n, n).x;
    const float peakPdf = 1.0f / (4.0f * kUpt05PbrPi * a2);
    results[0] = float4(peak, 0, 0, 0);
    bool ok = abs(peak / (f0 * peakPdf) - 1.0f) < 1.e-4f;
    // Oblique mirror and near-grazing directions on a tilted surface.
    const float3 tilted = float3(0.6f, 0, 0.8f);
    for (int j = 0; j < 2; ++j) {
        const float cosV = j != 0 ? 0.01f : 0.5f;
        const float3 v = tilted * cosV + float3(0, sqrt(1 - cosV * cosV), 0);
        const float3 l = reflect(-v, tilted);
        const float d = Upt05OpenPbrGgxReflectionPdf(roughness, tilted, l, v);
        const float brdf = Upt05OpenPbrEvaluateGgx(float3(f0), roughness, tilted, l, v).x;
        const float g = Upt05OpenPbrSmithG1(cosV, alpha);
        ok = ok && abs(d * cosV / (peakPdf * g) - 1) < 0.001f &&
            abs(brdf * cosV / d - g * Upt05OpenPbrFresnelSchlick(float3(f0), cosV).x) < 0.001f;
    }

    // At normal incidence the VNDF samples tan^2(theta_h) = a^2 u / (1-u).
    // Check the density independently; a shared clamp cancels in BRDF / PDF.
    const uint count = 1024;
    float energy = 0, reflectedSpot = 0;
    for (uint i = 0; i < count; ++i) {
        const float u = (float(i) + 0.5f) / float(count);
        float3 wi;
        const bool valid = Upt05OpenPbrSampleGgxVndf(roughness, n, n, float2(u, 0.125f), wi);
        if (valid != (a2 * u < 1.0f - u)) return false;
        if (!valid) continue;
        const float pdf = Upt05OpenPbrGgxReflectionPdf(roughness, n, wi, n);
        const float scale = (1.0f - u) + a2 * u;
        ok = ok && abs(pdf / (peakPdf * scale * scale) - 1.0f) < 0.001f;
        const float response = Upt05OpenPbrEvaluateGgx(float3(f0), roughness, n, wi, n).x * wi.z / pdf;
        if (!(response >= 0 && response <= 1.00001f)) return false;
        energy += response / float(count);
        // Unit white disk around the mirror direction, tan(half-angle) = 0.01.
        if (wi.z > (1.0f - 0.0001f) / (1.0f + 0.0001f))
            reflectedSpot += response / float(count);
    }
    results[0] = float4(peak, reflectedSpot, energy, 0);
    const float disk = f0 * 0.0001f / (0.0001f + a2);
    return ok && abs(reflectedSpot - disk) < 0.002f * f0 &&
        energy > 0.30f * f0 && energy <= 1.001f * f0 &&
        (roughness > 0.2f || energy >= 0.99f * f0);
}

[shader("compute")]
[numthreads(1, 1, 1)]
void checkGgx()
{
    const float2 material = results[0].xy;
    results[0] = float4(0);
    // Expected perceptual roughness from the editor's legacy conversion.
    // Clipping doubled brightness breaks the last two probes.
    float3 spec;
    float r;
    UptLegacyPBRFromSpecmap(float3(0.25f), spec, r);
    if (abs(r - 0.47235607f) > 1.e-5f) return;
    UptLegacyPBRFromSpecmap(float3(0.5f), spec, r);
    if (abs(r - 0.35872987f) > 1.e-5f) return;
    UptLegacyPBRFromSpecmap(float3(0.75f), spec, r);
    if (abs(r - 0.31736170f) > 1.e-5f) return;
    UptLegacyPBRFromSpecmap(float3(1.0f), spec, r);
    if (abs(r - 0.29976393f) > 1.e-5f || any(abs(spec - 1.0f) > 1.e-5f)) return;
    if (checkGloss(material.x, material.y)) results[0].w = 1;
}
"""


def main():
    shader = Path(__file__).resolve().parents[1] / "shaders/retained/neo/shaders/slang_upt04"
    compiler = Path(os.environ["VULKAN_SDK"]) / "Bin/slangc.exe"
    with tempfile.TemporaryDirectory(prefix="pt-ggx-") as directory:
        source = Path(directory) / "test.slang"
        source.write_text(TEST, encoding="utf-8")
        output = source.with_suffix(".dll")
        subprocess.run([str(compiler), str(source), "-target", "shader-sharedlib",
                        "-entry", "checkGgx", "-I", str(shader),
                        "-I", str(shader.parent / "slang_upt_primary"), "-o", str(output)], check=True)
        library = ctypes.CDLL(str(output))
        result = (ctypes.c_float * 4)()
        args = (ctypes.c_size_t * 2)(ctypes.addressof(result), 1)
        errors = 0
        try:
            for r in (0, .001, .02, .04, .05, .1, .2, .3, .6, 1):
                for m in (0, .2, 1):
                    result[:] = (r, m, 0, 0)
                    library.checkGgx_Thread((ctypes.c_uint32 * 6)(), None, ctypes.byref(args))
                    peak, spot, energy, ok = result
                    print(f"r {r:.3f} m {m:.1f} peak {peak:.5f} disk {spot:.6f} white {energy:.6f} {bool(ok)}")
                    errors += ok != 1
        finally:
            FreeLibrary(library._handle)
        if errors:
            raise AssertionError(f"{errors} GGX response checks failed")


if __name__ == "__main__":
    main()
