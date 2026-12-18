/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_PLAYERMAP_H
#define SEATKIT_SK_PLAYERMAP_H

#include "sk_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sk_playermap {
    uint32_t struct_size;
    unsigned players_of_seat[SK_MAX_SEATS + 1];
} sk_playermap;

typedef struct sk_porttable {
    uint32_t struct_size;
    int native_port_of_player[SK_MAX_PLAYERS + 1];
} sk_porttable;

typedef enum sk_playermap_error {
    SK_PLAYERMAP_OK = 0,
    SK_PLAYERMAP_ERR_SEAT,
    SK_PLAYERMAP_ERR_PLAYER,
    SK_PLAYERMAP_ERR_PLAYER_TWICE,
    SK_PLAYERMAP_ERR_PORT_TWICE
} sk_playermap_error;

void sk_playermap_default(sk_playermap *m, unsigned seat_mask);

sk_playermap_error sk_playermap_pin(sk_playermap *m, int seat, unsigned player_mask);

sk_playermap_error sk_playermap_validate(const sk_playermap *m, const sk_porttable *t);

unsigned sk_players_of_seat(const sk_playermap *m, int seat);
int      sk_seat_of_player(const sk_playermap *m, int player);

int sk_native_port_of_seat(const sk_playermap *m, const sk_porttable *t, int seat);
int sk_seat_of_native_port(const sk_playermap *m, const sk_porttable *t, int native_port);
int sk_player_of_native_port(const sk_porttable *t, int native_port);

void sk_porttable_four_ports(sk_porttable *t);
void sk_porttable_unified8(sk_porttable *t, int multitap );

#ifdef __cplusplus
}
#endif
#endif
