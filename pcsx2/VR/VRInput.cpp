// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/VRInput.h"
#include "VR/GloveHaptics.h"
#include "VR/HandTracking.h"
#include "VR/PadXRActions.h"
#include "VR/PadXRBindings.h"
#include "VR/PadXR.h"
#include "VR/PadXRHeadsetPad.h"
#include "VR/XRSession.h"
#include "seatkit/sk_input.h"

#include "common/Console.h"
#include "Host.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace VR
{
	namespace
	{
		constexpr const char* HAND_PATH[2] = {"/user/hand/left", "/user/hand/right"};

		namespace PA = PadXRActions;

		std::mutex s_snapshot_mutex;
		VRInputSnapshot s_snapshot;
		std::chrono::steady_clock::time_point s_snapshot_time{};
		PA::ActionState s_padxr_state;

		std::chrono::steady_clock::time_point SnapshotNow()
		{
			return std::chrono::steady_clock::now();
		}

		void PublishSnapshot(VRInputSnapshot snapshot, PA::ActionState padxr = PA::ActionState{})
		{
			std::lock_guard lock{s_snapshot_mutex};
			snapshot.generation = s_snapshot.generation + 1;
			snapshot.stale = false;
			s_snapshot = snapshot;
			padxr.generation = snapshot.generation;
			padxr.stale = false;
			s_padxr_state = padxr;
			s_snapshot_time = SnapshotNow();
		}

		void PublishNeutralIfActive()
		{
			{
				std::lock_guard lock{s_snapshot_mutex};
				if (s_snapshot.generation == 0 || !s_snapshot.actions_active)
					return;
			}
			PublishSnapshot(VRInputSnapshot{});
		}

		void ResetSnapshot()
		{
			std::lock_guard lock{s_snapshot_mutex};
			s_snapshot = VRInputSnapshot{};
			s_padxr_state = PA::ActionState{};
		}

		VRInput* s_publisher = nullptr;

		bool s_frame_extension_enabled = false;
		bool s_hand_interaction_enabled = false;
		std::atomic<bool> s_profile_changed{true};
		std::atomic<std::uint32_t> s_padxr_events{0};
		std::atomic<bool> s_ui_open{false};
		std::atomic<bool> s_ui_open_reported{false};

		constexpr int PulseAmp(long long p) { return static_cast<int>(p & 0xFFFF); }
		constexpr int PulseMs(long long p) { return static_cast<int>((p >> 16) & 0xFFFF); }
		constexpr u8 PulseLocus(long long p) { return static_cast<u8>((p >> 32) & 0xFF); }

		long long PackPulse(float amplitude, float seconds, u8 locus)
		{
			if (!std::isfinite(amplitude))
				amplitude = 0.f;
			if (!std::isfinite(seconds))
				seconds = 0.f;
			const int permille = static_cast<int>(std::lround(std::clamp(amplitude, 0.f, 1.f) * 1000.f));
			const int ms = static_cast<int>(std::lround(std::clamp(seconds, 0.f, 10.f) * 1000.f));
			return static_cast<long long>(permille) | (static_cast<long long>(ms) << 16) |
				   (static_cast<long long>(locus) << 32);
		}

		bool CheckXR(XrResult res, const char* what)
		{
			if (XR_SUCCEEDED(res))
				return true;

			char buf[XR_MAX_RESULT_STRING_SIZE] = "?";
			if (XRSession::HasInstance())
				xrResultToString(XRSession::GetInstance(), res, buf);
			Console.Error("(VR) %s failed: %s (%d)", what, buf, static_cast<int>(res));
			return false;
		}

		void CopyPose(const XrPosef& in, VRPose* out)
		{
			out->orientation_xyzw = {in.orientation.x, in.orientation.y, in.orientation.z, in.orientation.w};
			out->position_xyz = {in.position.x, in.position.y, in.position.z};
		}

		bool ReadBool(XrSession session, XrAction action, XrPath subaction_path)
		{
			if (action == XR_NULL_HANDLE)
				return false;

			XrActionStateGetInfo get_info = {XR_TYPE_ACTION_STATE_GET_INFO};
			get_info.action = action;
			get_info.subactionPath = subaction_path;

			XrActionStateBoolean state = {XR_TYPE_ACTION_STATE_BOOLEAN};
			if (XR_FAILED(xrGetActionStateBoolean(session, &get_info, &state)))
				return false;

			return state.isActive == XR_TRUE && state.currentState == XR_TRUE;
		}

		float ReadFloat(XrSession session, XrAction action, XrPath subaction_path)
		{
			if (action == XR_NULL_HANDLE)
				return 0.f;

			XrActionStateGetInfo get_info = {XR_TYPE_ACTION_STATE_GET_INFO};
			get_info.action = action;
			get_info.subactionPath = subaction_path;

			XrActionStateFloat state = {XR_TYPE_ACTION_STATE_FLOAT};
			if (XR_FAILED(xrGetActionStateFloat(session, &get_info, &state)) || state.isActive != XR_TRUE)
				return 0.f;

			return std::isfinite(state.currentState) ? state.currentState : 0.f;
		}

		XrVector2f ReadVector2(XrSession session, XrAction action, XrPath subaction_path)
		{
			if (action == XR_NULL_HANDLE)
				return {0.f, 0.f};

			XrActionStateGetInfo get_info = {XR_TYPE_ACTION_STATE_GET_INFO};
			get_info.action = action;
			get_info.subactionPath = subaction_path;

			XrActionStateVector2f state = {XR_TYPE_ACTION_STATE_VECTOR2F};
			if (XR_FAILED(xrGetActionStateVector2f(session, &get_info, &state)) || state.isActive != XR_TRUE)
				return {0.f, 0.f};

			if (!std::isfinite(state.currentState.x) || !std::isfinite(state.currentState.y))
				return {0.f, 0.f};

			return state.currentState;
		}
	}

	VRInputSnapshot GetInputSnapshot()
	{
		std::lock_guard lock{s_snapshot_mutex};
		if (s_snapshot.generation != 0 && SnapshotNow() - s_snapshot_time > std::chrono::milliseconds(kStaleSnapshotMs))
		{
			VRInputSnapshot neutral;
			neutral.generation = s_snapshot.generation;
			neutral.stale = true;
			return neutral;
		}
		return s_snapshot;
	}

	PadXRActions::ActionState GetPadXRActionState()
	{
		std::lock_guard lock{s_snapshot_mutex};
		const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(SnapshotNow() - s_snapshot_time).count();
		return PA::ApplyStaleRule(s_padxr_state, static_cast<std::int64_t>(age));
	}

	namespace
	{
		struct SeatSlot
		{
			std::mutex mutex;
			bool live = false;
			struct PendingPulse
			{
				long long packed = -1;
				u64 session = 0;
				std::chrono::steady_clock::time_point queued{};
			};
			PendingPulse pulse[2];
			PendingPulse fresh[2];
			u64 session = 1;
			SeatInput::PulseCounts counts;
			long long last_late_by_ms = 0;
			float rumble_large = 0.f;
			float rumble_small = 0.f;
			float pad_large = 0.f;
			float pad_small = 0.f;
			float bound[2] = {0.f, 0.f};
			bool gamepad_active = false;
			float applied[2] = {0.f, 0.f};
			float pad_applied[2] = {0.f, 0.f};
		};
		std::array<SeatSlot, SeatInput::kSeatSlots> s_seat_slots;

		bool CastSlot(int slot) { return slot >= 1 && slot < SeatInput::kSeatSlots; }

		std::uint64_t SeatKitNowMs(void*)
		{
			return static_cast<std::uint64_t>(
				std::chrono::duration_cast<std::chrono::milliseconds>(SnapshotNow().time_since_epoch()).count());
		}
		void EnsureSeatKitClock()
		{
			static std::once_flag once;
			std::call_once(once, [] {
				sk_input_set_clock(&SeatKitNowMs, nullptr);
			});
		}

		void ToSk(const VRPose& p, sk_pose* o)
		{
			for (int i = 0; i < 4; i++)
				o->orientation[i] = p.orientation_xyzw[i];
			for (int i = 0; i < 3; i++)
				o->position[i] = p.position_xyz[i];
			o->orientation_valid = o->position_valid = p.valid ? 1 : 0;
		}
		VRPose FromSk(const sk_pose& p)
		{
			VRPose o;
			if (p.orientation_valid == 0 || p.position_valid == 0)
				return o;
			for (int i = 0; i < 4; i++)
				o.orientation_xyzw[i] = p.orientation[i];
			for (int i = 0; i < 3; i++)
				o.position_xyz[i] = p.position[i];
			o.valid = p.orientation_valid != 0 && p.position_valid != 0;
			return o;
		}
		u32 PadXRBitsOf(const PA::HandActions& h)
		{
			return (h.system ? SK_PADXR_SYSTEM : 0u) | (h.menu_select ? SK_PADXR_MENU_SELECT : 0u) |
				   (h.menu_back ? SK_PADXR_MENU_BACK : 0u) | (h.talk ? SK_PADXR_TALK : 0u);
		}
		sk_input_snapshot ToSk(const VRInputSnapshot& s, const PA::ActionState& a)
		{
			sk_input_snapshot k;
			std::memset(&k, 0, sizeof(k));
			k.struct_size = static_cast<uint32_t>(sizeof(k));
			k.active = s.actions_active ? 1 : 0;
			for (int h = 0; h < 2; h++)
			{
				const VRHandState& in = s.hands[h];
				sk_hand& o = k.hand[h];
				o.active = s.actions_active ? 1 : 0;
				o.buttons = (in.a ? SK_BTN_A : 0u) | (in.b ? SK_BTN_B : 0u) | (in.x ? SK_BTN_X : 0u) | (in.y ? SK_BTN_Y : 0u) |
							(in.menu ? SK_BTN_MENU : 0u) | (in.thumbstick_click ? SK_BTN_STICK_CLICK : 0u);
				o.trigger = in.trigger;
				o.squeeze = in.grip;
				o.thumbstick[0] = in.thumbstick_x;
				o.thumbstick[1] = in.thumbstick_y;
				ToSk(in.aim_pose, &o.aim);
				ToSk(in.grip_pose, &o.grip);
				for (int i = 0; i < 3; i++)
					k.hand_grip_linear_velocity[h][i] = in.grip_linear_velocity[i];
				k.hand_profile[h] = static_cast<uint8_t>(s.hand_profile[h]);
			}
			ToSk(s.head_pose, &k.head);
			k.padxr_buttons = PadXRBitsOf(a.hands[0]) | (PadXRBitsOf(a.hands[1]) << SK_PADXR_HAND_SHIFT);
			k.padxr_axes[0] = a.hands[0].navigate_x;
			k.padxr_axes[1] = a.hands[0].navigate_y;
			k.padxr_axes[2] = a.hands[1].navigate_x;
			k.padxr_axes[3] = a.hands[1].navigate_y;
			return k;
		}
		void FromSk(const sk_input_snapshot& k, VRInputSnapshot* s, PA::ActionState* a)
		{
			*s = VRInputSnapshot{};
			*a = PA::ActionState{};
			const bool stale = k.generation != 0 && k.age_ms > SK_INPUT_STALE_MS;
			s->generation = a->generation = k.generation;
			s->stale = a->stale = stale;
			s->actions_active = a->active = (k.active != 0);
			for (int h = 0; h < 2; h++)
			{
				const sk_hand& in = k.hand[h];
				VRHandState& o = s->hands[h];
				o.a = (in.buttons & SK_BTN_A) != 0;
				o.b = (in.buttons & SK_BTN_B) != 0;
				o.x = (in.buttons & SK_BTN_X) != 0;
				o.y = (in.buttons & SK_BTN_Y) != 0;
				o.menu = (in.buttons & SK_BTN_MENU) != 0;
				o.thumbstick_click = (in.buttons & SK_BTN_STICK_CLICK) != 0;
				o.trigger = in.trigger;
				o.grip = in.squeeze;
				o.thumbstick_x = in.thumbstick[0];
				o.thumbstick_y = in.thumbstick[1];
				o.aim_pose = FromSk(in.aim);
				o.grip_pose = FromSk(in.grip);
				for (int i = 0; i < 3; i++)
					o.grip_linear_velocity[i] = k.hand_grip_linear_velocity[h][i];
				s->hand_profile[h] = static_cast<VRInputSnapshot::HandProfile>(k.hand_profile[h]);
				const u32 bits = k.padxr_buttons >> (h ? SK_PADXR_HAND_SHIFT : 0);
				PA::HandActions& ha = a->hands[h];
				ha.system = (bits & SK_PADXR_SYSTEM) != 0;
				ha.menu_select = (bits & SK_PADXR_MENU_SELECT) != 0;
				ha.menu_back = (bits & SK_PADXR_MENU_BACK) != 0;
				ha.talk = (bits & SK_PADXR_TALK) != 0;
				ha.navigate_x = k.padxr_axes[h * 2];
				ha.navigate_y = k.padxr_axes[h * 2 + 1];
			}
			s->head_pose = FromSk(k.head);
		}

		bool ReadSeat(int slot, VRInputSnapshot* s, PA::ActionState* a)
		{
			EnsureSeatKitClock();
			sk_input_snapshot k;
			std::memset(&k, 0, sizeof(k));
			k.struct_size = static_cast<uint32_t>(sizeof(k));
			const int has = sk_input_get(slot + 1, &k);
			FromSk(k, s, a);
			return has != 0;
		}

		bool PublishSeat(int slot, const VRInputSnapshot& snapshot, const PA::ActionState& padxr)
		{
			EnsureSeatKitClock();
			SeatSlot& s = s_seat_slots[slot];
			std::lock_guard lock{s.mutex};
			const sk_input_snapshot k = ToSk(snapshot, padxr);
			if (sk_input_publish(slot, &k) == 0)
				return false;
			s.live = true;
			return true;
		}
	}

	VRInputSnapshot GetInputSnapshot(int seat)
	{
		if (seat == 0)
			return GetInputSnapshot();
		if (!CastSlot(seat))
			return VRInputSnapshot{};
		VRInputSnapshot s;
		PA::ActionState a;
		ReadSeat(seat, &s, &a);
		return s;
	}

	PadXRActions::ActionState GetPadXRActionState(int seat)
	{
		if (seat == 0)
			return GetPadXRActionState();
		if (!CastSlot(seat))
			return PA::ActionState{};
		VRInputSnapshot s;
		PA::ActionState a;
		ReadSeat(seat, &s, &a);
		return a;
	}

	namespace SeatInput
	{
		int SlotForCastSeat(int seat_number)
		{
			return (seat_number >= 2 && seat_number <= kSeatSlots) ? seat_number - 1 : -1;
		}

		bool Publish(int slot, VRInputSnapshot snapshot, PA::ActionState padxr)
		{
			if (!CastSlot(slot))
				return false;
			return PublishSeat(slot, snapshot, padxr);
		}

		void PublishNeutralIfActive(int slot)
		{
			if (!CastSlot(slot))
				return;
			EnsureSeatKitClock();
			sk_input_publish_neutral_if_active(slot);
		}

		void Retire(int slot)
		{
			if (!CastSlot(slot))
				return;
			SeatSlot& s = s_seat_slots[slot];
			std::lock_guard lock{s.mutex};
			sk_input_retire(slot);
			s.live = false;
			s.session++;
			s.applied[0] = s.applied[1] = 0.f;
			s.pad_applied[0] = s.pad_applied[1] = 0.f;
			s.gamepad_active = false;
			PadXR::HeadsetPad::Clear(static_cast<u32>(slot));
		}

		namespace
		{
			enum class PulseFate : u8 { Live, OldSession, Late };
			PulseFate FateOf(const SeatSlot& s, const SeatSlot::PendingPulse& p, std::chrono::steady_clock::time_point now)
			{
				if (p.session != s.session)
					return PulseFate::OldSession;
				if (now - p.queued > std::chrono::milliseconds(SeatInput::kPulseMaxAgeMs))
					return PulseFate::Late;
				return PulseFate::Live;
			}

			void CountDrop(SeatSlot& s, PulseFate fate, const SeatSlot::PendingPulse& p, std::chrono::steady_clock::time_point now)
			{
				if (fate == PulseFate::OldSession)
					s.counts.dropped_old_session++;
				else if (fate == PulseFate::Late)
				{
					s.counts.dropped_late++;
					s.last_late_by_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - p.queued).count() -
										SeatInput::kPulseMaxAgeMs;
				}
			}

			std::atomic<u64> s_p1_late_lines{0};
			std::atomic<long long> s_p1_late_said_ms{0};
			std::atomic<bool> s_p1_late_said{false};
			void SayPlayerOneLateDrop(long long late_by_ms)
			{
				const long long now_ms =
					std::chrono::duration_cast<std::chrono::milliseconds>(SnapshotNow().time_since_epoch()).count();
				long long last = s_p1_late_said_ms.load(std::memory_order_relaxed);
				if (s_p1_late_said.load(std::memory_order_relaxed) && now_ms >= last && now_ms - last < 1000)
					return;
				if (!s_p1_late_said_ms.compare_exchange_strong(last, now_ms, std::memory_order_relaxed))
					return;
				s_p1_late_said.store(true, std::memory_order_relaxed);
				s_p1_late_lines.fetch_add(1, std::memory_order_relaxed);
				Console.WriteLn("(VR) Seat pulse: player 1 cue dropped (late by %lld ms)", late_by_ms);
			}
		}

		namespace
		{
			void QueuePulseLocked(SeatSlot& s, int hand, long long packed, std::chrono::steady_clock::time_point now,
				bool latest_wins)
			{
				SeatSlot::PendingPulse& best = s.pulse[hand];
				SeatSlot::PendingPulse& fresh = s.fresh[hand];
				for (SeatSlot::PendingPulse* p : {&best, &fresh})
				{
					if (p->packed < 0)
						continue;
					const PulseFate fate = FateOf(s, *p, now);
					if (fate != PulseFate::Live)
					{
						CountDrop(s, fate, *p, now);
						p->packed = -1;
					}
				}
				if (best.packed < 0 && fresh.packed >= 0)
				{
					best = fresh;
					fresh.packed = -1;
				}
				const SeatSlot::PendingPulse incoming{packed, s.session, now};
				if (best.packed < 0 || latest_wins)
				{
					if (best.packed >= 0)
						s.counts.merged++;
					if (latest_wins)
						fresh.packed = -1;
					best = incoming;
					s.counts.queued++;
					return;
				}
				const int cur_amp = PulseAmp(best.packed), new_amp = PulseAmp(packed);
				const bool keep_best = cur_amp > new_amp || (cur_amp == new_amp && PulseMs(best.packed) >= PulseMs(packed));
				if (keep_best)
				{
					if (fresh.packed >= 0)
						s.counts.merged++;
					fresh = incoming;
					s.counts.queued++;
					return;
				}
				s.counts.merged++;
				if (fresh.packed >= 0)
					s.counts.merged++;
				fresh.packed = -1;
				best = incoming;
				s.counts.queued++;
			}

			bool TakePulseLocked(SeatSlot& s, int hand, long long* out)
			{
				const auto now = SnapshotNow();
				long long pulse = -1;
				for (SeatSlot::PendingPulse* p : {&s.pulse[hand], &s.fresh[hand]})
				{
					if (p->packed < 0)
						continue;
					const PulseFate fate = FateOf(s, *p, now);
					if (fate == PulseFate::Live && pulse < 0)
						pulse = p->packed;
					else if (fate != PulseFate::Live)
						CountDrop(s, fate, *p, now);
					else
						s.counts.merged++;
					p->packed = -1;
				}
				if (pulse < 0)
					return false;
				s.counts.taken++;
				*out = pulse;
				return true;
			}

			bool ChannelSlot(int slot) { return slot >= 0 && slot < kSeatSlots; }

			float Level01(float v) { return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f; }

			float GameHandLevelLocked(const SeatSlot& s, int hand)
			{
				return hand == 1 ? std::max(s.rumble_large, s.rumble_small) : s.rumble_large;
			}

			float GamepadLevelLocked(const SeatSlot& s, int motor)
			{
				if (!s.gamepad_active)
					return 0.f;
				return motor == 0 ? s.pad_large : s.pad_small;
			}

			void StartPlayerOneSession()
			{
				SeatSlot& s = s_seat_slots[0];
				std::lock_guard lock{s.mutex};
				s.pulse[0].packed = s.pulse[1].packed = -1;
				s.fresh[0].packed = s.fresh[1].packed = -1;
				s.bound[0] = s.bound[1] = 0.f;
				s.applied[0] = s.applied[1] = 0.f;
				s.pad_applied[0] = s.pad_applied[1] = 0.f;
				s.gamepad_active = false;
			}

			void EndPlayerOneSession()
			{
				SeatSlot& s = s_seat_slots[0];
				std::lock_guard lock{s.mutex};
				s.session++;
				s.applied[0] = s.applied[1] = 0.f;
				s.pad_applied[0] = s.pad_applied[1] = 0.f;
				s.gamepad_active = false;
			}
		}

		bool QueuePulse(int slot, int hand, float amplitude, float seconds, u8 locus)
		{
			if (!CastSlot(slot) || hand < 0 || hand >= 2)
				return false;
			SeatSlot& s = s_seat_slots[slot];
			const long long packed = PackPulse(amplitude, seconds, locus);
			const auto now = SnapshotNow();
			std::lock_guard lock{s.mutex};
			if (!s.live)
				return false;
			QueuePulseLocked(s, hand, packed, now, false);
			return true;
		}

		bool TakePulse(int slot, int hand, float* amplitude, float* seconds, u8* locus)
		{
			if (!CastSlot(slot) || hand < 0 || hand >= 2)
				return false;
			SeatSlot& s = s_seat_slots[slot];
			long long pulse = -1;
			{
				std::lock_guard lock{s.mutex};
				if (!TakePulseLocked(s, hand, &pulse))
					return false;
			}
			if (amplitude)
				*amplitude = static_cast<float>(PulseAmp(pulse)) / 1000.f;
			if (seconds)
				*seconds = static_cast<float>(PulseMs(pulse)) / 1000.f;
			if (locus)
				*locus = PulseLocus(pulse);
			return true;
		}

		PulseCounts GetPulseCounts(int slot)
		{
			if (!ChannelSlot(slot))
				return {};
			SeatSlot& s = s_seat_slots[slot];
			std::lock_guard lock{s.mutex};
			return s.counts;
		}

		bool SetGameRumble(int slot, float large, float small)
		{
			if (!ChannelSlot(slot))
				return false;
			SeatSlot& s = s_seat_slots[slot];
			std::lock_guard lock{s.mutex};
			s.rumble_large = Level01(large);
			s.rumble_small = Level01(small);
			s.pad_large = s.rumble_large;
			s.pad_small = s.rumble_small;
			return true;
		}

		bool SetGamepadRumble(int slot, float large, float small)
		{
			if (!ChannelSlot(slot))
				return false;
			SeatSlot& s = s_seat_slots[slot];
			std::lock_guard lock{s.mutex};
			s.pad_large = Level01(large);
			s.pad_small = Level01(small);
			return true;
		}

		bool SetSeatRumble(int slot, float hand_large, float hand_small, float pad_large, float pad_small)
		{
			if (!ChannelSlot(slot))
				return false;
			SeatSlot& s = s_seat_slots[slot];
			std::lock_guard lock{s.mutex};
			s.rumble_large = Level01(hand_large);
			s.rumble_small = Level01(hand_small);
			s.pad_large = Level01(pad_large);
			s.pad_small = Level01(pad_small);
			return true;
		}

		float HandRumbleLevel(int slot, int hand)
		{
			if (!ChannelSlot(slot) || hand < 0 || hand >= 2)
				return 0.f;
			SeatSlot& s = s_seat_slots[slot];
			std::lock_guard lock{s.mutex};
			return GameHandLevelLocked(s, hand);
		}

		float GamepadRumbleLevel(int slot, int motor)
		{
			if (!ChannelSlot(slot) || motor < 0 || motor >= 2)
				return 0.f;
			SeatSlot& s = s_seat_slots[slot];
			std::lock_guard lock{s.mutex};
			return GamepadLevelLocked(s, motor);
		}

		void SetGamepadActive(int slot, bool active)
		{
			if (!ChannelSlot(slot))
				return;
			SeatSlot& s = s_seat_slots[slot];
			std::lock_guard lock{s.mutex};
			s.gamepad_active = active;
		}

		HandFrame TakeHandFrame(int slot, int hand)
		{
			HandFrame f;
			if (!ChannelSlot(slot) || hand < 0 || hand >= 2)
				return f;
			SeatSlot& s = s_seat_slots[slot];
			u64 late_before = 0, late_after = 0;
			long long late_by_ms = 0;
			{
				std::lock_guard lock{s.mutex};
				late_before = s.counts.dropped_late;
				const float level = std::max(s.bound[hand], GameHandLevelLocked(s, hand));
				f.level = level;
				f.stop = level <= 0.f && s.applied[hand] > 0.f;
				f.changed = level != s.applied[hand];
				s.applied[hand] = level;
				long long pulse;
				if (TakePulseLocked(s, hand, &pulse))
				{
					f.pulse = true;
					f.pulse_amplitude = static_cast<float>(PulseAmp(pulse)) / 1000.f;
					f.pulse_seconds = static_cast<float>(PulseMs(pulse)) / 1000.f;
					f.pulse_locus = PulseLocus(pulse);
				}
				late_after = s.counts.dropped_late;
				late_by_ms = s.last_late_by_ms;
			}
			if (slot == 0 && late_after != late_before)
				SayPlayerOneLateDrop(late_by_ms);
			return f;
		}

		GamepadFrame TakeGamepadFrame(int slot)
		{
			GamepadFrame g;
			if (!ChannelSlot(slot))
				return g;
			SeatSlot& s = s_seat_slots[slot];
			std::lock_guard lock{s.mutex};
			for (int motor = 0; motor < 2; motor++)
			{
				const float level = GamepadLevelLocked(s, motor);
				g.level[motor] = level;
				g.stop[motor] = level <= 0.f && s.pad_applied[motor] > 0.f;
				g.changed[motor] = level != s.pad_applied[motor];
				s.pad_applied[motor] = level;
			}
			return g;
		}

		std::vector<PA::Binding> GamepadHapticBindings()
		{
			return {{kGamepadHapticAction[0], std::string(kGamepadUserPath) + "/output/haptic_left"},
				{kGamepadHapticAction[1], std::string(kGamepadUserPath) + "/output/haptic_right"}};
		}

		std::vector<PA::Binding> GamepadBindings()
		{
			std::vector<PA::Binding> b = GamepadHapticBindings();
			for (const PadXR::HeadsetPad::Fill::InputDef& d : PadXR::HeadsetPad::Fill::InputDefs())
				b.push_back({d.action, d.path});
			return b;
		}

		namespace
		{
			using K = PA::Component::Kind;
			constexpr std::array<CoreActionDef, 15> kCoreActionDefs = {{
				{"aim_pose", "Aim Pose", K::Pose},
				{"grip_pose", "Grip Pose", K::Pose},
				{"button_a", "A Button", K::Bool},
				{"button_b", "B Button", K::Bool},
				{"button_x", "X Button", K::Bool},
				{"button_y", "Y Button", K::Bool},
				{"button_menu", "Menu Button", K::Bool},
				{"thumbstick_click", "Thumbstick Click", K::Bool},
				{"trigger", "Trigger", K::Float},
				{"grip", "Grip", K::Float},
				{"thumbstick", "Thumbstick", K::Vec2},
				{"haptic", "Haptic Feedback", K::Haptic},
				{"hand_aim_pose", "Hand Aim Pose", K::Pose},
				{"pinch_value", "Pinch", K::Float},
				{"pinch_ready", "Pinch Ready", K::Bool},
			}};

			constexpr int CoreIndexOf(std::string_view name)
			{
				for (size_t i = 0; i < kCoreActionDefs.size(); i++)
					if (name == kCoreActionDefs[i].name)
						return static_cast<int>(i);
				return -1;
			}
			static_assert(CoreIndexOf("haptic") >= 0 && kCoreActionDefs[CoreIndexOf("haptic")].kind == K::Haptic,
				"the core table must hold the `haptic` vibration action");
			static_assert(CoreIndexOf("no_such_action") == -1);
		}

		int CoreActionIndex(std::string_view name)
		{
			return CoreIndexOf(name);
		}

		const std::array<CoreActionDef, 15>& CoreActions()
		{
			return kCoreActionDefs;
		}

		std::vector<std::string> Profiles()
		{
			return PA::ProfilesToSuggest(false, false);
		}

		std::vector<PA::Binding> Suggestion(std::string_view profile)
		{
			return PA::MergeSuggestions(PA::CoreBindings(profile), PA::DefaultPadXRBindings(profile));
		}
	}

	VRScreenTransform GetScreenTransform()
	{
		return VRScreenTransform{};
	}

	VRInput::VRInput() = default;

	VRInput::~VRInput()
	{
		Shutdown();
	}

	bool VRInput::CreateAction(XrActionSet set, XrActionType type, const char* name, const char* localized_name,
		XrAction* out)
	{
		XrActionCreateInfo create_info = {XR_TYPE_ACTION_CREATE_INFO};
		create_info.actionType = type;
		std::strncpy(create_info.actionName, name, XR_MAX_ACTION_NAME_SIZE - 1);
		std::strncpy(create_info.localizedActionName, localized_name, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
		create_info.countSubactionPaths = static_cast<uint32_t>(m_hand_paths.size());
		create_info.subactionPaths = m_hand_paths.data();

		const XrResult res = xrCreateAction(set, &create_info, out);
		if (XR_FAILED(res))
		{
			char what[64];
			std::snprintf(what, sizeof(what), "xrCreateAction(%s)", name);
			return CheckXR(res, what);
		}
		return true;
	}

	bool VRInput::CreateActionSetAndActions(XrInstance instance)
	{
		XrActionSetCreateInfo set_info = {XR_TYPE_ACTION_SET_CREATE_INFO};
		std::strncpy(set_info.actionSetName, "pcsx2_vr", XR_MAX_ACTION_SET_NAME_SIZE - 1);
		std::strncpy(set_info.localizedActionSetName, "PCSX2 VR", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
		set_info.priority = 0;
		if (!CheckXR(xrCreateActionSet(instance, &set_info, &m_action_set), "xrCreateActionSet"))
		{
			m_action_set = XR_NULL_HANDLE;
			return false;
		}

		for (int hand = 0; hand < HAND_COUNT; ++hand)
		{
			if (!CheckXR(xrStringToPath(instance, HAND_PATH[hand], &m_hand_paths[hand]), "xrStringToPath(hand)"))
				return false;
		}

		// clang-format off
		return CreateAction(m_action_set, XR_ACTION_TYPE_POSE_INPUT,       "aim_pose",         "Aim Pose",         &m_aim_pose) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_POSE_INPUT,       "grip_pose",        "Grip Pose",        &m_grip_pose) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_BOOLEAN_INPUT,    "button_a",         "A Button",         &m_button_a) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_BOOLEAN_INPUT,    "button_b",         "B Button",         &m_button_b) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_BOOLEAN_INPUT,    "button_x",         "X Button",         &m_button_x) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_BOOLEAN_INPUT,    "button_y",         "Y Button",         &m_button_y) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_BOOLEAN_INPUT,    "button_menu",      "Menu Button",      &m_button_menu) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_BOOLEAN_INPUT,    "thumbstick_click", "Thumbstick Click", &m_thumbstick_click) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_FLOAT_INPUT,      "trigger",          "Trigger",          &m_trigger) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_FLOAT_INPUT,      "grip",             "Grip",             &m_grip) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_VECTOR2F_INPUT,   "thumbstick",       "Thumbstick",       &m_thumbstick) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_VIBRATION_OUTPUT, "haptic",           "Haptic Feedback",  &m_haptic) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_POSE_INPUT,       "hand_aim_pose",    "Hand Aim Pose",    &m_hand_aim_pose) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_FLOAT_INPUT,      "pinch_value",      "Pinch",            &m_pinch_value) &&
		       CreateAction(m_action_set, XR_ACTION_TYPE_BOOLEAN_INPUT,    "pinch_ready",      "Pinch Ready",      &m_pinch_ready);
		// clang-format on
	}

	void VRInput::CreatePadXRSet(XrInstance instance)
	{
		XrActionSetCreateInfo set_info = {XR_TYPE_ACTION_SET_CREATE_INFO};
		std::strncpy(set_info.actionSetName, PA::kActionSetName, XR_MAX_ACTION_SET_NAME_SIZE - 1);
		std::strncpy(set_info.localizedActionSetName, PA::kActionSetLocalizedName, XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
		set_info.priority = PA::kActionSetPriority;
		if (!CheckXR(xrCreateActionSet(instance, &set_info, &m_padxr_set), "xrCreateActionSet(padxr)"))
		{
			m_padxr_set = XR_NULL_HANDLE;
			Console.Warning("(VR) PadXR: no padxr action set; the controllers run on the core set alone.");
			return;
		}
		for (int i = 0; i < PA::ActionCount; i++)
		{
			const PA::ActionDef& def = PA::Actions()[i];
			const XrActionType type =
				def.type == PA::ActionType::Vector2 ? XR_ACTION_TYPE_VECTOR2F_INPUT : XR_ACTION_TYPE_BOOLEAN_INPUT;
			if (!CreateAction(m_padxr_set, type, def.name, def.localized, &m_padxr_actions[i]))
			{
				Console.Warning("(VR) PadXR: action %s could not be created; the padxr set is dropped.", def.name);
				DestroyPadXRSet(true);
				return;
			}
		}
	}

	void VRInput::DestroyPadXRSet(bool instance_alive)
	{
		for (XrAction& action : m_padxr_actions)
		{
			if (action != XR_NULL_HANDLE && instance_alive)
				xrDestroyAction(action);
			action = XR_NULL_HANDLE;
		}
		if (m_padxr_set != XR_NULL_HANDLE)
		{
			if (instance_alive)
				xrDestroyActionSet(m_padxr_set);
			m_padxr_set = XR_NULL_HANDLE;
		}
	}

	XrAction VRInput::CoreAction(const char* name) const
	{
		// clang-format off
		const struct { const char* name; XrAction action; } table[] = {
			{"aim_pose", m_aim_pose}, {"grip_pose", m_grip_pose}, {"button_a", m_button_a}, {"button_b", m_button_b},
			{"button_x", m_button_x}, {"button_y", m_button_y}, {"button_menu", m_button_menu},
			{"thumbstick_click", m_thumbstick_click}, {"trigger", m_trigger}, {"grip", m_grip},
			{"thumbstick", m_thumbstick}, {"haptic", m_haptic},
			{"hand_aim_pose", m_hand_aim_pose}, {"pinch_value", m_pinch_value}, {"pinch_ready", m_pinch_ready},
		};
		// clang-format on
		for (const auto& e : table)
		{
			if (std::strcmp(e.name, name) == 0)
				return e.action;
		}
		return XR_NULL_HANDLE;
	}

	XrAction VRInput::PadXRAction(const char* name) const
	{
		const int id = PA::FindAction(name);
		return id < PA::ActionCount ? m_padxr_actions[id] : XR_NULL_HANDLE;
	}

	bool VRInput::SuggestBindings(XrInstance instance)
	{
		const auto submit_for = [&](const std::string& profile) -> PA::SubmitFn {
			return [&, profile](const std::vector<PA::Binding>& list) {
				std::vector<XrActionSuggestedBinding> bindings;
				bindings.reserve(list.size());
				for (const PA::Binding& b : list)
				{
					XrAction action = CoreAction(b.action.c_str());
					if (action == XR_NULL_HANDLE)
						action = PadXRAction(b.action.c_str());
					XrPath path = XR_NULL_PATH;
					if (action == XR_NULL_HANDLE || XR_FAILED(xrStringToPath(instance, b.path.c_str(), &path)))
					{
						Console.Warning("(VR) xrStringToPath failed for %s", b.path.c_str());
						continue;
					}
					bindings.push_back({action, path});
				}

				XrPath profile_path = XR_NULL_PATH;
				if (!CheckXR(xrStringToPath(instance, profile.c_str(), &profile_path), "xrStringToPath(profile)"))
					return false;

				XrInteractionProfileSuggestedBinding suggested = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
				suggested.interactionProfile = profile_path;
				suggested.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
				suggested.suggestedBindings = bindings.data();

				if (XR_FAILED(xrSuggestInteractionProfileBindings(instance, &suggested)))
				{
					Console.Warning("(VR) Runtime rejected the suggested bindings for %s", profile.c_str());
					return false;
				}

				Console.WriteLn("(VR) Suggested %u controller bindings for %s", static_cast<unsigned>(bindings.size()),
					profile.c_str());
				return true;
			};
		};

		PadXRBindings::Model model;
		if (m_padxr_set != XR_NULL_HANDLE)
		{
			const PadXRBindings::LoadReport report = model.Load([](const std::string& key) -> std::optional<std::string> {
				std::string v = Host::GetBaseStringSettingValue(PadXRBindings::kSettingsSection, key.c_str(), "");
				if (v.empty())
					return std::nullopt;
				return v;
			});
			for (const std::string& r : report.rejected)
				Console.Warning("(VR) PadXR: ignored [%s] %s (the default is kept)", PadXRBindings::kSettingsSection, r.c_str());
			if (report.overridden > 0)
				Console.WriteLn("(VR) PadXR: %d binding(s) from the settings.", report.overridden);
		}

		bool any_ok = false;
		for (const std::string& profile : PA::ProfilesToSuggest(s_frame_extension_enabled, s_hand_interaction_enabled))
		{
			const std::vector<PA::Binding> padxr =
				m_padxr_set != XR_NULL_HANDLE ? model.BindingsFor(profile) : std::vector<PA::Binding>{};
			const PA::SuggestResult r = PA::SuggestWithRetry(profile, PA::CoreBindings(profile), padxr, submit_for(profile));
			if (!r.log.empty())
				Console.Warning("(VR) %s", r.log.c_str());
			any_ok = any_ok || r.outcome != PA::SuggestOutcome::Refused;
		}

		if (!any_ok)
		{
			Console.Error("(VR) No interaction profile bindings were accepted; controllers will produce nothing.");
			return false;
		}

		return true;
	}

	bool VRInput::AttachAndCreateSpaces(XrInstance instance, XrSession session)
	{
		const XrActionSet sets[2] = {m_action_set, m_padxr_set};
		XrSessionActionSetsAttachInfo attach_info = {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
		attach_info.countActionSets = m_padxr_set != XR_NULL_HANDLE ? 2u : 1u;
		attach_info.actionSets = sets;
		if (!CheckXR(xrAttachSessionActionSets(session, &attach_info), "xrAttachSessionActionSets"))
			return false;

		for (int hand = 0; hand < HAND_COUNT; ++hand)
		{
			XrActionSpaceCreateInfo space_info = {XR_TYPE_ACTION_SPACE_CREATE_INFO};
			space_info.subactionPath = m_hand_paths[hand];
			space_info.poseInActionSpace.orientation.w = 1.0f;

			space_info.action = m_aim_pose;
			if (!CheckXR(xrCreateActionSpace(session, &space_info, &m_aim_spaces[hand]), "xrCreateActionSpace(aim)"))
				return false;

			space_info.action = m_grip_pose;
			if (!CheckXR(xrCreateActionSpace(session, &space_info, &m_grip_spaces[hand]), "xrCreateActionSpace(grip)"))
				return false;

			space_info.action = m_hand_aim_pose;
			if (XR_FAILED(xrCreateActionSpace(session, &space_info, &m_hand_aim_spaces[hand])))
				m_hand_aim_spaces[hand] = XR_NULL_HANDLE;
		}

		XrReferenceSpaceCreateInfo rsci = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
		rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
		rsci.poseInReferenceSpace.orientation.w = 1.0f;
		if (XR_FAILED(xrCreateReferenceSpace(session, &rsci, &m_view_space)))
		{
			m_view_space = XR_NULL_HANDLE;
			Console.Warning("(VR) VIEW space for the input snapshot failed; head_pose stays invalid.");
		}

		return true;
	}

	bool VRInput::Initialize()
	{
		if (m_action_set != XR_NULL_HANDLE)
		{
			Console.Error("(VR) VRInput::Initialize called twice.");
			return false;
		}
		if (!XRSession::HasInstance() || !XRSession::HasSession())
		{
			Console.Error("(VR) VRInput::Initialize needs a live instance and session.");
			return false;
		}

		const XrInstance instance = XRSession::GetInstance();
		const bool core_ok = CreateActionSetAndActions(instance);
		if (core_ok)
		{
			CreatePadXRSet(instance);
			CreateGamepadHaptics(instance);
		}
		const bool suggested = core_ok && SuggestBindings(instance);
		if (suggested)
			SuggestGamepadHaptics(instance);
		if (!suggested || !AttachAndCreateSpaces(instance, XRSession::GetSession()))
		{
			Shutdown();
			return false;
		}

		m_attached = true;
		m_locate_warned = false;
		m_last_actions_active = -1;
		m_profile_latch = PA::ProfileLogLatch{};
		m_profile_names = HandTracking::ProfilesAtSessionStart();
		m_profile_schedule.Reset();
		m_profile_fail_warned = false;
		m_gamepad_logged = -1;
		m_gamepad_present = false;
		m_gamepad_profile.clear();
		m_headset_pad_logged = -1;
		s_profile_changed.store(true, std::memory_order_relaxed);
		if (m_padxr_set != XR_NULL_HANDLE)
			Console.WriteLn("(VR) PadXR action set attached beside the core set.");
		s_publisher = this;
		ResetSnapshot();
		Console.WriteLn("(VR) Controller action set attached (spatial controls can read the hands).");
		return true;
	}

	void VRInput::Shutdown()
	{
		const bool session_alive = m_attached && XRSession::HasSession();
		const bool instance_alive = m_attached && XRSession::HasInstance();

		for (int hand = 0; hand < HAND_COUNT; ++hand)
		{
			if (m_aim_spaces[hand] != XR_NULL_HANDLE)
			{
				if (session_alive)
					xrDestroySpace(m_aim_spaces[hand]);
				m_aim_spaces[hand] = XR_NULL_HANDLE;
			}
			if (m_grip_spaces[hand] != XR_NULL_HANDLE)
			{
				if (session_alive)
					xrDestroySpace(m_grip_spaces[hand]);
				m_grip_spaces[hand] = XR_NULL_HANDLE;
			}
			if (m_hand_aim_spaces[hand] != XR_NULL_HANDLE)
			{
				if (session_alive)
					xrDestroySpace(m_hand_aim_spaces[hand]);
				m_hand_aim_spaces[hand] = XR_NULL_HANDLE;
			}
		}
		if (m_view_space != XR_NULL_HANDLE)
		{
			if (session_alive)
				xrDestroySpace(m_view_space);
			m_view_space = XR_NULL_HANDLE;
		}

		for (XrAction* action : {&m_aim_pose, &m_grip_pose, &m_button_a, &m_button_b, &m_button_x, &m_button_y,
				 &m_button_menu, &m_thumbstick_click, &m_trigger, &m_grip, &m_thumbstick, &m_haptic,
				 &m_hand_aim_pose, &m_pinch_value, &m_pinch_ready, &m_gamepad_haptic[0], &m_gamepad_haptic[1]})
		{
			if (*action != XR_NULL_HANDLE)
			{
				if (instance_alive)
					xrDestroyAction(*action);
				*action = XR_NULL_HANDLE;
			}
		}

		for (XrAction& action : m_gamepad_inputs)
		{
			if (action != XR_NULL_HANDLE && instance_alive)
				xrDestroyAction(action);
			action = XR_NULL_HANDLE;
		}
		m_gamepad_present = false;
		m_gamepad_profile.clear();
		PadXR::HeadsetPad::Clear(0);

		DestroyPadXRSet(instance_alive);

		if (m_action_set != XR_NULL_HANDLE)
		{
			if (instance_alive)
				xrDestroyActionSet(m_action_set);
			m_action_set = XR_NULL_HANDLE;
			Console.WriteLn("(VR) Controller action set destroyed.");
		}

		m_hand_paths = {};
		m_attached = false;
		if (s_publisher == this)
		{
			s_publisher = nullptr;
			ResetSnapshot();
		}
	}

	bool VRInput::ReadHand(XrSession session, int hand, XrTime time, VRHandState* out)
	{
		const XrPath hand_path = m_hand_paths[hand];

		out->a = ReadBool(session, m_button_a, hand_path);
		out->b = ReadBool(session, m_button_b, hand_path);
		out->x = ReadBool(session, m_button_x, hand_path);
		out->y = ReadBool(session, m_button_y, hand_path);
		out->menu = ReadBool(session, m_button_menu, hand_path);
		out->thumbstick_click = ReadBool(session, m_thumbstick_click, hand_path);
		out->trigger = ReadFloat(session, m_trigger, hand_path);
		out->grip = ReadFloat(session, m_grip, hand_path);

		const XrVector2f thumbstick = ReadVector2(session, m_thumbstick, hand_path);
		out->thumbstick_x = thumbstick.x;
		out->thumbstick_y = thumbstick.y;

		if (time == 0)
			return false;

		const XrSpace base_space = XRSession::GetSpace();
		constexpr XrSpaceLocationFlags POSE_VALID =
			XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;

		bool ok = true;

		XrSpaceLocation aim_location = {XR_TYPE_SPACE_LOCATION};
		if (XR_SUCCEEDED(xrLocateSpace(m_aim_spaces[hand], base_space, time, &aim_location)))
		{
			if ((aim_location.locationFlags & POSE_VALID) == POSE_VALID)
			{
				CopyPose(aim_location.pose, &out->aim_pose);
				out->aim_pose.valid = true;
			}
		}
		else
		{
			ok = false;
		}

		XrSpaceVelocity grip_velocity = {XR_TYPE_SPACE_VELOCITY};
		XrSpaceLocation grip_location = {XR_TYPE_SPACE_LOCATION, &grip_velocity};
		if (XR_SUCCEEDED(xrLocateSpace(m_grip_spaces[hand], base_space, time, &grip_location)))
		{
			if ((grip_location.locationFlags & POSE_VALID) == POSE_VALID)
			{
				CopyPose(grip_location.pose, &out->grip_pose);
				out->grip_pose.valid = true;
			}
			if ((grip_velocity.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT) != 0)
			{
				out->grip_linear_velocity = {grip_velocity.linearVelocity.x, grip_velocity.linearVelocity.y,
					grip_velocity.linearVelocity.z};
			}
		}
		else
		{
			ok = false;
		}

		return ok;
	}

	void VRInput::ReadRuntimeHand(XrSession session, int hand, XrTime time, HandTracking::RuntimeHand* out)
	{
		*out = HandTracking::RuntimeHand{};
		const XrPath hand_path = m_hand_paths[hand];
		out->pinch_value = ReadFloat(session, m_pinch_value, hand_path);
		out->pinch_ready = ReadBool(session, m_pinch_ready, hand_path);
		if (time == 0 || m_hand_aim_spaces[hand] == XR_NULL_HANDLE)
			return;
		constexpr XrSpaceLocationFlags POSE_VALID =
			XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
		XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
		if (XR_SUCCEEDED(xrLocateSpace(m_hand_aim_spaces[hand], XRSession::GetSpace(), time, &loc)) &&
			(loc.locationFlags & POSE_VALID) == POSE_VALID)
		{
			CopyPose(loc.pose, &out->aim);
			out->aim.valid = true;
		}
	}

	void VRInput::ReadPadXR(XrSession session, PA::ActionState* out)
	{
		if (m_padxr_set == XR_NULL_HANDLE)
			return;
		for (int hand = 0; hand < HAND_COUNT; ++hand)
		{
			const XrPath hand_path = m_hand_paths[hand];
			PA::HandActions& h = out->hands[hand];
			h.system = ReadBool(session, m_padxr_actions[PA::System], hand_path);
			h.menu_select = ReadBool(session, m_padxr_actions[PA::MenuSelect], hand_path);
			h.menu_back = ReadBool(session, m_padxr_actions[PA::MenuBack], hand_path);
			h.talk = ReadBool(session, m_padxr_actions[PA::Talk], hand_path);
			const XrVector2f nav = ReadVector2(session, m_padxr_actions[PA::MenuNavigate], hand_path);
			h.navigate_x = nav.x;
			h.navigate_y = nav.y;
		}
	}

	void VRInput::LogInteractionProfileIfChanged(XrInstance instance, XrSession session)
	{
		HandTracking::ProfileProbe probe;
		probe.get = [&](int hand, XrPath* out) {
			XrInteractionProfileState state = {XR_TYPE_INTERACTION_PROFILE_STATE};
			const XrResult r = xrGetCurrentInteractionProfile(session, m_hand_paths[hand], &state);
			*out = XR_SUCCEEDED(r) ? state.interactionProfile : XR_NULL_PATH;
			return r;
		};
		probe.to_string = [&](XrPath path, std::string* out) {
			char buf[XR_MAX_PATH_LENGTH] = {};
			u32 len = 0;
			const XrResult r = xrPathToString(instance, path, sizeof(buf), &len, buf);
			if (XR_SUCCEEDED(r))
				out->assign(buf, len > 0 ? len - 1 : 0);
			return r;
		};
		const HandTracking::ProfileCheckResult r = HandTracking::CheckProfiles(m_profile_names, probe);
		m_profile_names = r.names;
		m_profile_schedule.Done(r.AnyFailed());
		if (r.AnyFailed() && !m_profile_fail_warned)
		{
			m_profile_fail_warned = true;
			Console.Warning("(VR) Interaction profile check failed (left %d, right %d); keeping the last profile, "
							"retrying (next frame, then about once a second). Logged once.", static_cast<int>(r.failure[0]), static_cast<int>(r.failure[1]));
		}
		const std::array<std::string, 2>& names = m_profile_names;
		std::string line;
		if (m_profile_latch.Changed(names[0], names[1], &line))
			Console.WriteLn("%s", line.c_str());
		CheckGamepad(instance, session);
	}

	void VRInput::CreateGamepadHaptics(XrInstance instance)
	{
		m_gamepad_suggested = false;
		if (XR_FAILED(xrStringToPath(instance, SeatInput::kGamepadUserPath, &m_gamepad_path)))
		{
			m_gamepad_path = XR_NULL_PATH;
			return;
		}
		for (int motor = 0; motor < 2; motor++)
		{
			XrActionCreateInfo ci = {XR_TYPE_ACTION_CREATE_INFO};
			ci.actionType = XR_ACTION_TYPE_VIBRATION_OUTPUT;
			std::strncpy(ci.actionName, SeatInput::kGamepadHapticAction[motor], XR_MAX_ACTION_NAME_SIZE - 1);
			std::strncpy(ci.localizedActionName, SeatInput::kGamepadHapticLocalized[motor], XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
			ci.countSubactionPaths = 0;
			if (XR_FAILED(xrCreateAction(m_action_set, &ci, &m_gamepad_haptic[motor])))
			{
				m_gamepad_haptic[motor] = XR_NULL_HANDLE;
				Console.Warning("(VR) Gamepad rumble: action %s could not be created; no gamepad rumble this session.",
					SeatInput::kGamepadHapticAction[motor]);
			}
		}
		static_assert(std::tuple_size_v<decltype(m_gamepad_inputs)> == PadXR::HeadsetPad::Fill::kInputCount);
		bool inputs_ok = true;
		for (size_t i = 0; inputs_ok && i < PadXR::HeadsetPad::Fill::kInputCount; i++)
		{
			const PadXR::HeadsetPad::Fill::InputDef& d = PadXR::HeadsetPad::Fill::InputDefs()[i];
			XrActionCreateInfo ci = {XR_TYPE_ACTION_CREATE_INFO};
			ci.actionType = d.analog ? XR_ACTION_TYPE_FLOAT_INPUT : XR_ACTION_TYPE_BOOLEAN_INPUT;
			std::strncpy(ci.actionName, d.action, XR_MAX_ACTION_NAME_SIZE - 1);
			std::strncpy(ci.localizedActionName, d.localized, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
			ci.countSubactionPaths = 0;
			inputs_ok = XR_SUCCEEDED(xrCreateAction(m_action_set, &ci, &m_gamepad_inputs[i]));
		}
		if (!inputs_ok)
		{
			for (XrAction& action : m_gamepad_inputs)
			{
				if (action != XR_NULL_HANDLE)
					xrDestroyAction(action);
				action = XR_NULL_HANDLE;
			}
			Console.Warning("(VR) Headset pad: player 1's gamepad input actions could not be created; no headset pad this session.");
		}
	}

	void VRInput::SuggestGamepadHaptics(XrInstance instance)
	{
		const bool haptics = m_gamepad_haptic[0] != XR_NULL_HANDLE && m_gamepad_haptic[1] != XR_NULL_HANDLE;
		const bool inputs = m_gamepad_inputs[0] != XR_NULL_HANDLE;
		if (!haptics && !inputs)
			return;
		const auto action_named = [this](const std::string& name) -> XrAction {
			for (int motor = 0; motor < 2; motor++)
				if (name == SeatInput::kGamepadHapticAction[motor])
					return m_gamepad_haptic[motor];
			for (size_t i = 0; i < PadXR::HeadsetPad::Fill::kInputCount; i++)
				if (name == PadXR::HeadsetPad::Fill::InputDefs()[i].action)
					return m_gamepad_inputs[i];
			return XR_NULL_HANDLE;
		};
		std::vector<XrActionSuggestedBinding> bindings;
		u32 outputs = 0, input_count = 0;
		for (const PA::Binding& b : SeatInput::GamepadBindings())
		{
			const XrAction a = action_named(b.action);
			if (a == XR_NULL_HANDLE)
				continue;
			XrPath path = XR_NULL_PATH;
			if (XR_FAILED(xrStringToPath(instance, b.path.c_str(), &path)))
				return;
			bindings.push_back({a, path});
			(b.path.find("/output/") != std::string::npos ? outputs : input_count)++;
		}
		XrPath profile = XR_NULL_PATH;
		if (XR_FAILED(xrStringToPath(instance, SeatInput::kGamepadProfile, &profile)))
			return;
		XrInteractionProfileSuggestedBinding sb = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
		sb.interactionProfile = profile;
		sb.countSuggestedBindings = static_cast<u32>(bindings.size());
		sb.suggestedBindings = bindings.data();
		m_gamepad_suggested = XR_SUCCEEDED(xrSuggestInteractionProfileBindings(instance, &sb));
		if (m_gamepad_suggested && input_count == 0)
			Console.WriteLn("(VR) Gamepad rumble: suggested %u rumble outputs for %s (no gamepad input).",
				static_cast<unsigned>(bindings.size()), SeatInput::kGamepadProfile);
		else if (m_gamepad_suggested)
			Console.WriteLn("(VR) Headset pad: player 1 suggested %u gamepad inputs and %u rumble outputs for %s (one suggestion).",
				input_count, outputs, SeatInput::kGamepadProfile);
		else
		{
			Console.Warning("(VR) Gamepad rumble: the runtime rejected %s; game rumble goes to the hand controllers only.",
				SeatInput::kGamepadProfile);
			if (input_count != 0)
				Console.Warning("(VR) Headset pad: the runtime rejected %s; player 1 has no headset pad this session.",
					SeatInput::kGamepadProfile);
		}
	}

	void VRInput::CheckGamepad(XrInstance instance, XrSession session)
	{
		bool active = false;
		m_gamepad_profile.clear();
		if (m_gamepad_suggested && m_gamepad_path != XR_NULL_PATH)
		{
			XrInteractionProfileState state = {XR_TYPE_INTERACTION_PROFILE_STATE};
			char buf[XR_MAX_PATH_LENGTH] = {};
			u32 len = 0;
			if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(session, m_gamepad_path, &state)) &&
				state.interactionProfile != XR_NULL_PATH &&
				XR_SUCCEEDED(xrPathToString(instance, state.interactionProfile, sizeof(buf), &len, buf)))
			{
				m_gamepad_profile.assign(buf, len > 0 ? len - 1 : 0);
				active = m_gamepad_profile == SeatInput::kGamepadProfile;
			}
		}
		m_gamepad_present = active;
		SeatInput::SetGamepadActive(0, active);
		if (static_cast<int>(active) != m_gamepad_logged)
		{
			m_gamepad_logged = static_cast<int>(active);
			Console.WriteLn("(VR) Gamepad rumble: player 1's gamepad %s; the game's rumble goes to %s.",
				active ? "is active" : "is not active", active ? "the hand controllers and the gamepad" : "the hand controllers");
		}
	}

	void VRInput::FillHeadsetPad(XrSession session, bool actions_active)
	{
		namespace FL = PadXR::HeadsetPad::Fill;
		FL::Raw raw;
		if (session != XR_NULL_HANDLE && m_gamepad_inputs[0] != XR_NULL_HANDLE)
		{
			for (size_t i = 0; i < FL::kInputCount; i++)
			{
				XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
				gi.action = m_gamepad_inputs[i];
				if (FL::InputDefs()[i].analog)
				{
					XrActionStateFloat st = {XR_TYPE_ACTION_STATE_FLOAT};
					if (XR_SUCCEEDED(xrGetActionStateFloat(session, &gi, &st)))
					{
						raw.active[i] = st.isActive == XR_TRUE;
						raw.value[i] = st.currentState;
					}
				}
				else
				{
					XrActionStateBoolean st = {XR_TYPE_ACTION_STATE_BOOLEAN};
					if (XR_SUCCEEDED(xrGetActionStateBoolean(session, &gi, &st)))
					{
						raw.active[i] = st.isActive == XR_TRUE;
						raw.value[i] = st.currentState == XR_TRUE ? 1.0f : 0.0f;
					}
				}
			}
		}
		const FL::Result r = FL::Decide(session != XR_NULL_HANDLE && m_gamepad_present, actions_active, raw);
		FL::Apply(0, r);
		if (const std::string line = FL::LogLineIfChanged(1, r.set, m_gamepad_profile, &m_headset_pad_logged); !line.empty())
			Console.WriteLn("%s", line.c_str());
	}

	void VRInput::ApplyGamepadHaptic(int motor, float duration_seconds, float amplitude)
	{
		if (motor < 0 || motor >= 2 || m_gamepad_haptic[motor] == XR_NULL_HANDLE || !m_attached || !XRSession::IsSessionRunning())
			return;
		XrHapticVibration vibration = {XR_TYPE_HAPTIC_VIBRATION};
		vibration.duration = static_cast<XrDuration>(duration_seconds * 1'000'000'000.0);
		vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
		vibration.amplitude = std::clamp(amplitude, 0.f, 1.f);
		XrHapticActionInfo action_info = {XR_TYPE_HAPTIC_ACTION_INFO};
		action_info.action = m_gamepad_haptic[motor];
		action_info.subactionPath = XR_NULL_PATH;
		xrApplyHapticFeedback(XRSession::GetSession(), &action_info, reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
	}

	void VRInput::StopGamepadHaptic(int motor)
	{
		if (motor < 0 || motor >= 2 || m_gamepad_haptic[motor] == XR_NULL_HANDLE || !m_attached || !XRSession::IsSessionRunning())
			return;
		XrHapticActionInfo action_info = {XR_TYPE_HAPTIC_ACTION_INFO};
		action_info.action = m_gamepad_haptic[motor];
		action_info.subactionPath = XR_NULL_PATH;
		xrStopHapticFeedback(XRSession::GetSession(), &action_info);
	}

	bool VRInput::Update(XrTime display_time)
	{
		if (m_action_set == XR_NULL_HANDLE || !m_attached)
			return false;

		const XrSession session = XRSession::GetSession();
		if (session == XR_NULL_HANDLE || !XRSession::IsSessionRunning())
		{
			PublishNeutralIfActive();
			FillHeadsetPad(XR_NULL_HANDLE, false);
			return false;
		}

		const XrActiveActionSet active_sets[2] = {{m_action_set, XR_NULL_PATH}, {m_padxr_set, XR_NULL_PATH}};
		XrActionsSyncInfo sync_info = {XR_TYPE_ACTIONS_SYNC_INFO};
		sync_info.countActiveActionSets = m_padxr_set != XR_NULL_HANDLE ? 2u : 1u;
		sync_info.activeActionSets = active_sets;
		const XrResult sync_result = xrSyncActions(session, &sync_info);
		if (!CheckXR(sync_result, "xrSyncActions"))
		{
			PublishNeutralIfActive();
			FillHeadsetPad(XR_NULL_HANDLE, false);
			return false;
		}
		const bool actions_active = sync_result == XR_SUCCESS;
		if (m_last_actions_active != static_cast<int>(actions_active))
		{
			m_last_actions_active = static_cast<int>(actions_active);
			Console.WriteLn("(VR) Controller actions %s (session %sfocused).",
				actions_active ? "active" : "inactive", actions_active ? "" : "not ");
		}

		if (m_profile_schedule.Due(s_profile_changed.exchange(false, std::memory_order_acq_rel),
				actions_active && m_last_actions_active_for_profile != 1))
			LogInteractionProfileIfChanged(XRSession::GetInstance(), session);
		m_last_actions_active_for_profile = actions_active ? 1 : 0;
		FillHeadsetPad(session, actions_active);

		const XrTime time = display_time;

		VRInputSnapshot snapshot;
		snapshot.actions_active = actions_active;
		bool located = true;
		for (int hand = 0; hand < HAND_COUNT; ++hand)
			located = ReadHand(session, hand, time, &snapshot.hands[hand]) && located;
		for (int hand = 0; hand < HAND_COUNT; ++hand)
			snapshot.hand_profile[hand] = PA::ClassifyProfile(m_profile_names[hand]);
		for (int hand = 0; hand < HAND_COUNT; ++hand)
			ReadRuntimeHand(session, hand, time, &m_runtime_hands[hand]);

		if (time != 0 && m_view_space != XR_NULL_HANDLE)
		{
			XrSpaceLocation head_location = {XR_TYPE_SPACE_LOCATION};
			if (XR_SUCCEEDED(xrLocateSpace(m_view_space, XRSession::GetSpace(), time, &head_location)))
			{
				constexpr XrSpaceLocationFlags POSE_VALID =
					XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
				if ((head_location.locationFlags & POSE_VALID) == POSE_VALID)
				{
					CopyPose(head_location.pose, &snapshot.head_pose);
					snapshot.head_pose.valid = true;
				}
			}
			else
			{
				located = false;
			}
		}

		if (!located && !m_locate_warned)
		{
			m_locate_warned = true;
			if (time == 0)
			{
				Console.Warning("(VR) Input update without a display time; poses are published invalid, "
								"buttons/axes stay live. Logged once.");
			}
			else
			{
				Console.Warning("(VR) xrLocateSpace failed (time %lld); poses will be published invalid "
								"until it recovers. Logged once.",
					static_cast<long long>(time));
			}
		}

		PA::ActionState padxr;
		padxr.active = actions_active && m_padxr_set != XR_NULL_HANDLE;
		ReadPadXR(session, &padxr);
		PublishSnapshot(PA::CoreSnapshotToPublish(snapshot, padxr), padxr);
		return true;
	}

	void VRInput::TriggerHaptic(int hand, float duration_seconds, float frequency_hz, float amplitude)
	{
		if (m_haptic == XR_NULL_HANDLE || !m_attached || !XRSession::IsSessionRunning())
			return;
		if (hand < 0 || hand >= HAND_COUNT)
			return;

		XrHapticVibration vibration = {XR_TYPE_HAPTIC_VIBRATION};
		vibration.duration = duration_seconds > 0.f ?
								 static_cast<XrDuration>(duration_seconds * 1'000'000'000.0) :
								 XR_MIN_HAPTIC_DURATION;
		vibration.frequency = frequency_hz > 0.f ? frequency_hz : XR_FREQUENCY_UNSPECIFIED;
		vibration.amplitude = std::clamp(amplitude, 0.f, 1.f);

		XrHapticActionInfo action_info = {XR_TYPE_HAPTIC_ACTION_INFO};
		action_info.action = m_haptic;
		action_info.subactionPath = m_hand_paths[hand];

		xrApplyHapticFeedback(XRSession::GetSession(), &action_info,
			reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
	}

	void VRInput::StopHaptic(int hand)
	{
		if (m_haptic == XR_NULL_HANDLE || !m_attached || !XRSession::IsSessionRunning())
			return;
		if (hand < 0 || hand >= HAND_COUNT)
			return;

		XrHapticActionInfo action_info = {XR_TYPE_HAPTIC_ACTION_INFO};
		action_info.action = m_haptic;
		action_info.subactionPath = m_hand_paths[hand];

		xrStopHapticFeedback(XRSession::GetSession(), &action_info);
	}

	namespace XRInput
	{
		namespace
		{
			VRInput s_input;
			constexpr float kHapticPulseSeconds = SeatInput::kLevelPulseSeconds;

			PA::EventMachine s_events;

			void StepPadXREvents()
			{
				const PA::ActionState state = GetPadXRActionState();
				const bool live = state.generation != 0 && !state.stale && state.active;
				const std::int64_t now_ms =
					std::chrono::duration_cast<std::chrono::milliseconds>(SnapshotNow().time_since_epoch()).count();
				const std::uint32_t events = s_events.Step(HandTracking::SystemForEvents(state, HandTracking::SystemHeld()), live, s_ui_open.load(std::memory_order_acquire), now_ms);
				if (events == PA::EventNone)
					return;
				for (const std::uint32_t e : {PA::EventMenuOpen, PA::EventMenuClose, PA::EventRecentre})
				{
					if (!(events & e))
						continue;
					Console.WriteLn("(VR) PadXR: %s", PA::EventName(e));
					if (!s_ui_open_reported.load(std::memory_order_acquire) && e != PA::EventRecentre)
						s_ui_open.store(e == PA::EventMenuOpen, std::memory_order_release);
				}
				s_padxr_events.fetch_or(events, std::memory_order_acq_rel);
			}
		}

		static void FirePulse(int hand, float amplitude, float seconds, u8 locus)
		{
			s_input.TriggerHaptic(hand, seconds, 0.f, amplitude);
			GloveHaptics::Send(hand, locus, amplitude, seconds);
		}

		bool Initialize()
		{
			SeatInput::StartPlayerOneSession();
			s_events.Reset();
			s_padxr_events.store(0, std::memory_order_relaxed);
			return s_input.Initialize();
		}

		void Update(XrTime display_time)
		{
			if (!s_input.IsInitialized())
				return;
			s_input.Update(display_time);
			HandTracking::Update(display_time);
			StepPadXREvents();


			for (int hand = 0; hand < 2; ++hand)
			{
				const SeatInput::HandFrame f = SeatInput::TakeHandFrame(0, hand);
				if (f.level > 0.f)
					s_input.TriggerHaptic(hand, kHapticPulseSeconds, 0.f, f.level);
				else if (f.stop)
					s_input.StopHaptic(hand);

				if (f.pulse)
				{
					FirePulse(hand, f.pulse_amplitude, f.pulse_seconds, f.pulse_locus);
				}
			}
			const SeatInput::GamepadFrame pad = SeatInput::TakeGamepadFrame(0);
			for (int motor = 0; motor < 2; ++motor)
			{
				if (pad.level[motor] > 0.f)
					s_input.ApplyGamepadHaptic(motor, kHapticPulseSeconds, pad.level[motor]);
				else if (pad.stop[motor])
					s_input.StopGamepadHaptic(motor);
			}
		}

		void Shutdown()
		{
			s_input.Shutdown();
			SeatInput::EndPlayerOneSession();
		}

		bool IsInitialized()
		{
			return s_input.IsInitialized();
		}

		std::string CurrentInteractionProfile(int hand)
		{
			return s_input.IsInitialized() ? s_input.ProfileName(hand) : std::string();
		}


		HandTracking::RuntimeHand RuntimeHandState(int hand)
		{
			return s_input.IsInitialized() ? s_input.RuntimeHandAt(hand) : HandTracking::RuntimeHand{};
		}

		void QueueHaptic(int hand, float amplitude)
		{
			if (hand < 0 || hand >= 2)
				return;
			if (!std::isfinite(amplitude))
				amplitude = 0.f;
			const int permille = static_cast<int>(std::lround(std::clamp(amplitude, 0.f, 1.f) * 1000.f));
			SeatSlot& s = s_seat_slots[0];
			std::lock_guard lock{s.mutex};
			s.bound[hand] = static_cast<float>(permille) / 1000.f;
		}

		void QueuePulse(int hand, float amplitude, float seconds, u8 locus)
		{
			if (hand < 0 || hand >= 2)
				return;
			const long long packed = PackPulse(amplitude, seconds, locus);
			SeatSlot& s = s_seat_slots[0];
			const auto now = SnapshotNow();
			u64 late_before = 0, late_after = 0;
			long long late_by_ms = 0;
			{
				std::lock_guard lock{s.mutex};
				late_before = s.counts.dropped_late;
				SeatInput::QueuePulseLocked(s, hand, packed, now, false);
				late_after = s.counts.dropped_late;
				late_by_ms = s.last_late_by_ms;
			}
			if (late_after != late_before)
				SeatInput::SayPlayerOneLateDrop(late_by_ms);
		}





		void SetFrameControllerExtensionEnabled(bool enabled)
		{
			s_frame_extension_enabled = enabled;
		}

		void SetHandInteractionExtensionEnabled(bool enabled)
		{
			s_hand_interaction_enabled = enabled;
		}

		void NoteInteractionProfileChanged()
		{
			s_profile_changed.store(true, std::memory_order_release);
		}

		std::uint32_t TakePadXREvents()
		{
			return s_padxr_events.exchange(0, std::memory_order_acq_rel);
		}

		void NoteUiOpen(bool open)
		{
			s_ui_open_reported.store(true, std::memory_order_release);
			s_ui_open.store(open, std::memory_order_release);
		}




		s64 InputClockMs()
		{
			return static_cast<s64>(std::chrono::duration_cast<std::chrono::milliseconds>(SnapshotNow().time_since_epoch()).count());
		}

		void HeadsetPadSessionGate(bool session_running)
		{
			PadXR::HeadsetPad::SessionGate(0, session_running);
		}
	}
}
