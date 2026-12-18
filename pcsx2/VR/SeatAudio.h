// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/SeatAudioBus.h"

#include "common/Pcsx2Types.h"

class AudioStream;

namespace VR::SeatAudio
{
	struct TsPending;

	void OnVsync();

	void OnSoundStartHit();

	void OnAudioTagHit();

	void OnKeyOn(int core, int voice, u32 ssa_words, u16 voll, u16 volr);

	bool VoiceVolumes(int core, int voice, TsPending* out);

	struct Counters
	{
		u64 calls = 0;
		u64 starting = 0;
		u64 unreadable = 0;
		u64 keyons_matched = 0;
		u64 keyons_unmatched = 0;
		u64 model_equal = 0;
		u64 model_unequal = 0;
	};
	Counters GetCounters();

	extern bool g_bus_voice_live;
	extern bool g_bus_on;

	void BusVoice(u32 core, u32 voice, s32 l, s32 r, s32 dry_l, s32 dry_r);
	void BusReverb(u32 core, s32 l, s32 r);
	void BusEndTick(BusTickRegs& t);

	void OpenSeatStreams(u32 sample_rate, const AudioStream* main);
	void FollowMainStream(const AudioStream* main, bool emptied);
	void CloseSeatStreams();
}
