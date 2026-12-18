/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_AUDIO_H
#define SEATKIT_SK_AUDIO_H

#include "sk_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SK_AUDIO_MAX_TAGS 16
#define SK_AUDIO_MAX_PLAYERS 4
#define SK_AUDIO_MAX_SEATS 4
#define SK_AUDIO_MAX_VOICES 64
#define SK_AUDIO_MAX_SHARED 32
#define SK_AUDIO_UNITY 0x8000
#define SK_AUDIO_ANY_VOICE (-1)
#define SK_AUDIO_SHARED_OWNER (-1)

typedef struct sk_audio_tag_entry {
    uint32_t seq;
    uint32_t key;
    uint32_t time;
    int32_t player;
    int32_t voice;
} sk_audio_tag_entry;

typedef struct sk_audio_counters {
    uint64_t tagged;
    uint64_t refused_player;
    uint64_t refused_shared;
    uint64_t matched;
    uint64_t unmatched;
    uint64_t expired;
    uint64_t replaced;
    uint64_t overflow;
} sk_audio_counters;

typedef struct sk_audio_state {
    sk_audio_tag_entry q[SK_AUDIO_MAX_TAGS];
    uint32_t seq;
    uint32_t window;
    int32_t other_q15;
    int8_t owner[SK_AUDIO_MAX_VOICES];
    int8_t seat_of_player[SK_AUDIO_MAX_PLAYERS];
    uint32_t shared[SK_AUDIO_MAX_SHARED];
    int32_t n_shared;
    sk_audio_counters count;
} sk_audio_state;

void sk_audio_init(sk_audio_state *st, uint32_t window, int32_t other_q15);

void sk_audio_clear(sk_audio_state *st);

int sk_audio_add_shared(sk_audio_state *st, uint32_t key);
int sk_audio_is_shared(const sk_audio_state *st, uint32_t key);

int sk_audio_tag(sk_audio_state *st, int32_t player, uint32_t key, int32_t voice, uint32_t now);

int32_t sk_audio_keyon(sk_audio_state *st, int32_t voice, uint32_t key, uint32_t now);

int32_t sk_audio_owner(const sk_audio_state *st, int32_t voice);

int32_t sk_audio_seat_gain_q15(const sk_audio_state *st, int32_t owner, int32_t seat, int32_t n_seats);

#ifdef __cplusplus
}
#endif
#endif
