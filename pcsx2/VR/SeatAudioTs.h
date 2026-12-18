// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Types.h"

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace VR::SeatAudio
{
	namespace EeFloat
	{
		inline float Bits(u32 w)
		{
			float f;
			std::memcpy(&f, &w, 4);
			return f;
		}
		inline u32 Word(float f)
		{
			u32 w;
			std::memcpy(&w, &f, 4);
			return w;
		}
		inline float Flush(float f)
		{
			return (std::fabs(f) < FLT_MIN) ? std::copysign(0.0f, f) : f;
		}
		inline float AwayFrom(float f, double d)
		{
			return std::nextafter(f, d > 0.0 ? INFINITY : -INFINITY);
		}
		inline float ChopRaw(double d)
		{
			if (d == 0.0 || std::isnan(d))
				return static_cast<float>(d);
			if (std::fabs(d) >= static_cast<double>(FLT_MAX))
				return d > 0.0 ? FLT_MAX : -FLT_MAX;
			float f = static_cast<float>(d);
			if (std::fabs(static_cast<double>(f)) > std::fabs(d))
				f = std::nextafter(f, 0.0f);
			const float up = AwayFrom(f, d);
			if (std::isfinite(up) && std::fabs(static_cast<double>(up)) <= std::fabs(d))
				f = up;
			return f;
		}
		inline float Chop(double d) { return Flush(ChopRaw(d)); }
		inline float Nearest(double d)
		{
			if (d == 0.0 || std::isnan(d))
				return static_cast<float>(d);
			if (std::fabs(d) >= static_cast<double>(FLT_MAX))
				return d > 0.0 ? FLT_MAX : -FLT_MAX;
			const float lo = ChopRaw(d);
			if (static_cast<double>(lo) == d)
				return Flush(lo);
			const float hi = AwayFrom(lo, d);
			if (!std::isfinite(hi))
				return Flush(lo);
			const double dlo = std::fabs(d - static_cast<double>(lo));
			const double dhi = std::fabs(static_cast<double>(hi) - d);
			if (dlo < dhi)
				return Flush(lo);
			if (dhi < dlo)
				return Flush(hi);
			return Flush((Word(lo) & 1u) ? hi : lo);
		}
		inline float Mul(float a, float b)
		{
			return Chop(static_cast<double>(Flush(a)) * static_cast<double>(Flush(b)));
		}
		inline float Add(float a, float b)
		{
			a = Flush(a);
			b = Flush(b);
			if (a == 0.0f)
				return (b == 0.0f) ? Chop(static_cast<double>(a) + static_cast<double>(b)) : b;
			if (b == 0.0f)
				return a;
			int ea = 0, eb = 0;
			std::frexp(a, &ea);
			std::frexp(b, &eb);
			if (std::abs(ea - eb) > 28)
			{
				const float big = (ea > eb) ? a : b;
				const float lesser = (ea > eb) ? b : a;
				return ((big > 0.0f) == (lesser > 0.0f)) ? big : Flush(std::nextafter(big, 0.0f));
			}
			return Chop(static_cast<double>(a) + static_cast<double>(b));
		}
		inline float Sub(float a, float b) { return Add(a, -b); }
		inline float Div(float a, float b)
		{
			a = Flush(a);
			b = Flush(b);
			if (b == 0.0f)
			{
				if (a == 0.0f)
					return FLT_MAX;
				return (std::signbit(a) != std::signbit(b)) ? -FLT_MAX : FLT_MAX;
			}
			return Nearest(static_cast<double>(a) / static_cast<double>(b));
		}
		inline float Sqrt(float a)
		{
			return Nearest(std::sqrt(static_cast<double>(Flush(std::fabs(a)))));
		}
		inline float FromInt(s32 i) { return Chop(static_cast<double>(i)); }
		inline s32 Trunc(float f)
		{
			if (std::isnan(f) || f <= -2147483648.0f)
				return INT32_MIN;
			if (f >= 2147483648.0f)
				return INT32_MAX;
			return static_cast<s32>(f);
		}
		inline s32 MulLo(s32 a, s32 b) { return static_cast<s32>(static_cast<u32>(a) * static_cast<u32>(b)); }
	}

	static constexpr s32 TS_FULL_SCALE = 8191;
	static constexpr float TS_PERCENT = 100.0f;
	static constexpr float TS_NO_LISTENER = FLT_MAX;
	static constexpr int TS_MASTER_SHIFT = 4;
	static constexpr int TS_MAX_PLAYERS = 4;

	struct TsVec
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
	};

	struct TsListener
	{
		TsVec eye;
		bool has_matrix = false;
		float m[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
	};

	struct TsSoundParams
	{
		s32 base_vol = 100;
		s32 min_vol = 1024;
		float range = 50.0f;
		s32 master = 16;
		s32 full_scale = TS_FULL_SCALE;
	};

	struct TsVol
	{
		s32 voll = 0;
		s32 volr = 0;
		bool written = false;
		float dist2 = 0.0f;
	};

	inline float TsDist2(const TsVec& e, const TsVec& eye, TsVec* delta)
	{
		using namespace EeFloat;
		const float dx = Sub(e.x, eye.x);
		const float dy = Sub(e.y, eye.y);
		const float dz = Sub(e.z, eye.z);
		if (delta)
			*delta = TsVec{dx, dy, dz};
		return Add(Add(Mul(dx, dx), Mul(dy, dy)), Mul(dz, dz));
	}

	inline s32 TsLevelAt(float dist2, const TsSoundParams& p)
	{
		using namespace EeFloat;
		float d = Sqrt(dist2);
		if (p.range < d)
			d = p.range;
		const float nearness = Div(Sub(p.range, d), p.range);
		const float base = Div(FromInt(p.base_vol), TS_PERCENT);
		float v = Mul(base, FromInt(p.full_scale - p.min_vol));
		v = Mul(v, nearness);
		return p.min_vol + Trunc(v);
	}

	inline s32 TsLevelFlat(const TsSoundParams& p)
	{
		using namespace EeFloat;
		const float base = Div(FromInt(p.base_vol), TS_PERCENT);
		return p.min_vol + Trunc(Mul(base, FromInt(p.full_scale - p.min_vol)));
	}

	inline void TsPan(const TsListener& l, const TsVec& d, s32 level, s32* voll, s32* volr)
	{
		using namespace EeFloat;
		const float x = Add(Mul(l.m[8], d.z), Add(Mul(l.m[4], d.y), Mul(l.m[0], d.x)));
		const float z = Add(Mul(l.m[10], d.z), Add(Mul(l.m[6], d.y), Mul(l.m[2], d.x)));
		const float q = Sqrt(Add(Mul(x, x), Mul(z, z)));
		const float p = Div(x, q);
		*voll = level;
		*volr = level;
		if (0.0f < p)
			*voll = Trunc(Mul(FromInt(level), Sub(1.0f, p)));
		else
			*volr = Trunc(Add(Mul(p, FromInt(level)), FromInt(level)));
	}

	inline s32 TsMaster(s32 v, s32 master)
	{
		return EeFloat::MulLo(v, master) >> TS_MASTER_SHIFT;
	}

	inline TsVol TsSoundVolume(const TsVec& emitter, const TsListener& l, const TsSoundParams& p, bool pan)
	{
		TsVol r;
		TsVec d;
		r.dist2 = TsDist2(emitter, l.eye, &d);
		if (!(r.dist2 < TS_NO_LISTENER))
			return r;
		const s32 level = TsLevelAt(r.dist2, p);
		s32 L = level, R = level;
		if (pan && l.has_matrix)
			TsPan(l, d, level, &L, &R);
		r.voll = TsMaster(L, p.master);
		r.volr = TsMaster(R, p.master);
		r.written = true;
		return r;
	}

	inline TsVol TsGameVolume(const TsVec* emitter, const TsListener* players, int n, const TsListener* current,
		const TsSoundParams& p)
	{
		TsVol r;
		s32 L, R;
		if (!emitter)
		{
			L = R = TsLevelFlat(p);
		}
		else
		{
			float best = TS_NO_LISTENER;
			TsVec last;
			for (int i = 0; i < n; i++)
			{
				const float d2 = TsDist2(*emitter, players[i].eye, &last);
				if (d2 < best)
					best = d2;
			}
			if (best == TS_NO_LISTENER)
				return r;
			r.dist2 = best;
			L = R = TsLevelAt(best, p);
			if (n == 1 && current && current->has_matrix)
				TsPan(*current, last, L, &L, &R);
		}
		r.voll = TsMaster(L, p.master);
		r.volr = TsMaster(R, p.master);
		r.written = true;
		return r;
	}

	struct TsLayout
	{
		u32 sounds = 0;
		u32 sound_stride = 36;
		u32 base_vol_off = 20;
		u32 ssa_off = 24;
		u32 numplayers = 0;
		u32 players = 0;
		u32 player_stride = 1820;
		u32 eye_off = 0x98;
		u32 currentplayer = 0;
		u32 matrix_off = 0x6E4;
		u32 master = 0;
		u32 sound_on = 0;
		u32 frame = 0;
		u32 last_frame = 0;
		u32 started_count = 0;
		u32 started_list = 0;
		u32 started_max = 100;
		u32 fixed_voice = 0;
		u32 fixed_core = 0;
		u32 next_core = 0;
		u32 next_voice = 0;
	};

	struct TsCall
	{
		u32 id = 0;
		u32 pos = 0;
		s32 min_vol = 0;
		float range = 0.0f;
	};

	struct TsInputs
	{
		bool will_start = false;
		u32 ssa_bytes = 0;
		s32 core = -1;
		s32 voice = -1;
		TsSoundParams p;
		bool positional = false;
		TsVec emitter;
		int n = 0;
		TsListener players[TS_MAX_PLAYERS];
		TsListener current;
		int current_index = -1;
	};

	template <typename Read32>
	inline bool TsReadCall(Read32 read32, const TsLayout& L, const TsCall& c, u32 ram_end, TsInputs* out)
	{
		const auto ok = [ram_end](u64 a, u32 align) { return a >= 0x00010000u && (a % align) == 0 && a + 4 <= ram_end; };
		const auto rd = [&](u64 a, u32* v) {
			if (!ok(a, 4))
				return false;
			*v = read32(static_cast<u32>(a));
			return true;
		};
		const auto rdf = [&](u64 a, float* f) {
			u32 w;
			if (!rd(a, &w))
				return false;
			*f = EeFloat::Bits(w);
			return std::isfinite(*f);
		};
		const auto rdvec = [&](u64 a, TsVec* v) { return rdf(a, &v->x) && rdf(a + 4, &v->y) && rdf(a + 8, &v->z); };
		const auto rdmat = [&](u32 holder, TsListener* l) {
			u32 m = 0;
			l->has_matrix = false;
			if (!rd(static_cast<u64>(holder) + L.matrix_off, &m) || m == 0 || !ok(m, 16) || !ok(static_cast<u64>(m) + 44, 4))
				return;
			for (int i = 0; i < 12; i++)
				if (!rdf(static_cast<u64>(m) + 4u * i, &l->m[i]))
					return;
			l->has_matrix = true;
		};

		TsInputs r;
		const u64 entry = static_cast<u64>(L.sounds) + static_cast<u64>(c.id) * L.sound_stride;
		u32 w = 0, master = 0, on = 0, frame = 0, last = 0;
		if (c.id > 0xFFFFu || !rd(entry + (L.base_vol_off & ~3u), &w) || !rd(entry + L.ssa_off, &r.ssa_bytes) ||
			!rd(L.master, &master) || !rd(L.sound_on, &on) || !rd(L.frame, &frame) || !rd(L.last_frame, &last))
			return false;
		r.p.base_vol = static_cast<s32>((L.base_vol_off & 2) ? (w >> 16) : (w & 0xFFFFu));
		r.p.min_vol = c.min_vol;
		r.p.range = c.range;
		r.p.master = static_cast<s32>(master);

		bool dropped = false;
		if (frame == last)
		{
			u32 cnt = 0;
			if (!rd(L.started_count, &cnt))
				return false;
			for (u32 k = 0; k < cnt && k < L.started_max && !dropped; k++)
			{
				u32 id = 0;
				if (!rd(static_cast<u64>(L.started_list) + 4u * k, &id))
					return false;
				dropped = (id == c.id);
			}
		}
		r.will_start = (on != 0) && !dropped && r.ssa_bytes != 0;
		u32 fv = 0, fc = 0, nc = 0, nv = 0;
		if (!rd(L.fixed_voice, &fv) || !rd(L.fixed_core, &fc) || !rd(L.next_core, &nc) || !rd(L.next_voice, &nv))
			return false;
		r.core = static_cast<s32>(static_cast<s32>(fv) >= 0 ? fc : nc);
		r.voice = static_cast<s32>(static_cast<s32>(fv) >= 0 ? fv : nv);

		u32 n = 0, base = 0, cur = 0;
		if (!rd(L.numplayers, &n) || n < 1 || n > TS_MAX_PLAYERS || !rd(L.players, &base) || !rd(L.currentplayer, &cur))
			return false;
		r.n = static_cast<int>(n);
		for (int i = 0; i < r.n; i++)
		{
			const int src = i;
			const u64 player = static_cast<u64>(base) + static_cast<u64>(src) * L.player_stride;
			if (!rdvec(player + L.eye_off, &r.players[i].eye))
				return false;
			rdmat(static_cast<u32>(player), &r.players[i]);
			if (player == cur)
				r.current_index = i;
		}
		if (cur != 0 && ok(cur, 4))
		{
			if (!rdvec(static_cast<u64>(cur) + L.eye_off, &r.current.eye))
				return false;
			rdmat(cur, &r.current);
		}

		r.positional = (c.pos != 0);
		if (r.positional && !rdvec(c.pos, &r.emitter))
			return false;
		*out = r;
		return true;
	}

	struct TsPending
	{
		u64 seq = 0;
		u32 vsync = 0;
		u32 id = 0;
		u32 ssa_words = 0;
		s32 core = -1, voice = -1;
		TsVol game;
		int n = 0;
		TsVol mono[TS_MAX_PLAYERS];
		TsVol panned[TS_MAX_PLAYERS];
	};

	class TsPendingStore
	{
	public:
		static constexpr int SLOTS = 32;

		void Push(const TsPending& p)
		{
			int slot = -1;
			for (int i = 0; i < SLOTS && slot < 0; i++)
				if (m_q[i].seq != 0 && m_q[i].core == p.core && m_q[i].voice == p.voice)
				{
					slot = i;
					m_replaced++;
				}
			for (int i = 0; i < SLOTS && slot < 0; i++)
				if (m_q[i].seq == 0)
					slot = i;
			if (slot < 0)
			{
				slot = Oldest();
				m_overflow++;
			}
			m_q[slot] = p;
			m_q[slot].seq = ++m_seq;
		}

		bool Take(s32 core, s32 voice, u32 ssa_words, u32 vsync, u32 window, TsPending* out)
		{
			int best = -1;
			for (int i = 0; i < SLOTS; i++)
			{
				if (m_q[i].seq == 0)
					continue;
				if (vsync - m_q[i].vsync > window)
				{
					m_q[i] = TsPending{};
					m_expired++;
					continue;
				}
				if (m_q[i].core == core && m_q[i].voice == voice && m_q[i].ssa_words == ssa_words &&
					(best < 0 || m_q[i].seq < m_q[best].seq))
					best = i;
			}
			if (best < 0)
				return false;
			*out = m_q[best];
			m_q[best] = TsPending{};
			return true;
		}

		void Clear()
		{
			for (TsPending& p : m_q)
				p = TsPending{};
		}
		u64 Expired() const { return m_expired; }
		u64 Overflow() const { return m_overflow; }
		u64 Replaced() const { return m_replaced; }

	private:
		int Oldest() const
		{
			int o = 0;
			for (int i = 1; i < SLOTS; i++)
				if (m_q[i].seq < m_q[o].seq)
					o = i;
			return o;
		}
		TsPending m_q[SLOTS];
		u64 m_seq = 0;
		u64 m_expired = 0;
		u64 m_overflow = 0;
		u64 m_replaced = 0;
	};

	inline TsPending TsEvaluate(const TsInputs& in, u32 id, u32 vsync)
	{
		TsPending r;
		r.vsync = vsync;
		r.id = id;
		r.ssa_words = in.ssa_bytes >> 1;
		r.core = in.core;
		r.voice = in.voice;
		r.n = in.n;
		r.game = TsGameVolume(in.positional ? &in.emitter : nullptr, in.players, in.n,
			in.current_index >= 0 || in.current.has_matrix ? &in.current : nullptr, in.p);
		if (in.positional)
		{
			for (int i = 0; i < in.n; i++)
			{
				r.mono[i] = TsSoundVolume(in.emitter, in.players[i], in.p, false);
				r.panned[i] = TsSoundVolume(in.emitter, in.players[i], in.p, true);
			}
		}
		return r;
	}
}
