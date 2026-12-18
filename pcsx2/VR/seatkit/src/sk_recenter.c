/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_recenter.h"

#include <math.h>
#include <stdio.h>

#define SK_SEAT_MASK_ALL 0x1Eu

const char *sk_recenter_asker_name(sk_recenter_asker a)
{
    switch (a) {
    case SK_ASKER_CHORD: return "the pad chord (L1+R1+L3+R3)";
    case SK_ASKER_HOTKEY: return "the recenter hotkey";
    case SK_ASKER_SYSTEM: return "a long hold of the system button";
    case SK_ASKER_NONE:
    default: return "nothing";
    }
}

unsigned sk_recenter_chord(const sk_playermap *m, const sk_porttable *t, int native_port, unsigned live_seat_mask)
{
    int seat;
    if (native_port < 0 || native_port >= SK_MAX_NATIVE_PORTS)
        return 0u;
    seat = sk_seat_of_native_port(m, t, native_port);
    if (seat < 1 || seat > SK_MAX_SEATS || !(live_seat_mask & (1u << seat)))
        return 0u;
    return 1u << seat;
}

unsigned sk_recenter_hotkey(unsigned live_seat_mask)
{
    return live_seat_mask & SK_SEAT_MASK_ALL;
}

unsigned sk_recenter_system(int seat, unsigned live_seat_mask)
{
    if (seat < 1 || seat > SK_MAX_SEATS || !(live_seat_mask & (1u << seat)))
        return 0u;
    return 1u << seat;
}

int sk_recenter_chord_edge(sk_chord_edges *e, int native_port, int b0, int b1, int b2, int b3)
{
    int held, fire;
    if (native_port < 0 || native_port >= SK_MAX_NATIVE_PORTS)
        return 0;
    held = (b0 && b1 && b2 && b3) ? 1 : 0;
    fire = held && !e->held[native_port];
    e->held[native_port] = (uint8_t)held;
    return fire;
}

int sk_reanchor(sk_anchor *a, const sk_pose *head, float recenter_pitch_rad)
{
    float qx, qy, qz, qw, fx, fz;
    if (!head->orientation_valid)
        return 0;
    qx = head->orientation[0];
    qy = head->orientation[1];
    qz = head->orientation[2];
    qw = head->orientation[3];
    fx = -2.0f * (qw * qy + qz * qx);
    fz = -(1.0f - 2.0f * (qx * qx + qy * qy));
    if ((fx * fx + fz * fz) > 1.0e-4f)
        a->yaw = atan2f(-fx, -fz);
    a->pitch = recenter_pitch_rad;
    if (head->position_valid) {
        a->x = head->position[0];
        a->y = head->position[1];
        a->z = head->position[2];
    }
    return 1;
}

int sk_recenter_format_line(char *buf, size_t n, int seat, int pad_port_1based, const char *asker_words,
                            const sk_anchor *a)
{
    return snprintf(buf, n,
                    "Seat recenter: seat %d (pad port %d) by %s: screen anchor (%.2f, %.2f, %.2f) yaw %.1f deg pitch "
                    "%.1f deg.",
                    seat, pad_port_1based, asker_words, (double)a->x, (double)a->y, (double)a->z,
                    (double)(a->yaw * (180.0f / 3.14159265f)), (double)(a->pitch * (180.0f / 3.14159265f)));
}
