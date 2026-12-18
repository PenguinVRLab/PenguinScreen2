// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "VR/VRRelaunch.h"

#include "CDVD/CDVDcommon.h"
#include "VMManager.h"

#include "common/Console.h"
#include "common/FileSystem.h"

#include <cstddef>
#include <cstdlib>

#include <algorithm>
#include <mutex>
#include <iterator>
#include <string_view>

namespace VR::Relaunch
{
	namespace
	{
		constexpr std::string_view kValueOptions[] = {
			"--vr-seat", "-vr-seat", "--vr-cast", "-vr-cast", "--vr-seat-dirs", "-vr-seat-dirs", "--vr-seat-jsons",
			"-vr-seat-jsons", "-datapath", "-state", "-statefile", "-elf", "-gameargs", "-disc", "-logfile", "-texturepack",
		};
		constexpr std::string_view kDropped[] = {"-updatecleanup", "-setupwizard", "-testconfig", "-help", "-version", "-vr-info"};

		template <size_t N>
		bool In(const std::string_view (&a)[N], std::string_view s)
		{
			return std::find(std::begin(a), std::end(a), s) != std::end(a);
		}
	}

	std::vector<std::string> BuildArgs(const std::vector<std::string>& original, const Boot& boot)
	{
		std::vector<std::string> out;
		std::vector<std::string> target_options;
		std::vector<std::string> files;
		std::optional<bool> fast_boot;
		std::vector<size_t> texture_pack_at;
		bool no_more = false;
		for (size_t i = 0; i < original.size(); i++)
		{
			const std::string& a = original[i];
			if (no_more)
			{
				files.push_back(a);
				continue;
			}
			if (a == "--")
			{
				no_more = true;
				continue;
			}
			if (In(kValueOptions, a) && i + 1 < original.size())
			{
				const std::string& v = original[++i];
				if (a == "-state" || a == "-statefile")
					continue;
				if (a == "-elf" || a == "-disc")
				{
					target_options.push_back(a);
					target_options.push_back(v);
					continue;
				}
				if (a == "-texturepack")
				{
					texture_pack_at.push_back(out.size());
				}
				out.push_back(a);
				out.push_back(v);
				continue;
			}
			if (In(kDropped, a))
				continue;
			if (a == "-fastboot" || a == "-slowboot")
			{
				fast_boot = (a == "-fastboot");
				continue;
			}
			if (a == "-bios")
			{
				target_options.push_back(a);
				continue;
			}
			if (!a.empty() && a[0] == '-')
			{
				out.push_back(a);
				continue;
			}
			files.push_back(a);
		}

		const auto drop_texture_pack = [&out, &texture_pack_at]() {
			for (auto at = texture_pack_at.rbegin(); at != texture_pack_at.rend(); ++at)
				out.erase(out.begin() + static_cast<std::ptrdiff_t>(*at), out.begin() + static_cast<std::ptrdiff_t>(*at) + 2);
		};
		const auto choice = [&out](std::optional<bool> fast) {
			if (fast.has_value())
				out.push_back(fast.value() ? "-fastboot" : "-slowboot");
		};
		if (boot.source == Boot::Source::None)
		{
			drop_texture_pack();
			return out;
		}
		const bool known = boot.source != Boot::Source::Unknown &&
						   (!boot.elf_override.empty() || boot.source == Boot::Source::Disc || boot.source == Boot::Source::NoDisc ||
							   !boot.path.empty());
		if (!known)
		{
			choice(fast_boot);
			out.insert(out.end(), target_options.begin(), target_options.end());
			if (!files.empty())
			{
				out.push_back("--");
				out.insert(out.end(), files.begin(), files.end());
			}
			return out;
		}
		{
			bool same_game = false;
			if (boot.source == Boot::Source::File)
				same_game = std::find(files.begin(), files.end(), boot.path) != files.end();
			else if (boot.source == Boot::Source::Disc)
				for (size_t t = 0; t + 1 < target_options.size(); t++)
					same_game |= (target_options[t] == "-disc" && target_options[t + 1] == boot.path);
			if (!same_game)
				drop_texture_pack();
		}
		choice(boot.fast_boot);
		if (!boot.elf_override.empty())
		{
			out.push_back("-elf");
			out.push_back(boot.elf_override);
		}
		switch (boot.source)
		{
			case Boot::Source::Disc:
				out.push_back("-disc");
				out.push_back(boot.path);
				break;
			case Boot::Source::NoDisc:
				out.push_back("-bios");
				break;
			case Boot::Source::File:
			default:
				if (!boot.path.empty())
				{
					out.push_back("--");
					out.push_back(boot.path);
				}
				break;
		}
		return out;
	}

	Boot BootFrom(const VMBootParameters& b)
	{
		Boot boot;
		boot.elf_override = b.elf_override;
		boot.path = b.filename;
		boot.fast_boot = b.fast_boot;
		if (b.source_type == CDVD_SourceType::Disc)
			boot.source = Boot::Source::Disc;
		else if (b.source_type == CDVD_SourceType::NoDisc)
			boot.source = Boot::Source::NoDisc;
		else if (!b.filename.empty() || !b.elf_override.empty())
			boot.source = Boot::Source::File;
		return boot;
	}

	Boot WithDiscNow(Boot boot, const std::string& disc_path_now)
	{
		if (boot.source == Boot::Source::File && boot.elf_override.empty() && !disc_path_now.empty())
			boot.path = disc_path_now;
		return boot;
	}

	Boot WithGameStillThere(Boot boot, const std::function<bool(const std::string&)>& exists)
	{
		if (boot.source != Boot::Source::File)
			return boot;
		for (const std::string* file : {&boot.path, &boot.elf_override})
		{
			if (!file->empty() && !exists(*file))
			{
				Boot list;
				list.source = Boot::Source::None;
				return list;
			}
		}
		return boot;
	}

	namespace
	{
		std::mutex s_boot_mutex;
		Boot s_recorded_boot;
	}

	void RecordBoot(const VMBootParameters& params)
	{
		Boot boot = BootFrom(params);
		std::lock_guard lock(s_boot_mutex);
		s_recorded_boot = std::move(boot);
	}

	void OnBootEnded(const VMBootParameters& params, bool succeeded)
	{
		if (succeeded)
			RecordBoot(params);
	}

	void OnVMShutdown()
	{
		ForgetRecordedBoot();
	}


	Boot RecordedBoot()
	{
		std::lock_guard lock(s_boot_mutex);
		return s_recorded_boot;
	}

	void ForgetRecordedBoot()
	{
		std::lock_guard lock(s_boot_mutex);
		s_recorded_boot = {};
	}


	std::string ChooseProgram(const std::string& self_exe, const char* appimage_env, const char* appdir_env)
	{
		if (!appimage_env || !*appimage_env || !appdir_env || !*appdir_env)
			return self_exe;
		std::string dir(appdir_env);
		while (dir.size() > 1 && dir.back() == '/')
			dir.pop_back();
		const bool inside = self_exe.size() > dir.size() && self_exe.compare(0, dir.size(), dir) == 0 && self_exe[dir.size()] == '/';
		return inside ? std::string(appimage_env) : self_exe;
	}

	std::string CouldNotCloseText(std::string_view why)
	{
		return "The emulator could not close: " + std::string(why) + ". Your switches are saved; restart the emulator to apply them.";
	}

	std::string Pending::Settle(bool shutdown_proceeds, std::vector<std::string> args, std::string_view why)
	{
		if (shutdown_proceeds)
		{
			m_args = std::move(args);
			return {};
		}
		m_args.reset();
		return CouldNotCloseText(why);
	}
	bool RestartAfterGameClosed(bool armed, bool app_exits)
	{
		return armed && !app_exits;
	}

	namespace
	{
		std::mutex s_close_mutex;
		std::string s_close_pending;
		bool s_close_armed = false;
	}

	void PendRestartAfterGameCloses(std::string game)
	{
		std::lock_guard lock(s_close_mutex);
		s_close_pending = std::move(game);
	}

	void CancelRestartAfterGameCloses()
	{
		std::lock_guard lock(s_close_mutex);
		s_close_pending.clear();
	}

	void GameShutdownRequested(std::string_view game)
	{
		std::lock_guard lock(s_close_mutex);
		if (!s_close_pending.empty() && s_close_pending == game)
			s_close_armed = true;
		s_close_pending.clear();
	}

	bool TakeRestartAfterGameCloses()
	{
		std::lock_guard lock(s_close_mutex);
		const bool armed = s_close_armed;
		s_close_armed = false;
		s_close_pending.clear();
		return armed;
	}

	Boot RestartBoot(bool to_game_list, const std::string& disc_path_now)
	{
		Boot boot;
		if (to_game_list)
		{
			boot.source = Boot::Source::None;
			return boot;
		}
		boot = WithDiscNow(RecordedBoot(), disc_path_now);
		const bool was_file = (boot.source == Boot::Source::File);
		boot = WithGameStillThere(std::move(boot), GameFileIsThere);
		if (was_file && boot.source == Boot::Source::None)
			Console.Warning("(VR) Restart: the game's file is no longer there; restarting to the game list.");
		return boot;
	}

	bool GameFileIsThere(const std::string& file)
	{
		return FileSystem::FileExists(file.c_str());
	}
}
