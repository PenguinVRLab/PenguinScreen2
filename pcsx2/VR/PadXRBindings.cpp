// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRBindings.h"

#include <algorithm>
#include <cctype>

namespace VR::PadXRBindings
{
	namespace PA = VR::PadXRActions;

	namespace
	{
		const std::vector<ProfileInfo> s_profiles = {
			{"touch", PA::kTouchProfile, "Oculus / Meta Touch"},
			{"simple", PA::kSimpleProfile, "Khronos simple controller"},
			{"frame", PA::kFrameProfile, "Steam Frame (UNTESTED)"},
		};

		const char* HandName(int hand)
		{
			return hand == 0 ? "left" : hand == 1 ? "right" : nullptr;
		}

		const char* HandPath(int hand)
		{
			return hand == 0 ? PA::kLeftHand : PA::kRightHand;
		}

		const ProfileInfo* FindProfile(std::string_view path)
		{
			for (const ProfileInfo& p : s_profiles)
			{
				if (path == p.path)
					return &p;
			}
			return nullptr;
		}

		bool Valid(std::string_view profile, int action, int hand)
		{
			return FindProfile(profile) && action >= 0 && action < PA::ActionCount && (hand == 0 || hand == 1);
		}

		const std::vector<std::string> s_empty;
	}

	const std::vector<ProfileInfo>& Profiles()
	{
		return s_profiles;
	}

	std::string SlotKey(std::string_view profile_path, int action, int hand)
	{
		if (!Valid(profile_path, action, hand))
			return {};
		return std::string(FindProfile(profile_path)->id) + "." + PA::Actions()[action].name + "." + HandName(hand);
	}

	std::string Encode(const std::vector<std::string>& subpaths)
	{
		if (subpaths.empty())
			return "none";
		std::string out;
		for (size_t i = 0; i < subpaths.size(); i++)
		{
			if (i)
				out += ';';
			out += subpaths[i];
		}
		return out;
	}

	std::optional<std::vector<std::string>> Decode(std::string_view value)
	{
		if (value == "none")
			return std::vector<std::string>{};
		std::vector<std::string> out;
		size_t start = 0;
		while (start <= value.size())
		{
			const size_t end = std::min(value.find(';', start), value.size());
			const std::string_view part = value.substr(start, end - start);
			if (part.empty() || part.front() != '/')
				return std::nullopt;
			out.emplace_back(part);
			start = end + 1;
		}
		if (out.empty() || out.size() > static_cast<size_t>(kMaxPathsPerSlot))
			return std::nullopt;
		return out;
	}

	Model::Model()
	{
		for (const ProfileInfo& p : s_profiles)
		{
			for (int a = 0; a < PA::ActionCount; a++)
			{
				for (int h = 0; h < 2; h++)
					m_defaults[SlotKey(p.path, a, h)];
			}
			const std::string left = PA::kLeftHand;
			for (const PA::Binding& b : PA::DefaultPadXRBindings(p.path))
			{
				const int a = PA::FindAction(b.action);
				const int h = b.path.compare(0, left.size(), left) == 0 ? 0 : 1;
				const size_t prefix = std::string(HandPath(h)).size();
				m_defaults[SlotKey(p.path, a, h)].push_back(b.path.substr(prefix));
			}
		}
		m_slots = m_defaults;
	}

	void Model::ResetToDefaults()
	{
		m_slots = m_defaults;
	}

	const std::vector<std::string>& Model::Paths(std::string_view profile_path, int action, int hand) const
	{
		const auto it = m_slots.find(SlotKey(profile_path, action, hand));
		return it == m_slots.end() ? s_empty : it->second;
	}

	bool Model::IsDefault(std::string_view profile_path, int action, int hand) const
	{
		const std::string key = SlotKey(profile_path, action, hand);
		const auto a = m_slots.find(key), d = m_defaults.find(key);
		return a != m_slots.end() && d != m_defaults.end() && a->second == d->second;
	}

	bool Model::SetPaths(std::string_view profile_path, int action, int hand, std::vector<std::string> subpaths,
		std::string* error)
	{
		const auto fail = [&](std::string why) {
			if (error)
				*error = std::move(why);
			return false;
		};
		if (!Valid(profile_path, action, hand))
			return fail("unknown profile, action or hand");
		if (subpaths.size() > static_cast<size_t>(kMaxPathsPerSlot))
			return fail("more than " + std::to_string(kMaxPathsPerSlot) + " inputs");
		const PA::Component::Kind kind = PA::KindForAction(PA::Actions()[action].name);
		for (size_t i = 0; i < subpaths.size(); i++)
		{
			if (std::find(subpaths.begin(), subpaths.begin() + i, subpaths[i]) != subpaths.begin() + i)
				return fail(subpaths[i] + " repeats");
			if (!PA::PathAllowed(profile_path, std::string(HandPath(hand)) + subpaths[i], kind))
				return fail(subpaths[i] + " is not an input this controller offers for this action");
		}
		m_slots[SlotKey(profile_path, action, hand)] = std::move(subpaths);
		return true;
	}

	std::vector<std::string> Model::Choices(std::string_view profile_path, int action, int hand) const
	{
		std::vector<std::string> out;
		if (!Valid(profile_path, action, hand))
			return out;
		const PA::Component::Kind kind = PA::KindForAction(PA::Actions()[action].name);
		for (const PA::Component& c : PA::ProfileComponents(profile_path, hand))
		{
			if (PA::PathAllowed(profile_path, std::string(HandPath(hand)) + c.subpath, kind))
				out.emplace_back(c.subpath);
		}
		return out;
	}

	std::vector<PA::Binding> Model::BindingsFor(std::string_view profile_path) const
	{
		std::vector<PA::Binding> out;
		if (!FindProfile(profile_path))
			return out;
		for (int a = 0; a < PA::ActionCount; a++)
		{
			for (int h = 0; h < 2; h++)
			{
				for (const std::string& sub : Paths(profile_path, a, h))
					out.push_back({PA::Actions()[a].name, std::string(HandPath(h)) + sub});
			}
		}
		return out;
	}

	LoadReport Model::Load(const Getter& get)
	{
		LoadReport report;
		m_slots = m_defaults;
		for (const ProfileInfo& p : s_profiles)
		{
			for (int a = 0; a < PA::ActionCount; a++)
			{
				for (int h = 0; h < 2; h++)
				{
					const std::string key = SlotKey(p.path, a, h);
					const std::optional<std::string> value = get(key);
					if (!value)
						continue;
					const std::optional<std::vector<std::string>> paths = Decode(*value);
					if (!paths)
					{
						report.rejected.push_back(key + "=" + *value + ": not a binding list");
						continue;
					}
					std::string why;
					if (!SetPaths(p.path, a, h, *paths, &why))
					{
						report.rejected.push_back(key + "=" + *value + ": " + why);
						continue;
					}
					report.overridden++;
				}
			}
		}
		return report;
	}

	void Model::Save(const Setter& set) const
	{
		for (const auto& [key, paths] : m_slots)
		{
			const auto d = m_defaults.find(key);
			if (d != m_defaults.end() && d->second == paths)
				set(key, std::nullopt);
			else
				set(key, Encode(paths));
		}
	}

	namespace PadMotionMap
	{
		namespace
		{
			struct InputInfo
			{
				const char* value;
				const char* name;
			};
			constexpr InputInfo kInputs[M::kMapInputCount] = {
				{"a", "A button"},
				{"b", "B button"},
				{"x", "X button"},
				{"y", "Y button"},
				{"leftGrip", "Left grip"},
				{"rightGrip", "Right grip"},
				{"leftTrigger", "Left trigger"},
				{"rightTrigger", "Right trigger"},
				{"leftStickClick", "Left stick click"},
				{"rightStickClick", "Right stick click"},
				{"leftStick", "Left stick"},
				{"rightStick", "Right stick"},
				{"xy", "X + Y together"},
				{"ab", "A + B together"},
			};

			struct TargetInfo
			{
				s8 target;
				const char* value;
				const char* name;
			};
			constexpr TargetInfo kTargets[] = {
				{M::Bit::Cross, "cross", "Cross"},
				{M::Bit::Circle, "circle", "Circle"},
				{M::Bit::Square, "square", "Square"},
				{M::Bit::Triangle, "triangle", "Triangle"},
				{M::Bit::L1, "l1", "L1"},
				{M::Bit::R1, "r1", "R1"},
				{M::Bit::L2, "l2", "L2"},
				{M::Bit::R2, "r2", "R2"},
				{M::Bit::L3, "l3", "L3"},
				{M::Bit::R3, "r3", "R3"},
				{M::Bit::Start, "start", "Start"},
				{M::Bit::Select, "select", "Select"},
				{M::Bit::Up, "up", "D-pad up"},
				{M::Bit::Down, "down", "D-pad down"},
				{M::Bit::Left, "left", "D-pad left"},
				{M::Bit::Right, "right", "D-pad right"},
				{M::kToLeftStick, "leftStick", "Left stick"},
				{M::kToRightStick, "rightStick", "Right stick"},
				{M::kToNothing, "none", "Nothing"},
			};

			const TargetInfo* FindTarget(s8 target)
			{
				for (const TargetInfo& t : kTargets)
				{
					if (t.target == target)
						return &t;
				}
				return nullptr;
			}

			bool EqualNoCase(std::string_view a, std::string_view b)
			{
				if (a.size() != b.size())
					return false;
				for (size_t i = 0; i < a.size(); i++)
				{
					if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
						return false;
				}
				return true;
			}

			std::string_view Trim(std::string_view v)
			{
				while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front())))
					v.remove_prefix(1);
				while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back())))
					v.remove_suffix(1);
				return v;
			}

			std::optional<int> InputOfKey(std::string_view key)
			{
				const std::string_view prefix = kKeyPrefix;
				if (key.size() < prefix.size() || !EqualNoCase(key.substr(0, prefix.size()), prefix))
					return std::nullopt;
				const std::string_view name = Trim(key.substr(prefix.size()));
				for (int i = 0; i < M::kMapInputCount; i++)
				{
					if (EqualNoCase(name, kInputs[i].value))
						return i;
				}
				return -1;
			}

			s8 SharedStick(const M::PadMap& map)
			{
				const s8 l = map[static_cast<size_t>(M::MapInput::LeftStick)];
				const s8 r = map[static_cast<size_t>(M::MapInput::RightStick)];
				return (l != M::kToNothing && l == r) ? l : M::kToNothing;
			}
		}

		const char* InputValue(M::MapInput in)
		{
			const size_t i = static_cast<size_t>(in);
			return i < static_cast<size_t>(M::kMapInputCount) ? kInputs[i].value : "";
		}

		std::string Key(M::MapInput in)
		{
			return std::string(kKeyPrefix) + InputValue(in);
		}

		std::string InputName(M::MapInput in)
		{
			const size_t i = static_cast<size_t>(in);
			return i < static_cast<size_t>(M::kMapInputCount) ? kInputs[i].name : "";
		}

		const char* TargetValue(s8 target)
		{
			const TargetInfo* t = FindTarget(target);
			return t ? t->value : "";
		}

		std::string TargetName(s8 target)
		{
			const TargetInfo* t = FindTarget(target);
			return t ? t->name : "";
		}

		std::optional<s8> ParseTarget(std::string_view value)
		{
			value = Trim(value);
			for (const TargetInfo& t : kTargets)
			{
				if (EqualNoCase(value, t.value))
					return t.target;
			}
			return std::nullopt;
		}

		std::vector<s8> Choices(M::MapInput in)
		{
			std::vector<s8> out;
			const s8 def = M::DefaultPadMap()[static_cast<size_t>(in)];
			out.push_back(def);
			for (const TargetInfo& t : kTargets)
			{
				if (t.target != def && M::TargetFits(in, t.target))
					out.push_back(t.target);
			}
			return out;
		}

		M::PadMap ApplyLayer(const M::PadMap& below, const KeyValues& kv, Report* report)
		{
			Report local;
			Report& rep = report ? *report : local;
			M::PadMap map = below;
			std::array<bool, M::kMapInputCount> from_layer{};
			for (const auto& [key, value] : kv)
			{
				const std::optional<int> in = InputOfKey(key);
				if (!in)
					continue;
				if (*in < 0)
				{
					rep.refused.push_back(key + "=" + value + ": not a controller input padMotion maps");
					continue;
				}
				const std::optional<s8> target = ParseTarget(value);
				if (!target)
				{
					rep.refused.push_back(key + "=" + value + ": not a pad button, a stick or none");
					continue;
				}
				if (!M::TargetFits(static_cast<M::MapInput>(*in), *target))
				{
					rep.refused.push_back(key + "=" + value + ": " +
										  (M::IsStickInput(static_cast<M::MapInput>(*in)) ? "a stick takes a stick or none" :
																							"a button takes a pad button or none"));
					continue;
				}
				map[static_cast<size_t>(*in)] = *target;
				from_layer[static_cast<size_t>(*in)] = true;
			}
			if (SharedStick(map) != M::kToNothing)
			{
				for (const M::MapInput in : {M::MapInput::LeftStick, M::MapInput::RightStick})
				{
					const size_t i = static_cast<size_t>(in);
					if (!from_layer[i])
						continue;
					rep.refused.push_back(Key(in) + "=" + TargetValue(map[i]) + ": the other stick already drives " +
										  TargetName(map[i]) + " (one input per game stick)");
					map[i] = below[i];
					from_layer[i] = false;
				}
			}
			for (const bool b : from_layer)
				rep.taken += b ? 1 : 0;
			return map;
		}

		Resolved Resolve(const KeyValues& global, const KeyValues* game)
		{
			Resolved r;
			r.global = ApplyLayer(M::DefaultPadMap(), global, &r.global_report);
			r.map = game ? ApplyLayer(r.global, *game, &r.game_report) : r.global;
			return r;
		}

		std::string Check(const M::PadMap& map)
		{
			for (int i = 0; i < M::kMapInputCount; i++)
			{
				const M::MapInput in = static_cast<M::MapInput>(i);
				if (!M::TargetFits(in, map[static_cast<size_t>(i)]))
					return InputName(in) + " cannot drive that target";
			}
			if (const s8 st = SharedStick(map); st != M::kToNothing)
				return "both sticks drive the " + TargetName(st);
			return {};
		}

		bool Assign(M::PadMap& map, M::MapInput in, s8 target, std::string* error)
		{
			const size_t i = static_cast<size_t>(in);
			if (i >= static_cast<size_t>(M::kMapInputCount) || !M::TargetFits(in, target))
			{
				if (error)
					*error = InputName(in) + " cannot drive " + TargetName(target);
				return false;
			}
			if (M::IsStickInput(in) && target != M::kToNothing)
			{
				const size_t other = static_cast<size_t>(in == M::MapInput::LeftStick ? M::MapInput::RightStick : M::MapInput::LeftStick);
				if (map[other] == target)
					map[other] = map[i];
			}
			map[i] = target;
			return true;
		}

		void Save(const M::PadMap& map, const M::PadMap& below, const Model::Setter& set)
		{
			for (int i = 0; i < M::kMapInputCount; i++)
			{
				const std::string key = Key(static_cast<M::MapInput>(i));
				if (map[static_cast<size_t>(i)] == below[static_cast<size_t>(i)])
					set(key, std::nullopt);
				else
					set(key, std::string(TargetValue(map[static_cast<size_t>(i)])));
			}
		}

		const M::PadMap& Cache::Get(const KeyValues& global, const KeyValues* game, bool* changed, Resolved* fresh)
		{
			const bool same = m_have && m_global == global && m_has_game == (game != nullptr) && (!game || m_game == *game);
			if (changed)
				*changed = !same;
			if (same)
				return m_map;
			m_have = true;
			m_global = global;
			m_has_game = game != nullptr;
			m_game = game ? *game : KeyValues{};
			Resolved r = Resolve(global, game);
			m_map = r.map;
			if (fresh)
				*fresh = std::move(r);
			return m_map;
		}
	}
}
