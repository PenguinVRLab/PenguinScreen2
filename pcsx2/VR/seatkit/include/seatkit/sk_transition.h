/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_TRANSITION_H
#define SEATKIT_SK_TRANSITION_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SK_TRANS_DEFAULT_KIND "cut"
#define SK_TRANS_MAX_LAYERS   4
#define SK_TRANS_MAX_OTHERS   3

#define SK_TRANS_FEAT_COLOR_SCALE 0x1u

typedef enum sk_trans_edge {
    SK_TRANS_EDGE_DEBOUNCED = 0,
    SK_TRANS_EDGE_PENDING   = 1
} sk_trans_edge;

typedef enum sk_trans_layer_kind {
    SK_TRANS_LAYER_SCREEN = 0,
    SK_TRANS_LAYER_CARD   = 1
} sk_trans_layer_kind;

typedef struct sk_trans_screen {
    double rect[4];
    double aspect;
} sk_trans_screen;

typedef struct sk_trans_in {
    uint32_t        struct_size;
    double          t_s;
    double          duration_s;
    sk_trans_screen from;
    sk_trans_screen to;
    int             n_others;
    sk_trans_screen others[SK_TRANS_MAX_OTHERS];
    double          from_height_m;
    double          card_distance_m;
    int             seat;
    int             card_player;
    uint32_t        features;
    int             start_edge;
    int             aborted;
} sk_trans_in;

typedef struct sk_trans_layer {
    int     kind;
    int     view;
    double  rect[4];
    int32_t rect_px[4];
    double  aspect;
    double  pose_dy_m;
    int     has_color_scale;
    double  color_scale[4];
    double  card_pos_m[3];
    double  card_size_m[2];
    int     card_player;
} sk_trans_layer;

typedef struct sk_trans_out {
    uint32_t       struct_size;
    int            n_layers;
    sk_trans_layer layer[SK_TRANS_MAX_LAYERS];
    int            done;
    int            degraded;
} sk_trans_out;

typedef struct sk_trans_kind sk_trans_kind;

typedef void (*sk_trans_eval_fn)(const sk_trans_in *in, double dur_s, int degraded, sk_trans_out *out);

struct sk_trans_kind {
    const char      *name;
    double           default_duration_s;
    uint32_t         needs;
    const char      *fallback;
    sk_trans_eval_fn eval;
};

typedef struct sk_trans_choice {
    const sk_trans_kind *kind;
    int                  degraded;
    const char          *reason;
} sk_trans_choice;

int                  sk_trans_kind_count(void);
const sk_trans_kind *sk_trans_kind_at(int i);
const sk_trans_kind *sk_trans_find(const char *name);

int sk_trans_select(const char *name, uint32_t features, sk_trans_choice *out);

int sk_trans_eval(const sk_trans_choice *choice, const sk_trans_in *in, sk_trans_out *out);

double  sk_trans_cylinder_height(double radius_m, double angle_rad, double aspect);
int32_t sk_trans_round_half_even(double x);

#ifdef __cplusplus
}
#endif
#endif
