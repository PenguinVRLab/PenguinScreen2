/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_TYPES_H
#define SEATKIT_SK_TYPES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SK_ABI_VERSION 1

#define SK_MAX_SEATS        4
#define SK_MAX_PLAYERS      4
#define SK_MAX_VIEWS        4
#define SK_MAX_LAYOUT_ROWS  8
#define SK_MAX_NATIVE_PORTS 8

typedef enum sk_mode {
    SK_MODE_OFF    = 0,
    SK_MODE_SHARED = 1,
    SK_MODE_SPLIT  = 2
} sk_mode;

typedef enum sk_state {
    SK_STATE_IDLE = 0,
    SK_STATE_CONNECTING,
    SK_STATE_WAITING,
    SK_STATE_RUNNING,
    SK_STATE_FAILED
} sk_state;

typedef enum sk_tier {
    SK_TIER_FLAT   = 0,
    SK_TIER_CURVED = 1,
    SK_TIER_WORLD  = 2
} sk_tier;

typedef struct sk_rect_f { float x, y, w, h; } sk_rect_f;

typedef struct sk_rect_i { int32_t x0, y0, x1, y1; } sk_rect_i;

typedef struct sk_pose {
    float orientation[4];
    float position[3];
    int   orientation_valid;
    int   position_valid;
} sk_pose;

typedef enum sk_pixel_layout {
    SK_PIXELS_MONO = 0,
    SK_PIXELS_SIDE_BY_SIDE = 1
} sk_pixel_layout;

#define SK_EYE_GUARD_COLS  1u
#define SK_CAP_EYE_WIDTH   1280u
#define SK_CAP_EYE_HEIGHT  2048u
#define SK_MAX_SEAT_FRAME_BYTES ((size_t)(SK_CAP_EYE_WIDTH * 2u + 2u * SK_EYE_GUARD_COLS + 64u) * 4u * SK_CAP_EYE_HEIGHT)

typedef struct sk_screen {
    uint32_t struct_size;
    int   known;
    float arc_deg;
    float height_m;
    float distance_m;
    float voffset_m;
    float aspect;
    int   follow_head;
    int   curve_fallback;
    int   force_fallback;
    int   primary_mode;
    int   primary_cylinder;
    int   primary_surface;
    int   primary_stereo;
    int   crop;
    uint64_t described_at;
    float curvature;
    float flat_distance_m;
} sk_screen;

#ifdef __cplusplus
}
#endif
#endif
