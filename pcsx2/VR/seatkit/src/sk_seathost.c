/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#define _POSIX_C_SOURCE 200809L
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_seathost.h"

#ifdef SK_HAVE_SEATS

#include "seatkit/sk_mailbox.h"

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct sk_seat_block {
    pthread_t thread;
    int       has_thread;
    int       exited;
    int       abandoned;
    int       run;
    int       up;
    sk_state  state;
    int       recenter_asker;
    uint32_t  max_w;
    int64_t   beat_ms;
    int       hung;
} sk_seat_block;

static pthread_mutex_t g_lk = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cv = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t g_bind_mx = PTHREAD_MUTEX_INITIALIZER;
static sk_seat_block   g_seat[SK_MAX_SEATS + 1];
static sk_host_ops     g_ops;
static int             g_inited;
static unsigned        g_armed;
static sk_mode         g_mode = SK_MODE_OFF;
static unsigned        g_phase_pending;
static long            g_stop_timeout_ms = SK_STOP_JOIN_TIMEOUT_MS;
static long            g_hang_ms = SK_SEAT_HANG_MS;
static char           *g_saved_dir;
static int             g_saved_had;
static int             g_swapped;

#define SK_EXTRA_MASK 0x1Cu

static int valid_seat(int seat) { return seat >= 2 && seat <= SK_MAX_SEATS; }
static unsigned bit(int seat) { return 1u << (unsigned)seat; }

static int64_t now_ms(void);

static int lowest_seat(unsigned mask)
{
    int s;
    for (s = 2; s <= SK_MAX_SEATS; s++)
        if (mask & bit(s))
            return s;
    return 0;
}

int sk_init(const sk_host_ops *ops)
{
    if (!ops || !ops->log || ops->abi_version != SK_ABI_VERSION || ops->struct_size < sizeof(sk_host_ops) ||
        !ops->seat_thread)
        return 0;
    pthread_mutex_lock(&g_lk);
    g_ops = *ops;
    g_inited = 1;
    pthread_mutex_unlock(&g_lk);
    return 1;
}

void sk_shutdown(void)
{
    (void)sk_seats_stop();
}

unsigned sk_arm(sk_mode mode, unsigned seat_mask)
{
    unsigned m = seat_mask & SK_EXTRA_MASK;
    pthread_mutex_lock(&g_lk);
    g_armed = m;
    g_mode = m ? mode : SK_MODE_OFF;
    pthread_mutex_unlock(&g_lk);
    return m;
}

unsigned sk_armed_mask(void)
{
    unsigned m;
    pthread_mutex_lock(&g_lk);
    m = g_armed;
    pthread_mutex_unlock(&g_lk);
    return m;
}

sk_mode sk_mode_now(void)
{
    sk_mode m;
    pthread_mutex_lock(&g_lk);
    m = g_mode;
    pthread_mutex_unlock(&g_lk);
    return m;
}

void sk_set_mode(sk_mode mode)
{
    pthread_mutex_lock(&g_lk);
    if (g_armed)
        g_mode = mode;
    pthread_mutex_unlock(&g_lk);
    sk_mailbox_clear(-1);
}

static void *seat_main(void *arg)
{
    const int seat = (int)(intptr_t)arg;
    sk_seat_block *s = &g_seat[seat];
    void (*body)(void *, int);
    void *user;
    pthread_mutex_lock(&g_lk);
    body = g_ops.seat_thread;
    user = g_ops.user;
    pthread_mutex_unlock(&g_lk);
    body(user, seat);
    pthread_mutex_lock(&g_lk);
    g_phase_pending &= ~bit(seat);
    s->up = 0;
    if (s->state != SK_STATE_FAILED)
        s->state = SK_STATE_IDLE;
    s->exited = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_lk);
    return NULL;
}

void sk_seats_start(unsigned *started, unsigned *refused_stuck)
{
    unsigned go = 0, stuck = 0;
    int seat;
    pthread_mutex_lock(&g_lk);
    if (g_inited) {
        for (seat = 2; seat <= SK_MAX_SEATS; seat++) {
            sk_seat_block *s = &g_seat[seat];
            if (!(g_armed & bit(seat)))
                continue;
            if (s->has_thread)
                continue;
            if (s->abandoned) {
                if (!s->exited) {
                    stuck |= bit(seat);
                    continue;
                }
                s->abandoned = 0;
            }
            go |= bit(seat);
        }
        g_phase_pending |= go;
        for (seat = 2; seat <= SK_MAX_SEATS; seat++) {
            sk_seat_block *s = &g_seat[seat];
            if (!(go & bit(seat)))
                continue;
            s->run = 1;
            s->exited = 0;
            s->up = 0;
            s->recenter_asker = 0;
            s->hung = 0;
            s->state = SK_STATE_CONNECTING;
            if (pthread_create(&s->thread, NULL, seat_main, (void *)(intptr_t)seat) != 0) {
                s->run = 0;
                s->exited = 1;
                s->state = SK_STATE_FAILED;
                g_phase_pending &= ~bit(seat);
                go &= ~bit(seat);
                continue;
            }
            s->has_thread = 1;
        }
    }
    pthread_mutex_unlock(&g_lk);
    if (started)
        *started = go;
    if (refused_stuck)
        *refused_stuck = stuck;
}

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

unsigned sk_seats_stop(void)
{
    unsigned joinable = 0, detached = 0;
    int seat;
    int64_t deadline;
    long timeout;
    pthread_mutex_lock(&g_lk);
    for (seat = 2; seat <= SK_MAX_SEATS; seat++) {
        sk_seat_block *s = &g_seat[seat];
        if (s->has_thread) {
            s->run = 0;
            joinable |= bit(seat);
        }
    }
    timeout = g_stop_timeout_ms;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_lk);

    deadline = now_ms() + timeout;
    for (seat = 2; seat <= SK_MAX_SEATS; seat++) {
        sk_seat_block *s = &g_seat[seat];
        int exited;
        if (!(joinable & bit(seat)))
            continue;
        pthread_mutex_lock(&g_lk);
        while (!s->exited) {
            struct timespec ts = {0, 10 * 1000000L};
            if (now_ms() >= deadline)
                break;
            pthread_mutex_unlock(&g_lk);
            nanosleep(&ts, NULL);
            pthread_mutex_lock(&g_lk);
        }
        exited = s->exited;
        pthread_mutex_unlock(&g_lk);
        if (exited) {
            pthread_join(s->thread, NULL);
            pthread_mutex_lock(&g_lk);
            s->has_thread = 0;
            s->state = SK_STATE_IDLE;
            s->up = 0;
            s->hung = 0;
            pthread_mutex_unlock(&g_lk);
        } else {
            pthread_detach(s->thread);
            pthread_mutex_lock(&g_lk);
            s->has_thread = 0;
            s->abandoned = 1;
            s->hung = 0;
            pthread_mutex_unlock(&g_lk);
            detached |= bit(seat);
        }
    }
    sk_mailbox_clear(-1);
    return detached;
}

sk_state sk_seat_state(int seat)
{
    sk_state st;
    if (!valid_seat(seat))
        return SK_STATE_IDLE;
    pthread_mutex_lock(&g_lk);
    st = g_seat[seat].state;
    pthread_mutex_unlock(&g_lk);
    return st;
}

const char *sk_state_name(sk_state s)
{
    switch (s) {
    case SK_STATE_IDLE: return "IDLE";
    case SK_STATE_CONNECTING: return "CONNECTING";
    case SK_STATE_WAITING: return "WAITING";
    case SK_STATE_RUNNING: return "RUNNING";
    case SK_STATE_FAILED: return "FAILED";
    }
    return "?";
}

unsigned sk_live_seat_mask(void)
{
    unsigned m = 0;
    int seat;
    pthread_mutex_lock(&g_lk);
    for (seat = 2; seat <= SK_MAX_SEATS; seat++)
        if (g_seat[seat].state == SK_STATE_RUNNING)
            m |= bit(seat);
    pthread_mutex_unlock(&g_lk);
    return m;
}

unsigned sk_up_seat_mask(void)
{
    unsigned m = 0;
    int seat;
    pthread_mutex_lock(&g_lk);
    for (seat = 2; seat <= SK_MAX_SEATS; seat++)
        if (g_seat[seat].up)
            m |= bit(seat);
    pthread_mutex_unlock(&g_lk);
    return m;
}

uint32_t sk_seat_max_image_width(int seat)
{
    uint32_t w;
    if (!valid_seat(seat))
        return 0;
    pthread_mutex_lock(&g_lk);
    w = g_seat[seat].max_w;
    pthread_mutex_unlock(&g_lk);
    return w;
}

uint32_t sk_shared_max_image_width(void)
{
    uint32_t best = 0;
    int seat;
    pthread_mutex_lock(&g_lk);
    for (seat = 2; seat <= SK_MAX_SEATS; seat++) {
        const sk_seat_block *s = &g_seat[seat];
        if ((g_armed & bit(seat)) && s->max_w && (best == 0 || s->max_w < best))
            best = s->max_w;
    }
    pthread_mutex_unlock(&g_lk);
    return best;
}

void sk_request_recenter(unsigned seat_mask, int asker)
{
    int seat;
    if (asker == 0)
        return;
    pthread_mutex_lock(&g_lk);
    for (seat = 2; seat <= SK_MAX_SEATS; seat++)
        if (seat_mask & bit(seat))
            g_seat[seat].recenter_asker = asker;
    pthread_mutex_unlock(&g_lk);
}

int sk_seat_should_run(int seat)
{
    int r;
    if (!valid_seat(seat))
        return 0;
    pthread_mutex_lock(&g_lk);
    r = g_seat[seat].run;
    pthread_mutex_unlock(&g_lk);
    return r;
}

void sk_seat_set_state(int seat, sk_state st)
{
    if (!valid_seat(seat))
        return;
    pthread_mutex_lock(&g_lk);
    if (!g_seat[seat].hung) {
        if (st == SK_STATE_RUNNING && g_seat[seat].state != SK_STATE_RUNNING)
            g_seat[seat].beat_ms = now_ms();
        g_seat[seat].state = st;
    }
    pthread_mutex_unlock(&g_lk);
}

void sk_seat_set_up(int seat, int up)
{
    if (!valid_seat(seat))
        return;
    pthread_mutex_lock(&g_lk);
    g_seat[seat].up = up ? 1 : 0;
    pthread_mutex_unlock(&g_lk);
}

void sk_seat_set_max_image_width(int seat, uint32_t w)
{
    if (!valid_seat(seat))
        return;
    pthread_mutex_lock(&g_lk);
    g_seat[seat].max_w = w;
    pthread_mutex_unlock(&g_lk);
}

int sk_seat_recenter_pending(int seat)
{
    int a;
    if (!valid_seat(seat))
        return 0;
    pthread_mutex_lock(&g_lk);
    a = g_seat[seat].recenter_asker;
    pthread_mutex_unlock(&g_lk);
    return a;
}

int sk_seat_take_recenter(int seat)
{
    int a;
    if (!valid_seat(seat))
        return 0;
    pthread_mutex_lock(&g_lk);
    a = g_seat[seat].recenter_asker;
    g_seat[seat].recenter_asker = 0;
    pthread_mutex_unlock(&g_lk);
    return a;
}

int sk_seat_bind_begin(int seat, const char *runtime_dir)
{
    if (!valid_seat(seat))
        return 0;
    pthread_mutex_lock(&g_lk);
    while (g_seat[seat].run && (g_phase_pending & bit(seat)) && lowest_seat(g_phase_pending) != seat)
        pthread_cond_wait(&g_cv, &g_lk);
    if (!g_seat[seat].run) {
        pthread_mutex_unlock(&g_lk);
        return 0;
    }
    pthread_mutex_unlock(&g_lk);
    pthread_mutex_lock(&g_bind_mx);
    g_swapped = 0;
    if (runtime_dir && runtime_dir[0]) {
        const char *old = getenv("XDG_RUNTIME_DIR");
        free(g_saved_dir);
        g_saved_dir = old ? strdup(old) : NULL;
        g_saved_had = old != NULL;
        setenv("XDG_RUNTIME_DIR", runtime_dir, 1);
        g_swapped = 1;
    }
    return 1;
}

void sk_seat_bind_end(int seat)
{
    if (g_swapped) {
        if (g_saved_had && g_saved_dir)
            setenv("XDG_RUNTIME_DIR", g_saved_dir, 1);
        else
            unsetenv("XDG_RUNTIME_DIR");
        g_swapped = 0;
    }
    pthread_mutex_unlock(&g_bind_mx);
    if (!valid_seat(seat))
        return;
    pthread_mutex_lock(&g_lk);
    g_phase_pending &= ~bit(seat);
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_lk);
}

int sk_seat_bind_phase_wait(int seat)
{
    int r;
    if (!valid_seat(seat))
        return 0;
    pthread_mutex_lock(&g_lk);
    while (g_seat[seat].run && g_phase_pending != 0)
        pthread_cond_wait(&g_cv, &g_lk);
    r = g_seat[seat].run;
    pthread_mutex_unlock(&g_lk);
    return r;
}

void sk_seat_heartbeat(int seat)
{
    if (!valid_seat(seat))
        return;
    pthread_mutex_lock(&g_lk);
    g_seat[seat].beat_ms = now_ms();
    pthread_mutex_unlock(&g_lk);
}

unsigned sk_seats_check_hung(void)
{
    unsigned m = 0;
    int seat;
    int64_t now = now_ms();
    pthread_mutex_lock(&g_lk);
    for (seat = 2; seat <= SK_MAX_SEATS; seat++) {
        sk_seat_block *s = &g_seat[seat];
        if (s->has_thread && !s->exited && !s->hung && s->state == SK_STATE_RUNNING && now - s->beat_ms > g_hang_ms) {
            s->hung = 1;
            s->state = SK_STATE_FAILED;
            s->run = 0;
            m |= bit(seat);
        }
    }
    pthread_mutex_unlock(&g_lk);
    return m;
}

void sk_seathost_test_set_hang_ms(long ms)
{
    pthread_mutex_lock(&g_lk);
    g_hang_ms = ms > 0 ? ms : SK_SEAT_HANG_MS;
    pthread_mutex_unlock(&g_lk);
}

void sk_seathost_test_set_stop_timeout_ms(long ms)
{
    pthread_mutex_lock(&g_lk);
    g_stop_timeout_ms = ms > 0 ? ms : SK_STOP_JOIN_TIMEOUT_MS;
    pthread_mutex_unlock(&g_lk);
}

#else
typedef int sk_seathost_compiled_out;
#endif
