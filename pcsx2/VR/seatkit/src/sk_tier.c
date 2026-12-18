/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_tier.h"

int sk_headlook_allowed(sk_mode mode, int seat, int split_active, int player_has_camera_lever)
{
    if (seat < 1 || seat > SK_MAX_SEATS)
        return 0;
    switch (mode) {
    case SK_MODE_SHARED:
        return 0;
    case SK_MODE_SPLIT:
        if (!split_active)
            return 1;
        return player_has_camera_lever ? 1 : 0;
    case SK_MODE_OFF:
    default:
        return (seat == 1) ? 1 : 0;
    }
}

sk_tier sk_tier_choose(const sk_tier_inputs *in)
{
    int fov_ok;
    if (!in || in->struct_size != (uint32_t)sizeof(sk_tier_inputs))
        return SK_TIER_FLAT;
    fov_ok = in->player_has_fov_lever;
    if (in->mode == SK_MODE_SPLIT && in->split_active && in->has_view && in->player_has_camera_lever && fov_ok &&
        in->head_pose_valid)
        return SK_TIER_WORLD;
    return in->curved_available ? SK_TIER_CURVED : SK_TIER_FLAT;
}

const char *sk_tier_name(sk_tier t)
{
    switch (t) {
    case SK_TIER_WORLD: return "world";
    case SK_TIER_CURVED: return "curved";
    case SK_TIER_FLAT:
    default: return "flat";
    }
}
