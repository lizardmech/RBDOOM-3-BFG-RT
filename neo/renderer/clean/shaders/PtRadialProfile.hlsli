// SPDX-License-Identifier: GPL-3.0-or-later
// Shared by the PT projector, editor plot and native profile tests.
// Distances are fractions of the spill radius on a plane facing the light.
#ifndef PT_RADIAL_PROFILE
#define PT_RADIAL_PROFILE
#ifdef __cplusplus
namespace renderer_clean::radial {
using uint = uint32_t;
#define PT_LENS_FN inline
#else
#define PT_LENS_FN
#endif

PT_LENS_FN float PtLensFade(float distanceFromCenter, float width)
{
    if (distanceFromCenter <= 0.0f) return 1.0f;
    if (distanceFromCenter >= width) return 0.0f;
    const float x = distanceFromCenter / width;
    return 1.0f - x*x*(3.0f - 2.0f*x);
}

// Ring payload: center and half-width in 1/255 radius units, signed
// contrast biased by 100. Zero contrast is exactly neutral.
PT_LENS_FN float PtLensRing(float r, uint bits)
{
    const float center = float(bits & 255u) / 255.0f;
    const float width = float((bits >> 8u) & 255u) / 255.0f;
    const float gain = (float((bits >> 16u) & 255u) - 100.0f) * 0.01f;
    return 1.0f + gain * PtLensFade(r < center ? center-r : r-center, width);
}

PT_LENS_FN float PtRadialProfile(float r, uint lens, uint ringA, uint ringB)
{
    if (!(r >= 0.0f && r < 1.0f)) return 0.0f;
    const float radius = float((ringA >> 24u) | ((ringB >> 24u) << 8u)) / 65535.0f;
    const float soft = float((lens >> 14u) & 255u) / 255.0f;
    const float outer = float((lens >> 4u) & 1023u) / 1023.0f;
    const float spill = float((lens >> 22u) & 511u) / 511.0f;
    const float core = PtLensFade(r-radius*(1.0f-soft), radius*soft);
    const float halo = spill * PtLensRing(r, ringA) * PtLensRing(r, ringB);
    return (core + (1.0f-core)*halo) * PtLensFade(r-(1.0f-outer), outer);
}

#undef PT_LENS_FN
#ifdef __cplusplus
}
#endif
#endif
