// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "VR/SeatAudioTs.h"

#include "common/Pcsx2Types.h"

#include <algorithm>
#include <vector>

namespace VR::SeatAudio
{
	static constexpr int BUS_MAX_SEATS = 4;
	static constexpr int BUS_CORES = 2;
	static constexpr int BUS_VOICES = 24;
	static constexpr s32 GAIN_UNITY = 0x8000;

	struct BusLR
	{
		s32 l = 0;
		s32 r = 0;
	};

	struct BusCoreRegs
	{
		BusLR input;
		s32 inp_l = 0, inp_r = 0;
		s32 snd_l = 0, snd_r = 0;
		s32 ext_l = 0, ext_r = 0;
		BusLR fx;
		BusLR master;
		BusLR extvol;
		BusLR rv;
	};

	struct BusTickRegs
	{
		BusCoreRegs core[BUS_CORES];
		bool core0_silenced = false;
		bool cdda = false;
		BusLR main_out;
	};

	inline s32 BusVol(s32 data, s32 vol) { return (vol * data) >> 15; }
	inline s32 BusClamp(s32 x) { return std::clamp(x, -0x8000, 0x7fff); }

	inline bool VoiceFeedsSeats(s32 l, s32 r)
	{
		return (l | r) != 0;
	}

	inline BusLR BusCoreTail(const BusCoreRegs& c, const BusLR& dry, const BusLR& ext)
	{
		BusLR o;
		o.l = (c.input.l & c.inp_l) + (BusClamp(dry.l) & c.snd_l) + (ext.l & c.ext_l) + BusVol(c.rv.l, c.fx.l);
		o.r = (c.input.r & c.inp_r) + (BusClamp(dry.r) & c.snd_r) + (ext.r & c.ext_r) + BusVol(c.rv.r, c.fx.r);
		return o;
	}

	inline BusLR BusMixTail(const BusTickRegs& t, const BusLR& dry0, const BusLR& dry1)
	{
		BusLR ext = BusCoreTail(t.core[0], dry0, BusLR{});
		if (t.core0_silenced)
			ext = BusLR{};
		else
			ext = {BusVol(BusClamp(ext.l), t.core[0].master.l), BusVol(BusClamp(ext.r), t.core[0].master.r)};
		ext = {BusVol(ext.l, t.core[1].extvol.l), BusVol(ext.r, t.core[1].extvol.r)};
		const BusLR out = BusCoreTail(t.core[1], dry1, ext);
		if (t.cdda)
			return t.main_out;
		return {BusVol(BusClamp(out.l), t.core[1].master.l), BusVol(BusClamp(out.r), t.core[1].master.r)};
	}

	inline s32 BusGainFromVolumes(s32 player_vol, s32 register_vol)
	{
		if (register_vol <= 0 || register_vol > 0x3FFF || player_vol < 0)
			return GAIN_UNITY;
		if (player_vol >= register_vol)
			return GAIN_UNITY;
		return (player_vol << 15) / register_vol;
	}

	inline float BusSyncSpreadMs(const u32* buffered, int n, u32 sample_rate)
	{
		if (n <= 1 || sample_rate == 0)
			return 0.0f;
		u32 lo = buffered[0], hi = buffered[0];
		for (int i = 1; i < n; i++)
		{
			lo = std::min(lo, buffered[i]);
			hi = std::max(hi, buffered[i]);
		}
		return static_cast<float>(hi - lo) * 1000.0f / static_cast<float>(sample_rate);
	}

	struct BusPlantDelay
	{
		int seat = -1;
		u32 frames = 0;
		bool buffer = false;
	};
	inline BusPlantDelay BusParsePlantDelay(const char* s, u32 sample_rate)
	{
		BusPlantDelay p;
		u32 ms = 0, seat = 0;
		const char* c = s;
		if (!c || *c < '0' || *c > '9')
			return p;
		for (; *c >= '0' && *c <= '9' && ms <= 1000; c++)
			ms = ms * 10 + static_cast<u32>(*c - '0');
		if (*c++ != ':' || *c < '1' || *c > '9')
			return p;
		for (; *c >= '0' && *c <= '9' && seat <= BUS_MAX_SEATS; c++)
			seat = seat * 10 + static_cast<u32>(*c - '0');
		const bool buf = c[0] == ':' && c[1] == 'b' && c[2] == 'u' && c[3] == 'f' && c[4] == '\0';
		if ((*c != '\0' && !buf) || ms < 1 || ms > 1000 || seat < 1 || seat > BUS_MAX_SEATS || sample_rate == 0)
			return p;
		p.seat = static_cast<int>(seat) - 1;
		p.frames = static_cast<u32>((static_cast<u64>(ms) * sample_rate) / 1000u);
		p.buffer = buf;
		return p;
	}

	class BusDelay
	{
	public:
		void Configure(u32 frames)
		{
			m_ring.assign(frames, BusLR{});
			m_pos = 0;
		}
		u32 Frames() const { return static_cast<u32>(m_ring.size()); }
		BusLR Push(const BusLR& in)
		{
			if (m_ring.empty())
				return in;
			const BusLR out = m_ring[m_pos];
			m_ring[m_pos] = in;
			m_pos = (m_pos + 1 == m_ring.size()) ? 0 : m_pos + 1;
			return out;
		}

	private:
		std::vector<BusLR> m_ring;
		size_t m_pos = 0;
	};

	class SeatBusEngine
	{
	public:
		void Configure(int seats)
		{
			m_seats = std::clamp(seats, 0, BUS_MAX_SEATS);
			ResetAll();
		}
		int Seats() const { return m_seats; }

		void SetLive(bool split_live, bool profile_allows)
		{
			m_live = split_live;
			m_profile = profile_allows;
		}

		bool VoiceHookLive() const
		{
			return m_seats > 0 && m_live && m_profile;
		}

		void SetIdentity(bool on) { m_identity = on; }
		bool Identity() const { return m_identity; }

		void ResetAll()
		{
			for (auto& seat : m_gain)
				for (auto& core : seat)
					for (auto& v : core)
						v = BusLR{GAIN_UNITY, GAIN_UNITY};
			for (auto& seat : m_dry)
				for (auto& core : seat)
					core = BusLR{};
			for (auto& core : m_tagged)
				for (bool& t : core)
					t = false;
			for (BusLR& sh : m_shared)
				sh = BusLR{};
		}

		void ResetVoice(int core, int voice)
		{
			if (!InRange(core, voice))
				return;
			for (int s = 0; s < BUS_MAX_SEATS; s++)
				m_gain[s][core][voice] = BusLR{GAIN_UNITY, GAIN_UNITY};
			UpdateTagged(core, voice);
		}

		void SetVoiceGain(int seat, int core, int voice, s32 gl, s32 gr)
		{
			if (seat < 0 || seat >= BUS_MAX_SEATS || !InRange(core, voice) || m_identity)
				return;
			m_gain[seat][core][voice] = BusLR{std::clamp(gl, 0, GAIN_UNITY), std::clamp(gr, 0, GAIN_UNITY)};
			UpdateTagged(core, voice);
		}
		BusLR Gain(int seat, int core, int voice) const { return m_gain[seat][core][voice]; }

		void Voice(int core, int voice, s32 vl, s32 vr, s32 dry_l, s32 dry_r)
		{
			if (!m_tagged[core][voice])
			{
				m_shared[core].l += BusVol(vl, GAIN_UNITY) & dry_l;
				m_shared[core].r += BusVol(vr, GAIN_UNITY) & dry_r;
			}
			else
			{
				for (int s = 0; s < m_seats; s++)
				{
					const BusLR g = m_gain[s][core][voice];
					m_dry[s][core].l += BusVol(vl, g.l) & dry_l;
					m_dry[s][core].r += BusVol(vr, g.r) & dry_r;
				}
			}
			m_voice_ops += static_cast<u64>(m_seats);
		}

		void EndTick(const BusTickRegs& t, BusLR* out)
		{
			const bool fed = VoiceHookLive();
			for (int s = 0; s < m_seats; s++)
			{
				const BusLR d0{m_dry[s][0].l + m_shared[0].l, m_dry[s][0].r + m_shared[0].r};
				const BusLR d1{m_dry[s][1].l + m_shared[1].l, m_dry[s][1].r + m_shared[1].r};
				out[s] = fed ? BusMixTail(t, d0, d1) : t.main_out;
				m_dry[s][0] = BusLR{};
				m_dry[s][1] = BusLR{};
				if (out[s].l == t.main_out.l && out[s].r == t.main_out.r)
					m_equal_main[s]++;
			}
			m_shared[0] = m_shared[1] = BusLR{};
			m_ticks++;
			if (fed)
				m_fed_ticks++;
		}

		u64 VoiceOps() const { return m_voice_ops; }
		u64 Ticks() const { return m_ticks; }
		u64 FedTicks() const { return m_fed_ticks; }
		u64 EqualMain(int seat) const { return m_equal_main[seat]; }
		void ClearCounters()
		{
			m_voice_ops = m_ticks = m_fed_ticks = 0;
			for (u64& e : m_equal_main)
				e = 0;
		}

	private:
		static bool InRange(int core, int voice) { return core >= 0 && core < BUS_CORES && voice >= 0 && voice < BUS_VOICES; }

		void UpdateTagged(int core, int voice)
		{
			bool t = false;
			for (int s = 0; s < BUS_MAX_SEATS; s++)
			{
				const BusLR g = m_gain[s][core][voice];
				t = t || g.l != GAIN_UNITY || g.r != GAIN_UNITY;
			}
			m_tagged[core][voice] = t;
		}

		int m_seats = 0;
		bool m_live = false;
		bool m_profile = true;
		bool m_identity = false;
		BusLR m_gain[BUS_MAX_SEATS][BUS_CORES][BUS_VOICES];
		BusLR m_dry[BUS_MAX_SEATS][BUS_CORES];
		bool m_tagged[BUS_CORES][BUS_VOICES] = {};
		BusLR m_shared[BUS_CORES];
		u64 m_voice_ops = 0;
		u64 m_ticks = 0;
		u64 m_fed_ticks = 0;
		u64 m_equal_main[BUS_MAX_SEATS] = {};
	};

	inline void BusTagFromTs(SeatBusEngine& e, int core, int voice, const TsPending& p, s32 voll, s32 volr)
	{
		if (!p.mono[0].written)
			return;
		for (int s = 0; s < e.Seats() && s < p.n && s < TS_MAX_PLAYERS; s++)
		{
			if (!p.mono[s].written)
				continue;
			const int src = s;
			e.SetVoiceGain(s, core, voice, BusGainFromVolumes(p.mono[src].voll, voll), BusGainFromVolumes(p.mono[src].volr, volr));
		}
	}
}
