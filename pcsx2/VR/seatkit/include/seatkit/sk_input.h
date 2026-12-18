/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_INPUT_H
#define SEATKIT_SK_INPUT_H

#include <stddef.h>
#include <string.h>

#include "sk_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SK_SEAT_SLOTS     4
#define SK_INPUT_STALE_MS 500

#define SK_BTN_A           (1u << 2)
#define SK_BTN_B           (1u << 3)
#define SK_BTN_X           (1u << 4)
#define SK_BTN_Y           (1u << 5)
#define SK_BTN_MENU        (1u << 6)
#define SK_BTN_STICK_CLICK (1u << 7)
#define SK_BTN_PINCH_READY (1u << 14)
#define SK_BTN_ALL         (SK_BTN_A | SK_BTN_B | SK_BTN_X | SK_BTN_Y | SK_BTN_MENU | SK_BTN_STICK_CLICK | SK_BTN_PINCH_READY)

#define SK_HAND_PROFILE_NONE       0u
#define SK_HAND_PROFILE_CONTROLLER 1u
#define SK_HAND_PROFILE_SIMPLE     2u
#define SK_HAND_PROFILE_HANDS      3u
#define SK_HAND_PROFILE_OTHER      4u

#define SK_PADXR_SYSTEM      (1u << 0)
#define SK_PADXR_MENU_SELECT (1u << 1)
#define SK_PADXR_MENU_BACK   (1u << 2)
#define SK_PADXR_TALK        (1u << 4)
#define SK_PADXR_HAND_SHIFT  8

typedef struct sk_hand {
    int      active;
    uint32_t buttons;
    float    trigger, squeeze;
    float    thumbstick[2];
    sk_pose  aim, grip;
} sk_hand;

typedef struct sk_input_snapshot {
    uint32_t struct_size;
    uint64_t generation;
    uint32_t age_ms;
    int      active;
    sk_hand  hand[2];
    sk_pose  head;
    uint32_t padxr_buttons;
    float    padxr_axes[4];
    int      system_held_ms;
    float    hand_grip_linear_velocity[2][3];
    uint8_t  hand_profile[2];
} sk_input_snapshot;

#define SK_INPUT_MIN_SIZE (offsetof(sk_input_snapshot, head))

int sk_input_slot_for_seat(int seat);

#ifdef SK_HAVE_SEATS
int  sk_input_publish(int slot, const sk_input_snapshot *s);
void sk_input_publish_neutral_if_active(int slot);
void sk_input_retire(int slot);

int sk_input_get(int seat, sk_input_snapshot *out);

typedef uint64_t (*sk_input_clock_fn)(void *ctx);
void sk_input_set_clock(sk_input_clock_fn now_ms, void *ctx);
#else
static inline int  sk_input_publish(int slot, const sk_input_snapshot *s) { (void)slot; (void)s; return 0; }
static inline void sk_input_publish_neutral_if_active(int slot) { (void)slot; }
static inline void sk_input_retire(int slot) { (void)slot; }
typedef uint64_t (*sk_input_clock_fn)(void *ctx);
static inline void sk_input_set_clock(sk_input_clock_fn now_ms, void *ctx) { (void)now_ms; (void)ctx; }
static inline int  sk_input_get(int seat, sk_input_snapshot *out)
{
    (void)seat;
    if (out) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(sk_input_snapshot);
    }
    return 0;
}
#endif

#ifdef __cplusplus
}
#endif
#endif
