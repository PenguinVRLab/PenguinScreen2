// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/SeatAudio.h"
#include "VR/SeatAudioTag.h"
#include "VR/SeatAudioTs.h"

#include "Counters.h"
#include "Memory.h"
#include "R5900.h"
#include "VMManager.h"
#include "VR/ExecHook.h"
#include "VR/SplitState.h"
#include "VR/VRProfileDB.h"

#include "Config.h"
#include "Host.h"
#include "Host/AudioStream.h"

#include "common/Console.h"
#include "common/Error.h"
#include "common/WAVWriter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace VR::SeatAudio
{
	namespace
	{
		bool s_armed = false;
		u32 s_armed_pc = 0;
		u32 s_retry_at = 0;
		TsLayout s_layout;
		u32 s_window = 4;
		TsPendingStore s_store;
		Counters s_count;
		static constexpr int CORES = 2, VOICES = 24;
		TsPending s_voice[CORES][VOICES];

		bool s_tag_armed = false;
		u32 s_tag_pc = 0;
		bool s_tag_shares_pc = false;
		TagLayout s_tag_layout;
		sk_audio_state s_tags;
		u64 s_tag_verdicts[5] = {};
		u64 s_tag_not_started = 0;
		bool s_tag_expect_warned = false;
		bool s_last_ok = false;
		TsInputs s_last;


		u16 Lo16(s32 v) { return static_cast<u16>(static_cast<u32>(v) & 0xFFFFu); }

		SeatBusEngine s_bus;
		BusLR s_rv[BUS_CORES];
		struct SeatOut
		{
			std::unique_ptr<AudioStream> stream;
			std::string sink;
			std::array<float, AudioStream::CHUNK_SIZE * 2> chunk{};
			u32 pos = 0;
			float dc_in[2] = {}, dc_out[2] = {};
		};
		std::vector<SeatOut> s_seats;

		void UpdateBusFlags()
		{
			g_bus_on = !s_seats.empty();
			g_bus_voice_live = g_bus_on && s_bus.VoiceHookLive();
		}


		void SeatWrite(SeatOut& so, const BusLR& v)
		{
			float conv[2] = {static_cast<float>(BusClamp(v.l)) / INT16_MAX, static_cast<float>(BusClamp(v.r)) / INT16_MAX};
			for (int i = 0; i < 2; i++)
			{
				const float o = conv[i] - so.dc_in[i] + 0.995f * so.dc_out[i];
				so.dc_in[i] = conv[i];
				so.dc_out[i] = o;
				conv[i] = o;
			}
			so.chunk[so.pos++] = conv[0];
			so.chunk[so.pos++] = conv[1];
			if (so.pos == so.chunk.size())
			{
				so.pos = 0;
				if (so.stream)
					so.stream->WriteChunk(so.chunk.data());
			}
		}

		void BusKeyOn(int core, int voice)
		{
			s_bus.ResetVoice(core, voice);
		}

		void BusTag(int core, int voice, const TsPending& p, u16 voll, u16 volr)
		{
			if (s_bus.Seats() == 0)
				return;
			BusTagFromTs(s_bus, core, voice, p, voll, volr);
		}

		void BusVsync(bool profile_allows, bool split_live)
		{
			s_bus.SetLive(split_live, profile_allows);
			UpdateBusFlags();
			if (!g_bus_voice_live)
				s_rv[0] = s_rv[1] = BusLR{};
		}
	}

	bool g_bus_voice_live = false;
	bool g_bus_on = false;

	void BusVoice(u32 core, u32 voice, s32 l, s32 r, s32 dry_l, s32 dry_r)
	{
		s_bus.Voice(static_cast<int>(core), static_cast<int>(voice), l, r, dry_l, dry_r);
	}

	void BusReverb(u32 core, s32 l, s32 r)
	{
		if (core < BUS_CORES)
			s_rv[core] = BusLR{l, r};
	}

	void BusEndTick(BusTickRegs& t)
	{
		t.core[0].rv = s_rv[0];
		t.core[1].rv = s_rv[1];
		BusLR out[BUS_MAX_SEATS];
		s_bus.EndTick(t, out);
		for (size_t s = 0; s < s_seats.size(); s++)
			SeatWrite(s_seats[s], out[s]);
	}

	void OpenSeatStreams(u32 sample_rate, const AudioStream* main)
	{
		CloseSeatStreams();
		std::string names = Host::GetBaseStringSettingValue("VR", "SeatAudioSinks", "");
		if (names.empty())
			return;
		std::vector<std::string> list;
		for (size_t a = 0; a <= names.size() && static_cast<int>(list.size()) < BUS_MAX_SEATS;)
		{
			const size_t b = std::min(names.find(':', a), names.size());
			if (b > a)
				list.emplace_back(names.substr(a, b - a));
			a = b + 1;
		}
		const auto devices = AudioStream::GetOutputDevices(EmuConfig.SPU2.Backend, EmuConfig.SPU2.DriverName.c_str());
		const u32 buffer_ms = EmuConfig.SPU2.StreamParameters.buffer_ms;
		for (const std::string& sink : list)
		{
			SeatOut so;
			so.sink = sink;
			const bool listed = std::any_of(devices.begin(), devices.end(), [&sink](const auto& d) { return d.name == sink; });
			if (sink != "null" && listed)
			{
				Error error;
				so.stream = AudioStream::CreateStream(EmuConfig.SPU2.Backend, sample_rate, EmuConfig.SPU2.StreamParameters,
					EmuConfig.SPU2.DriverName.c_str(), sink.c_str(), EmuConfig.SPU2.IsTimeStretchEnabled(), &error);
				if (!so.stream)
					Console.WarningFmt("(VR) AudioXR: seat {} output '{}' could not be opened ({}); that seat gets a null "
									   "stream", s_seats.size() + 1, sink, error.GetDescription());
			}
			else if (sink != "null")
				Console.WarningFmt("(VR) AudioXR: seat {} output '{}' is not a device of this audio backend; that seat gets "
								   "a null stream (never the default device)", s_seats.size() + 1, sink);
			if (!so.stream)
				so.stream = AudioStream::CreateNullStream(sample_rate, buffer_ms);
			s_seats.push_back(std::move(so));
		}
		s_bus.Configure(static_cast<int>(s_seats.size()));
		s_bus.ClearCounters();
		const bool per_player = Host::GetBoolSettingValue("VR", "PerPlayerSound", false);
		s_bus.SetIdentity(!per_player);
		FollowMainStream(main, true);
		UpdateBusFlags();
		std::string desc;
		for (size_t s = 0; s < s_seats.size(); s++)
			desc += fmt::format("{}seat {} -> {}", s ? ", " : "", s + 1, s_seats[s].sink);
		Console.WriteLnFmt("(VR) AudioXR: {} seat output(s): {}; a seat gets its own mix only while split is live in a game "
						   "whose profile has audioxr.seatBuses", s_seats.size(), desc);
		if (!s_seats.empty())
			Console.WriteLnFmt("(VR) AudioXR: per-player sound {} ([VR] PerPlayerSound)",
				s_bus.Identity() ? "off: every seat hears the main mix" : "on: each seat hears its own mix");
	}

	void FollowMainStream(const AudioStream* main, bool emptied)
	{
		if (!main)
			return;
		for (SeatOut& so : s_seats)
		{
			if (!so.stream)
				continue;
			so.stream->SetOutputVolume(main->GetOutputVolume());
			so.stream->SetNominalRate(main->GetNominalTempo());
			if (so.stream->IsStretchEnabled() != main->IsStretchEnabled())
				so.stream->SetStretchEnabled(main->IsStretchEnabled());
			if (so.stream->IsPaused() != main->IsPaused())
				so.stream->SetPaused(main->IsPaused());
			if (emptied)
			{
				so.stream->EmptyBuffer();
				so.pos = 0;
			}
		}
	}

	void CloseSeatStreams()
	{
		s_seats.clear();
		s_bus.Configure(0);
		UpdateBusFlags();
	}

	void OnVsync()
	{
		ProfileDB::EnsureLoaded();
		const std::string serial = VMManager::GetDiscSerial();
		const ProfileDB::Profile* profile = serial.empty() ? nullptr : ProfileDB::Lookup(serial, VMManager::GetDiscCRC());
		const ProfileDB::AudioXRCalcVol* cv =
			(profile && profile->audioxr_calcvol.has_value() && profile->audioxr_calcvol->enabled) ?
				&profile->audioxr_calcvol.value() :
				nullptr;
		bool live = SplitState::Active();
		const bool want = (cv != nullptr) && live;
		BusVsync(profile != nullptr && profile->audioxr_seatbuses, SplitState::Active());

		const ProfileDB::AudioXRTag* tg =
			(profile && profile->audioxr_tag.has_value() && profile->audioxr_tag->enabled) ? &profile->audioxr_tag.value() :
																							   nullptr;
		const AudioHookPlan plan = PlanAudioHooks(want, want ? cv->hook : 0, want ? cv->expect : 0,
			(tg != nullptr) && SplitState::Active(), tg ? tg->hook : 0, tg ? tg->expect : 0);
		if (plan.expect_conflict && !s_tag_expect_warned)
		{
			Console.WarningFmt("(VR) AudioXR: the tag block and calcVol both hook {:#010x} but expect different "
							   "instructions ({:#010x}, {:#010x}); own-sound tags are off", tg->hook, tg->expect, cv->expect);
			s_tag_expect_warned = true;
		}
		const bool want_tag = plan.tag;
		const u32 want_pc = want ? cv->hook : 0, want_tag_pc = want_tag ? tg->hook : 0;
		if ((s_armed || s_tag_armed) &&
			(want_pc != (s_armed ? s_armed_pc : 0u) || want_tag_pc != (s_tag_armed ? s_tag_pc : 0u)))
		{
			ExecHookClearAll(ExecOwner::Audio);
			if (s_armed && !want)
			{
				s_store.Clear();
				Console.WriteLnFmt("(VR) AudioXR: per-player volume hook disarmed: {} calls, {} KeyOns matched ({} equal to the "
								   "game, {} not), {} unmatched", s_count.calls, s_count.keyons_matched, s_count.model_equal,
					s_count.model_unequal, s_count.keyons_unmatched);
			}
			if (s_tag_armed && !want_tag)
			{
				Console.WriteLnFmt("(VR) AudioXR: own-sound tag hook disarmed: {} calls tagged, {} KeyOns took a tag, {} tags "
								   "expired; calls not tagged: {} placed, {} other callers, {} no player, {} unreadable",
					s_tags.count.tagged, s_tags.count.matched, s_tags.count.expired,
					s_tag_verdicts[static_cast<int>(TagVerdict::Positioned)],
					s_tag_verdicts[static_cast<int>(TagVerdict::OtherCaller)],
					s_tag_verdicts[static_cast<int>(TagVerdict::NoPlayer)],
					s_tag_verdicts[static_cast<int>(TagVerdict::Unreadable)]);
				sk_audio_clear(&s_tags);
			}
			s_armed = false;
			s_tag_armed = false;
		}
		if ((want && !s_armed) || (want_tag && !s_tag_armed))
		{
			if (g_FrameCount < s_retry_at)
				return;
			const bool shared_pc = plan.volume_as_tag;
			if (want && !s_armed)
			{
				ExecHookSpec spec;
				spec.pc = cv->hook;
				spec.expect_op = cv->expect;
				spec.action = shared_pc ? ExecAction::AudioTag : ExecAction::SoundVolume;
				spec.owner = ExecOwner::Audio;
				if (ExecHookArm(spec) < 0)
				{
					s_retry_at = g_FrameCount + 300;
					return;
				}
				s_armed = true;
				s_armed_pc = cv->hook;
				s_layout = cv->layout;
				s_window = cv->window;
				s_store.Clear();
				for (auto& core : s_voice)
					for (TsPending& v : core)
						v = TsPending{};
				Console.WriteLnFmt("(VR) AudioXR: per-player volume hook armed at {:#010x} (the game's sound call; nothing "
								   "heard changes)", cv->hook);
			}
			if (want_tag && !s_tag_armed)
			{
				if (plan.tag_own_hook)
				{
					ExecHookSpec spec;
					spec.pc = tg->hook;
					spec.expect_op = tg->expect;
					spec.action = ExecAction::AudioTag;
					spec.owner = ExecOwner::Audio;
					if (ExecHookArm(spec) < 0)
					{
						s_retry_at = g_FrameCount + 300;
						return;
					}
				}
				s_tag_armed = true;
				s_tag_pc = tg->hook;
				s_tag_shares_pc = shared_pc;
				s_tag_layout = tg->layout;
				sk_audio_init(&s_tags, tg->window, static_cast<int32_t>((tg->other_percent * SK_AUDIO_UNITY) / 100u));
				for (const u32 a : tg->shared)
					sk_audio_add_shared(&s_tags, a >> 1);
				for (u64& v : s_tag_verdicts)
					v = 0;
				s_tag_not_started = 0;
				Console.WriteLnFmt("(VR) AudioXR: own-sound tag hook armed at {:#010x} (a player's own flat sounds go to "
								   "that player's seat; placed sounds keep their per-player volume){}", tg->hook,
					shared_pc ? ", sharing the per-player volume hook" : "");
			}
		}
	}

	void OnSoundStartHit()
	{
		s_last_ok = false;
		if (!s_armed)
			return;
		TsCall c;
		c.id = cpuRegs.GPR.n.a0.UL[0];
		c.pos = cpuRegs.GPR.n.a1.UL[0];
		c.min_vol = static_cast<s32>(cpuRegs.GPR.n.a2.UL[0]);
		c.range = fpuRegs.fpr[12].f;
		s_count.calls++;

		TsInputs in;
		if (!TsReadCall([](u32 a) { return memRead32(a); }, s_layout, c, Ps2MemSize::ExposedRam, &in))
		{
			if (s_count.unreadable++ == 0)
				Console.WarningFmt("(VR) AudioXR: a sound call's inputs could not be read (id {}, position {:#010x}); such "
								   "calls are left alone", c.id, c.pos);
			return;
		}
		s_last = in;
		s_last_ok = true;
		const TsPending p = TsEvaluate(in, c.id, g_FrameCount);
		if (in.will_start)
		{
			s_count.starting++;
			s_store.Push(p);
		}
	}

	void OnAudioTagHit()
	{
		if (s_tag_shares_pc)
			OnSoundStartHit();
		if (!s_tag_armed)
			return;
		TagRegs r;
		r.a0 = cpuRegs.GPR.n.a0.UL[0];
		r.a1 = cpuRegs.GPR.n.a1.UL[0];
		r.ra = cpuRegs.GPR.n.ra.UL[0];
		r.sp = cpuRegs.GPR.n.sp.UL[0];
		TagCall tc;
		const TagVerdict v = TagReadCall([](u32 a) { return memRead32(a); }, s_tag_layout, r, Ps2MemSize::ExposedRam, &tc);
		s_tag_verdicts[static_cast<int>(v)]++;
		int slot = SK_AUDIO_ANY_VOICE;
		bool queued = false;
		if (v == TagVerdict::Tagged)
		{
			const bool known = s_tag_shares_pc && s_last_ok;
			if (known && (!s_last.will_start || s_last.core < 0 || s_last.core >= CORES || s_last.voice < 0 ||
							 s_last.voice >= VOICES))
				s_tag_not_started++;
			else if (s_tag_shares_pc && !s_last_ok)
				s_tag_verdicts[static_cast<int>(TagVerdict::Unreadable)]++;
			else
			{
				if (known)
					slot = TagSlot(s_last.core, s_last.voice);
				queued = sk_audio_tag(&s_tags, tc.player, tc.key_words, slot, g_FrameCount) != 0;
			}
		}
		(void)queued;
	}

	static void KeyOnTag(int core, int voice, u32 ssa_words, bool placed)
	{
		if (!s_tag_armed || core < 0 || core >= CORES || voice < 0 || voice >= VOICES)
			return;
		const int owner = TagKeyOn(&s_tags, s_bus, core, voice, ssa_words, g_FrameCount, placed);
		(void)owner;
	}

	static bool KeyOnTs(int core, int voice, u32 ssa_words, u16 voll, u16 volr)
	{
		if (!s_armed || core < 0 || core >= CORES || voice < 0 || voice >= VOICES)
			return false;
		s_voice[core][voice] = TsPending{};
		TsPending p;
		if (!s_store.Take(core, voice, ssa_words, g_FrameCount, s_window, &p))
		{
			s_count.keyons_unmatched++;
			return false;
		}
		s_count.keyons_matched++;
		s_voice[core][voice] = p;
		BusTag(core, voice, p, voll, volr);
		const bool eq = p.game.written && Lo16(p.game.voll) == voll && Lo16(p.game.volr) == volr;
		eq ? s_count.model_equal++ : s_count.model_unequal++;
		return p.mono[0].written;
	}

	void OnKeyOn(int core, int voice, u32 ssa_words, u16 voll, u16 volr)
	{
		BusKeyOn(core, voice);
		const bool placed = KeyOnTs(core, voice, ssa_words, voll, volr);
		KeyOnTag(core, voice, ssa_words, placed);
	}

	bool VoiceVolumes(int core, int voice, TsPending* out)
	{
		if (core < 0 || core >= CORES || voice < 0 || voice >= VOICES || s_voice[core][voice].seq == 0)
			return false;
		*out = s_voice[core][voice];
		return true;
	}

	Counters GetCounters() { return s_count; }
}
