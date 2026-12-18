/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "sk_trans_internal.h"

static void sk_trans_cut_eval(const sk_trans_in *in, double dur_s, int degraded, sk_trans_out *out)
{
    int after = in->t_s >= 0.0;
    (void)dur_s;
    (void)degraded;
    if (after)
        sk_tr_screen(out, 0, in->to.rect, in->to.aspect, 0.0);
    else
        sk_tr_screen(out, -1, in->from.rect, in->from.aspect, 0.0);
}

const sk_trans_kind sk_trans_kind_cut = {"cut", 0.0, 0u, "none needed", sk_trans_cut_eval};
