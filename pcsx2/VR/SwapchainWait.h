// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/XRFrameHealth.h"

#include "common/Pcsx2Defs.h"

#include "seatkit/sk_xrhealth.h"

#include <openxr/openxr.h>

namespace VR::SwapchainWait
{
	enum class Outcome
	{
		Ready = SK_WAIT_READY,
		TimedOut = SK_WAIT_TIMED_OUT,
		Failed = SK_WAIT_FAILED,
	};

	inline Outcome Classify(XrResult res) { return static_cast<Outcome>(sk_wait_classify(static_cast<int32_t>(res))); }

	constexpr XrDuration kPresentWaitBudgetNs = SK_PRESENT_WAIT_BUDGET_NS;

	constexpr u32 kMaxWaitFailures = SK_MAX_WAIT_FAILURES;

	class Budget
	{
	public:
		explicit Budget(XrDuration total) { sk_wait_budget_init(&m_b, total); }

		XrDuration Next() const { return sk_wait_budget_next(&m_b); }

		void Spend(XrDuration ns) { sk_wait_budget_spend(&m_b, ns); }

	private:
		sk_wait_budget m_b;
	};

	enum class Action
	{
		Use = SK_WAIT_USE,
		Hold = SK_WAIT_HOLD,
		Reacquire = SK_WAIT_REACQUIRE,
		Lost = SK_WAIT_LOST,
	};

	struct FailureTracker
	{
		u32 failures = 0;
	};

	inline Action OnWait(FailureTracker& t, XrResult res)
	{
		sk_wait_tracker k = {t.failures};
		const sk_wait_action a = sk_wait_on(&k, static_cast<int32_t>(res));
		t.failures = k.failures;
		return static_cast<Action>(a);
	}

	struct PairPlan
	{
		bool copy[2] = {false, false};
	};

	inline PairPlan PlanEyePair(bool left_ready, bool right_ready)
	{
		const sk_eye_pair k = sk_wait_plan_eye_pair(left_ready ? 1 : 0, right_ready ? 1 : 0);
		PairPlan p;
		p.copy[0] = k.copy[0] != 0;
		p.copy[1] = k.copy[1] != 0;
		return p;
	}
}
