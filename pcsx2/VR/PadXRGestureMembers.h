// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/PadXRGestures.h"
#include "VR/VRProfileDB.h"

#include <string>
#include <string_view>

namespace VR::PadXR::Gestures
{
	inline constexpr std::string_view kReach = "padReach";
	inline constexpr std::string_view kSwing = "padGesture.swing";
	inline constexpr std::string_view kShake = "padGesture.shake";
	inline constexpr std::string_view kCarry = "padGesture.carry";

	bool IsMemberKind(std::string_view kind);

	struct Built
	{
		std::string kind;
		float tx_per_second = 0.0f;
		PadXRGestures::SwingDetector swing;
		PadXRGestures::ShakeDetector shake;
		PadXRGestures::CarryDetector carry;
		PadXRGestures::ReachDetector reach;
	};

	std::string Configure(const ProfileDB::PadXRMemberSpec& s, Built* out);
	std::string Validate(const ProfileDB::PadXRMemberSpec& s);

	int ButtonBit(std::string_view name);
}
