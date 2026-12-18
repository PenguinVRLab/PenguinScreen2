// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Defs.h"

#include <algorithm>
#include <atomic>
#include <mutex>

namespace VR::SnapTurnFade
{
	inline constexpr const char* kSettingKey = "PadXRSnapTurnFade";
	inline constexpr bool kSettingDefault = true;

	inline constexpr int kSeats = 4;

	inline constexpr s64 kMs = 1000000;
	inline constexpr s64 kDownNs = 50 * kMs;
	inline constexpr s64 kCoverNs = 50 * kMs;
	inline constexpr s64 kUpNs = 100 * kMs;
	inline constexpr s64 kGiveUpNs = 120 * kMs;
	inline constexpr int kMaxHeld = 4;

	struct Track
	{
		bool active = false;
		s64 start_ns = 0;
		float start_level = 1.f;
		int held = 0;
		bool released = false;
		s64 up_ns = 0;
		bool up_known = false;
		float up_level = 0.f;
	};

	inline float Clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

	inline s64 DarkAt(const Track& t)
	{
		return t.start_ns + static_cast<s64>(static_cast<double>(t.start_level) * static_cast<double>(kDownNs));
	}

	inline float DownLevel(const Track& t, s64 now_ns)
	{
		const s64 dark = DarkAt(t);
		if (now_ns >= dark)
			return 0.f;
		if (now_ns <= t.start_ns)
			return t.start_level;
		return Clamp01(t.start_level - static_cast<float>(static_cast<double>(now_ns - t.start_ns) / static_cast<double>(kDownNs)));
	}

	inline bool UpStart(const Track& t, s64 now_ns, s64* up_ns, float* up_level)
	{
		if (t.up_known)
		{
			*up_ns = t.up_ns;
			*up_level = t.up_level;
			return true;
		}
		const s64 give_up = DarkAt(t) + kGiveUpNs;
		if (!t.released && now_ns >= give_up)
		{
			*up_ns = give_up;
			*up_level = 0.f;
			return true;
		}
		return false;
	}

	inline float Level(const Track& t, s64 now_ns)
	{
		if (!t.active)
			return 1.f;
		s64 up = 0;
		float from = 0.f;
		if (UpStart(t, now_ns, &up, &from) && now_ns >= up)
		{
			return Clamp01(from + static_cast<float>(static_cast<double>(now_ns - up) / static_cast<double>(kUpNs)));
		}
		return DownLevel(t, now_ns);
	}

	inline bool Finished(const Track& t, s64 now_ns)
	{
		s64 up = 0;
		float from = 0.f;
		return t.active && UpStart(t, now_ns, &up, &from) && now_ns >= up && Level(t, now_ns) >= 1.f;
	}

	inline bool Joinable(const Track& t, s64 now_ns)
	{
		s64 up = 0;
		float from = 0.f;
		return t.active && !t.released && !UpStart(t, now_ns, &up, &from);
	}

	inline void OnFlick(Track& t, int steps, s64 now_ns)
	{
		if (steps == 0)
			return;
		if (Joinable(t, now_ns))
		{
			t.held = std::clamp(t.held + steps, -kMaxHeld, kMaxHeld);
			return;
		}
		const float from = Level(t, now_ns);
		t = Track{};
		t.active = true;
		t.start_ns = now_ns;
		t.start_level = from;
		t.held = std::clamp(steps, -kMaxHeld, kMaxHeld);
	}

	inline int OnTake(Track& t, s64 now_ns)
	{
		if (!t.active || t.released)
			return 0;
		if (now_ns < DarkAt(t))
			return 0;
		t.released = true;
		if (now_ns >= DarkAt(t) + kGiveUpNs)
		{
			t.held = 0;
			t.up_known = true;
			t.up_ns = DarkAt(t) + kGiveUpNs;
			t.up_level = 0.f;
			return 0;
		}
		const int steps = t.held;
		t.held = 0;
		t.up_known = true;
		t.up_ns = now_ns + kCoverNs;
		t.up_level = 0.f;
		return steps;
	}

	inline void OnCancel(Track& t, s64 now_ns)
	{
		if (!t.active || t.released)
			return;
		const float lvl = Level(t, now_ns);
		t.held = 0;
		t.released = true;
		t.up_known = true;
		t.up_ns = now_ns;
		t.up_level = lvl;
	}

	class Channel
	{
	public:
		void SetCanFade(bool on) { m_can.store(on, std::memory_order_relaxed); }
		bool CanFade() const { return m_can.load(std::memory_order_relaxed); }

		bool Hold(int steps, s64 now_ns)
		{
			if (!CanFade())
				return false;
			if (steps == 0)
				return true;
			std::lock_guard<std::mutex> lk(m_mu);
			OnFlick(m_t, steps, now_ns);
			return true;
		}
		int TakeDue(s64 now_ns)
		{
			std::lock_guard<std::mutex> lk(m_mu);
			return OnTake(m_t, now_ns);
		}
		void Cancel(s64 now_ns)
		{
			std::lock_guard<std::mutex> lk(m_mu);
			OnCancel(m_t, now_ns);
		}
		float Level(s64 now_ns)
		{
			std::lock_guard<std::mutex> lk(m_mu);
			const float lvl = SnapTurnFade::Level(m_t, now_ns);
			if (Finished(m_t, now_ns))
				m_t = Track{};
			return lvl;
		}
		void Reset()
		{
			std::lock_guard<std::mutex> lk(m_mu);
			m_t = Track{};
		}

	private:
		std::mutex m_mu;
		Track m_t;
		std::atomic<bool> m_can{false};
	};

	inline Channel& Seat(int seat)
	{
		static Channel s_ch[kSeats];
		return s_ch[std::clamp(seat, 0, kSeats - 1)];
	}

	inline float SeatLevel(int seat, s64 now_ns)
	{
		return Seat(seat).Level(now_ns);
	}

	template <class Header, class ScaleBias, u32 Cap>
	struct LayerScale
	{
		ScaleBias sb[Cap]{};
		Header* hdr[Cap]{};
		const void* saved_next[Cap]{};
		u32 n = 0;

		u32 Attach(const Header* const* layers, u32 count, float level, decltype(ScaleBias{}.type) type)
		{
			n = 0;
			if (level >= 1.f)
				return 0;
			const float v = Clamp01(level);
			for (u32 i = 0; i < count && n < Cap; i++)
			{
				if (!layers[i])
					continue;
				Header* h = const_cast<Header*>(layers[i]);
				ScaleBias& s = sb[n];
				s = ScaleBias{};
				s.type = type;
				s.next = h->next;
				s.colorScale.r = v;
				s.colorScale.g = v;
				s.colorScale.b = v;
				s.colorScale.a = 1.f;
				s.colorBias.r = s.colorBias.g = s.colorBias.b = s.colorBias.a = 0.f;
				hdr[n] = h;
				saved_next[n] = h->next;
				h->next = &s;
				n++;
			}
			return n;
		}
		void Detach()
		{
			for (u32 i = 0; i < n; i++)
				hdr[i]->next = saved_next[i];
			n = 0;
		}
	};
}
