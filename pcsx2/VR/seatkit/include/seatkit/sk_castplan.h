/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_CASTPLAN_H
#define SEATKIT_SK_CASTPLAN_H

#include "sk_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sk_cast_kind {
    SK_CAST_NONE = 0,
    SK_CAST_WHOLE_MONO,
    SK_CAST_WHOLE_STEREO,
    SK_CAST_CROP,
    SK_CAST_NO_VIEW
} sk_cast_kind;

typedef enum sk_cast_why {
    SK_CAST_SENT = 0, SK_CAST_NOT_ARMED, SK_CAST_NO_GAME, SK_CAST_NO_FRAME, SK_CAST_EMPTY_CROP, SK_CAST_NO_VIEW_ROW,
    SK_CAST_NO_SEAT
} sk_cast_why;

typedef struct sk_cast_inputs {
    uint32_t struct_size;
    int      mode;
    unsigned armed_seat_mask;
    unsigned running_seat_mask;
    int      game_running;
    int      has_frame;
    uint32_t frame_w, frame_h;
    int      layered;
    float    screen_aspect;
    uint32_t view_w, view_h;
    uint32_t max_eye_w, max_eye_h;
    uint32_t max_image_w[SK_MAX_SEATS + 1];
    size_t   budget_bytes;
    sk_layout_snapshot layout;
} sk_cast_inputs;

#define SK_CAST_DEFAULT_BUDGET_BYTES SK_MAX_SEAT_FRAME_BYTES

typedef struct sk_cast_stretch {
    uint32_t  layer;
    sk_rect_i src;
    float     srcf[4];
    sk_rect_i dst;
} sk_cast_stretch;

#define SK_MAX_STRETCHES (4 * (SK_MAX_SEATS - 1))

typedef struct sk_cast_part {
    int       kind;
    int       why;
    int       pixel_layout;
    uint32_t  eyes;
    uint32_t  eye_w, eye_h;
    sk_rect_i in_target;
    int       viewport;
    int       seat_capped;
    int       budget_capped;
    float     display_aspect;
} sk_cast_part;

typedef struct sk_cast_plan {
    uint32_t        struct_size;
    uint32_t        target_w, target_h;
    uint32_t        stretch_count;
    sk_cast_stretch stretch[SK_MAX_STRETCHES];
    int             shared;
    sk_cast_part    part[SK_MAX_SEATS + 1];
} sk_cast_plan;

int sk_cast_decide(const sk_cast_inputs *in, sk_cast_plan *out);

void sk_cast_fit_to_cap(uint32_t w, uint32_t h, uint32_t max_w, uint32_t max_h, uint32_t *out_w, uint32_t *out_h);

const char *sk_cast_kind_name(int kind);
const char *sk_cast_why_name(int why);

#ifdef __cplusplus
}
#endif
#endif
