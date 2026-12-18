/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_playermap.h"
#include "seatkit/sk_layout.h"

#include <string.h>

#define SK_PLAYER_BITS 0x1Eu

void sk_playermap_default(sk_playermap *m, unsigned seat_mask)
{
    int s;
    memset(m, 0, sizeof(*m));
    m->struct_size = (uint32_t)sizeof(sk_playermap);
    seat_mask |= 1u << 1;
    for (s = 1; s <= SK_MAX_SEATS; s++)
        m->players_of_seat[s] = (seat_mask & (1u << s)) ? (1u << s) : 0u;
}

sk_playermap_error sk_playermap_pin(sk_playermap *m, int seat, unsigned player_mask)
{
    int s;
    if (seat < 1 || seat > SK_MAX_SEATS)
        return SK_PLAYERMAP_ERR_SEAT;
    if (player_mask & ~SK_PLAYER_BITS)
        return SK_PLAYERMAP_ERR_PLAYER;
    for (s = 1; s <= SK_MAX_SEATS; s++)
        if (s != seat)
            m->players_of_seat[s] &= ~player_mask;
    m->players_of_seat[seat] = player_mask;
    return SK_PLAYERMAP_OK;
}

sk_playermap_error sk_playermap_validate(const sk_playermap *m, const sk_porttable *t)
{
    unsigned seen = 0u;
    int s, p, q;
    if (!m || m->struct_size != (uint32_t)sizeof(sk_playermap))
        return SK_PLAYERMAP_ERR_SEAT;
    for (s = 1; s <= SK_MAX_SEATS; s++) {
        const unsigned held = m->players_of_seat[s];
        if (held & ~SK_PLAYER_BITS)
            return SK_PLAYERMAP_ERR_PLAYER;
        if (held & seen)
            return SK_PLAYERMAP_ERR_PLAYER_TWICE;
        seen |= held;
    }
    if (m->players_of_seat[0] != 0u)
        return SK_PLAYERMAP_ERR_SEAT;
    if (t) {
        if (t->struct_size != (uint32_t)sizeof(sk_porttable))
            return SK_PLAYERMAP_ERR_PLAYER;
        for (p = 1; p <= SK_MAX_PLAYERS; p++)
            for (q = p + 1; q <= SK_MAX_PLAYERS; q++)
                if (t->native_port_of_player[p] >= 0 && t->native_port_of_player[p] == t->native_port_of_player[q])
                    return SK_PLAYERMAP_ERR_PORT_TWICE;
    }
    return SK_PLAYERMAP_OK;
}

unsigned sk_players_of_seat(const sk_playermap *m, int seat)
{
    if (!m || seat < 1 || seat > SK_MAX_SEATS)
        return 0u;
    return m->players_of_seat[seat] & SK_PLAYER_BITS;
}

int sk_seat_of_player(const sk_playermap *m, int player)
{
    int s;
    if (!m || player < 1 || player > SK_MAX_PLAYERS)
        return 0;
    for (s = 1; s <= SK_MAX_SEATS; s++)
        if (m->players_of_seat[s] & (1u << player))
            return s;
    return 0;
}

int sk_native_port_of_seat(const sk_playermap *m, const sk_porttable *t, int seat)
{
    const unsigned held = sk_players_of_seat(m, seat);
    int p;
    if (!t)
        return -1;
    for (p = 1; p <= SK_MAX_PLAYERS; p++)
        if (held & (1u << p))
            return t->native_port_of_player[p];
    return -1;
}

int sk_player_of_native_port(const sk_porttable *t, int native_port)
{
    int p;
    if (!t || native_port < 0)
        return 0;
    for (p = 1; p <= SK_MAX_PLAYERS; p++)
        if (t->native_port_of_player[p] == native_port)
            return p;
    return 0;
}

int sk_seat_of_native_port(const sk_playermap *m, const sk_porttable *t, int native_port)
{
    const int p = sk_player_of_native_port(t, native_port);
    return p ? sk_seat_of_player(m, p) : 0;
}

void sk_porttable_four_ports(sk_porttable *t)
{
    int p;
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(sk_porttable);
    t->native_port_of_player[0] = -1;
    for (p = 1; p <= SK_MAX_PLAYERS; p++)
        t->native_port_of_player[p] = p - 1;
}

void sk_porttable_unified8(sk_porttable *t, int multitap)
{
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(sk_porttable);
    t->native_port_of_player[0] = -1;
    t->native_port_of_player[1] = 0;
    if (multitap == SK_MULTITAP_PORT1) {
        t->native_port_of_player[2] = 2;
        t->native_port_of_player[3] = 3;
        t->native_port_of_player[4] = 4;
    } else {
        t->native_port_of_player[2] = 1;
        t->native_port_of_player[3] = -1;
        t->native_port_of_player[4] = -1;
    }
}
