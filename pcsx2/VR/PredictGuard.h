// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace VR::PredictGuard
{
	inline constexpr int64_t kWindowNs = 1'000'000'000;
	inline constexpr int64_t kMaxPeriodNs = 100'000'000;
	inline constexpr int64_t kDefaultPeriodNs = 11'111'111;
	inline constexpr int64_t kLogEveryNs = 1'000'000'000;
	inline constexpr int kFollowAfter = 10;
	inline constexpr int kKeep = 4;
	inline constexpr int kReturnAfter = 2;
	inline constexpr int64_t kWalkShare = 1000;

#ifdef _WIN32
	inline constexpr const char* kClockExtension = "XR_KHR_win32_convert_performance_counter_time";
	inline constexpr const char* kClockFunction = "xrConvertWin32PerformanceCounterToTimeKHR";
#else
	inline constexpr const char* kClockExtension = "XR_KHR_convert_timespec_time";
	inline constexpr const char* kClockFunction = "xrConvertTimespecTimeToTimeKHR";
#endif

	enum class Verdict
	{
		Taken,
		Unjudged,
		Confirmed,
		Followed,
		Ahead,
		Behind,
		NotPositive,
		Returned,
	};

	struct Kept
	{
		int64_t xr = 0;
		int64_t local = 0;
	};

	struct State
	{
		bool have_ref = false;
		int64_t ref_xr = 0;
		int64_t ref_local = 0;
		int run = 0;
		int64_t run_xr = 0;
		int64_t run_local = 0;
		int64_t last_sent = 0;
		Kept kept[kKeep];
		int kept_n = 0;
		int back = 0;
		int back_n = 0;
		int64_t anchor_xr = 0;
		int64_t anchor_local = 0;
		bool anchor_kept = false;
		int64_t period = kDefaultPeriodNs;
		uint64_t substituted = 0;
		bool logged = false;
		int64_t last_log_local = 0;
		bool clock_said_failing = false;
		bool clock_noticed = false;
		int64_t clock_notice_local = 0;
	};

	struct Result
	{
		int64_t time;
		Verdict verdict;
		bool log;
		int64_t off_ns;
		bool clock;
	};

	inline int64_t MovedOn(int64_t t, int64_t then, int64_t now)
	{
		const int64_t elapsed = now > then ? now - then : 0;
		return elapsed > std::numeric_limits<int64_t>::max() - t ? std::numeric_limits<int64_t>::max() : t + elapsed;
	}

	inline bool Within(int64_t predicted, int64_t expected)
	{
		return predicted >= expected ? predicted - expected <= kWindowNs : expected - predicted <= kWindowNs;
	}

	inline int64_t Offset(int64_t predicted, int64_t against)
	{
		if (predicted >= 0 || against <= std::numeric_limits<int64_t>::max() + predicted)
			return predicted - against;
		return std::numeric_limits<int64_t>::min();
	}

	inline void Keep(State& s, int64_t xr, int64_t local)
	{
		for (int i = s.kept_n < kKeep ? s.kept_n : kKeep - 1; i > 0; i--)
			s.kept[i] = s.kept[i - 1];
		s.kept[0] = {xr, local};
		if (s.kept_n < kKeep)
			s.kept_n++;
	}

	inline Result Take(State& s, int64_t predicted, int64_t period, int64_t now, int64_t now_xr)
	{
		const bool period_ok = period > 0 && period <= kMaxPeriodNs;
		const bool clock = now_xr > 0;
		Verdict v = Verdict::Taken;
		bool bad = false;
		int64_t against = 0;
		int64_t sub = 0;
		if (clock)
		{
			s.run = 0;
			s.kept_n = 0;
			s.anchor_kept = false;
			s.back = 0;
			s.back_n = 0;
			if (!(predicted > 0 && Within(predicted, now_xr)))
			{
				bad = true;
				against = now_xr;
				const int64_t from = s.last_sent > now_xr && s.last_sent - now_xr <= kWindowNs ? s.last_sent : now_xr;
				sub = MovedOn(from, 0, period_ok ? period : s.period);
			}
		}
		else
		{
			const bool agrees = predicted > 0 && s.run > 0 && Within(predicted, MovedOn(s.run_xr, s.run_local, now));
			if (!s.have_ref)
			{
				if (!(agrees && s.run + 1 >= kFollowAfter))
				{
					s.run = predicted > 0 ? (agrees ? s.run + 1 : 1) : 0;
					s.run_xr = predicted;
					s.run_local = now;
					s.last_sent = predicted;
					return {predicted, Verdict::Unjudged, false, 0, false};
				}
				v = Verdict::Confirmed;
			}
			else
			{
				const int64_t expected = MovedOn(s.ref_xr, s.ref_local, now);
				const int64_t anchor = MovedOn(s.anchor_xr, s.anchor_local, now);
				if (!(predicted > 0 && Within(predicted, expected)) || (predicted > anchor && predicted - anchor > kWindowNs))
				{
					against = expected;
					int k = 0;
					for (int i = 0; predicted > 0 && i < s.kept_n && k == 0; i++)
						if (Within(predicted, MovedOn(s.kept[i].xr, s.kept[i].local, now)))
							k = i + 1;
					const int back_n = k != 0 && k == s.back ? s.back_n + 1 : (k != 0 ? 1 : 0);
					const bool behind = predicted > 0 && predicted < expected;
					if (back_n >= kReturnAfter)
					{
						v = Verdict::Returned;
						for (int i = 0; i + k < s.kept_n; i++)
							s.kept[i] = s.kept[i + k];
						s.kept_n -= k;
					}
					else if (behind && agrees && s.run + 1 >= kFollowAfter)
					{
						v = Verdict::Followed;
						Keep(s, s.ref_xr, s.ref_local);
					}
					else
					{
						bad = true;
						sub = behind ? predicted : expected;
						s.run = behind ? (agrees ? s.run + 1 : 1) : 0;
						s.run_xr = predicted;
						s.run_local = now;
						s.back = k;
						s.back_n = back_n;
					}
				}
			}
		}
		if (!bad)
		{
			const int64_t anchor = MovedOn(s.anchor_xr, s.anchor_local, now);
			const int64_t gap = anchor > predicted ? anchor - predicted : predicted - anchor;
			if (clock || v != Verdict::Taken || gap <= (now > s.anchor_local ? now - s.anchor_local : 0) / kWalkShare)
			{
				s.anchor_xr = predicted;
				s.anchor_local = now;
				s.anchor_kept = false;
			}
			else if (!s.anchor_kept && gap > kWindowNs)
			{
				Keep(s, s.anchor_xr, s.anchor_local);
				s.anchor_kept = true;
			}
			s.have_ref = true;
			s.ref_xr = predicted;
			s.ref_local = now;
			s.run = 0;
			s.back = 0;
			s.back_n = 0;
			s.last_sent = predicted;
			if (period_ok)
				s.period = period;
			if (v != Verdict::Followed && v != Verdict::Returned)
				return {predicted, v, false, 0, clock};
			s.logged = true;
			s.last_log_local = now;
			return {predicted, v, true, Offset(predicted, against), false};
		}
		v = Verdict::NotPositive;
		if (predicted > against)
			v = Verdict::Ahead;
		else if (predicted > 0)
			v = Verdict::Behind;
		s.last_sent = sub;
		s.substituted++;
		const bool log = !s.logged || now - s.last_log_local >= kLogEveryNs;
		if (log)
		{
			s.logged = true;
			s.last_log_local = now;
		}
		return {sub, v, log, Offset(predicted, against), clock};
	}

	inline const char* Why(Verdict v)
	{
		switch (v)
		{
			case Verdict::Ahead: return "ahead";
			case Verdict::Behind: return "behind";
			case Verdict::NotPositive: return "not a time";
			case Verdict::Followed: return "followed";
			case Verdict::Returned: return "returned";
			default: return "taken";
		}
	}

	inline int64_t Now()
	{
		return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count());
	}

	inline int Line(char* buf, size_t n, const char* who, const Result& r, const State& s)
	{
		const double off = static_cast<double>(r.off_ns) / 1e9;
		const unsigned long long count = static_cast<unsigned long long>(s.substituted);
		if (r.verdict == Verdict::Followed)
			return std::snprintf(buf, n,
				"(VR) Predict guard: %s: the runtime's predictions moved %+.3f s from the expected time and agree with each "
				"other: followed from this frame (%llu frame(s) so far).",
				who, off, count);
		if (r.verdict == Verdict::Returned)
			return std::snprintf(buf, n,
				"(VR) Predict guard: %s: the runtime's predictions came back to an earlier reference, %+.3f s from the "
				"expected time: taken from this frame (%llu frame(s) so far).",
				who, off, count);
		if (!r.clock && r.verdict == Verdict::Behind)
			return std::snprintf(buf, n,
				"(VR) Predict guard: %s: the runtime predicted a display time %+.3f s from the expected one (behind); sent "
				"as predicted, not trusted (%llu frame(s) so far).",
				who, off, count);
		if (r.clock)
			return std::snprintf(buf, n,
				"(VR) Predict guard: %s: the runtime predicted a display time %+.3f s from its own clock (%s); sent one "
				"display period after its clock instead (%llu frame(s) so far).",
				who, off, Why(r.verdict), count);
		return std::snprintf(buf, n,
			"(VR) Predict guard: %s: the runtime predicted a display time %+.3f s from the expected one (%s); sent the "
			"expected time instead (%llu frame(s) so far).",
			who, off, Why(r.verdict), count);
	}

	inline int ModeLine(char* buf, size_t n, const char* who, bool clock)
	{
		if (clock)
			return std::snprintf(buf, n, "(VR) Predict guard: %s: judged against the runtime's clock (%s).", who, kClockExtension);
		return std::snprintf(buf, n, "(VR) Predict guard: %s: %s.", who,
			"the runtime offers no clock conversion; judged against the last trusted prediction");
	}

	inline bool ClockNotice(State& s, bool offered, int64_t now_xr, int64_t now)
	{
		const bool failing = offered && now_xr <= 0;
		if (!offered || failing == s.clock_said_failing)
			return false;
		if (s.clock_noticed && now - s.clock_notice_local < kLogEveryNs)
			return false;
		s.clock_said_failing = failing;
		s.clock_noticed = true;
		s.clock_notice_local = now;
		return true;
	}

	inline int ClockLine(char* buf, size_t n, const char* who, const State& s)
	{
		if (s.clock_said_failing)
			return std::snprintf(buf, n,
				"(VR) Predict guard: %s: the runtime's clock conversion failed (%s); judged against the last trusted "
				"prediction until it works again.",
				who, kClockExtension);
		return std::snprintf(buf, n, "(VR) Predict guard: %s: the runtime's clock conversion works again (%s).", who,
			kClockExtension);
	}

}
