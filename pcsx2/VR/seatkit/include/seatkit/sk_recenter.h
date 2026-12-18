/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_RECENTER_H
#define SEATKIT_SK_RECENTER_H

#include "sk_playermap.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sk_recenter_asker {
    SK_ASKER_NONE   = 0,
    SK_ASKER_CHORD  = 1,
    SK_ASKER_HOTKEY = 2,
    SK_ASKER_SYSTEM = 3
} sk_recenter_asker;

const char *sk_recenter_asker_name(sk_recenter_asker a);

unsigned sk_recenter_chord(const sk_playermap *m, const sk_porttable *t, int native_port, unsigned live_seat_mask);

unsigned sk_recenter_hotkey(unsigned live_seat_mask);

unsigned sk_recenter_system(int seat, unsigned live_seat_mask);

typedef struct sk_chord_edges { uint8_t held[SK_MAX_NATIVE_PORTS]; } sk_chord_edges;
int sk_recenter_chord_edge(sk_chord_edges *e, int native_port, int b0, int b1, int b2, int b3);

typedef struct sk_anchor {
    float x, y, z;
    float yaw;
    float pitch;
} sk_anchor;

int sk_reanchor(sk_anchor *a, const sk_pose *head, float recenter_pitch_rad);

int sk_recenter_format_line(char *buf, size_t n, int seat, int pad_port_1based, const char *asker_words,
                            const sk_anchor *a);

#ifdef __cplusplus
}
#endif
#endif
