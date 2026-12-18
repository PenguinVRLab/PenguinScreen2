/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_XRHEALTH_H
#define SEATKIT_SK_XRHEALTH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SK_XR_SUCCESS 0
#define SK_XR_TIMEOUT_EXPIRED 1
#define SK_XR_SESSION_LOSS_PENDING 3
#define SK_XR_ERROR_RUNTIME_FAILURE (-2)
#define SK_XR_ERROR_HANDLE_INVALID (-12)
#define SK_XR_ERROR_INSTANCE_LOST (-13)
#define SK_XR_ERROR_SESSION_NOT_RUNNING (-16)
#define SK_XR_ERROR_SESSION_LOST (-17)
#define SK_XR_ERROR_CALL_ORDER_INVALID (-37)
#define SK_XR_SUCCEEDED(r) ((r) >= 0)
#define SK_XR_FAILED(r) ((r) < 0)

#define SK_XR_MAX_CONSECUTIVE_FRAME_FAILURES 300u

int sk_xr_is_terminal(int32_t res);

typedef struct sk_xr_streak {
    uint32_t failures;
} sk_xr_streak;

int sk_xr_streak_record(sk_xr_streak *s, int32_t res);

typedef enum sk_wait_outcome {
    SK_WAIT_READY = 0,
    SK_WAIT_TIMED_OUT = 1,
    SK_WAIT_FAILED = 2
} sk_wait_outcome;

sk_wait_outcome sk_wait_classify(int32_t res);

#define SK_PRESENT_WAIT_BUDGET_NS 4000000
#define SK_MAX_WAIT_FAILURES 30u

typedef struct sk_wait_budget {
    int64_t left;
} sk_wait_budget;

void sk_wait_budget_init(sk_wait_budget *b, int64_t total_ns);
int64_t sk_wait_budget_next(const sk_wait_budget *b);
void sk_wait_budget_spend(sk_wait_budget *b, int64_t ns);

typedef enum sk_wait_action {
    SK_WAIT_USE = 0,
    SK_WAIT_HOLD = 1,
    SK_WAIT_REACQUIRE = 2,
    SK_WAIT_LOST = 3
} sk_wait_action;

typedef struct sk_wait_tracker {
    uint32_t failures;
} sk_wait_tracker;

sk_wait_action sk_wait_on(sk_wait_tracker *t, int32_t res);

typedef struct sk_eye_pair {
    int copy[2];
} sk_eye_pair;

sk_eye_pair sk_wait_plan_eye_pair(int left_ready, int right_ready);

#ifdef __cplusplus
}
#endif

#endif
