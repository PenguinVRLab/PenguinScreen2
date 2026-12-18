// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "VR/QuickMenuPad.h"

#include "SIO/Pad/Pad.h"

#include "common/SettingsInterface.h"

#include <algorithm>
#include <string_view>

#include <fmt/format.h>

namespace VR::QuickMenuPad
{
	std::vector<std::string> HomeButtonBindings()
	{
		std::vector<std::string> out;
		for (u32 i = 0; i < kHomeButtonPads; i++)
			out.push_back(fmt::format("SDL-{}/Guide", i));
		return out;
	}

	bool IsHomeButtonBinding(const std::string& binding)
	{
		constexpr std::string_view pre = "SDL-", post = "/Guide";
		const std::string_view b = binding;
		if (b.size() <= pre.size() + post.size() || b.substr(0, pre.size()) != pre || b.substr(b.size() - post.size()) != post)
			return false;
		const std::string_view num = b.substr(pre.size(), b.size() - pre.size() - post.size());
		return std::all_of(num.begin(), num.end(), [](char c) { return c >= '0' && c <= '9'; });
	}

	bool MentionsHomeButton(const std::string& binding)
	{
		size_t start = 0;
		while (start <= binding.size())
		{
			size_t end = binding.find('&', start);
			if (end == std::string::npos)
				end = binding.size();
			std::string part = binding.substr(start, end - start);
			const size_t first = part.find_first_not_of(' ');
			const size_t last = part.find_last_not_of(' ');
			part = (first == std::string::npos) ? std::string() : part.substr(first, last - first + 1);
			if (IsHomeButtonBinding(part))
				return true;
			start = end + 1;
		}
		return false;
	}

	static std::vector<std::string> AddHomeToPauseMenu(SettingsInterface& si)
	{
		const std::vector<std::string> have = si.GetStringList(kHotkeySection, kPauseHotkeyName);
		std::vector<std::string> added;
		for (const std::string& home : HomeButtonBindings())
		{
			if (std::find(have.begin(), have.end(), home) != have.end())
				continue;
			si.AddToStringList(kHotkeySection, kPauseHotkeyName, home.c_str());
			added.push_back(home);
		}
		return added;
	}

	void WriteHomeDefault(SettingsInterface& si)
	{
		AddHomeToPauseMenu(si);
		si.SetBoolValue(kMarkSection, kHomeMarkKey, true);
	}

	HomeStepReport ApplyHomeStepOnce(SettingsInterface& si)
	{
		HomeStepReport r;
		if (si.GetBoolValue(kMarkSection, kHomeMarkKey, false))
			return r;
		r.ran = true;
		r.changed = true;

		if (si.ContainsValue(kMarkSection, kOldMarkKey))
		{
			std::vector<std::string> quick = si.GetStringList(kHotkeySection, kHotkeyName);
			std::sort(quick.begin(), quick.end());
			if (quick == HomeButtonBindings())
			{
				si.DeleteValue(kHotkeySection, kHotkeyName);
				r.old_quick_menu_default_removed = true;
			}
			si.DeleteValue(kMarkSection, kOldMarkKey);
		}

		r.added_to_pause_menu = AddHomeToPauseMenu(si);

		for (u32 i = 0; i < Pad::NUM_CONTROLLER_PORTS; i++)
		{
			const std::string section = Pad::GetConfigSection(i);
			if (!si.ContainsValue(section.c_str(), kAnalogBindName))
				continue;
			const std::vector<std::string> binds = si.GetStringList(section.c_str(), kAnalogBindName);
			std::vector<std::string> keep;
			for (const std::string& b : binds)
			{
				if (IsHomeButtonBinding(b))
					r.analog_cleared.push_back(fmt::format("[{}] {}: {}", section, kAnalogBindName, b));
				else
					keep.push_back(b);
			}
			if (keep.size() == binds.size())
				continue;
			if (keep.empty())
			{
				si.DeleteValue(section.c_str(), kAnalogBindName);
				r.analog_left_unbound.push_back(section);
			}
			else
				si.SetStringList(section.c_str(), kAnalogBindName, keep);
		}

		auto scan = [&r, &si](const std::string& section, const char* skip_key) {
			for (const auto& [key, value] : si.GetKeyValueList(section.c_str()))
			{
				if (skip_key && key == skip_key)
					continue;
				if (MentionsHomeButton(value))
					r.other_home_bindings.push_back(fmt::format("[{}] {} = {}", section, key, value));
			}
		};
		scan(kHotkeySection, kPauseHotkeyName);
		for (u32 i = 0; i < Pad::NUM_CONTROLLER_PORTS; i++)
			scan(Pad::GetConfigSection(i), nullptr);

		si.SetBoolValue(kMarkSection, kHomeMarkKey, true);
		return r;
	}

	PausePress DecidePausePress(PauseHotkeyOver over, bool dialog_open)
	{
		if (dialog_open)
			return PausePress::Ignore;
		switch (over)
		{
			case PauseHotkeyOver::Nothing:
				return PausePress::Open;
			case PauseHotkeyOver::PauseMenu:
			case PauseHotkeyOver::Settings:
				return PausePress::Close;
			case PauseHotkeyOver::QuickMenu:
				return PausePress::CloseQuickMenu;
			case PauseHotkeyOver::OtherWindow:
			default:
				return PausePress::Ignore;
		}
	}

	bool PausePressNeedsCanPause(PausePress press)
	{
		return press == PausePress::Open;
	}

	bool PressActs(bool vr_session, bool has_vm)
	{
		(void)vr_session;
		return has_vm;
	}

	Back BackFrom(Entry opened_by, bool on_mods_page)
	{
		switch (opened_by)
		{
			case Entry::PauseMenuMain:
				return on_mods_page ? Back::MainPage : Back::PauseMenu;
			case Entry::PauseMenuMods:
				return Back::PauseMenu;
			case Entry::Direct:
			default:
				return on_mods_page ? Back::MainPage : Back::CloseMenu;
		}
	}

	bool StepChord(ChordState& s, bool select, bool down, float dt_s)
	{
		if (!(select && down))
		{
			s = ChordState{};
			return false;
		}
		s.held_s += dt_s;
		if (s.fired || s.held_s < kChordHoldSeconds - 1e-4f)
			return false;
		s.fired = true;
		return true;
	}
}

namespace VR::QuickMenuPad
{
	void ChordWatcher::SetButton(u32 pad, ChordButton button, bool pressed)
	{
		Pad* p = nullptr;
		for (Pad& q : m_pads)
		{
			if (q.id == pad)
				p = &q;
		}
		if (!p)
		{
			m_pads.push_back(Pad{pad});
			p = &m_pads.back();
		}
		(button == ChordButton::Select ? p->select : p->down) = pressed;
	}

	bool ChordWatcher::Tick(float dt_s)
	{
		m_fired.clear();
		for (Pad& p : m_pads)
		{
			if (StepChord(p.state, p.select, p.down, dt_s))
				m_fired.push_back(p.id);
		}
		return !m_fired.empty();
	}

	void ChordWatcher::Reset()
	{
		m_pads.clear();
		m_fired.clear();
	}
}
