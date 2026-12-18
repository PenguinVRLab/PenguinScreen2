/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_xrhealth.h"

int sk_xr_is_terminal(int32_t res)
{
    return res == SK_XR_ERROR_SESSION_LOST || res == SK_XR_ERROR_INSTANCE_LOST || res == SK_XR_ERROR_HANDLE_INVALID;
}

int sk_xr_streak_record(sk_xr_streak *s, int32_t res)
{
    if (SK_XR_SUCCEEDED(res) || res == SK_XR_ERROR_SESSION_NOT_RUNNING) {
        s->failures = 0;
        return 0;
    }
    if (sk_xr_is_terminal(res))
        return 1;
    return ++s->failures >= SK_XR_MAX_CONSECUTIVE_FRAME_FAILURES;
}

sk_wait_outcome sk_wait_classify(int32_t res)
{
    if (res == SK_XR_TIMEOUT_EXPIRED)
        return SK_WAIT_TIMED_OUT;
    return SK_XR_SUCCEEDED(res) ? SK_WAIT_READY : SK_WAIT_FAILED;
}

void sk_wait_budget_init(sk_wait_budget *b, int64_t total_ns)
{
    b->left = total_ns;
}

int64_t sk_wait_budget_next(const sk_wait_budget *b)
{
    return b->left > 0 ? b->left : 0;
}

void sk_wait_budget_spend(sk_wait_budget *b, int64_t ns)
{
    b->left -= (ns > 0 ? ns : 0);
}

sk_wait_action sk_wait_on(sk_wait_tracker *t, int32_t res)
{
    switch (sk_wait_classify(res)) {
    case SK_WAIT_READY:
        t->failures = 0;
        return SK_WAIT_USE;
    case SK_WAIT_TIMED_OUT:
        return SK_WAIT_HOLD;
    case SK_WAIT_FAILED:
    default:
        if (sk_xr_is_terminal(res))
            return SK_WAIT_LOST;
        if (res == SK_XR_ERROR_CALL_ORDER_INVALID || ++t->failures >= SK_MAX_WAIT_FAILURES) {
            t->failures = 0;
            return SK_WAIT_REACQUIRE;
        }
        return SK_WAIT_HOLD;
    }
}

sk_eye_pair sk_wait_plan_eye_pair(int left_ready, int right_ready)
{
    sk_eye_pair p;
    p.copy[0] = p.copy[1] = (left_ready && right_ready) ? 1 : 0;
    return p;
}
