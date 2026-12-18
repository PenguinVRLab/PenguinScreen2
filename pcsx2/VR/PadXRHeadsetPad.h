// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/PadXR.h"
#include "VR/PadXRCore.h"

#include "common/Pcsx2Defs.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

namespace VR::QuickMenuPad
{
	class ChordWatcher;
}

enum class GenericInputBinding : u8;

namespace VR::PadXR::HeadsetPad
{
	struct Input
	{
		bool a = false, b = false, x = false, y = false;
		bool view = false, menu = false;
		bool shoulder_left = false, shoulder_right = false;
		bool thumbstick_left_click = false, thumbstick_right_click = false;
		bool dpad_up = false, dpad_down = false, dpad_left = false, dpad_right = false;
		float trigger_left = 0.0f, trigger_right = 0.0f;
		float thumbstick_left_x = 0.0f, thumbstick_left_y = 0.0f;
		float thumbstick_right_x = 0.0f, thumbstick_right_y = 0.0f;
	};

	static constexpr bool kStickYPositiveUp = true;

	static constexpr float kTriggerPressAt = 0.5f;
	static constexpr u8 kRest = 0x7F;

	struct Pad
	{
		u16 down = 0;
		std::array<u8, kAxisCount> stick{kRest, kRest, kRest, kRest};
		u8 l2 = 0, r2 = 0;
		bool operator==(const Pad&) const = default;
	};

	inline u8 StickByte(float v)
	{
		if (!std::isfinite(v))
			v = 0.0f;
		v = std::clamp(v, -1.0f, 1.0f);
		return static_cast<u8>(std::clamp(static_cast<int>(std::lround(static_cast<float>(kRest) + v * 127.5f)), 0, 255));
	}

	Pad Map(const Input& in);

	inline u8 PressureOf(const Pad& p, int bit)
	{
		if (bit < 0 || bit >= kButtonBits || !(p.down & (1u << bit)))
			return 0;
		if (bit == 0)
			return p.l2;
		if (bit == 1)
			return p.r2;
		return 0xFF;
	}

	namespace TwoPadsOnOnePort
	{
		u32 Word(u32 host_raw, u16 headset_down);
		u8 Pressure(u8 host, u8 headset);
		std::pair<u8, u8> Stick(std::pair<u8, u8> host, std::pair<u8, u8> headset);
	}

	void Set(u32 seat, const Input& in);
	void Clear(u32 seat);
	bool Get(u32 seat, Pad* out);
	bool IsStale(s64 set_ms, s64 now_ms);
	void SessionGate(u32 seat, bool session_running);

	u16 HoldBack(bool ui_owns_input, u16 down, u16* held);

	constexpr u32 ChordPadId(u32 seat) { return 0x10000u | seat; }
	void FeedChord(QuickMenuPad::ChordWatcher& w);

	inline constexpr u32 kMenuSeat = 0;
	struct MenuSink
	{
		virtual ~MenuSink() = default;
		virtual void Button(u32 pad_id, GenericInputBinding key, bool down) = 0;
		virtual void Stick(u32 pad_id, GenericInputBinding negative, GenericInputBinding positive, float value) = 0;
	};
	inline float MenuStickValue(u8 byte)
	{
		return std::clamp((static_cast<float>(byte) - static_cast<float>(kRest)) / 127.5f, -1.0f, 1.0f);
	}
	class MenuFeed
	{
	public:
		void Feed(MenuSink& sink);

	private:
		Pad m_last{};
	};

	namespace Fill
	{
		inline constexpr size_t kInputCount = 20;
		struct InputDef
		{
			const char* action;
			const char* localized;
			const char* path;
			bool analog;
		};
		const std::array<InputDef, kInputCount>& InputDefs();

		struct Raw
		{
			std::array<float, kInputCount> value{};
			std::array<bool, kInputCount> active{};
		};

		struct Result
		{
			bool set = false;
			Input input;
		};
		Result Decide(bool profile_is_xbox, bool session_focused, const Raw& raw);
		void Apply(u32 seat, const Result& r);

		std::string LogLineIfChanged(int seat_number, bool present, std::string_view profile, int* last);
	}
}
