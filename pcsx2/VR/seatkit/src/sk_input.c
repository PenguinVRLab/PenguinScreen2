/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#define _POSIX_C_SOURCE 200809L
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_input.h"

int sk_input_slot_for_seat(int seat)
{
    if (seat < 2 || seat > SK_SEAT_SLOTS)
        return -1;
    return seat - 1;
}

#ifdef SK_HAVE_SEATS

#include <pthread.h>
#include <string.h>
#include <time.h>

typedef struct sk_input_slot {
    pthread_mutex_t   lk;
    sk_input_snapshot snap;
    uint64_t          next_gen;
    uint64_t          pub_ms;
} sk_input_slot;

static sk_input_slot  g_slot[SK_SEAT_SLOTS];
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static void init_slots(void)
{
    int i;
    for (i = 0; i < SK_SEAT_SLOTS; i++)
        pthread_mutex_init(&g_slot[i].lk, NULL);
}

static sk_input_clock_fn g_clock;
static void             *g_clock_ctx;

void sk_input_set_clock(sk_input_clock_fn fn, void *ctx)
{
    g_clock_ctx = ctx;
    g_clock = fn;
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    if (g_clock)
        return g_clock(g_clock_ctx);
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

static sk_input_slot *cast_slot(int slot)
{
    if (slot < 1 || slot >= SK_SEAT_SLOTS)
        return NULL;
    pthread_once(&g_once, init_slots);
    return &g_slot[slot];
}

static void store(sk_input_slot *s, const sk_input_snapshot *in)
{
    s->snap = *in;
    s->snap.struct_size = (uint32_t)sizeof(sk_input_snapshot);
    s->snap.generation = ++s->next_gen;
    s->snap.age_ms = 0;
    s->pub_ms = now_ms();
}

int sk_input_publish(int slot, const sk_input_snapshot *in)
{
    sk_input_slot *s = cast_slot(slot);
    sk_input_snapshot copy;
    size_t n;
    if (!s || !in)
        return 0;
    n = (size_t)in->struct_size;
    if (n < SK_INPUT_MIN_SIZE)
        return 0;
    if (n > sizeof(copy))
        n = sizeof(copy);
    memset(&copy, 0, sizeof(copy));
    memcpy(&copy, in, n);
    pthread_mutex_lock(&s->lk);
    store(s, &copy);
    pthread_mutex_unlock(&s->lk);
    return 1;
}

void sk_input_publish_neutral_if_active(int slot)
{
    sk_input_slot *s = cast_slot(slot);
    sk_input_snapshot neutral;
    if (!s)
        return;
    memset(&neutral, 0, sizeof(neutral));
    pthread_mutex_lock(&s->lk);
    if (s->snap.generation != 0 && s->snap.active)
        store(s, &neutral);
    pthread_mutex_unlock(&s->lk);
}

void sk_input_retire(int slot)
{
    sk_input_slot *s = cast_slot(slot);
    if (!s)
        return;
    pthread_mutex_lock(&s->lk);
    memset(&s->snap, 0, sizeof(s->snap));
    pthread_mutex_unlock(&s->lk);
}

int sk_input_get(int seat, sk_input_snapshot *out)
{
    sk_input_slot *s;
    uint64_t age;
    int slot;
    if (!out)
        return 0;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(sk_input_snapshot);
    slot = sk_input_slot_for_seat(seat);
    s = cast_slot(slot);
    if (!s)
        return 0;
    pthread_mutex_lock(&s->lk);
    *out = s->snap;
    age = s->snap.generation ? now_ms() - s->pub_ms : 0;
    pthread_mutex_unlock(&s->lk);
    out->struct_size = (uint32_t)sizeof(sk_input_snapshot);
    if (out->generation == 0)
        return 0;
    out->age_ms = age > 0xffffffffu ? 0xffffffffu : (uint32_t)age;
    if (age > SK_INPUT_STALE_MS) {
        const uint64_t gen = out->generation;
        const uint32_t a = out->age_ms;
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(sk_input_snapshot);
        out->generation = gen;
        out->age_ms = a;
    }
    return 1;
}

#endif
