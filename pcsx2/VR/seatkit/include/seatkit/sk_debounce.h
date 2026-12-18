/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_DEBOUNCE_H
#define SEATKIT_SK_DEBOUNCE_H

#include "sk_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SK_DEBOUNCE_VSYNCS 30u

typedef struct sk_probe_sample {
    int gate;
    int players;
    int layout_word;
} sk_probe_sample;

typedef struct sk_debounce {
    uint32_t struct_size;
    int      memo_valid;
    int      current_row;
    int      pending_row;
    uint32_t pending_count;
} sk_debounce;

void sk_debounce_init(sk_debounce *d);

void sk_debounce_invalidate(sk_debounce *d);

int sk_debounce_step(sk_debounce *d, const sk_layout_rows *rows, const sk_probe_sample *s,
                     unsigned armed_seat_mask, sk_layout_snapshot *out);

#ifdef __cplusplus
}
#endif
#endif
