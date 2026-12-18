// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRSnapTurn.h"

#include "VR/GuestRam.h"
#include "VR/SnapTurnFade.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace VR::PadXR::SnapTurn
{
	namespace
	{
		constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
		std::atomic<int> s_pending{0};
		std::atomic<int> s_angle{kDefaultDeg};
		std::atomic<bool> s_override{false};

		constexpr float kFitSlack = 1.0e-4f;
		bool Narrower(float half, float step)
		{
			return half * (1.0f + kFitSlack) < step;
		}

		int ClampTooNarrow(const ProfileDB::CameraProfile& cam, float deg)
		{
			const int target = TargetOp(cam);
			for (size_t i = 0; i < cam.writes.size(); i++)
			{
				const ProfileDB::CameraWriteOp& op = cam.writes[i];
				if (op.source != ProfileDB::CameraSource::HeadYaw)
					continue;
				if (std::isfinite(op.clamp_min) && std::isfinite(op.clamp_max) &&
					Narrower((op.clamp_max - op.clamp_min) * 0.5f, std::fabs(StepWordUnits(op, 1, deg))))
					return 1;
			}
			(void)target;
			for (const ProfileDB::CameraMatrixOp& op : cam.matrix_writes)
			{
				if (std::isfinite(op.yaw_min_deg) && std::isfinite(op.yaw_max_deg) &&
					Narrower((op.yaw_max_deg - op.yaw_min_deg) * 0.5f, deg))
					return 2;
			}
			return 0;
		}
	}

	int Poll(float x, bool active, State& st)
	{
		if (!std::isfinite(x))
			x = 0.0f;
		const float mag = std::fabs(x);
		if (mag < kRearmBelow)
		{
			st.armed = true;
			return 0;
		}
		if (!active)
		{
			st.armed = false;
			return 0;
		}
		if (!st.armed || mag < kFlickAt)
			return 0;
		st.armed = false;
		return x > 0.0f ? +1 : -1;
	}

	float PadX(u8 byte) { return static_cast<float>(static_cast<int>(byte) - 0x7F) / 127.5f; }

	int PollBoth(float hand_x, float pad_x, bool active, State& st)
	{
		if (!std::isfinite(hand_x))
			hand_x = 0.0f;
		if (!std::isfinite(pad_x))
			pad_x = 0.0f;
		return Poll(std::fabs(pad_x) > std::fabs(hand_x) ? pad_x : hand_x, active, st);
	}

	float HandX(const VRInputSnapshot& s, bool pad_motion_on)
	{
		if (!pad_motion_on || s.hand_profile[VRInputSnapshot::RIGHT] != VRInputSnapshot::HandProfile::Controller)
			return 0.0f;
		const float x = s.hands[VRInputSnapshot::RIGHT].thumbstick_x;
		return std::isfinite(x) ? x : 0.0f;
	}

	Decision Decide(float hand_x, u8 pad_rx, bool applies, State& st)
	{
		Decision d;
		d.step = PollBoth(hand_x, PadX(pad_rx), applies, st);
		d.own_stick = applies;
		return d;
	}

	bool Applies(bool profile_on, ProfileDB::PadMotionRightStick right_stick, u32 seat, bool head_driven)
	{
		return profile_on && right_stick == ProfileDB::PadMotionRightStick::Auto && seat == 0 && head_driven;
	}

	bool Wanted(bool profile_on, ProfileDB::PadMotionRightStick right_stick)
	{
		return profile_on && right_stick == ProfileDB::PadMotionRightStick::Auto;
	}

	bool HeadDrives(bool head_look, bool lever, bool world_projection)
	{
		(void)lever;
		(void)world_projection;
		return head_look;
	}

	u8 WiderStick(u8 a, u8 b)
	{
		return std::abs(static_cast<int>(b) - 0x7F) > std::abs(static_cast<int>(a) - 0x7F) ? b : a;
	}

	void CameraVsync::Begin(int taken)
	{
		pending = taken;
		steps = 0;
		op = -1;
	}

	void CameraVsync::Arm(bool camera_armed, bool ui_owns_input, int target_op)
	{
		steps = Consume(pending, camera_armed, ui_owns_input);
		op = target_op;
	}

	int CameraVsync::TakeFor(int op_index)
	{
		if (op_index != op)
			return 0;
		return std::exchange(steps, 0);
	}

	int Consume(int pending, bool camera_armed, bool ui_owns_input)
	{
		return (camera_armed && !ui_owns_input) ? pending : 0;
	}

	int TargetOp(const ProfileDB::CameraProfile& cam)
	{
		for (size_t i = 0; i < cam.writes.size(); i++)
		{
			const ProfileDB::CameraWriteOp& op = cam.writes[i];
			if (op.compose == ProfileDB::CameraCompose::Delta && op.source == ProfileDB::CameraSource::HeadYaw)
				return static_cast<int>(i);
		}
		return -1;
	}

	float StepWordUnits(const ProfileDB::CameraWriteOp& op, int steps)
	{
		return StepWordUnits(op, steps, kStepDeg);
	}

	float StepWordUnits(const ProfileDB::CameraWriteOp& op, int steps, float deg)
	{
		return static_cast<float>(-steps) * deg * kDegToRad * op.axis_sign * op.scale;
	}

	const char* Refusal(const std::optional<ProfileDB::CameraProfile>& cam, ProfileDB::PadMotionRightStick right_stick)
	{
		if (right_stick == ProfileDB::PadMotionRightStick::Game)
			return "rightStick: game gives the right stick to the game";
		if (right_stick == ProfileDB::PadMotionRightStick::None)
			return "rightStick: none gives the right stick to nothing, so snap turn would never fire";
		if (!cam.has_value())
			return "no camera: block (snap turn needs a head-driven camera)";
		const int target = TargetOp(*cam);
		if (target < 0)
			return "no head-driven camera write for the step (snap turn needs a `compose: delta` head_yaw write)";
		switch (ClampTooNarrow(*cam, kStepDeg))
		{
			case 1: return "a head_yaw write clamps the yaw to a window narrower than the 45 degree step";
			case 2: return "a matrix op's yawMin..yawMax window is narrower than the 45 degree step";
			default: break;
		}
		return nullptr;
	}

	Gate ReadGate(MemoryInterface* mem, const std::vector<ProfileDB::CameraGuard>& when)
	{
		if (when.empty())
			return Gate::Hold;
		if (!mem)
			return Gate::Unreadable;
		for (const ProfileDB::CameraGuard& g : when)
			if (g.is_chain && !GuestRam::WalkChain(*mem, g.pointer_addr, g.deref_offsets).has_value())
				return Gate::Unreadable;
		return GuestRam::GuardListPass(*mem, when) ? Gate::Hold : Gate::Closed;
	}

	GatedDecision DecideGated(float hand_x, u8 pad_rx, bool applies, Gate gate, State& st)
	{
		GatedDecision g;
		const bool hold = gate == Gate::Hold;
		g.d = Decide(hand_x, pad_rx, applies && hold, st);
		g.drop_pending = !hold;
		return g;
	}

	const char* GateChangeLine(Gate prev, Gate now)
	{
		if (prev == now)
			return nullptr;
		switch (now)
		{
			case Gate::Hold:
				return "snapTurn on seat 0 applies again: its snapTurnWhen gates hold";
			case Gate::Closed:
				return "snapTurn on seat 0 stands down: a snapTurnWhen gate does not hold; the game reads the right stick";
			case Gate::Unreadable:
				return "snapTurn on seat 0 stands down: its snapTurnWhen gates cannot be read (no guest memory, or a "
					   "pointer chain does not resolve); the game reads the right stick";
		}
		return nullptr;
	}

	bool IsAngleChoice(int deg)
	{
		for (const int c : kAngleChoices)
			if (c == deg)
				return true;
		return false;
	}

	GatedDecision DecideStyled(float hand_x, u8 pad_rx, bool applies, Gate gate, PadTurn pad, State& st)
	{
		switch (pad)
		{
			case PadTurn::Snap:
				return DecideGated(hand_x, pad_rx, applies, gate, st);
			case PadTurn::Smooth:
			{
				const u8 polled = u8{0x7F};
				GatedDecision g = DecideGated(hand_x, polled, applies, gate, st);
				g.d.own_stick = false;
				return g;
			}
			case PadTurn::Controller:
			{
				GatedDecision c = DecideGated(hand_x, pad_rx, false, gate, st);
				c.drop_pending = true;
				return c;
			}
		}
		return DecideGated(hand_x, pad_rx, applies, gate, st);
	}

	bool SecondPadOwned(bool applies, Gate gate, PadTurn pad)
	{
		switch (pad)
		{
			case PadTurn::Snap:
				return applies && gate == Gate::Hold;
			case PadTurn::Smooth:
				return false;
			case PadTurn::Controller:
				return false;
		}
		return applies && gate == Gate::Hold;
	}

	OptionChange TrackOption(std::optional<TurnOption>& last, const TurnOption& now, State& st)
	{
		OptionChange c;
		const bool changed = !last.has_value() || last->pad != now.pad || last->deg != now.deg;
		c.log = changed;
		if (changed && last.has_value())
		{
			st = {};
			c.drop_pending = true;
		}
		last = now;
		return c;
	}

	std::string OptionLine(const TurnOption& o)
	{
		std::string s;
		switch (o.pad)
		{
			case PadTurn::Snap: s = "snapTurn option: a gamepad's right stick is snap turn"; break;
			case PadTurn::Smooth:
				s = "snapTurn option: a gamepad's right stick is the game's own smooth turning (the VR controller's stick still snaps)";
				break;
			case PadTurn::Controller:
				s = "snapTurn option: the right stick is the controller (a gamepad's and the VR controller's): while it moves it "
					"steers the game's view as the flat game does and the head adds nothing";
				break;
		}
		s += "; a snap turn step is " + std::to_string(o.deg) + " degrees";
		if (o.pad_unknown)
			s += "; the stored PadXRGamepadTurn is not snap or smooth, so snap is used";
		if (o.deg_unknown)
			s += "; the stored PadXRSnapTurnDegrees is not 30, 45, 60 or 90, so 45 is used";
		return s;
	}

	AngleChoice AngleFor(const ProfileDB::CameraProfile& cam, int chosen)
	{
		AngleChoice a;
		if (!IsAngleChoice(chosen))
			return a;
		if (ClampTooNarrow(cam, static_cast<float>(chosen)) != 0)
		{
			a.refused = true;
			return a;
		}
		a.deg = static_cast<float>(chosen);
		return a;
	}

	bool TrackMoved(float mag, bool live, MovedState& st)
	{
		if (!std::isfinite(mag))
			mag = 0.0f;
		if (!live)
		{
			st = {};
			return false;
		}
		if (mag >= kMovedAt)
		{
			st.moved = true;
			st.quiet = 0;
		}
		else if (st.moved)
		{
			if (mag < kRestBelow)
			{
				if (++st.quiet >= kRestHoldOff)
					st = {};
			}
			else
				st.quiet = 0;
		}
		return st.moved;
	}

	float StickMag(u8 x, u8 y) { return std::min(1.0f, std::max(std::fabs(PadX(x)), std::fabs(PadX(y)))); }

	float HandMag(const VRInputSnapshot& s, bool pad_motion_on)
	{
		if (!pad_motion_on || s.hand_profile[VRInputSnapshot::RIGHT] != VRInputSnapshot::HandProfile::Controller)
			return 0.0f;
		const float x = s.hands[VRInputSnapshot::RIGHT].thumbstick_x, y = s.hands[VRInputSnapshot::RIGHT].thumbstick_y;
		return std::min(1.0f, std::max(std::isfinite(x) ? std::fabs(x) : 0.0f, std::isfinite(y) ? std::fabs(y) : 0.0f));
	}

	bool HandStickToGame(PadTurn pad, bool applies, Gate gate)
	{
		if (!applies)
			return false;
		if (pad == PadTurn::Controller)
			return true;
		return gate != Gate::Hold;
	}

	void PublishOverride(bool moved) { s_override.store(moved, std::memory_order_relaxed); }

	bool TakeOverride() { return s_override.exchange(false, std::memory_order_relaxed); }

	void PublishAngle(int deg) { s_angle.store(IsAngleChoice(deg) ? deg : kDefaultDeg, std::memory_order_relaxed); }

	int AngleNow() { return s_angle.load(std::memory_order_relaxed); }

	static s64 FadeNowNs()
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	void Publish(int steps) { PublishAt(steps, FadeNowNs()); }
	int Take() { return TakeAt(FadeNowNs()); }
	int Drop() { return DropAt(FadeNowNs()); }

	void PublishAt(int steps, s64 now_ns)
	{
		if (steps == 0)
			return;
		if (VR::SnapTurnFade::Seat(0).Hold(steps, now_ns))
			return;
		int cur = s_pending.load(std::memory_order_relaxed);
		while (!s_pending.compare_exchange_weak(cur, std::clamp(cur + steps, -kMaxPending, kMaxPending),
			std::memory_order_relaxed))
		{
		}
	}

	int TakeAt(s64 now_ns)
	{
		const int held = VR::SnapTurnFade::Seat(0).TakeDue(now_ns);
		return std::clamp(s_pending.exchange(0, std::memory_order_relaxed) + held, -kMaxPending, kMaxPending);
	}

	int DropAt(s64 now_ns)
	{
		VR::SnapTurnFade::Seat(0).Cancel(now_ns);
		return s_pending.exchange(0, std::memory_order_relaxed);
	}
}
