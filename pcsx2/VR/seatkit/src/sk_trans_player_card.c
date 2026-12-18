/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "sk_trans_internal.h"

#define SK_TR_CARD_W_M 0.9
#define SK_TR_CARD_H_M 0.225

static void sk_trans_player_card_eval(const sk_trans_in *in, double dur_s, int degraded, sk_trans_out *out)
{
    const double r = dur_s / 0.8;
    const double t1 = 0.2 * r, t2 = 0.6 * r, fin = 0.2 * r;
    double ramp = 0.08 * r;
    const double u = in->t_s;
    sk_trans_layer *L;
    if (u < 0.0) {
        sk_tr_screen(out, -1, in->from.rect, in->from.aspect, 0.0);
    } else if (u < t1) {
        L = sk_tr_screen(out, -1, in->from.rect, in->from.aspect, 0.0);
        if (!degraded)
            sk_tr_rgb(L, 1 - u / t1);
    } else if (u < t2) {
        const double a = sk_tr_min(sk_tr_min(1.0, (u - t1) / ramp), (t2 - u) / ramp);
        L = &out->layer[out->n_layers++];
        L->kind = SK_TRANS_LAYER_CARD;
        L->view = -1;
        L->card_pos_m[0] = 0.0;
        L->card_pos_m[1] = 0.0;
        L->card_pos_m[2] = -(in->card_distance_m > 0.0 ? in->card_distance_m : 2.0);
        L->card_size_m[0] = SK_TR_CARD_W_M;
        L->card_size_m[1] = SK_TR_CARD_H_M;
        L->card_player = in->card_player > 0 ? in->card_player : in->seat;
        L->color_scale[0] = L->color_scale[1] = L->color_scale[2] = 1.0;
        L->color_scale[3] = degraded ? 1.0 : a;
        L->has_color_scale = !degraded;
    } else {
        const double k = sk_tr_min(1.0, (u - t2) / fin);
        L = sk_tr_screen(out, 0, in->to.rect, in->to.aspect, 0.0);
        if (!degraded)
            sk_tr_rgb(L, k);
    }
}

const sk_trans_kind sk_trans_kind_player_card = {"player-card", 0.8, SK_TRANS_FEAT_COLOR_SCALE,
                                                 "cuts to the card at full alpha, then to the view, no fades",
                                                 sk_trans_player_card_eval};
