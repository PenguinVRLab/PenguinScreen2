/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_debounce.h"

#include <stddef.h>

void sk_debounce_init(sk_debounce *d)
{
    d->struct_size = (uint32_t)sizeof(sk_debounce);
    d->memo_valid = 0;
    d->current_row = -1;
    d->pending_row = -1;
    d->pending_count = 0u;
}

void sk_debounce_invalidate(sk_debounce *d)
{
    d->memo_valid = 0;
    d->pending_row = -1;
    d->pending_count = 0u;
}

static int sk_sample_row(const sk_layout_rows *rows, const sk_probe_sample *s)
{
    const sk_layout_row *r;
    if (!rows || s->gate != 1)
        return -1;
    r = sk_layout_select(rows, s->players >= 0 ? s->players : 2, s->layout_word);
    return r ? (int)(r - rows->row) : -1;
}

int sk_debounce_step(sk_debounce *d, const sk_layout_rows *rows, const sk_probe_sample *s, unsigned armed_seat_mask,
                     sk_layout_snapshot *out)
{
    uint32_t need = SK_DEBOUNCE_VSYNCS;
    int match;
    if (!d || !s || !out || d->struct_size != (uint32_t)sizeof(sk_debounce))
        return 0;

    if (s->gate == -1) {
        d->pending_row = -1;
        d->pending_count = 0u;
        if (d->current_row == -1) {
            d->memo_valid = 1;
            return 0;
        }
        match = -1;
    } else {
        match = sk_sample_row(rows, s);
        if (d->memo_valid) {
            if (match == d->current_row) {
                d->pending_row = match;
                d->pending_count = 0u;
                return 0;
            }
            if (match != d->pending_row) {
                d->pending_row = match;
                d->pending_count = 1u;
                return 0;
            }
            if (++d->pending_count < need)
                return 0;
        }
    }
    d->memo_valid = 1;
    d->current_row = match;
    d->pending_row = match;
    d->pending_count = 0u;
    sk_layout_snapshot_of(match >= 0 ? &rows->row[match] : NULL, armed_seat_mask, out);
    return 1;
}
