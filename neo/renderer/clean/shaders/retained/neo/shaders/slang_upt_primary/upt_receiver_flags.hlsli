// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RB_UPT_RECEIVER_FLAGS
#define RB_UPT_RECEIVER_FLAGS
#define UPT_RECEIVER_VERSION_MASK 0x00ff0000u
#define UPT_RECEIVER_DEPTH_HACK 0x01000000u
// Current-view weapon screen tile plus one; zero denotes no emitting owner.
#define UPT_RECEIVER_WEAPON_SCREEN_SHIFT 25u
#define UPT_RECEIVER_WEAPON_SCREEN_MASK 0x3e000000u
#if (UPT_RECEIVER_WEAPON_SCREEN_MASK & (UPT_RECEIVER_DEPTH_HACK | UPT_RECEIVER_VERSION_MASK | 0x0000ffffu)) != 0
#error Weapon screen owner overlaps another receiver field
#endif
#if (UPT_RECEIVER_DEPTH_HACK & (UPT_RECEIVER_VERSION_MASK | 0x0000ffffu)) != 0
#error Receiver depth-hack flag overlaps the version or low flags
#endif
#endif
