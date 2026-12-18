/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#define _POSIX_C_SOURCE 200809L
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_mailbox.h"

#ifdef SK_HAVE_SEATS

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define SK_BOX_COUNT (SK_MAX_SEATS + 1)
#define SK_BOX_BUFS  ((SK_MAX_SEATS - 1) + 2)

typedef struct sk_buf {
    uint8_t *px;
    size_t   cap;
    sk_frame desc;
    uint8_t  meta[SK_FRAME_META_MAX];
    int      pins;
} sk_buf;

typedef struct sk_box {
    pthread_mutex_t lk;
    pthread_mutex_t pub;
    sk_buf   buf[SK_BOX_BUFS];
    int      newest;
    int      filling;
    int      pinned_by[SK_MAX_SEATS + 1];
    uint64_t seq;
} sk_box;

static sk_box         g_box[SK_BOX_COUNT];
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static void init_boxes(void)
{
    int b, i;
    for (b = 0; b < SK_BOX_COUNT; b++) {
        pthread_mutex_init(&g_box[b].lk, NULL);
        pthread_mutex_init(&g_box[b].pub, NULL);
        g_box[b].newest = -1;
        g_box[b].filling = -1;
        for (i = 0; i <= SK_MAX_SEATS; i++)
            g_box[b].pinned_by[i] = -1;
    }
}

static sk_box *box_of(int box)
{
    if (box != SK_BOX_SHARED && (box < 2 || box > SK_MAX_SEATS))
        return NULL;
    pthread_once(&g_once, init_boxes);
    return &g_box[box];
}

static int free_buf(sk_box *b)
{
    int i;
    for (i = 0; i < SK_BOX_BUFS; i++)
        if (i != b->newest && b->buf[i].pins == 0)
            return i;
    return -1;
}

static int publish(sk_box *b, const sk_frame *desc, const void *pixels, size_t bytes, int no_view)
{
    sk_buf *d;
    int i;
    pthread_mutex_lock(&b->pub);
    pthread_mutex_lock(&b->lk);
    i = free_buf(b);
    if (i < 0) {
        pthread_mutex_unlock(&b->lk);
        pthread_mutex_unlock(&b->pub);
        return 0;
    }
    b->filling = i;
    pthread_mutex_unlock(&b->lk);

    d = &b->buf[i];
    if (bytes > d->cap) {
        uint8_t *np = (uint8_t *)realloc(d->px, bytes);
        if (!np) {
            pthread_mutex_lock(&b->lk);
            b->filling = -1;
            pthread_mutex_unlock(&b->lk);
            pthread_mutex_unlock(&b->pub);
            return 0;
        }
        d->px = np;
        d->cap = bytes;
    }
    if (bytes)
        memcpy(d->px, pixels, bytes);
    memset(&d->desc, 0, sizeof(d->desc));
    if (desc) {
        d->desc = *desc;
        if (desc->meta && desc->meta_size)
            memcpy(d->meta, desc->meta, desc->meta_size);
        d->desc.meta_size = desc->meta ? desc->meta_size : 0u;
    }
    d->desc.struct_size = (uint32_t)sizeof(sk_frame);
    d->desc.no_view = no_view;
    d->desc.pixels = NULL;
    d->desc.meta = NULL;

    pthread_mutex_lock(&b->lk);
    d->desc.seq = ++b->seq;
    b->newest = i;
    b->filling = -1;
    pthread_mutex_unlock(&b->lk);
    pthread_mutex_unlock(&b->pub);
    return 1;
}

int sk_mailbox_publish(int box, const sk_frame *desc, const void *pixels)
{
    sk_box *b = box_of(box);
    size_t bytes;
    if (!b || !desc || !pixels || !desc->width || !desc->height || !desc->stride)
        return 0;
    if (desc->meta_size > SK_FRAME_META_MAX)
        return 0;
    bytes = (size_t)desc->stride * desc->height;
    if (bytes > SK_MAX_SEAT_FRAME_BYTES)
        return 0;
    return publish(b, desc, pixels, bytes, 0);
}

int sk_mailbox_publish_no_view(int box)
{
    sk_box *b = box_of(box);
    if (!b)
        return 0;
    return publish(b, NULL, NULL, 0, 1);
}

static void unpin(sk_box *b, int reader_seat)
{
    const int i = b->pinned_by[reader_seat];
    if (i >= 0) {
        b->buf[i].pins--;
        b->pinned_by[reader_seat] = -1;
    }
}

int sk_mailbox_acquire(int box, int reader_seat, uint64_t last_seq, sk_frame *out)
{
    sk_box *b = box_of(box);
    sk_buf *d;
    if (!b || !out || reader_seat < 2 || reader_seat > SK_MAX_SEATS)
        return 0;
    pthread_mutex_lock(&b->lk);
    unpin(b, reader_seat);
    if (b->newest < 0 || b->buf[b->newest].desc.seq == last_seq) {
        pthread_mutex_unlock(&b->lk);
        return 0;
    }
    d = &b->buf[b->newest];
    d->pins++;
    b->pinned_by[reader_seat] = b->newest;
    *out = d->desc;
    out->pixels = d->px;
    out->meta = d->desc.meta_size ? d->meta : NULL;
    pthread_mutex_unlock(&b->lk);
    return 1;
}

void sk_mailbox_release(int box, int reader_seat)
{
    sk_box *b = box_of(box);
    if (!b || reader_seat < 2 || reader_seat > SK_MAX_SEATS)
        return;
    pthread_mutex_lock(&b->lk);
    unpin(b, reader_seat);
    pthread_mutex_unlock(&b->lk);
}

void sk_mailbox_clear(int box)
{
    int i;
    if (box < 0) {
        for (i = 0; i < SK_BOX_COUNT; i++)
            if (i != 1)
                sk_mailbox_clear(i);
        return;
    }
    {
        sk_box *b = box_of(box);
        if (!b)
            return;
        pthread_mutex_lock(&b->lk);
        b->newest = -1;
        pthread_mutex_unlock(&b->lk);
    }
}

#else
typedef int sk_mailbox_compiled_out;
#endif
