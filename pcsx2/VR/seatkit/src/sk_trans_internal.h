/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_TRANS_INTERNAL_H
#define SEATKIT_SK_TRANS_INTERNAL_H

#include "seatkit/sk_transition.h"

extern const sk_trans_kind sk_trans_kind_cut;
extern const sk_trans_kind sk_trans_kind_push_in;
extern const sk_trans_kind sk_trans_kind_seam_opens;
extern const sk_trans_kind sk_trans_kind_player_card;

static inline double sk_tr_smooth(double u)
{
    u = u < 0.0 ? 0.0 : (u > 1.0 ? 1.0 : u);
    return u * u * (3 - 2 * u);
}

static inline double sk_tr_lerp(double a, double b, double k) { return a + (b - a) * k; }

static inline double sk_tr_min(double a, double b) { return b < a ? b : a; }

static inline sk_trans_layer *sk_tr_screen(sk_trans_out *out, int view, const double rect[4], double aspect,
                                           double dy)
{
    sk_trans_layer *L = &out->layer[out->n_layers++];
    int i;
    L->kind = SK_TRANS_LAYER_SCREEN;
    L->view = view;
    for (i = 0; i < 4; i++) {
        L->rect[i] = rect[i];
        L->rect_px[i] = sk_trans_round_half_even(rect[i]);
        L->color_scale[i] = 1.0;
    }
    L->aspect = aspect;
    L->pose_dy_m = dy;
    L->has_color_scale = 0;
    L->card_pos_m[0] = L->card_pos_m[1] = L->card_pos_m[2] = 0.0;
    L->card_size_m[0] = L->card_size_m[1] = 0.0;
    L->card_player = 0;
    return L;
}

static inline void sk_tr_rgb(sk_trans_layer *L, double v)
{
    L->has_color_scale = 1;
    L->color_scale[0] = L->color_scale[1] = L->color_scale[2] = v;
    L->color_scale[3] = 1.0;
}

#endif
