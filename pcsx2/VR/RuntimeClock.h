// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0
#pragma once

#include "VR/PredictGuard.h"

#include <openxr/openxr.h>

#ifdef _WIN32
#include "common/RedtapeWindows.h"
#else
#include <time.h>
#endif

namespace VR::RuntimeClock
{
#ifdef _WIN32
	using Reading = LARGE_INTEGER;
	inline bool Read(Reading& r)
	{
		return QueryPerformanceCounter(&r) != 0;
	}
#else
	using Reading = struct timespec;
	inline bool Read(Reading& r)
	{
		return clock_gettime(CLOCK_MONOTONIC, &r) == 0;
	}
#endif

	using ConvertFn = XrResult(XRAPI_PTR*)(XrInstance, const Reading*, XrTime*);

	inline XrTime Now(XrInstance instance, ConvertFn fn)
	{
		if (!fn)
			return 0;
		Reading r = {};
		if (!Read(r))
			return 0;
		XrTime t = 0;
		if (XR_FAILED(fn(instance, &r, &t)))
			return 0;
		return t;
	}
}
