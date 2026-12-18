/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "sk_trans_internal.h"

#define SK_TR_SEAM_DROP_M 0.6

static double sk_tr_centre_y(const sk_trans_screen *s) { return s->rect[1] + s->rect[3] / 2; }

static void sk_trans_seam_opens_eval(const sk_trans_in *in, double dur_s, int degraded, sk_trans_out *out)
{
    const double H = in->from_height_m;
    const double fc = sk_tr_centre_y(&in->from), fh = in->from.rect[3];
    const double own_cy = sk_tr_centre_y(&in->to);
    double k, dy0;
    int j, fade = !degraded;
    if (in->t_s < 0.0) {
        sk_tr_screen(out, -1, in->from.rect, in->from.aspect, 0.0);
        return;
    }
    k = sk_tr_smooth(in->t_s / dur_s);
    if (k < 1.0) {
        for (j = 0; j < in->n_others; j++) {
            const sk_trans_screen *o = &in->others[j];
            const double ocy = sk_tr_centre_y(o);
            double target;
            sk_trans_layer *L;
            dy0 = ((fc - ocy) / fh) * H;
            target = ocy > own_cy ? dy0 - SK_TR_SEAM_DROP_M : dy0 + SK_TR_SEAM_DROP_M;
            L = sk_tr_screen(out, j + 1, o->rect, o->aspect, sk_tr_lerp(dy0, target, k));
            if (fade)
                sk_tr_rgb(L, 1 - k);
        }
    }
    dy0 = ((fc - own_cy) / fh) * H;
    sk_tr_screen(out, 0, in->to.rect, in->to.aspect, sk_tr_lerp(dy0, 0.0, k));
}

const sk_trans_kind sk_trans_kind_seam_opens = {"seam-opens", 0.50, SK_TRANS_FEAT_COLOR_SCALE,
                                                "the other views slide away without fading",
                                                sk_trans_seam_opens_eval};
