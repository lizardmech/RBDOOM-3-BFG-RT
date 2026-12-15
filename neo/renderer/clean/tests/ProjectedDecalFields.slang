// SPDX-License-Identifier: GPL-3.0-or-later
// Run with slangi ProjectedDecalFields.slang. No GPU or game required.
#include "../shaders/retained/neo/shaders/slang_upt_primary/upt_projected_decal_address.slang"

int main()
{
    uint failures = 0;
    for (uint id = 0; id <= 8191; ++id) {
        uint bits = UptPackProjectedDecal(id);
        // Temporal and spatial reuse must reject every marked receiver,
        // including chart 4096 whose original low 12 bits are all zero.
        if (((bits & kUptProjectedDecalMask) != 0) != (id != 0)) ++failures;
        for (uint kind = 0; kind < 4; ++kind) {
            uint permanent = kind == 0 ? 0 : kind == 1 ? kUptScreenFirstChart - 1 :
                kind == 2 ? kUptScreenFirstChart : kUptScreenFirstChart + kUptScreenTileCount - 1;
            uint packed = bits | (permanent << 16) | kind;
            if (UptUnpackProjectedDecal(packed) != id ||
                (packed & 15u) != kind || ((packed >> 16) & 4095u) != permanent) ++failures;
        }
        if ((bits & 0x0fff000fu) != 0) ++failures;
    }
    printf("Projected receiver fields: %u failures\n", failures);
    return failures == 0 ? 0 : 1;
}
