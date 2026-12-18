// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "VR/VoiceMic.h"

#include "VMManager.h"
#include "VR/VRManager.h"
#include "VR/VRProfileDB.h"

#include "common/Console.h"
#include "common/StringUtil.h"

#include "fmt/format.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace VR::VoiceMic
{
	namespace
	{
		std::vector<RuntimePattern> MeasuredPatterns()
		{
			return {{"WiVRn", "wivrn.source"}};
		}
	}

	bool IsPickable(const Input& in)
	{
		if (in.id.empty() || in.id == "cubeb_default")
			return false;
		if (in.id.size() >= 8 && std::string_view(in.id).substr(in.id.size() - 8) == ".monitor")
			return false;
		if (std::string_view(in.name).starts_with("Monitor of "))
			return false;
		return true;
	}

	bool Matches(std::string_view pattern, const Input& in)
	{
		if (pattern.empty())
			return false;
		const std::string pat(pattern);
		return StringUtil::WildcardMatch(in.id.c_str(), pat.c_str(), false) ||
			   StringUtil::WildcardMatch(in.name.c_str(), pat.c_str(), false);
	}

	Choice Decide(bool asks, bool armed, bool user_set, std::span<const Input> inputs,
		std::span<const RuntimePattern> patterns)
	{
		Choice c;
		if (!asks)
			return c;
		if (!armed)
		{
			c.outcome = Outcome::NotArmed;
			return c;
		}
		if (user_set)
		{
			c.outcome = Outcome::UserSetting;
			return c;
		}
		if (patterns.empty())
		{
			c.outcome = Outcome::NoPattern;
			return c;
		}
		for (const Input& in : inputs)
		{
			if (!IsPickable(in))
				continue;
			for (const RuntimePattern& p : patterns)
			{
				if (!Matches(p.pattern, in))
					continue;
				if (c.matches == 0)
				{
					c.input = in;
					c.runtime = p.runtime;
					c.pattern = p.pattern;
				}
				c.matches++;
				break;
			}
		}
		if (c.matches == 1)
			c.outcome = Outcome::Picked;
		else if (c.matches > 1)
			c.outcome = Outcome::Ambiguous;
		else
		{
			c.outcome = Outcome::NoMatch;
		}
		return c;
	}

	std::string Apply(const Choice& c, std::string configured)
	{
		if (c.outcome == Outcome::Picked)
			return c.input.id;
		return configured;
	}

	std::vector<RuntimePattern> Patterns()
	{
		std::vector<RuntimePattern> r = MeasuredPatterns();
		return r;
	}

	std::string LogLine(std::string_view serial, u32 port, const Choice& c, std::string_view configured)
	{
		const std::string keeps = configured.empty() ? std::string("Not Connected") : fmt::format("'{}'", configured);
		const std::string head = fmt::format("(VR) VoiceMic: {} voice.route stream, USB port {}:", serial, port + 1);
		switch (c.outcome)
		{
			case Outcome::NotAsked:
				return {};
			case Outcome::Picked:
				return fmt::format("{} the headset reads '{}' ('{}'), matched by the {} pattern '{}'.", head, c.input.id,
					c.input.name, c.runtime, c.pattern);
			case Outcome::NotArmed:
				return fmt::format("{} REFUSED, --vr is not armed; the headset input stays {}.", head, keeps);
			case Outcome::UserSetting:
				return fmt::format("{} REFUSED, the user's Input Device setting wins; the headset input stays {}.", head,
					keeps);
			case Outcome::NoPattern:
				return fmt::format("{} REFUSED, no runtime microphone name is known yet; the headset "
								   "input stays {}.",
					head, keeps);
			case Outcome::NoMatch:
				return fmt::format("{} REFUSED, no input matches a runtime microphone pattern; the headset input stays {}.",
					head, keeps);
			case Outcome::Ambiguous:
				return fmt::format("{} REFUSED, {} inputs match a runtime microphone pattern (first '{}'); the headset "
								   "input stays {}.",
					head, c.matches, c.input.id, keeps);
		}
		return {};
	}

	std::string HeadsetInput(u32 port, std::string configured, bool user_key_present,
		const std::function<std::vector<std::pair<std::string, std::string>>()>& list_inputs)
	{
		ProfileDB::EnsureLoaded();
		const std::string serial = VMManager::GetDiscSerial();
		const ProfileDB::Profile* profile = serial.empty() ? nullptr : ProfileDB::Lookup(serial, VMManager::GetDiscCRC());
		const bool asks = profile && profile->voice.has_value() && profile->voice->route == ProfileDB::VoiceRoute::Stream;
		if (!asks)
			return configured;

		const bool armed = VR::LaunchRequestedVR();
		const bool user_set = user_key_present || !configured.empty();
		std::vector<Input> inputs;
		std::vector<RuntimePattern> patterns;
		if (armed && !user_set)
		{
			patterns = Patterns();
			if (!patterns.empty())
				for (auto& [id, name] : list_inputs())
					inputs.push_back({std::move(id), std::move(name)});
		}
		const Choice c = Decide(asks, armed, user_set, inputs, patterns);
		const std::string line = LogLine(StringUtil::toUpper(serial), port, c, configured);
		if (c.outcome == Outcome::Picked)
			Console.WriteLn(line);
		else if (!line.empty())
			Console.Warning(line);
		return Apply(c, std::move(configured));
	}

}
