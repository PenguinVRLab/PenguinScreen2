/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "sk_trans_internal.h"

static void sk_trans_push_in_eval(const sk_trans_in *in, double dur_s, int degraded, sk_trans_out *out)
{
    double k = sk_tr_smooth(in->t_s / dur_s);
    double rect[4];
    int i;
    (void)degraded;
    for (i = 0; i < 4; i++)
        rect[i] = sk_tr_lerp(in->from.rect[i], in->to.rect[i], k);
    sk_tr_screen(out, in->t_s >= 0.0 ? 0 : -1, rect, 1.0 / sk_tr_lerp(1.0 / in->from.aspect, 1.0 / in->to.aspect, k),
                 0.0);
}

const sk_trans_kind sk_trans_kind_push_in = {"push-in", 0.40, 0u, "none needed", sk_trans_push_in_eval};
