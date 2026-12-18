// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Types.h"

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace VR::VoiceMic
{
	struct Input
	{
		std::string id;
		std::string name;
	};

	struct RuntimePattern
	{
		std::string runtime;
		std::string pattern;
	};

	enum class Outcome : u8
	{
		NotAsked,
		NotArmed,
		UserSetting,
		NoPattern,
		NoMatch,
		Ambiguous,
		Picked,
	};

	struct Choice
	{
		Outcome outcome = Outcome::NotAsked;
		Input input;
		std::string runtime;
		std::string pattern;
		u32 matches = 0;
	};

	bool IsPickable(const Input& in);

	bool Matches(std::string_view pattern, const Input& in);

	Choice Decide(bool asks, bool armed, bool user_set, std::span<const Input> inputs,
		std::span<const RuntimePattern> patterns);

	std::string Apply(const Choice& c, std::string configured);

	std::vector<RuntimePattern> Patterns();

	std::string LogLine(std::string_view serial, u32 port, const Choice& c, std::string_view configured);

	std::string HeadsetInput(u32 port, std::string configured, bool user_key_present,
		const std::function<std::vector<std::pair<std::string, std::string>>()>& list_inputs);

}
