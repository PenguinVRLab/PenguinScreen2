// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Defs.h"

#include "seatkit/sk_xrhealth.h"

#include <openxr/openxr.h>

namespace VR::XRFrameHealth
{
	constexpr u32 kMaxConsecutiveFrameFailures = SK_XR_MAX_CONSECUTIVE_FRAME_FAILURES;

	inline bool IsTerminal(XrResult res) { return sk_xr_is_terminal(static_cast<int32_t>(res)) != 0; }

	struct Streak
	{
		u32 failures = 0;

		bool Record(XrResult res)
		{
			sk_xr_streak s = {failures};
			const bool lost = sk_xr_streak_record(&s, static_cast<int32_t>(res)) != 0;
			failures = s.failures;
			return lost;
		}
	};

	static_assert(XR_SUCCESS == SK_XR_SUCCESS && XR_TIMEOUT_EXPIRED == SK_XR_TIMEOUT_EXPIRED &&
				  XR_SESSION_LOSS_PENDING == SK_XR_SESSION_LOSS_PENDING && XR_ERROR_RUNTIME_FAILURE == SK_XR_ERROR_RUNTIME_FAILURE &&
				  XR_ERROR_HANDLE_INVALID == SK_XR_ERROR_HANDLE_INVALID && XR_ERROR_INSTANCE_LOST == SK_XR_ERROR_INSTANCE_LOST &&
				  XR_ERROR_SESSION_NOT_RUNNING == SK_XR_ERROR_SESSION_NOT_RUNNING && XR_ERROR_SESSION_LOST == SK_XR_ERROR_SESSION_LOST &&
				  XR_ERROR_CALL_ORDER_INVALID == SK_XR_ERROR_CALL_ORDER_INVALID,
		"SeatKit's XrResult numbers are the registry's");
}
