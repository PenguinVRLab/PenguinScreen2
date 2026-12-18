/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_transition.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#define SK_TRANS_KINDS(X)                                                                                            \
    X(cut)                                                                                                           \
    X(push_in)                                                                                                       \
    X(seam_opens)                                                                                                    \
    X(player_card)

#define SK_TR_DECL(n) extern const sk_trans_kind sk_trans_kind_##n;
SK_TRANS_KINDS(SK_TR_DECL)
#undef SK_TR_DECL

#define SK_TR_ENTRY(n) &sk_trans_kind_##n,
static const sk_trans_kind *const sk_trans_registry[] = {SK_TRANS_KINDS(SK_TR_ENTRY)};
#undef SK_TR_ENTRY

int sk_trans_kind_count(void) { return (int)(sizeof(sk_trans_registry) / sizeof(sk_trans_registry[0])); }

const sk_trans_kind *sk_trans_kind_at(int i)
{
    return (i >= 0 && i < sk_trans_kind_count()) ? sk_trans_registry[i] : NULL;
}

const sk_trans_kind *sk_trans_find(const char *name)
{
    int i;
    if (!name)
        return NULL;
    for (i = 0; i < sk_trans_kind_count(); i++)
        if (strcmp(sk_trans_registry[i]->name, name) == 0)
            return sk_trans_registry[i];
    return NULL;
}

int sk_trans_select(const char *name, uint32_t features, sk_trans_choice *out)
{
    const sk_trans_kind *k;
    if (!out)
        return 0;
    out->degraded = 0;
    if (!name || !name[0]) {
        out->kind = sk_trans_find(SK_TRANS_DEFAULT_KIND);
        out->reason = "default";
    } else if ((k = sk_trans_find(name)) != NULL) {
        out->kind = k;
        out->reason = "ok";
    } else {
        out->kind = sk_trans_registry[0];
        out->reason = "unknown-kind";
    }
    if ((out->kind->needs & features) != out->kind->needs) {
        out->degraded = 1;
        out->reason = "fallback-features";
    }
    return 1;
}

int32_t sk_trans_round_half_even(double x)
{
    const double f = floor(x);
    const double d = x - f;
    if (d > 0.5)
        return (int32_t)f + 1;
    if (d < 0.5)
        return (int32_t)f;
    return (fmod(f, 2.0) == 0.0) ? (int32_t)f : (int32_t)f + 1;
}

double sk_trans_cylinder_height(double radius_m, double angle_rad, double aspect)
{
    return radius_m * angle_rad / aspect;
}

int sk_trans_eval(const sk_trans_choice *choice, const sk_trans_in *in, sk_trans_out *out)
{
    double dur;
    int i;
    if (!choice || !choice->kind || !choice->kind->eval || !in || !out)
        return 0;
    if (in->struct_size != (uint32_t)sizeof(sk_trans_in) || out->struct_size != (uint32_t)sizeof(sk_trans_out))
        return 0;
    if (in->n_others < 0 || in->n_others > SK_TRANS_MAX_OTHERS || !isfinite(in->t_s))
        return 0;
    dur = in->duration_s > 0.0 ? in->duration_s : choice->kind->default_duration_s;
    memset(out->layer, 0, sizeof(out->layer));
    out->n_layers = 0;
    out->degraded = choice->degraded;
    if (in->aborted) {
        out->layer[0].kind = SK_TRANS_LAYER_SCREEN;
        out->layer[0].view = -1;
        for (i = 0; i < 4; i++) {
            out->layer[0].rect[i] = in->from.rect[i];
            out->layer[0].rect_px[i] = sk_trans_round_half_even(in->from.rect[i]);
            out->layer[0].color_scale[i] = 1.0;
        }
        out->layer[0].aspect = in->from.aspect;
        out->n_layers = 1;
        out->done = 1;
        return 1;
    }
    choice->kind->eval(in, dur, choice->degraded, out);
    out->done = in->t_s >= dur;
    return 1;
}
