// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRHeadsetPad.h"

#include "VR/QuickMenuPad.h"
#include "VR/VRInput.h"
#include "VR/VRInputState.h"

#include "Config.h"

#include <atomic>
#include <functional>
#include <string>

namespace VR::PadXR::HeadsetPad
{
	namespace
	{
		namespace Bit
		{
			static constexpr int L2 = 0, R2 = 1, L1 = 2, R1 = 3, Triangle = 4, Circle = 5, Cross = 6, Square = 7, Select = 8,
								 L3 = 9, R3 = 10, Start = 11, Up = 12, Right = 13, Down = 14, Left = 15;
		}
		static_assert(kButtonBits == 16);

		u8 TriggerPressure(float v)
		{
			if (!std::isfinite(v))
				v = 0.0f;
			return static_cast<u8>(std::clamp(static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)), 0, 255));
		}

		struct Slot
		{
			std::atomic<u64> packed{0};
			std::atomic<bool> present{false};
			std::atomic<s64> set_ms{0};
		};
		Slot s_slots[kSeats];

		u64 Pack(const Pad& p)
		{
			u64 v = p.down;
			for (size_t i = 0; i < kAxisCount; i++)
				v |= static_cast<u64>(p.stick[i]) << (16 + 8 * i);
			v |= static_cast<u64>(p.l2) << 48;
			v |= static_cast<u64>(p.r2) << 56;
			return v;
		}
		Pad Unpack(u64 v)
		{
			Pad p;
			p.down = static_cast<u16>(v & 0xFFFFu);
			for (size_t i = 0; i < kAxisCount; i++)
				p.stick[i] = static_cast<u8>((v >> (16 + 8 * i)) & 0xFFu);
			p.l2 = static_cast<u8>((v >> 48) & 0xFFu);
			p.r2 = static_cast<u8>((v >> 56) & 0xFFu);
			return p;
		}

		[[maybe_unused]] float Push2(std::pair<u8, u8> s)
		{
			const float x = (static_cast<float>(s.first) - static_cast<float>(kRest)) / 127.5f;
			const float y = (static_cast<float>(s.second) - static_cast<float>(kRest)) / 127.5f;
			return x * x + y * y;
		}
	}

	Pad Map(const Input& in)
	{
		Pad p;
		auto press = [&p](bool on, int bit) {
			if (on)
				p.down |= static_cast<u16>(1u << bit);
		};
		press(in.a, Bit::Cross);
		press(in.b, Bit::Circle);
		press(in.x, Bit::Square);
		press(in.y, Bit::Triangle);
		press(in.view, Bit::Select);
		press(in.menu, Bit::Start);
		press(in.shoulder_left, Bit::L1);
		press(in.shoulder_right, Bit::R1);
		press(in.thumbstick_left_click, Bit::L3);
		press(in.thumbstick_right_click, Bit::R3);
		press(in.dpad_up, Bit::Up);
		press(in.dpad_down, Bit::Down);
		press(in.dpad_left, Bit::Left);
		press(in.dpad_right, Bit::Right);
		if (std::isfinite(in.trigger_left) && in.trigger_left >= kTriggerPressAt)
		{
			press(true, Bit::L2);
			p.l2 = TriggerPressure(in.trigger_left);
		}
		if (std::isfinite(in.trigger_right) && in.trigger_right >= kTriggerPressAt)
		{
			press(true, Bit::R2);
			p.r2 = TriggerPressure(in.trigger_right);
		}
		constexpr float ysign = kStickYPositiveUp ? -1.0f : 1.0f;
		p.stick[static_cast<size_t>(Axis::LX)] = StickByte(in.thumbstick_left_x);
		p.stick[static_cast<size_t>(Axis::LY)] = StickByte(ysign * in.thumbstick_left_y);
		p.stick[static_cast<size_t>(Axis::RX)] = StickByte(in.thumbstick_right_x);
		p.stick[static_cast<size_t>(Axis::RY)] = StickByte(ysign * in.thumbstick_right_y);
		return p;
	}

	namespace TwoPadsOnOnePort
	{
		u32 Word(u32 host_raw, u16 headset_down)
		{
			return host_raw & ~static_cast<u32>(headset_down);
		}

		u8 Pressure(u8 host, u8 headset) { return std::max(host, headset); }

		std::pair<u8, u8> Stick(std::pair<u8, u8> host, std::pair<u8, u8> headset)
		{
			const float rest2 = kPlayerStickRest * kPlayerStickRest;
			const float h = Push2(host), s = Push2(headset);
			const bool host_off = h > rest2, headset_off = s > rest2;
			if (headset_off && (!host_off || s > h))
				return headset;
			return host;
		}
	}

	void Set(u32 seat, const Input& in)
	{
		if (seat >= kSeats)
			return;
		s_slots[seat].packed.store(Pack(Map(in)), std::memory_order_relaxed);
		s_slots[seat].set_ms.store(XRInput::InputClockMs(), std::memory_order_relaxed);
		s_slots[seat].present.store(true, std::memory_order_release);
	}

	void Clear(u32 seat)
	{
		if (seat >= kSeats)
			return;
		s_slots[seat].present.store(false, std::memory_order_release);
		s_slots[seat].packed.store(Pack(Pad{}), std::memory_order_relaxed);
	}


	bool Get(u32 seat, Pad* out)
	{
		if (seat >= kSeats || !s_slots[seat].present.load(std::memory_order_acquire))
			return false;
		if (IsStale(s_slots[seat].set_ms.load(std::memory_order_relaxed), XRInput::InputClockMs()))
			return false;
		if (out)
			*out = Unpack(s_slots[seat].packed.load(std::memory_order_relaxed));
		return true;
	}

	bool IsStale(s64 set_ms, s64 now_ms)
	{
		return now_ms - set_ms > static_cast<s64>(kStaleSnapshotMs);
	}

	void SessionGate(u32 seat, bool session_running)
	{
		if (!session_running)
			Clear(seat);
	}

	u16 HoldBack(bool ui_owns_input, u16 down, u16* held)
	{
		if (ui_owns_input)
		{
			*held = 0xFFFFu;
			return 0;
		}
		*held &= down;
		return static_cast<u16>(down & ~*held);
	}

	void FeedChord(QuickMenuPad::ChordWatcher& w)
	{
		for (u32 seat = 0; seat < kSeats; seat++)
		{
			Pad p;
			bool present = Get(seat, &p);
			if (seat != kUiSeat)
				present = false;
			w.SetButton(ChordPadId(seat), QuickMenuPad::ChordButton::Select, present && (p.down & (1u << Bit::Select)));
			w.SetButton(ChordPadId(seat), QuickMenuPad::ChordButton::Down, present && (p.down & (1u << Bit::Down)));
		}
	}

	void MenuFeed::Feed(MenuSink& sink)
	{
		using G = GenericInputBinding;
		struct BitKey
		{
			int bit;
			G key;
		};
		static constexpr BitKey kKeys[] = {
			{Bit::Cross, G::Cross},
			{Bit::Circle, G::Circle},
			{Bit::Square, G::Square},
			{Bit::Triangle, G::Triangle},
			{Bit::Select, G::Select},
			{Bit::Start, G::Start},
			{Bit::L1, G::L1},
			{Bit::R1, G::R1},
			{Bit::L2, G::L2},
			{Bit::R2, G::R2},
			{Bit::L3, G::L3},
			{Bit::R3, G::R3},
			{Bit::Up, G::DPadUp},
			{Bit::Down, G::DPadDown},
			{Bit::Left, G::DPadLeft},
			{Bit::Right, G::DPadRight},
		};
		static_assert(sizeof(kKeys) / sizeof(kKeys[0]) == static_cast<size_t>(kButtonBits), "every DS2 button bit has its menu key");
		const u32 seat = kMenuSeat;
		Pad p;
		if (!Get(seat, &p))
		{
			p = Pad{};
		}
		const u32 id = ChordPadId(kMenuSeat);
		const u32 changed = static_cast<u32>(p.down ^ m_last.down);
		for (const BitKey& k : kKeys)
		{
			if (changed & (1u << k.bit))
				sink.Button(id, k.key, ((p.down >> k.bit) & 1u) != 0);
		}
		const size_t x = static_cast<size_t>(Axis::LX), y = static_cast<size_t>(Axis::LY);
		if (p.stick[x] != m_last.stick[x])
			sink.Stick(id, G::LeftStickLeft, G::LeftStickRight, MenuStickValue(p.stick[x]));
		if (p.stick[y] != m_last.stick[y])
			sink.Stick(id, G::LeftStickUp, G::LeftStickDown, MenuStickValue(p.stick[y]));
		m_last = p;
	}

	namespace Fill
	{
		const std::array<InputDef, kInputCount>& InputDefs()
		{
			static constexpr std::array<InputDef, kInputCount> kDefs = {{
				{"gamepad_a", "Gamepad A", "/user/gamepad/input/a/click", false},
				{"gamepad_b", "Gamepad B", "/user/gamepad/input/b/click", false},
				{"gamepad_x", "Gamepad X", "/user/gamepad/input/x/click", false},
				{"gamepad_y", "Gamepad Y", "/user/gamepad/input/y/click", false},
				{"gamepad_view", "Gamepad View", "/user/gamepad/input/view/click", false},
				{"gamepad_menu", "Gamepad Menu", "/user/gamepad/input/menu/click", false},
				{"gamepad_shoulder_left", "Gamepad Left Bumper", "/user/gamepad/input/shoulder_left/click", false},
				{"gamepad_shoulder_right", "Gamepad Right Bumper", "/user/gamepad/input/shoulder_right/click", false},
				{"gamepad_thumbstick_left_click", "Gamepad Left Stick Click", "/user/gamepad/input/thumbstick_left/click", false},
				{"gamepad_thumbstick_right_click", "Gamepad Right Stick Click", "/user/gamepad/input/thumbstick_right/click", false},
				{"gamepad_dpad_up", "Gamepad D-pad Up", "/user/gamepad/input/dpad_up/click", false},
				{"gamepad_dpad_down", "Gamepad D-pad Down", "/user/gamepad/input/dpad_down/click", false},
				{"gamepad_dpad_left", "Gamepad D-pad Left", "/user/gamepad/input/dpad_left/click", false},
				{"gamepad_dpad_right", "Gamepad D-pad Right", "/user/gamepad/input/dpad_right/click", false},
				{"gamepad_trigger_left", "Gamepad Left Trigger", "/user/gamepad/input/trigger_left/value", true},
				{"gamepad_trigger_right", "Gamepad Right Trigger", "/user/gamepad/input/trigger_right/value", true},
				{"gamepad_thumbstick_left_x", "Gamepad Left Stick X", "/user/gamepad/input/thumbstick_left/x", true},
				{"gamepad_thumbstick_left_y", "Gamepad Left Stick Y", "/user/gamepad/input/thumbstick_left/y", true},
				{"gamepad_thumbstick_right_x", "Gamepad Right Stick X", "/user/gamepad/input/thumbstick_right/x", true},
				{"gamepad_thumbstick_right_y", "Gamepad Right Stick Y", "/user/gamepad/input/thumbstick_right/y", true},
			}};
			return kDefs;
		}

		Result Decide(bool profile_is_xbox, bool session_focused, const Raw& raw)
		{
			Result r;
			if (!profile_is_xbox)
				return r;
			if (!session_focused)
				return r;
			bool any_active = false;
			for (bool a : raw.active)
				any_active = any_active || a;
			if (!any_active)
				return r;
			const auto value = [&raw](size_t i) -> float {
				if (!raw.active[i])
					return 0.0f;
				return std::isfinite(raw.value[i]) ? raw.value[i] : 0.0f;
			};
			const auto pressed = [&value](size_t i) { return value(i) != 0.0f; };
			Input& in = r.input;
			in.a = pressed(0);
			in.b = pressed(1);
			in.x = pressed(2);
			in.y = pressed(3);
			in.view = pressed(4);
			in.menu = pressed(5);
			in.shoulder_left = pressed(6);
			in.shoulder_right = pressed(7);
			in.thumbstick_left_click = pressed(8);
			in.thumbstick_right_click = pressed(9);
			in.dpad_up = pressed(10);
			in.dpad_down = pressed(11);
			in.dpad_left = pressed(12);
			in.dpad_right = pressed(13);
			in.trigger_left = value(14);
			in.trigger_right = value(15);
			in.thumbstick_left_x = value(16);
			in.thumbstick_left_y = value(17);
			in.thumbstick_right_x = value(18);
			in.thumbstick_right_y = value(19);
			r.set = true;
			return r;
		}

		void Apply(u32 seat, const Result& r)
		{
			if (r.set)
				Set(seat, r.input);
			else
				Clear(seat);
		}

		std::string LogLineIfChanged(int seat_number, bool present, std::string_view profile, int* last)
		{
			const int now = static_cast<int>((std::hash<std::string_view>{}(profile) << 1 | (present ? 1u : 0u)) & 0x7FFFFFFFu);
			if (last && *last == now)
				return {};
			if (last)
				*last = now;
			std::string line = "(VR) Headset pad: seat ";
			line += std::to_string(seat_number);
			line += present ? " present (" : " absent (";
			line += profile.empty() ? std::string_view("none") : profile;
			line += ")";
			return line;
		}
	}
}
