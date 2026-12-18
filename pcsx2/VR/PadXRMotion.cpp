// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRMotion.h"

#include <algorithm>
#include <cmath>

namespace VR::PadXR::Motion
{
	Settings Resolve(bool switch_on, const ProfileDB::PadXRProfile* block)
	{
		Settings s;
		s.enabled = switch_on;
		if (block)
		{
			s.from_profile = true;
			if (block->pad_motion.has_value())
				s.enabled = switch_on && *block->pad_motion;
			if (block->dpad.has_value())
				s.dpad = *block->dpad;
			if (block->right_stick.has_value())
				s.right_stick = *block->right_stick;
			s.snap_turn = block->snap_turn;
		}
		return s;
	}

	void Deadzone(float x, float y, float* ox, float* oy)
	{
		if (!std::isfinite(x))
			x = 0.0f;
		if (!std::isfinite(y))
			y = 0.0f;
		x = std::clamp(x, -1.0f, 1.0f);
		y = std::clamp(y, -1.0f, 1.0f);
		const float mag = std::sqrt(x * x + y * y);
		if (mag < kStickDeadzone)
		{
			*ox = *oy = 0.0f;
			return;
		}
		const float scaled = std::min(1.0f, (mag - kStickDeadzone) / (1.0f - kStickDeadzone));
		*ox = x / mag * scaled;
		*oy = y / mag * scaled;
	}

	u16 InputMask(const VRInputSnapshot& s)
	{
		const VRHandState& l = s.hands[VRInputSnapshot::LEFT];
		const VRHandState& r = s.hands[VRInputSnapshot::RIGHT];
		u16 m = 0;
		const auto set = [&m](int i, bool on) { m |= on ? static_cast<u16>(1u << i) : u16{0}; };
		set(0, l.a || r.a);
		set(1, l.b || r.b);
		set(2, l.x || r.x);
		set(3, l.y || r.y);
		set(4, l.trigger >= kPressAt);
		set(5, r.trigger >= kPressAt);
		set(6, l.grip >= kPressAt);
		set(7, r.grip >= kPressAt);
		set(8, l.thumbstick_click);
		set(9, r.thumbstick_click);
		float x, y;
		Deadzone(l.thumbstick_x, l.thumbstick_y, &x, &y);
		set(10, x != 0.0f || y != 0.0f);
		Deadzone(r.thumbstick_x, r.thumbstick_y, &x, &y);
		set(11, x != 0.0f || y != 0.0f);
		return m;
	}

	namespace
	{
		u8 PressureOf(float v)
		{
			if (!std::isfinite(v))
				return 0;
			return static_cast<u8>(std::clamp(static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)), 0, 255));
		}

		void Press(Frame& f, int bit, u8 pressure)
		{
			f.hold |= static_cast<u16>(1u << bit);
			f.pressure_mask |= static_cast<u16>(1u << bit);
			f.pressure[bit] = std::max(f.pressure[bit], pressure);
		}

		void Stick(Frame& f, Axis a, float v)
		{
			if (v == 0.0f)
				return;
			f.stick_mask |= static_cast<u8>(1u << static_cast<int>(a));
			f.stick[static_cast<size_t>(a)] = v;
		}
	}

	Frame Map(const VRInputSnapshot& s, const Settings& c, const PadState& p, ChordLatch& latch)
	{
		Frame f;
		if (!c.enabled)
		{
			latch = ChordLatch{};
			return f;
		}
		static const VRHandState kAtRest{};
		const auto controller = [&s](int h) {
			return s.hand_profile[static_cast<size_t>(h)] == VRInputSnapshot::HandProfile::Controller;
		};
		const VRHandState& l = controller(VRInputSnapshot::LEFT) ? s.hands[VRInputSnapshot::LEFT] : kAtRest;
		const VRHandState& r = controller(VRInputSnapshot::RIGHT) ? s.hands[VRInputSnapshot::RIGHT] : kAtRest;
		const bool a = l.a || r.a, b = l.b || r.b, x = l.x || r.x, y = l.y || r.y;
		const auto to = [&c](MapInput in) { return c.map[static_cast<size_t>(in)]; };
		const auto press_to = [&f](s8 target, u8 pressure) {
			if (target >= 0 && target < kButtonBits)
				Press(f, target, pressure);
		};

		const bool chord_xy = to(MapInput::ChordXY) != kToNothing, chord_ab = to(MapInput::ChordAB) != kToNothing;
		if (chord_xy && x && y)
			latch.start = true;
		else if (!chord_xy || (!x && !y))
			latch.start = false;
		if (chord_ab && a && b)
			latch.select = true;
		else if (!chord_ab || (!a && !b))
			latch.select = false;
		const bool start_eats = latch.start, select_eats = latch.select;
		if (chord_xy && x && y)
			press_to(to(MapInput::ChordXY), 0xFF);
		if (chord_ab && a && b)
			press_to(to(MapInput::ChordAB), 0xFF);

		const s8 bit_a = to(MapInput::A), bit_b = to(MapInput::B);
		if (a && !select_eats)
			press_to(bit_a, 0xFF);
		if (b && !select_eats)
			press_to(bit_b, 0xFF);
		if (x && !start_eats)
			press_to(to(MapInput::X), 0xFF);
		if (y && !start_eats)
			press_to(to(MapInput::Y), 0xFF);

		const VRHandState* hand[2] = {&l, &r};
		for (int h = 0; h < 2; h++)
		{
			const float value[2] = {hand[h]->grip, hand[h]->trigger};
			const u8 bit[2] = {kOwnGrip, kOwnTrigger};
			for (int k = 0; k < 2; k++)
			{
				if (p.owned[h] & bit[k])
					latch.owned[h] |= bit[k];
				else if (!(value[k] >= kPressAt))
					latch.owned[h] &= static_cast<u8>(~bit[k]);
			}
		}
		const std::array<u8, 2> dropped = latch.owned;
		const auto sends = [&dropped](int h, u8 input) { return !(dropped[h] & input); };
		if (l.grip >= kPressAt && sends(VRInputSnapshot::LEFT, kOwnGrip))
			press_to(to(MapInput::LeftGrip), PressureOf(l.grip));
		if (r.grip >= kPressAt && sends(VRInputSnapshot::RIGHT, kOwnGrip))
			press_to(to(MapInput::RightGrip), PressureOf(r.grip));
		if (l.trigger >= kPressAt && sends(VRInputSnapshot::LEFT, kOwnTrigger))
			press_to(to(MapInput::LeftTrigger), PressureOf(l.trigger));
		if (r.trigger >= kPressAt && sends(VRInputSnapshot::RIGHT, kOwnTrigger))
			press_to(to(MapInput::RightTrigger), PressureOf(r.trigger));
		if (l.thumbstick_click)
			press_to(to(MapInput::LeftStickClick), 0xFF);
		if (r.thumbstick_click)
			press_to(to(MapInput::RightStickClick), 0xFF);

		const auto drive = [&](const VRHandState& hs, s8 target) {
			float sx, sy;
			Deadzone(hs.thumbstick_x, hs.thumbstick_y, &sx, &sy);
			if (target == kToLeftStick)
			{
				const bool dpad = c.dpad == ProfileDB::PadMotionDpad::LeftStick ||
								  (c.dpad == ProfileDB::PadMotionDpad::Auto && !p.analog);
				if (dpad && !p.player_stick[0])
				{
					const float rx = std::isfinite(hs.thumbstick_x) ? hs.thumbstick_x : 0.0f;
					const float ry = std::isfinite(hs.thumbstick_y) ? hs.thumbstick_y : 0.0f;
					if (sx != 0.0f || sy != 0.0f)
					{
						if (ry >= kDpadAt)
							Press(f, Bit::Up, 0xFF);
						if (ry <= -kDpadAt)
							Press(f, Bit::Down, 0xFF);
						if (rx >= kDpadAt)
							Press(f, Bit::Right, 0xFF);
						if (rx <= -kDpadAt)
							Press(f, Bit::Left, 0xFF);
					}
				}
				else
				{
					Stick(f, Axis::LX, sx);
					Stick(f, Axis::LY, -sy);
				}
			}
			else if (target == kToRightStick)
			{
				const bool right =
					c.right_stick == ProfileDB::PadMotionRightStick::Game ||
					(c.right_stick == ProfileDB::PadMotionRightStick::Auto && (!p.head_driven || p.right_to_game));
				if (right)
				{
					Stick(f, Axis::RX, sx);
					Stick(f, Axis::RY, -sy);
				}
			}
		};
		drive(l, to(MapInput::LeftStick));
		drive(r, to(MapInput::RightStick));
		return f;
	}

	std::span<const MapRow> MapTable()
	{
		using I = Input;
		constexpr auto btn = [](Input in, int bit) { return MapRow{in, Input::None, bit, -1, MapNote::None}; };
		constexpr auto chord = [](Input a, Input b, int bit) { return MapRow{a, b, bit, -1, MapNote::None}; };
		constexpr auto stick = [](Input in, int which, MapNote note) { return MapRow{in, Input::None, -1, which, note}; };
		static constexpr MapRow kRows[] = {
			btn(I::A, Bit::Cross),
			btn(I::B, Bit::Circle),
			btn(I::X, Bit::Square),
			btn(I::Y, Bit::Triangle),
			btn(I::LeftGrip, Bit::L1),
			btn(I::RightGrip, Bit::R1),
			btn(I::LeftTrigger, Bit::L2),
			btn(I::RightTrigger, Bit::R2),
			btn(I::LeftStickClick, Bit::L3),
			btn(I::RightStickClick, Bit::R3),
			chord(I::X, I::Y, Bit::Start),
			chord(I::A, I::B, Bit::Select),
			stick(I::LeftStick, 0, MapNote::DpadInDigitalMode),
			stick(I::RightStick, 1, MapNote::NotWhileHeadDrives),
		};
		return kRows;
	}

	const MemberDesc& Desc()
	{
		static const MemberDesc d = [] {
			MemberDesc m;
			m.id = kKind;
			m.kind = kKind;
			m.primitives = Prim::R1Source | Prim::R7Output | Prim::R11Seat;
			m.needs = {Need::Controllers, 0, 0, 0};
			m.res[static_cast<size_t>(Res::LeftStick)] = Claim::Add;
			m.res[static_cast<size_t>(Res::RightStick)] = Claim::Add;
			for (Claim& b : m.buttons)
				b = Claim::Add;
			m.family = Family::PAD;
			m.route = Route::Merge;
			m.online = Online::Any;
			m.clock = Clock::Game;
			m.session_gates = SessionGate::LiveSnapshot | SessionGate::ActionsActive | SessionGate::NotStale |
							  SessionGate::NotReplaying;
			m.skeleton_gates_needs = true;
			return m;
		}();
		return d;
	}
}
