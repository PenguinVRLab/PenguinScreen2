/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_LAYOUT_H
#define SEATKIT_SK_LAYOUT_H

#include "sk_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sk_layout_kind {
    SK_LAYOUT_HORIZONTAL = 0,
    SK_LAYOUT_VERTICAL   = 1,
    SK_LAYOUT_GRID       = 2,
    SK_LAYOUT_GRID3      = 3
} sk_layout_kind;

typedef enum sk_split_present {
    SK_SPLIT_FOCUS  = 0,
    SK_SPLIT_DUO    = 1,
    SK_SPLIT_LOCAL  = 2,
    SK_SPLIT_MIRROR = 3
} sk_split_present;

typedef enum sk_multitap {
    SK_MULTITAP_NONE  = 0,
    SK_MULTITAP_PORT1 = 1
} sk_multitap;

typedef struct sk_layout_row {
    int        players;
    int        layout_word;
    int        layout;
    int        has_rects;
    sk_rect_f  rects[SK_MAX_VIEWS];
    int        local_view;
    int        local_pad_port;
    int        seat_views[SK_MAX_SEATS + 1];
    int        multitap;
    int        present;
    int        stereo_on;
    float      side_scale;
    float      side_angle_deg;
} sk_layout_row;

typedef struct sk_layout_rows {
    uint32_t      struct_size;
    int           count;
    sk_layout_row row[SK_MAX_LAYOUT_ROWS];
} sk_layout_rows;

typedef struct sk_layout_snapshot {
    int        split_active;
    int        players;
    int        views;
    sk_rect_f  rect[SK_MAX_VIEWS];
    int        local_view;
    int        local_pad_port;
    int        view_of_seat[SK_MAX_SEATS + 1];
    int        multitap;
    int        present;
    int        stereo_on;
    float      side_scale;
    float      side_angle_deg;
    float      sep_scale;
} sk_layout_snapshot;

typedef enum sk_layout_error {
    SK_LAYOUT_OK = 0,
    SK_LAYOUT_ERR_PLAYERS,
    SK_LAYOUT_ERR_DUPLICATE_ROW,
    SK_LAYOUT_ERR_LOCAL_VIEW,
    SK_LAYOUT_ERR_RECT_RANGE,
    SK_LAYOUT_ERR_RECT_OVERLAP,
    SK_LAYOUT_ERR_GRID3_NO_RECTS,
    SK_LAYOUT_ERR_KIND_COUNT,
    SK_LAYOUT_ERR_SEAT_VIEWS,
    SK_LAYOUT_ERR_LOCAL_PAD_PORT,
    SK_LAYOUT_ERR_STRUCT_SIZE
} sk_layout_error;

sk_layout_error sk_layout_validate(sk_layout_rows *rows, int *bad_row);

const sk_layout_row *sk_layout_select(const sk_layout_rows *rows, int players, int layout_word);

void sk_layout_snapshot_of(const sk_layout_row *row, unsigned armed_seat_mask, sk_layout_snapshot *out);

const char *sk_layout_kind_name(int kind);
const char *sk_layout_error_name(sk_layout_error e);

#ifdef __cplusplus
}
#endif
#endif
