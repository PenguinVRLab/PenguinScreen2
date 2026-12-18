// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/SeatAudioBus.h"
#include "VR/sk_audio.h"

#include "common/Pcsx2Types.h"

namespace VR::SeatAudio
{
	static constexpr int TAG_CHAIN_MAX = 4;

	struct TagChainWord
	{
		bool use_ra = false;
		u32 sp_offset = 0;
		u32 equals = 0;
	};

	struct TagLayout
	{
		u32 player_ptr = 0;
		u32 player_off = 0;
		u32 numplayers = 0;
		u32 sounds = 0;
		u32 sound_stride = 36;
		u32 ssa_off = 24;
		int n_chain = 0;
		TagChainWord chain[TAG_CHAIN_MAX];
	};

	struct TagRegs
	{
		u32 a0 = 0;
		u32 a1 = 0;
		u32 ra = 0;
		u32 sp = 0;
	};

	enum class TagVerdict : u8
	{
		Tagged = 0,
		Positioned,
		OtherCaller,
		NoPlayer,
		Unreadable,
	};

	struct TagCall
	{
		s32 player = -1;
		u32 key_words = 0;
	};

	template <typename Read32>
	inline TagVerdict TagReadCall(Read32 read32, const TagLayout& L, const TagRegs& r, u32 ram_end, TagCall* out)
	{
		const auto ok = [ram_end](u64 a) { return a >= 0x00010000u && (a % 4) == 0 && a + 4 <= ram_end; };
		if (r.a1 != 0)
			return TagVerdict::Positioned;
		for (int i = 0; i < L.n_chain && i < TAG_CHAIN_MAX; i++)
		{
			const TagChainWord& w = L.chain[i];
			u32 v = 0;
			if (w.use_ra)
				v = r.ra;
			else
			{
				const u64 a = static_cast<u64>(r.sp) + w.sp_offset;
				if (!ok(a))
					return TagVerdict::Unreadable;
				v = read32(static_cast<u32>(a));
			}
			if (v != w.equals)
				return TagVerdict::OtherCaller;
		}
		if (!ok(L.player_ptr) || !ok(L.numplayers))
			return TagVerdict::Unreadable;
		const u32 p = read32(L.player_ptr);
		const u64 num_at = static_cast<u64>(p) + L.player_off;
		if (!ok(num_at))
			return TagVerdict::Unreadable;
		const u32 num = read32(static_cast<u32>(num_at));
		const u32 n = read32(L.numplayers);
		if (n > SK_AUDIO_MAX_PLAYERS || num >= n)
			return TagVerdict::NoPlayer;
		if (r.a0 > 0xFFFFu)
			return TagVerdict::Unreadable;
		const u64 entry = static_cast<u64>(L.sounds) + static_cast<u64>(r.a0) * L.sound_stride + L.ssa_off;
		if (!ok(entry))
			return TagVerdict::Unreadable;
		const u32 ssa_bytes = read32(static_cast<u32>(entry));
		if (ssa_bytes == 0)
			return TagVerdict::Unreadable;
		out->player = static_cast<s32>(num);
		out->key_words = ssa_bytes >> 1;
		return TagVerdict::Tagged;
	}

	struct AudioHookPlan
	{
		bool volume = false;
		u32 volume_pc = 0;
		bool volume_as_tag = false;
		bool tag = false;
		u32 tag_pc = 0;
		bool tag_own_hook = false;
		bool expect_conflict = false;
	};

	inline AudioHookPlan PlanAudioHooks(bool want_volume, u32 volume_pc, u32 volume_expect, bool want_tag, u32 tag_pc,
		u32 tag_expect)
	{
		AudioHookPlan p;
		p.volume = want_volume;
		p.volume_pc = want_volume ? volume_pc : 0;
		if (!want_tag)
			return p;
		const bool same = want_volume && tag_pc == volume_pc;
		if (same && tag_expect != volume_expect)
		{
			p.expect_conflict = true;
			return p;
		}
		p.tag = true;
		p.tag_pc = tag_pc;
		p.volume_as_tag = same;
		p.tag_own_hook = !same;
		return p;
	}

	inline int TagSlot(int core, int voice) { return core * BUS_VOICES + voice; }

	inline void BusTagOwned(SeatBusEngine& e, int core, int voice, int owner, const sk_audio_state& st)
	{
		if (owner < 0)
			return;
		for (int s = 0; s < e.Seats(); s++)
		{
			const s32 g = sk_audio_seat_gain_q15(&st, owner, s, e.Seats());
			e.SetVoiceGain(s, core, voice, g, g);
		}
	}

	inline int TagKeyOn(sk_audio_state* st, SeatBusEngine& e, int core, int voice, u32 ssa_words, u32 now, bool positioned)
	{
		if (!st)
			return SK_AUDIO_SHARED_OWNER;
		const int owner = sk_audio_keyon(st, TagSlot(core, voice), ssa_words, now);
		if (owner < 0 || positioned)
			return owner;
		BusTagOwned(e, core, voice, owner, *st);
		return owner;
	}
}
