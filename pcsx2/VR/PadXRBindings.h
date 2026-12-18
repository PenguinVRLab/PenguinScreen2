// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/PadXRActions.h"
#include "VR/PadXRMotion.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace VR::PadXRBindings
{
	inline constexpr const char* kSettingsSection = "PadXRBindings";
	inline constexpr int kMaxPathsPerSlot = 2;

	struct ProfileInfo
	{
		const char* id;
		const char* path;
		const char* title;
	};
	const std::vector<ProfileInfo>& Profiles();

	std::string SlotKey(std::string_view profile_path, int action, int hand);

	std::string Encode(const std::vector<std::string>& subpaths);
	std::optional<std::vector<std::string>> Decode(std::string_view value);

	struct LoadReport
	{
		int overridden = 0;
		std::vector<std::string> rejected;
	};

	class Model
	{
	public:
		Model();

		void ResetToDefaults();

		const std::vector<std::string>& Paths(std::string_view profile_path, int action, int hand) const;
		bool IsDefault(std::string_view profile_path, int action, int hand) const;

		bool SetPaths(std::string_view profile_path, int action, int hand, std::vector<std::string> subpaths,
			std::string* error = nullptr);

		std::vector<std::string> Choices(std::string_view profile_path, int action, int hand) const;

		std::vector<PadXRActions::Binding> BindingsFor(std::string_view profile_path) const;

		using Getter = std::function<std::optional<std::string>(const std::string& key)>;
		LoadReport Load(const Getter& get);

		using Setter = std::function<void(const std::string& key, const std::optional<std::string>& value)>;
		void Save(const Setter& set) const;

	private:
		std::map<std::string, std::vector<std::string>> m_slots;
		std::map<std::string, std::vector<std::string>> m_defaults;
	};

	namespace PadMotionMap
	{
		namespace M = VR::PadXR::Motion;

		inline constexpr const char* kKeyPrefix = "padMotion.";

		const char* InputValue(M::MapInput in);
		std::string Key(M::MapInput in);
		std::string InputName(M::MapInput in);

		const char* TargetValue(s8 target);
		std::string TargetName(s8 target);
		std::optional<s8> ParseTarget(std::string_view value);
		std::vector<s8> Choices(M::MapInput in);

		using KeyValues = std::vector<std::pair<std::string, std::string>>;

		struct Report
		{
			int taken = 0;
			std::vector<std::string> refused;
		};

		M::PadMap ApplyLayer(const M::PadMap& below, const KeyValues& kv, Report* report);

		struct Resolved
		{
			M::PadMap global;
			M::PadMap map;
			Report global_report;
			Report game_report;
		};
		Resolved Resolve(const KeyValues& global, const KeyValues* game);

		std::string Check(const M::PadMap& map);

		bool Assign(M::PadMap& map, M::MapInput in, s8 target, std::string* error = nullptr);

		void Save(const M::PadMap& map, const M::PadMap& below, const Model::Setter& set);

		class Cache
		{
		public:
			const M::PadMap& Get(const KeyValues& global, const KeyValues* game, bool* changed = nullptr,
				Resolved* fresh = nullptr);

		private:
			bool m_have = false;
			KeyValues m_global, m_game;
			bool m_has_game = false;
			M::PadMap m_map = M::DefaultPadMap();
		};
	}
}
