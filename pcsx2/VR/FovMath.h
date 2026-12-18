// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/VRProfileDB.h"

#include <string>

namespace VR::FovMath
{
	inline constexpr float kMinFovDeg = 1.0f;
	inline constexpr float kMaxFovDeg = 170.0f;

	bool Fit(ProfileDB::FovCalibration& cal, std::string* why);

	float DegFromConstant(const ProfileDB::FovCalibration& cal, float constant);

	float ConstantFromDeg(const ProfileDB::FovCalibration& cal, float deg);

	struct MeasuredHold
	{
		bool wide = true;
		bool narrow = true;
	};
	inline constexpr MeasuredHold kMeasuredHold{true, true};
	inline constexpr float kHoldNarrowestDeg = 50.0f;
	float ClampToMeasuredDeg(const ProfileDB::FovCalibration& cal, float deg, MeasuredHold hold = kMeasuredHold);
	float ClampToMeasuredConstant(const ProfileDB::FovCalibration& cal, float constant, MeasuredHold hold = kMeasuredHold);

	float WidenDeg(float game_deg, float factor);

	float LerpDeg(float from_deg, float to_deg, float t);
}
