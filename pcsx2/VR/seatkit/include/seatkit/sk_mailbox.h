/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_MAILBOX_H
#define SEATKIT_SK_MAILBOX_H

#include "sk_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SK_BOX_SHARED 0
#define SK_FRAME_META_MAX 256

typedef struct sk_frame {
    uint32_t       struct_size;
    uint32_t       width, height;
    uint32_t       stride;
    uint64_t       seq;
    int            pixel_layout;
    int            no_view;
    float          display_aspect;
    sk_screen      screen;
    const uint8_t *pixels;
    const void    *meta;
    uint32_t       meta_size;
} sk_frame;

#ifdef SK_HAVE_SEATS

int sk_mailbox_publish(int box, const sk_frame *desc, const void *pixels);

int sk_mailbox_publish_no_view(int box);

int  sk_mailbox_acquire(int box, int reader_seat, uint64_t last_seq, sk_frame *out);
void sk_mailbox_release(int box, int reader_seat);

void sk_mailbox_clear(int box);

#else
static inline int  sk_mailbox_publish(int box, const sk_frame *d, const void *p) { (void)box; (void)d; (void)p; return 0; }
static inline int  sk_mailbox_publish_no_view(int box) { (void)box; return 0; }
static inline int  sk_mailbox_acquire(int box, int r, uint64_t s, sk_frame *o) { (void)box; (void)r; (void)s; (void)o; return 0; }
static inline void sk_mailbox_release(int box, int r) { (void)box; (void)r; }
static inline void sk_mailbox_clear(int box) { (void)box; }
#endif

#ifdef __cplusplus
}
#endif
#endif
