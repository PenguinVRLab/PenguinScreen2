// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/PadXRMotion.h"
#include "VR/PadXRSeatMap.h"
#include "VR/PadXRSnapTurn.h"

#include <functional>
#include <string>
#include <vector>

namespace VR::PadXRSettings
{
	inline constexpr const char* kSection = "VR";
	inline constexpr const char* kPadMotionKey = "PadMotion";
	inline constexpr bool kPadMotionDefault = true;

	using BoolGetter = std::function<bool(const char* section, const char* key, bool default_value)>;
	using BoolSetter = std::function<void(const char* section, const char* key, bool value)>;

	bool ReadPadMotion(const BoolGetter& get);
	void WritePadMotion(const BoolSetter& set, bool on);

	enum class Applies : u8
	{
		Now,
		NextGameStart,
	};
	Applies PadMotionApplies();

	std::string SwitchTitle();
	std::string SwitchHint(Applies when);
	std::string StateWord(bool on);

	struct QuickRow
	{
		std::string title;
		std::string summary;
	};
	QuickRow QuickMenuRow(bool on);

	struct MapLine
	{
		std::string input;
		std::string button;
		std::string note;
	};

	struct SeatView
	{
		u32 seat = 0;
		u32 player = 0;
		std::string pad;
		std::string heading;
		std::vector<MapLine> lines;
	};

	struct MapView
	{
		std::string intro;
		std::vector<SeatView> seats;
	};

	MapView BuildMapView(bool game_running, const PadXR::SeatPortMap& live, bool pad_motion_on);
	MapView BuildMapView(bool game_running, const PadXR::SeatPortMap& live, bool pad_motion_on, const PadXR::Motion::PadMap& map);

	inline constexpr const char* kGamepadTurnKey = "PadXRGamepadTurn";
	inline constexpr const char* kSnapDegreesKey = "PadXRSnapTurnDegrees";
	inline constexpr const char* kGamepadTurnDefault = "snap";
	inline constexpr int kSnapDegreesDefault = PadXR::SnapTurn::kDefaultDeg;

	using StringGetter = std::function<std::string(const char* section, const char* key, const char* default_value)>;
	using StringSetter = std::function<void(const char* section, const char* key, const char* value)>;
	using IntGetter = std::function<int(const char* section, const char* key, int default_value)>;
	using IntSetter = std::function<void(const char* section, const char* key, int value)>;

	PadXR::SnapTurn::TurnOption ResolveTurnOption(const std::string& style, int deg);
	PadXR::SnapTurn::PadTurn ReadGamepadTurn(const StringGetter& get);
	void WriteGamepadTurn(const StringSetter& set, PadXR::SnapTurn::PadTurn pad);
	int ReadSnapDegrees(const IntGetter& get);
	void WriteSnapDegrees(const IntSetter& set, int deg);
	int NextSnapDegrees(int deg);
	PadXR::SnapTurn::PadTurn OtherGamepadTurn(PadXR::SnapTurn::PadTurn pad);
	PadXR::SnapTurn::PadTurn NextGamepadTurn(PadXR::SnapTurn::PadTurn pad);
	const char* GamepadTurnValue(PadXR::SnapTurn::PadTurn pad);

	std::string GamepadTurnLabel();
	std::string GamepadTurnName(PadXR::SnapTurn::PadTurn pad);
	std::string SnapAngleLabel();
	std::string SnapAngleName(int deg);
	std::string TurnHint();

	QuickRow GamepadTurnRow(PadXR::SnapTurn::PadTurn pad, bool in_effect);
	QuickRow SnapAngleRow(int deg, bool in_effect);

	std::vector<std::string> AllText();
}
