// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Types.h"

#include <string>
#include <vector>

class SettingsInterface;

namespace VR::QuickMenuPad
{
	inline constexpr const char* kHotkeySection = "Hotkeys";
	inline constexpr const char* kHotkeyName = "OpenVRQuickMenu";
	inline constexpr const char* kPauseHotkeyName = "OpenPauseMenu";
	inline constexpr const char* kMarkSection = "UI";
	inline constexpr const char* kHomeMarkKey = "VRHomeButtonPauseMenuDefault";
	inline constexpr const char* kOldMarkKey = "VRQuickMenuHomeButtonDefault";
	inline constexpr const char* kAnalogBindName = "Analog";
	inline constexpr u32 kHomeButtonPads = 4;

	std::vector<std::string> HomeButtonBindings();
	bool IsHomeButtonBinding(const std::string& binding);
	bool MentionsHomeButton(const std::string& binding);

	void WriteHomeDefault(SettingsInterface& si);

	struct HomeStepReport
	{
		bool ran = false;
		bool changed = false;
		std::vector<std::string> added_to_pause_menu;
		std::vector<std::string> analog_cleared;
		std::vector<std::string> analog_left_unbound;
		bool old_quick_menu_default_removed = false;
		std::vector<std::string> other_home_bindings;
	};
	HomeStepReport ApplyHomeStepOnce(SettingsInterface& si);

	enum class PauseHotkeyOver : u8
	{
		Nothing,
		PauseMenu,
		QuickMenu,
		Settings,
		OtherWindow,
	};
	enum class PausePress : u8
	{
		Open,
		Close,
		CloseQuickMenu,
		Ignore,
	};
	PausePress DecidePausePress(PauseHotkeyOver over, bool dialog_open);

	bool PausePressNeedsCanPause(PausePress press);

	bool PressActs(bool vr_session, bool has_vm);

	enum class Entry : u8
	{
		Direct,
		PauseMenuMain,
		PauseMenuMods,
	};
	enum class Back : u8
	{
		CloseMenu,
		MainPage,
		PauseMenu,
	};
	Back BackFrom(Entry opened_by, bool on_mods_page);

	inline constexpr float kChordHoldSeconds = 1.0f;
	struct ChordState
	{
		float held_s = 0.0f;
		bool fired = false;
	};
	bool StepChord(ChordState& s, bool select, bool down, float dt_s);

	enum class ChordButton : u8
	{
		Select,
		Down,
	};
	class ChordWatcher
	{
	public:
		void SetButton(u32 pad, ChordButton button, bool pressed);
		bool Tick(float dt_s);
		const std::vector<u32>& FiredPads() const { return m_fired; }
		void Reset();

	private:
		struct Pad
		{
			u32 id = 0;
			bool select = false;
			bool down = false;
			ChordState state;
		};
		std::vector<Pad> m_pads;
		std::vector<u32> m_fired;
	};
}
