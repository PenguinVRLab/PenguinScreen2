/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_audio.h"

void sk_audio_init(sk_audio_state *st, uint32_t window, int32_t other_q15)
{
    int i;
    for (i = 0; i < SK_AUDIO_MAX_TAGS; i++) {
        st->q[i].seq = 0;
        st->q[i].key = 0;
        st->q[i].time = 0;
        st->q[i].player = -1;
        st->q[i].voice = SK_AUDIO_ANY_VOICE;
    }
    st->seq = 0;
    st->window = window;
    st->other_q15 = other_q15 < 0 ? 0 : (other_q15 > SK_AUDIO_UNITY ? SK_AUDIO_UNITY : other_q15);
    for (i = 0; i < SK_AUDIO_MAX_VOICES; i++)
        st->owner[i] = (int8_t)SK_AUDIO_SHARED_OWNER;
    for (i = 0; i < SK_AUDIO_MAX_PLAYERS; i++)
        st->seat_of_player[i] = (int8_t)i;
    for (i = 0; i < SK_AUDIO_MAX_SHARED; i++)
        st->shared[i] = 0;
    st->n_shared = 0;
    st->count.tagged = st->count.refused_player = st->count.refused_shared = 0;
    st->count.matched = st->count.unmatched = st->count.expired = 0;
    st->count.replaced = st->count.overflow = 0;
}

void sk_audio_clear(sk_audio_state *st)
{
    int i;
    for (i = 0; i < SK_AUDIO_MAX_TAGS; i++)
        st->q[i].seq = 0;
    for (i = 0; i < SK_AUDIO_MAX_VOICES; i++)
        st->owner[i] = (int8_t)SK_AUDIO_SHARED_OWNER;
}

int sk_audio_add_shared(sk_audio_state *st, uint32_t key)
{
    if (key == 0 || st->n_shared >= SK_AUDIO_MAX_SHARED)
        return 0;
    st->shared[st->n_shared++] = key;
    return 1;
}

int sk_audio_is_shared(const sk_audio_state *st, uint32_t key)
{
    int i;
    for (i = 0; i < st->n_shared; i++)
        if (st->shared[i] == key)
            return 1;
    return 0;
}

int sk_audio_tag(sk_audio_state *st, int32_t player, uint32_t key, int32_t voice, uint32_t now)
{
    int i, slot = -1;
    if (player < 0 || player >= SK_AUDIO_MAX_PLAYERS) {
        st->count.refused_player++;
        return 0;
    }
    if (key == 0 || sk_audio_is_shared(st, key)) {
        st->count.refused_shared++;
        return 0;
    }
    if (voice < SK_AUDIO_ANY_VOICE || voice >= SK_AUDIO_MAX_VOICES)
        voice = SK_AUDIO_ANY_VOICE;
    for (i = 0; i < SK_AUDIO_MAX_TAGS && slot < 0 && voice != SK_AUDIO_ANY_VOICE; i++)
        if (st->q[i].seq != 0 && st->q[i].voice == voice) {
            slot = i;
            st->count.replaced++;
        }
    for (i = 0; i < SK_AUDIO_MAX_TAGS && slot < 0; i++)
        if (st->q[i].seq == 0)
            slot = i;
    if (slot < 0) {
        slot = 0;
        for (i = 1; i < SK_AUDIO_MAX_TAGS; i++)
            if (st->q[i].seq < st->q[slot].seq)
                slot = i;
        st->count.overflow++;
    }
    st->q[slot].seq = ++st->seq;
    st->q[slot].key = key;
    st->q[slot].time = now;
    st->q[slot].player = player;
    st->q[slot].voice = voice;
    st->count.tagged++;
    return 1;
}

int32_t sk_audio_keyon(sk_audio_state *st, int32_t voice, uint32_t key, uint32_t now)
{
    int i, best = -1;
    (void)now;
    (void)key;
    if (voice < 0 || voice >= SK_AUDIO_MAX_VOICES)
        return SK_AUDIO_SHARED_OWNER;
    st->owner[voice] = (int8_t)SK_AUDIO_SHARED_OWNER;
    for (i = 0; i < SK_AUDIO_MAX_TAGS; i++) {
        sk_audio_tag_entry *t = &st->q[i];
        if (t->seq == 0)
            continue;
        if ((uint32_t)(now - t->time) > st->window) {
            t->seq = 0;
            st->count.expired++;
            continue;
        }
        if (t->key != key || (t->voice != SK_AUDIO_ANY_VOICE && t->voice != voice))
            continue;
        if (best < 0 || t->seq < st->q[best].seq)
            best = i;
    }
    if (best < 0) {
        st->count.unmatched++;
        return st->owner[voice];
    }
    st->owner[voice] = (int8_t)st->q[best].player;
    st->q[best].seq = 0;
    st->count.matched++;
    return st->owner[voice];
}

int32_t sk_audio_owner(const sk_audio_state *st, int32_t voice)
{
    if (voice < 0 || voice >= SK_AUDIO_MAX_VOICES)
        return SK_AUDIO_SHARED_OWNER;
    return st->owner[voice];
}

int32_t sk_audio_seat_gain_q15(const sk_audio_state *st, int32_t owner, int32_t seat, int32_t n_seats)
{
    int32_t own_seat;
    if (owner < 0 || owner >= SK_AUDIO_MAX_PLAYERS || n_seats <= 0 || seat < 0 || seat >= n_seats)
        return SK_AUDIO_UNITY;
    own_seat = st->seat_of_player[owner];
    if (own_seat < 0 || own_seat >= n_seats)
        return SK_AUDIO_UNITY;
    return seat == own_seat ? SK_AUDIO_UNITY : st->other_q15;
}
