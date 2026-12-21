// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Types.h"
#include "common/YAML.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace VR::Mods
{
	static constexpr u32 VU1_MICRO_BYTES = 0x4000;

	struct Guard
	{
		u32 address = 0;
		u32 equals = 0;
		u32 width = 4;
		bool relative = false;
	};

	struct Vu1Signature
	{
		u32 micro = 0;
		std::vector<u32> words;
	};

	struct Vu1Patch
	{
		std::vector<Vu1Signature> match;
		u32 micro = 0;
		std::vector<u32> words;
	};

	struct EeWord
	{
		u32 address = 0;
		u32 value = 0;
		std::optional<u32> original;
		bool relative = false;
		u8 width = 4;
	};

	inline constexpr u32 kAtPage = 4096;

	struct At
	{
		u32 address = 0;
		u32 length = 0;
		std::array<u8, 32> sha256{};
	};

	struct Find
	{
		std::vector<u8> bytes;
		std::vector<u8> mask;
		u32 lo = 0, hi = 0;
		u32 align = 4;
	};

	enum RunsIn : u8
	{
		RUNS_OFFLINE = 1 << 0,
		RUNS_LAN = 1 << 1,
		RUNS_ONLINE = 1 << 2,
	};

	enum class NetMode
	{
		Offline,
		Networked,
	};

	enum Roles : u8
	{
		ROLE_HOST = 1 << 0,
		ROLE_JOINER = 1 << 1,
	};

	struct RoleWord
	{
		bool via_pointer = false;
		u32 address = 0;
		u32 pointer = 0;
		u32 offset = 0;
		u32 host = 0;
		u32 joiner = 0;
	};

	struct NetGate
	{
		u32 address = 0;
		u32 lan = 0;
		u32 online = 0;
		std::optional<RoleWord> role;
	};

	struct OnlineApproval
	{
		std::string service;
		std::string by;
	};

	struct Mod
	{
		std::string serial;
		std::string name;
		std::string source;
		std::string slug;
		std::string version;
		u8 runs_in = RUNS_OFFLINE;
		bool runs_in_stated = false;
		std::string effect;
		bool effect_old_spelling = false;
		bool game_no_network = false;
		std::optional<NetGate> gate;
		u8 roles = 0;
		std::optional<bool> both_must_run;
		std::vector<OnlineApproval> online_approval;
		bool user = false;
		std::vector<u32> crcs;
		bool from_fallback = false;
		bool enabled = true;
		bool restart_required = true;
		bool own_enabled = true;
		std::vector<Guard> guards;
		std::vector<Vu1Patch> vu1;
		std::vector<EeWord> ee;
		std::optional<Find> find;
		std::optional<At> at;
		std::optional<int> ee_cycle_rate;
		std::vector<std::string> patch_sections;
	};

	int FindSearch(const Mod& m, const u8* ram, u32 ram_size, u32* at);
	bool FindHolds(const Mod& m, const u8* ram, u32 ram_size, u32 at);

	bool CodeInMemory(const Mod& m, const u8* ram, u32 ram_size, const u8* micro, u32 micro_size);

	std::vector<Mod> ParseYAML(std::string_view text, std::string_view source, std::vector<std::string>* errors);

	class Vu1Tracker
	{
	public:
		struct Write
		{
			const Vu1Patch* patch;
		};

		void Reset();
		void SetPatches(std::vector<const Vu1Patch*> patches);
		bool HasPatches() const { return !m_patches.empty(); }

		std::vector<Write> OnUpload(u32 addr, const void* data, u32 size_bytes);

		void Commit(const Vu1Patch& patch);

		bool Matches(const Vu1Patch& patch) const;
		bool Present(const Vu1Patch& patch) const;

	private:
		void Store(u32 addr, const u8* data, u32 size_bytes);

		std::array<u8, VU1_MICRO_BYTES> m_shadow{};
		std::vector<const Vu1Patch*> m_patches;
	};

	void EnsureLoaded();
	void Reset();
	const std::vector<Mod>& All();
	const std::vector<std::string>& LoadIssues();
	const std::vector<std::string>& LoadNotes();

	enum class LineState : u8
	{
		Active,
		Waiting,
		Off,
		Refused,
		NotHere,
	};
	struct Line
	{
		std::string slug;
		u32 version = 0;
		std::string name;
		std::string description;
		u8 kind = 0;
		bool theirs = false;
		std::string by;
		bool restart_required = true;
		bool enabled = false;
		LineState state = LineState::Off;
		std::string reason;
		std::string note;
		std::string turned_on_for;
		std::vector<std::pair<std::string, std::string>> dependencies;
		bool vr_profile_binds = false;
		std::string source;
		bool user = false;
	};
	struct LiveFacts
	{
		bool refused = false;
		std::string refused_why;
		bool enabled = false;
		bool feature = false;
		bool bound = false;
		bool applies = false;
		std::string held_why;
		std::string not_here;
		bool has_find = false, anchor_found = false;
		bool has_ee = false, armed = false;
		bool has_vu1 = false, vu1_present = false;
	};
	LineState StateOf(const LiveFacts& f, std::string* why);
	std::string NotHereReason(const Mod& m, u32 crc, NetMode mode);
	bool HeldByAdapter(const Mod& m, u32 crc, NetMode mode);
	std::string AdapterHeldNotice(const Mod& m, bool in_memory);
	class NoticeOnce
	{
	public:
		bool First(const std::string& key);
		void Clear();

	private:
		std::vector<std::string> m_said;
	};
	std::vector<Line> Lines(std::string_view serial, u32 crc);
	std::vector<Line> Lines();
	bool IsOn(std::string_view serial, std::string_view slug);
	bool IsOn(std::string_view slug);
	struct Collision
	{
		const Mod* a = nullptr;
		const Mod* b = nullptr;
		bool vu1 = false;
		bool guard = false;
		u32 address = 0;
		u32 shared = 0;
	};
	std::vector<Collision> DropCollisions(std::vector<const Mod*>& active);
	std::string CollisionText(const Collision& c);
	std::vector<Mod> ModsOf(std::string_view serial);
	std::string CollidesWith(const std::vector<Mod>& mods, std::string_view slug, const std::vector<std::string>& on);
	std::vector<const Mod*> Select(std::string_view serial, u32 crc, NetMode mode, std::vector<Collision>* collisions = nullptr);
	bool AppliesOnCrc(const Mod& m, u32 crc);
	std::vector<const Mod*> Select(std::string_view serial, u32 crc);
	bool NeedsGate(const Mod& m);
	bool NeedsRoleWord(const Mod& m);
	bool NeedsBothMustRun(const Mod& m);
	bool NeedsOnlineApproval(const Mod& m);
	bool RunsInMode(const Mod& m, NetMode mode);
	std::string RunsInText(const Mod& m);
	inline constexpr char kOriginOurs[] = "PenguinVR";
	inline constexpr char kOriginRefusal[] =
		"origin: is 'PenguinVR' or the authors' names, or a map naming the tweak ('name') and its authors ('by')";
	inline constexpr char kOriginRepeated[] = "origin: is stated more than once";
	struct Origin
	{
		bool stated = false;
		bool ours = false;
		std::string by;
	};
	bool ParseOrigin(const ryml::ConstNodeRef& entry, Origin& out, std::string& why);
	bool ParseNetplay(const ryml::ConstNodeRef& entry, Mod& out, std::string& why);

	void OnVsync();
	void OnVU1Upload(u32 addr, const void* data, u32 size_bytes);
	void OnStateLoaded();

	extern const bool kShippedOverclockOnlyWhileOn;
	struct ShippedRate
	{
		int rate = 0;
		std::string name;
		std::string source;
	};
	std::optional<ShippedRate> ShippedOverclock(std::string_view serial, u32 crc, NetMode mode = NetMode::Offline,
		const std::vector<std::string>& patches_off = {});
	int ResolveEECycleRate(std::optional<int> per_game, std::optional<int> shipped, int current);
	std::string AsShippedLabel(std::string_view serial, u32 crc, std::string_view as_shipped, int option_offset,
		size_t option_count, const std::function<std::string(size_t)>& option_text);

	struct PatchSwitch
	{
		std::string section;
		std::string name;
		std::string source;
	};
	std::vector<PatchSwitch> PatchSwitches(std::string_view serial, u32 crc, NetMode mode = NetMode::Offline);
	inline NetMode NetModeOf(bool eth_enabled) { return eth_enabled ? NetMode::Networked : NetMode::Offline; }
	bool NoNetworkPlay(std::string_view serial);
	NetMode NetModeFor(std::string_view serial, bool eth_enabled);
	inline bool BoundNoNetwork(std::string_view serial, bool eth_enabled)
	{
		return eth_enabled && NetModeFor(serial, eth_enabled) == NetMode::Offline;
	}
	inline constexpr char kNoNetworkPlayNote[] = "this game has no network play, so the network adapter does not turn it off";

	enum class PatchRowState
	{
		Off,
		On,
		OnByEntry,
		OffByPlayer,
	};
	PatchRowState PatchRowStateOf(std::string_view section, bool switched, const std::vector<std::string>& enable,
		const std::vector<std::string>& disable);
	enum class PatchRowChoice
	{
		ByEntry,
		PlayerOn,
		PlayerOff,
	};
	bool ApplyPatchRowChoice(std::string_view section, PatchRowChoice choice, std::vector<std::string>& enable,
		std::vector<std::string>& disable);

	u32 FilesGeneration();
	void NoteFilesChanged();
	class AsShippedCache
	{
	public:
		const std::string& Get(std::string_view serial, u32 crc, const std::function<std::string()>& compute);
		void Invalidate() { m_valid = false; }
		size_t Computes() const { return m_computes; }

	private:
		bool m_valid = false;
		std::string m_serial;
		u32 m_crc = 0;
		u32 m_generation = 0;
		std::string m_label;
		size_t m_computes = 0;
	};

	std::vector<std::pair<u32, u32>> WordsToRestore(const Mod& m, const std::function<u32(u32)>& read);
	void OnPatchListsChanged();
	struct PatchMerge
	{
		std::vector<std::string> enabled;
		std::vector<PatchSwitch> switched_on;
		std::vector<PatchSwitch> kept_off;
	};
	PatchMerge MergePatchSwitches(const std::vector<std::string>& enable, const std::vector<std::string>& disable,
		const std::vector<PatchSwitch>& switches);
	std::vector<std::string> MissingPatchSections(const Mod& m, const std::vector<std::string>& active);
}
