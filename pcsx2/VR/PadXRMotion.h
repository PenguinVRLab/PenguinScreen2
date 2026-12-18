// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/PadXRCore.h"
#include "VR/PadXRSnapTurn.h"
#include "VR/VRInputState.h"
#include "VR/VRProfileDB.h"

#include "common/Pcsx2Defs.h"

#include <array>
#include <span>
#include <string_view>

namespace VR::PadXR::Motion
{
	static constexpr std::string_view kKind = "padMotion";

	static constexpr float kPressAt = 0.5f;
	static constexpr float kStickDeadzone = 0.10f;
	static constexpr float kDpadAt = 0.5f;

	namespace Bit
	{
		static constexpr int L2 = 0, R2 = 1, L1 = 2, R1 = 3, Triangle = 4, Circle = 5, Cross = 6, Square = 7, Select = 8,
							 L3 = 9, R3 = 10, Start = 11, Up = 12, Right = 13, Down = 14, Left = 15;
	}

	enum class MapInput : u8
	{
		A,
		B,
		X,
		Y,
		LeftGrip,
		RightGrip,
		LeftTrigger,
		RightTrigger,
		LeftStickClick,
		RightStickClick,
		LeftStick,
		RightStick,
		ChordXY,
		ChordAB,
	};
	inline constexpr int kMapInputCount = 14;

	inline constexpr s8 kToNothing = -1;
	inline constexpr s8 kToLeftStick = 16;
	inline constexpr s8 kToRightStick = 17;

	using PadMap = std::array<s8, kMapInputCount>;

	constexpr PadMap DefaultPadMap()
	{
		return {Bit::Cross, Bit::Circle, Bit::Square, Bit::Triangle, Bit::L1, Bit::R1, Bit::L2, Bit::R2, Bit::L3, Bit::R3,
			kToLeftStick, kToRightStick, Bit::Start, Bit::Select};
	}

	constexpr bool IsStickInput(MapInput in) { return in == MapInput::LeftStick || in == MapInput::RightStick; }
	constexpr bool TargetFits(MapInput in, s8 target)
	{
		if (target == kToNothing)
			return true;
		if (IsStickInput(in))
			return target == kToLeftStick || target == kToRightStick;
		return target >= 0 && target < kButtonBits;
	}

	struct Settings
	{
		PadMap map = DefaultPadMap();
		bool enabled = false;
		ProfileDB::PadMotionDpad dpad = ProfileDB::PadMotionDpad::Auto;
		ProfileDB::PadMotionRightStick right_stick = ProfileDB::PadMotionRightStick::Auto;
		bool from_profile = false;
		bool snap_turn = false;
	};

	Settings Resolve(bool switch_on, const ProfileDB::PadXRProfile* block);

	static constexpr u8 kOwnGrip = 1u << 0;
	static constexpr u8 kOwnTrigger = 1u << 1;

	struct PadState
	{
		bool analog = true;
		bool head_driven = false;
		std::array<u8, 2> owned{};
		std::array<bool, 2> player_stick{};
		bool right_to_game = false;
	};

	struct ChordLatch
	{
		bool start = false;
		bool select = false;
		std::array<u8, 2> owned{};
	};

	struct Frame
	{
		u16 hold = 0;
		u16 pressure_mask = 0;
		std::array<u8, kButtonBits> pressure{};
		u8 stick_mask = 0;
		std::array<float, kAxisCount> stick{};
	};

	Frame Map(const VRInputSnapshot& s, const Settings& c, const PadState& p, ChordLatch& latch);

	void Deadzone(float x, float y, float* ox, float* oy);

	u16 InputMask(const VRInputSnapshot& s);

	enum class Input : u8
	{
		None,
		A,
		B,
		X,
		Y,
		LeftGrip,
		RightGrip,
		LeftTrigger,
		RightTrigger,
		LeftStickClick,
		RightStickClick,
		LeftStick,
		RightStick,
	};

	enum class MapNote : u8
	{
		None,
		DpadInDigitalMode,
		NotWhileHeadDrives,
	};

	struct MapRow
	{
		Input first = Input::None;
		Input second = Input::None;
		int button = -1;
		int stick = -1;
		MapNote note = MapNote::None;
	};

	std::span<const MapRow> MapTable();

	const MemberDesc& Desc();
}
