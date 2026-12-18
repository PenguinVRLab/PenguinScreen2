// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/SceneMachine.h"
#include "VR/StereoState.h"
#include "VR/VRProfileDB.h"
#include "VR/ViewTier.h"

#include <string>
#include <string_view>
#include <vector>

namespace VR::SceneGlue
{
	struct Io
	{
		bool (*gate_open)() = nullptr;
		const ProfileDB::Profile* (*profile)() = nullptr;
		ViewTier::Tier (*view_tier)() = nullptr;
		u32 (*read8)(u32 ee_address) = nullptr;
		u32 (*read16)(u32 ee_address) = nullptr;
		u32 (*read32)(u32 ee_address) = nullptr;
		void (*publish)(const StereoState::Params& stereo) = nullptr;
		void (*osd)(std::string key, std::string message, float seconds) = nullptr;
		void (*log)(std::string_view line) = nullptr;
	};

	int FirstMatch(const std::vector<ProfileDB::StereoSceneRule>& rules, const Io& io);

	StereoState::Params ComposeSceneParams(const ProfileDB::StereoParams& base, const ProfileDB::StereoSceneRule* rule);

	std::string SceneMessage(
		const ProfileDB::StereoParams& base, const ProfileDB::StereoSceneRule& rule, const StereoState::Params& stereo);

	void Vsync(SceneMachine::State& s, const Io& io, u32 vsync);

	void OnStateLoaded();
}
