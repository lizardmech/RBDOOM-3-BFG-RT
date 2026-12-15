// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RB_WORLD_SCREEN_WEAPON_LAYOUT_HLSLI
#define RB_WORLD_SCREEN_WEAPON_LAYOUT_HLSLI

uint2 WeaponScreenSummaryAddress(uint tile, uint quadrant)
{
    // Final atlas row, after the 1024 two-texel world light records.
    return uint2(2048u+tile*8u+quadrant*2u,3840u);
}

#endif
