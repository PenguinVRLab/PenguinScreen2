/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_layout.h"

#include <math.h>
#include <string.h>

#define SK_RECT_SLACK   1e-4f
#define SK_OVERLAP_AREA 0.001f

static sk_rect_f sk_rect(float x, float y, float w, float h)
{
    sk_rect_f r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    return r;
}

static int sk_derive_rects(sk_layout_row *row)
{
    int v;
    for (v = 0; v < SK_MAX_VIEWS; v++)
        row->rects[v] = sk_rect(0.0f, 0.0f, 0.0f, 0.0f);
    switch (row->layout) {
    case SK_LAYOUT_HORIZONTAL:
        row->rects[0] = sk_rect(0.0f, 0.0f, 1.0f, 0.5f);
        row->rects[1] = sk_rect(0.0f, 0.5f, 1.0f, 0.5f);
        return 1;
    case SK_LAYOUT_VERTICAL:
        row->rects[0] = sk_rect(0.0f, 0.0f, 0.5f, 1.0f);
        row->rects[1] = sk_rect(0.5f, 0.0f, 0.5f, 1.0f);
        return 1;
    case SK_LAYOUT_GRID:
        row->rects[0] = sk_rect(0.0f, 0.0f, 0.5f, 0.5f);
        row->rects[1] = sk_rect(0.5f, 0.0f, 0.5f, 0.5f);
        row->rects[2] = sk_rect(0.0f, 0.5f, 0.5f, 0.5f);
        row->rects[3] = sk_rect(0.5f, 0.5f, 0.5f, 0.5f);
        return 1;
    default:
        return 0;
    }
}

static int sk_rect_in_frame(const sk_rect_f *r)
{
    if (!isfinite(r->x) || !isfinite(r->y) || !isfinite(r->w) || !isfinite(r->h))
        return 0;
    if (r->x < 0.0f || r->y < 0.0f || r->w <= 0.0f || r->h <= 0.0f)
        return 0;
    return (r->x + r->w <= 1.0f + SK_RECT_SLACK) && (r->y + r->h <= 1.0f + SK_RECT_SLACK);
}

static float sk_minf(float a, float b) { return a < b ? a : b; }
static float sk_maxf(float a, float b) { return a > b ? a : b; }

static int sk_rects_overlap(const sk_rect_f *a, const sk_rect_f *b)
{
    const float ox = sk_maxf(0.0f, sk_minf(a->x + a->w, b->x + b->w) - sk_maxf(a->x, b->x));
    const float oy = sk_maxf(0.0f, sk_minf(a->y + a->h, b->y + b->h) - sk_maxf(a->y, b->y));
    return ox * oy > SK_OVERLAP_AREA;
}

static sk_layout_error sk_check_row(sk_layout_row *row)
{
    int v, w, s;
    unsigned pinned = 0u;
    if (row->players < 2 || row->players > SK_MAX_PLAYERS || row->players > SK_MAX_VIEWS)
        return SK_LAYOUT_ERR_PLAYERS;
    if (row->local_view < 0 || row->local_view >= row->players)
        return SK_LAYOUT_ERR_LOCAL_VIEW;
    if (row->layout == SK_LAYOUT_GRID3 && !row->has_rects)
        return SK_LAYOUT_ERR_GRID3_NO_RECTS;
    if (row->layout < SK_LAYOUT_HORIZONTAL || row->layout > SK_LAYOUT_GRID3)
        return SK_LAYOUT_ERR_KIND_COUNT;
    if (!row->has_rects) {
        if ((row->layout == SK_LAYOUT_HORIZONTAL || row->layout == SK_LAYOUT_VERTICAL) && row->players != 2)
            return SK_LAYOUT_ERR_KIND_COUNT;
        if (row->layout == SK_LAYOUT_GRID && row->players != 4)
            return SK_LAYOUT_ERR_KIND_COUNT;
        sk_derive_rects(row);
    }
    for (v = 0; v < row->players; v++)
        if (!sk_rect_in_frame(&row->rects[v]))
            return SK_LAYOUT_ERR_RECT_RANGE;
    for (v = 0; v < row->players; v++)
        for (w = v + 1; w < row->players; w++)
            if (sk_rects_overlap(&row->rects[v], &row->rects[w]))
                return SK_LAYOUT_ERR_RECT_OVERLAP;
    for (s = 2; s <= SK_MAX_SEATS; s++) {
        const int pin = row->seat_views[s];
        if (pin == -1)
            continue;
        if (pin < 0 || pin >= row->players || pin == row->local_view || (pinned & (1u << pin)))
            return SK_LAYOUT_ERR_SEAT_VIEWS;
        pinned |= 1u << pin;
    }
    return SK_LAYOUT_OK;
}

sk_layout_error sk_layout_validate(sk_layout_rows *rows, int *bad_row)
{
    int i, j;
    if (bad_row)
        *bad_row = -1;
    if (!rows || rows->struct_size != (uint32_t)sizeof(sk_layout_rows))
        return SK_LAYOUT_ERR_STRUCT_SIZE;
    if (rows->count < 0 || rows->count > SK_MAX_LAYOUT_ROWS)
        return SK_LAYOUT_ERR_PLAYERS;
    for (i = 0; i < rows->count; i++) {
        const sk_layout_error e = sk_check_row(&rows->row[i]);
        if (e != SK_LAYOUT_OK) {
            if (bad_row)
                *bad_row = i;
            return e;
        }
        for (j = 0; j < i; j++)
            if (rows->row[j].players == rows->row[i].players && rows->row[j].layout_word == rows->row[i].layout_word) {
                if (bad_row)
                    *bad_row = i;
                return SK_LAYOUT_ERR_DUPLICATE_ROW;
            }
    }
    return SK_LAYOUT_OK;
}

const sk_layout_row *sk_layout_select(const sk_layout_rows *rows, int players, int layout_word)
{
    const sk_layout_row *any = NULL;
    int i;
    if (!rows || rows->count < 0 || rows->count > SK_MAX_LAYOUT_ROWS)
        return NULL;
    for (i = 0; i < rows->count; i++) {
        const sk_layout_row *r = &rows->row[i];
        if (r->players != players || r->present == SK_SPLIT_MIRROR)
            continue;
        if (r->layout_word == layout_word && layout_word != -1)
            return r;
        if (r->layout_word == -1 && !any)
            any = r;
    }
    return any;
}

void sk_layout_snapshot_of(const sk_layout_row *row, unsigned armed_seat_mask, sk_layout_snapshot *out)
{
    int v, s;
    unsigned used = 0u;
    memset(out, 0, sizeof(*out));
    for (v = 0; v < SK_MAX_VIEWS; v++)
        out->rect[v] = sk_rect(0.0f, 0.0f, 1.0f, 1.0f);
    for (s = 0; s <= SK_MAX_SEATS; s++)
        out->view_of_seat[s] = -1;
    out->side_scale = 0.4f;
    out->side_angle_deg = 35.0f;
    out->stereo_on = 1;
    out->sep_scale = 1.0f;
    if (!row)
        return;

    out->split_active = 1;
    out->players = row->players;
    out->views = row->players;
    for (v = 0; v < SK_MAX_VIEWS; v++)
        out->rect[v] = (v < row->players) ? row->rects[v] : sk_rect(0.0f, 0.0f, 0.0f, 0.0f);
    out->local_view = row->local_view;
    out->local_pad_port = row->local_pad_port;
    out->multitap = row->multitap;
    out->present = row->present;
    out->stereo_on = row->stereo_on;
    out->side_scale = row->side_scale;
    out->side_angle_deg = row->side_angle_deg;
    if (row->local_view >= 0 && row->local_view < SK_MAX_VIEWS && row->rects[row->local_view].w > 0.0f)
        out->sep_scale = row->rects[row->local_view].w;

    out->view_of_seat[1] = row->local_view;
    if (row->local_view >= 0 && row->local_view < SK_MAX_VIEWS)
        used |= 1u << row->local_view;
    for (s = 2; s <= SK_MAX_SEATS; s++) {
        const int pin = row->seat_views[s];
        if (!(armed_seat_mask & (1u << s)) || pin < 0 || pin >= row->players)
            continue;
        out->view_of_seat[s] = pin;
        used |= 1u << pin;
    }
    for (s = 2; s <= SK_MAX_SEATS; s++) {
        if (!(armed_seat_mask & (1u << s)) || out->view_of_seat[s] >= 0)
            continue;
        for (v = 0; v < row->players; v++)
            if (!(used & (1u << v))) {
                out->view_of_seat[s] = v;
                used |= 1u << v;
                break;
            }
    }
}

const char *sk_layout_kind_name(int kind)
{
    switch (kind) {
    case SK_LAYOUT_HORIZONTAL: return "horizontal";
    case SK_LAYOUT_VERTICAL: return "vertical";
    case SK_LAYOUT_GRID: return "grid";
    case SK_LAYOUT_GRID3: return "grid3";
    default: return "unknown";
    }
}

const char *sk_layout_error_name(sk_layout_error e)
{
    switch (e) {
    case SK_LAYOUT_OK: return "ok";
    case SK_LAYOUT_ERR_PLAYERS: return "players out of range";
    case SK_LAYOUT_ERR_DUPLICATE_ROW: return "two rows for one player count and layout word";
    case SK_LAYOUT_ERR_LOCAL_VIEW: return "localView out of range";
    case SK_LAYOUT_ERR_RECT_RANGE: return "a rect leaves the frame or has no area";
    case SK_LAYOUT_ERR_RECT_OVERLAP: return "rects overlap";
    case SK_LAYOUT_ERR_GRID3_NO_RECTS: return "grid3 without rects";
    case SK_LAYOUT_ERR_KIND_COUNT: return "layout kind does not fit the player count";
    case SK_LAYOUT_ERR_SEAT_VIEWS: return "seatViews pin out of range, local, or twice";
    case SK_LAYOUT_ERR_LOCAL_PAD_PORT: return "localPadPort is not seat 1's port";
    case SK_LAYOUT_ERR_STRUCT_SIZE: return "struct_size does not match this SeatKit";
    default: return "unknown";
    }
}
