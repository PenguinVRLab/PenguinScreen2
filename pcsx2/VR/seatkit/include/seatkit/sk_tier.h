/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_TIER_H
#define SEATKIT_SK_TIER_H

#include "sk_types.h"

#ifdef __cplusplus
extern "C" {
#endif

int sk_headlook_allowed(sk_mode mode, int seat, int split_active, int player_has_camera_lever);

typedef struct sk_tier_inputs {
    uint32_t struct_size;
    int mode;
    int seat;
    int split_active;
    int has_view;
    int player_has_camera_lever;
    int player_has_fov_lever;
    int head_pose_valid;
    int curved_available;
} sk_tier_inputs;

sk_tier sk_tier_choose(const sk_tier_inputs *in);

const char *sk_tier_name(sk_tier t);

#ifdef __cplusplus
}
#endif
#endif
