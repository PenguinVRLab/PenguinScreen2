// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Defs.h"

#include "VR/StereoState.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

namespace VR::ZQDepthFit
{
	constexpr u32 MIN_DRAWS = 16;

	constexpr double GAUGE_LO = 0.98630;
	constexpr double GAUGE_HI = 1.01390;

	constexpr u32 HOLD_MAX_FRAMES = 300;

	constexpr double HOLD_SLOPE_TOLERANCE = 0.30;
	constexpr u32 SLOPE_HISTORY = 64;

	inline bool SlopesAgree(double a, double b)
	{
		if (!(a > 0.0) || !(b > 0.0) || !std::isfinite(a) || !std::isfinite(b))
			return false;
		const double r = a / b;
		return r <= 1.0 + HOLD_SLOPE_TOLERANCE && r * (1.0 + HOLD_SLOPE_TOLERANCE) >= 1.0;
	}

	enum class Slope : u8
	{
		Ends = 0,
		Anchored = 1,
	};

	constexpr Slope DEFAULT_SLOPE = Slope::Ends;

	enum class Refusal : u8
	{
		None = 0,
		SlopeSign,
		Intercepts,
		NoGauge,
		R2,
	};

	inline const char* RefusalText(Refusal r)
	{
		switch (r)
		{
			case Refusal::SlopeSign: return "slope <= 0 (z and q disagree in sign)";
			case Refusal::Intercepts: return "z-intercepts do not agree — this game's Z is not affine in 1/w";
			case Refusal::NoGauge: return "no reference gauge (fewer than 2 draws at the median slope)";
			case Refusal::R2: return "R2 below threshold";
			case Refusal::None:
			default: return nullptr;
		}
	}

	inline bool IsEstimateRefusal(Refusal r) { return r == Refusal::NoGauge || r == Refusal::R2; }

	struct Accumulator
	{
		static constexpr u32 CAPACITY = 4096;
		u32 n = 0;
		u32 dropped = 0;
		float m[CAPACITY];
		float a[CAPACITY];
		float zr[CAPACITY];
		float qr[CAPACITY];
		float scratch[CAPACITY];

		__fi void AddDraw(float slope, float intercept, float z_rep, float q_rep)
		{
			if (n >= CAPACITY)
			{
				dropped++;
				return;
			}
			m[n] = slope;
			a[n] = intercept;
			zr[n] = z_rep;
			qr[n] = q_rep;
			n++;
		}

		__fi void ResetFrame()
		{
			n = 0;
			dropped = 0;
		}
	};

	inline bool SampleDraw(Accumulator& acc, double zlo, double zhi, double qlo, double qhi)
	{
		const double dz = zhi - zlo;
		const double dq = qhi - qlo;
		if (dz > 0.0 && dq > 0.0 && qlo > 0.0 && (dq / qhi) > 1e-3)
		{
			const double slope = dq / dz;
			const double intercept = zlo - qlo / slope;
			if (std::isfinite(slope) && std::isfinite(intercept))
			{
				acc.AddDraw(static_cast<float>(slope), static_cast<float>(intercept),
					static_cast<float>(zhi), static_cast<float>(qhi));
				return true;
			}
		}
		return false;
	}

	struct Solve
	{
		u32 n = 0;
		bool few = false;
		double m_ref = 0.0;
		double a_ref = 0.0;
		double agree = 0.0;
		u32 gauge_n = 0;
		double r2 = 0.0;
		double zlo = 0.0, zhi = 0.0;
		Refusal refusal = Refusal::None;
	};

	inline float AnchoredSlope(const Accumulator& f, u32 i, double a_ref)
	{
		const double d = static_cast<double>(f.zr[i]) - a_ref;
		if (!(d > 0.0))
			return 0.0f;
		const double s = static_cast<double>(f.qr[i]) / d;
		return std::isfinite(s) ? static_cast<float>(s) : 0.0f;
	}

	inline Solve SolveFrame(Accumulator& f, double min_agree, double min_r2, Slope est)
	{
		Solve s;
		const u32 n = f.n;
		s.n = n;
		if (n < MIN_DRAWS)
		{
			s.few = true;
			return s;
		}

		std::copy(f.a, f.a + n, f.scratch);
		std::nth_element(f.scratch, f.scratch + (n / 2), f.scratch + n);
		const double a_ref = static_cast<double>(f.scratch[n / 2]);

		double m_ref;
		if (est == Slope::Anchored)
		{
			for (u32 i = 0; i < n; i++)
				f.scratch[i] = AnchoredSlope(f, i, a_ref);
		}
		else
		{
			std::copy(f.m, f.m + n, f.scratch);
		}
		std::nth_element(f.scratch, f.scratch + (n / 2), f.scratch + n);
		m_ref = static_cast<double>(f.scratch[n / 2]);

		double zlo = f.zr[0], zhi = f.zr[0];
		for (u32 i = 1; i < n; i++)
		{
			zlo = std::min(zlo, static_cast<double>(f.zr[i]));
			zhi = std::max(zhi, static_cast<double>(f.zr[i]));
		}
		const double tol = 0.05 * std::max(std::abs(a_ref), std::max(zhi - zlo, 1.0));
		u32 agreeing = 0;
		for (u32 i = 0; i < n; i++)
			agreeing += (std::abs(static_cast<double>(f.a[i]) - a_ref) <= tol) ? 1u : 0u;
		const double agree = static_cast<double>(agreeing) / static_cast<double>(n);

		double ssr = 0.0, sq = 0.0, sqq = 0.0;
		u32 gauge_n = 0;
		const double lo_m = m_ref * GAUGE_LO, hi_m = m_ref * GAUGE_HI;
		for (u32 i = 0; i < n; i++)
		{
			const double mi = (est == Slope::Anchored) ? static_cast<double>(AnchoredSlope(f, i, a_ref)) :
			                                             static_cast<double>(f.m[i]);
			if (m_ref <= 0.0 || mi < lo_m || mi > hi_m)
				continue;
			const double q = static_cast<double>(f.qr[i]);
			const double qh = m_ref * (static_cast<double>(f.zr[i]) - a_ref);
			ssr += (q - qh) * (q - qh);
			sq += q;
			sqq += q * q;
			gauge_n++;
		}
		double r2 = 0.0;
		if (gauge_n >= 2)
		{
			const double sst = sqq - (sq * sq) / static_cast<double>(gauge_n);
			r2 = (sst > 0.0) ? (1.0 - ssr / sst) : 0.0;
		}

		s.m_ref = m_ref;
		s.a_ref = a_ref;
		s.agree = agree;
		s.gauge_n = gauge_n;
		s.r2 = r2;
		s.zlo = zlo;
		s.zhi = zhi;
		s.refusal =
			(m_ref <= 0.0)      ? Refusal::SlopeSign :
			(agree < min_agree) ? Refusal::Intercepts :
			(gauge_n < 2)       ? Refusal::NoGauge :
			(r2 < min_r2)       ? Refusal::R2 :
			                      Refusal::None;
		return s;
	}

	enum class Drop : u8
	{
		None = 0,
		Moved,
		Model,
		TooLong,
		Settings,
		Slope,
	};

	inline const char* DropText(Drop d)
	{
		switch (d)
		{
			case Drop::Moved: return "this frame's draws agree on another z-intercept (the Z mapping moved)";
			case Drop::Model: return "this frame failed the model test (its Z is not the fit's Z)";
			case Drop::TooLong: return "the hold reached its limit of refused frames";
			case Drop::Settings: return "the stereo settings changed (a profile reload, a scene's stereo, or stereo toggled)";
			case Drop::Slope: return "the held fit's slope is not the slope most recent accepted fits had (a fit on another Q gauge)";
			case Drop::None:
			default: return "";
		}
	}

	struct Settings
	{
		bool enabled = false;
		float separation = 0.0f;
		float convergence = 0.0f;
		u32 map = 0;
		u32 band_count = 0;
		float split_q[3] = {};
		float conv[4] = {};
		float sep[4] = {};
		float bias[4] = {};
		float log_w0 = 0.0f;
		float log_w1 = 0.0f;
		float log_dfar = 0.0f;
		float crossed_limit = 0.0f;
		float crossed_gain = 0.0f;
	};

	inline bool SameBits(float a, float b)
	{
		u32 x, y;
		std::memcpy(&x, &a, sizeof(x));
		std::memcpy(&y, &b, sizeof(y));
		return x == y;
	}

	template <size_t N>
	inline bool SameBits(const float (&a)[N], const float (&b)[N])
	{
		for (size_t i = 0; i < N; i++)
		{
			if (!SameBits(a[i], b[i]))
				return false;
		}
		return true;
	}

	inline bool SameSettings(const Settings& a, const Settings& b)
	{
		return a.enabled == b.enabled && SameBits(a.separation, b.separation) &&
		       SameBits(a.convergence, b.convergence) && a.map == b.map && a.band_count == b.band_count &&
		       SameBits(a.split_q, b.split_q) && SameBits(a.conv, b.conv) && SameBits(a.sep, b.sep) &&
		       SameBits(a.bias, b.bias) && SameBits(a.log_w0, b.log_w0) && SameBits(a.log_w1, b.log_w1) &&
		       SameBits(a.log_dfar, b.log_dfar) && SameBits(a.crossed_limit, b.crossed_limit) &&
		       SameBits(a.crossed_gain, b.crossed_gain);
	}

	inline bool operator==(const Settings& a, const Settings& b) { return SameSettings(a, b); }
	inline bool operator!=(const Settings& a, const Settings& b) { return !SameSettings(a, b); }

	struct State
	{
		bool valid = false;
		float a0 = 0.0f;
		float beta = 0.0f;
		float r2 = 0.0f;
		float agree = 0.0f;
		u32 fit_draws = 0;
		double a_raw = 0.0;
		double m_raw = 0.0;

		u64 frames_fitted = 0;
		u64 frames_rejected = 0;
		bool warned = false;
		bool warned_dropped = false;

		bool confirmed = false;
		bool holding = false;
		u32 held_frames = 0;
		u64 frames_bridged = 0;
		bool after_reset = false;

		double slope_hist[SLOPE_HISTORY] = {};
		u32 slope_hist_n = 0;
		u32 slope_hist_pos = 0;

		bool ctx_seen = false;
		Settings ctx_settings;
	};

	enum class Event : u8
	{
		KeptFewDraws = 0,
		Accepted,
		Held,
		Refused,
	};

	struct Outcome
	{
		Event event = Event::KeptFewDraws;
		bool first_accept = false;
		bool print_refused = false;
		bool hold_began = false;
		bool hold_returned = false;
		bool hold_dropped = false;
		bool after_reset = false;
		Drop drop = Drop::None;
		u32 bridged = 0;
		double held_agree = 0.0;
		u32 slope_agreeing = 0;
		u32 slope_recorded = 0;
	};

	inline double AgreementWith(const Accumulator& f, const Solve& s, double a_held)
	{
		if (s.n == 0)
			return 0.0;
		const double tol = 0.05 * std::max(std::abs(a_held), std::max(s.zhi - s.zlo, 1.0));
		u32 agreeing = 0;
		for (u32 i = 0; i < s.n; i++)
			agreeing += (std::abs(static_cast<double>(f.a[i]) - a_held) <= tol) ? 1u : 0u;
		return static_cast<double>(agreeing) / static_cast<double>(s.n);
	}

	inline u32 SlopeAgreement(const State& st, double m)
	{
		u32 k = 0;
		for (u32 i = 0; i < st.slope_hist_n; i++)
			k += SlopesAgree(m, st.slope_hist[i]) ? 1u : 0u;
		return k;
	}

	inline Outcome Decide(State& st, const Solve& s, const Accumulator& f, double min_agree)
	{
		Outcome o;
		if (s.few)
		{
			o.event = Event::KeptFewDraws;
			return o;
		}

		if (s.refusal == Refusal::None)
		{
			o.first_accept = (st.frames_fitted == 0);
			st.valid = true;
			st.a0 = static_cast<float>(s.a_ref * 0x1p-32);
			st.beta = static_cast<float>(s.m_ref * 0x1p32);
			st.r2 = static_cast<float>(s.r2);
			st.agree = static_cast<float>(s.agree);
			st.fit_draws = s.n;
			st.a_raw = s.a_ref;
			st.m_raw = s.m_ref;
			st.slope_hist[st.slope_hist_pos] = s.m_ref;
			st.slope_hist_pos = (st.slope_hist_pos + 1) % SLOPE_HISTORY;
			st.slope_hist_n = std::min(st.slope_hist_n + 1, SLOPE_HISTORY);
			st.frames_fitted++;
			st.warned = false;
			st.confirmed = true;
			if (st.holding)
			{
				o.hold_returned = true;
				o.bridged = st.held_frames;
			}
			st.holding = false;
			st.held_frames = 0;
			o.after_reset = st.after_reset;
			st.after_reset = false;
			o.event = Event::Accepted;
			return o;
		}

		Drop why = Drop::None;
		const bool holdable = st.valid && st.confirmed;
		if (holdable)
		{
			o.held_agree = AgreementWith(f, s, st.a_raw);
			o.slope_agreeing = SlopeAgreement(st, st.m_raw);
			o.slope_recorded = st.slope_hist_n;
			if (!IsEstimateRefusal(s.refusal))
				why = Drop::Model;
			else if (o.held_agree < min_agree)
				why = Drop::Moved;
			else if (2 * o.slope_agreeing <= o.slope_recorded)
				why = Drop::Slope;
			else if (st.held_frames >= HOLD_MAX_FRAMES)
				why = Drop::TooLong;
			if (why == Drop::None)
			{
				st.held_frames++;
				st.frames_bridged++;
				st.frames_rejected++;
				o.hold_began = !st.holding;
				st.holding = true;
				o.bridged = st.held_frames;
				o.event = Event::Held;
				return o;
			}
		}

		const bool was_valid = st.valid;
		if (holdable
		)
		{
			o.hold_dropped = true;
			o.drop = why;
			o.bridged = st.held_frames;
		}
		st.holding = false;
		st.held_frames = 0;
		st.valid = false;
		st.confirmed = false;
		st.frames_rejected++;
		if (!st.warned || was_valid)
		{
			st.warned = true;
			o.print_refused = true;
		}
		o.event = Event::Refused;
		return o;
	}

	inline void ForgetSlopes(State& st)
	{
		st.slope_hist_n = 0;
		st.slope_hist_pos = 0;
	}

	inline bool Reset(State& st)
	{
		const bool had = st.valid || st.holding;
		st.valid = false;
		st.confirmed = false;
		st.holding = false;
		st.held_frames = 0;
		st.warned = false;
		ForgetSlopes(st);
		if (had)
			st.after_reset = true;
		return had;
	}

	enum class Context : u8
	{
		Same = 0,
		FeatureOff,
		Changed,
	};

	struct ContextOutcome
	{
		Context what = Context::Same;
		bool fit_lost = false;
		u32 bridged = 0;
	};

	inline ContextOutcome ObserveContext(State& st, bool feature_on, const Settings& settings)
	{
		ContextOutcome r;
		const bool changed = st.ctx_seen && (settings != st.ctx_settings);
		st.ctx_seen = true;
		st.ctx_settings = settings;
		if (!feature_on)
		{
			if (st.valid || st.holding)
			{
				r.what = Context::FeatureOff;
				r.fit_lost = Reset(st);
			}
			ForgetSlopes(st);
			return r;
		}
		if (changed)
		{
			r.what = Context::Changed;
			if (st.holding)
			{
				r.fit_lost = true;
				r.bridged = st.held_frames;
				st.holding = false;
				st.held_frames = 0;
				st.valid = false;
				st.warned = false;
			}
			st.confirmed = false;
		}
		return r;
	}

	inline Settings SettingsSignature(bool enabled, float separation, float convergence, u32 map, u32 band_count)
	{
		Settings v;
		v.enabled = enabled;
		v.separation = separation;
		v.convergence = convergence;
		v.map = map;
		v.band_count = band_count;
		return v;
	}

	inline Settings SettingsOf(const VR::StereoState::Params& p)
	{
		Settings v = SettingsSignature(p.enabled, p.separation, p.convergence, static_cast<u32>(p.map), p.band_count);
		std::copy(std::begin(p.split_q), std::end(p.split_q), v.split_q);
		std::copy(std::begin(p.conv), std::end(p.conv), v.conv);
		std::copy(std::begin(p.sep), std::end(p.sep), v.sep);
		std::copy(std::begin(p.bias), std::end(p.bias), v.bias);
		v.log_w0 = p.log_w0;
		v.log_w1 = p.log_w1;
		v.log_dfar = p.log_dfar;
		v.crossed_limit = p.crossed_limit;
		v.crossed_gain = p.crossed_gain;
		return v;
	}
}
