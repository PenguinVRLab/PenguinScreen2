// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Types.h"

#include "VR/FovCore.h"

#include <optional>

namespace VR::FovDriver
{
	struct RateLogState
	{
		float scale = 0.0f;
		bool skipped_logged = false;
	};
	void LogRates(const FovCore::Status& st, RateLogState& state);

	void Apply();

	void OnStateLoaded();

	void BeforeStateSave();
	void AfterStateSave();

	float EffectiveFovDeg();

	void SetOverrideDeg(std::optional<float> deg);
	std::optional<float> OverrideDeg();

	std::optional<float> HeldConstant();
}
