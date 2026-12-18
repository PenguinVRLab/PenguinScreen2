// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "BuildVersion.h"
#include "CDVD/CDVDcommon.h"
#include "GS/Renderers/Common/GSDevice.h"
#include "GS/Renderers/Common/GSTexture.h"
#include "Achievements.h"
#include "CDVD/CDVDdiscReader.h"
#include "GameList.h"
#include "Host.h"
#include "Host/AudioStream.h"
#include "INISettingsInterface.h"
#include "ImGui/FullscreenUI.h"
#include "ImGui/FullscreenUI_Internal.h"
#include "ImGui/ImGuiDrawnModal.h"
#include "ImGui/ImGuiFullscreen.h"
#include "ImGui/ImGuiManager.h"
#include "ImGui/ImGuiOverlays.h"
#include "Input/InputManager.h"
#include "MTGS.h"
#include "Patch.h"
#include "SupportURLs.h"
#include "USB/USB.h"
#include "VMManager.h"
#include "ps2/BiosTools.h"
#ifdef ENABLE_VR
#include "VR/XRCompositor.h"
#include "VR/HandCapture.h"
#include "VR/NearField.h"
#include "VR/VRBigPicture.h"
#include "VR/VRManager.h"
#include "VR/VRMods.h"
#include "VR/VRModsMenu.h"
#include "VR/QuickMenuPad.h"
#include "VR/PadXRSettingsModel.h"
#include "VR/PadXR.h"
#include "VR/VRRelaunch.h"
#include "VR/VROptionsReadout.h"
#include "VR/WorldProjection.h"
#include "VR/VRProfileDB.h"
#include "common/Timer.h"
#endif

#include "common/Console.h"
#include "common/Error.h"
#include "common/FileSystem.h"
#include "common/Path.h"
#include "common/SettingsInterface.h"
#include "common/SmallString.h"
#include "common/StringUtil.h"
#include "common/Threading.h"

#include "SIO/Memcard/MemoryCardFile.h"
#include "SIO/Pad/Pad.h"
#include "SIO/Sio.h"

#include "IconsFontAwesome.h"
#include "IconsPromptFont.h"
#include "imgui.h"
#include "imgui_internal.h"

#include "fmt/chrono.h"

#ifdef ENABLE_VR
namespace FullscreenUI
{
	enum class VRQuickPage
	{
		Main,
		Mods,
		View,
	};
	enum class VRQuickClose
	{
		Resume,
		SystemButton,
		CloseGame,
	};
	static VRQuickPage s_vr_quick_page = VRQuickPage::Main;
	static std::vector<VR::OptionsReadout::Row> s_vr_readout;
	static std::vector<VR::ViewTier::MenuRow> s_vr_view_rows;
	static VR::ViewTier::EntryRow s_vr_view_entry;
	static bool s_vr_view_picked = false;
	static bool s_vr_readout_ready = false;
	static u32 s_vr_snapshot_seq = 0;
	static bool s_vr_snapshot_pending = false;
	static Common::Timer::Value s_vr_snapshot_time = 0;
	static bool s_vr_dialog_open = false;
	static VR::QuickMenuPad::Entry s_vr_quick_entry = VR::QuickMenuPad::Entry::Direct;

	static void RequestVRMenuSnapshot();
	static void RequestVRQuickMenuClose(VRQuickClose via);
	static void DrawVRModsPage(bool just_focused);
	static void DrawVRViewPage(bool just_focused);
	static void ResetVRQuickMenuState();
	static void ReportVRRestartRefused(std::string text);
	static void OpenVRQuickMenuFromPauseMenu(VR::QuickMenuPad::Entry entry);
	static void VRQuickMenuBackToPauseMenu();
	static void VRArmRestartAfterGameCloses();
	static void VRDisarmRestartAfterGameCloses();
}
#endif

namespace FullscreenUI
{
	static void OpenPauseMenuOnGSThread();
}

TinyString FullscreenUI::TimeToPrintableString(time_t t)
{
	struct tm lt = {};
#ifdef _MSC_VER
	localtime_s(&lt, &t);
#else
	localtime_r(&t, &lt);
#endif

	TinyString ret;
	std::strftime(ret.data(), ret.buffer_size(), "%c", &lt);
	ret.update_size();
	return ret;
}

void FullscreenUI::GetStandardSelectionFooterText(SmallStringBase& dest, bool back_instead_of_cancel)
{
	if (IsGamepadInputSource())
	{
		const bool circleOK = ImGui::GetIO().ConfigNavSwapGamepadButtons;
		const auto glyphs = GetGamepadGlyphs();
		ImGuiFullscreen::CreateFooterTextString(
			dest,
			std::array{
				std::make_pair(glyphs.dpad_ud, FSUI_VSTR("Change Selection")),
				std::make_pair(glyphs.confirm(circleOK), FSUI_VSTR("Select")),
				std::make_pair(glyphs.cancel(circleOK), back_instead_of_cancel ? FSUI_VSTR("Back") : FSUI_VSTR("Cancel")),
			});
	}
	else
	{
		ImGuiFullscreen::CreateFooterTextString(
			dest, std::array{
					  std::make_pair(ICON_PF_ARROW_UP ICON_PF_ARROW_DOWN, FSUI_VSTR("Change Selection")),
					  std::make_pair(ICON_PF_ENTER, FSUI_VSTR("Select")),
					  std::make_pair(ICON_PF_ESC, back_instead_of_cancel ? FSUI_VSTR("Back") : FSUI_VSTR("Cancel")),
				  });
	}
}

void FullscreenUI::SetStandardSelectionFooterText(bool back_instead_of_cancel)
{
	SmallString text;
	GetStandardSelectionFooterText(text, back_instead_of_cancel);
	ImGuiFullscreen::SetFullscreenFooterText(text);
}

void ImGuiFullscreen::GetChoiceDialogHelpText(SmallStringBase& dest)
{
	FullscreenUI::GetStandardSelectionFooterText(dest, false);
}

void ImGuiFullscreen::GetFileSelectorHelpText(SmallStringBase& dest)
{
	if (IsGamepadInputSource())
	{
		const bool circleOK = ImGui::GetIO().ConfigNavSwapGamepadButtons;
		const bool swapNorthWest = ImGuiManager::IsGamepadNorthWestSwapped();
		const auto glyphs = GetGamepadGlyphs();
		ImGuiFullscreen::CreateFooterTextString(
			dest, std::array{
					  std::make_pair(glyphs.dpad_ud, FSUI_VSTR("Change Selection")),
					  std::make_pair(swapNorthWest ? glyphs.west : glyphs.north, FSUI_VSTR("Parent Directory")),
					  std::make_pair(glyphs.confirm(circleOK), FSUI_VSTR("Select")),
					  std::make_pair(glyphs.cancel(circleOK), FSUI_VSTR("Cancel")),
				  });
	}
	else
	{
		ImGuiFullscreen::CreateFooterTextString(
			dest,
			std::array{
				std::make_pair(ICON_PF_ARROW_UP ICON_PF_ARROW_DOWN, FSUI_VSTR("Change Selection")),
				std::make_pair(ICON_PF_BACKSPACE, FSUI_VSTR("Parent Directory")),
				std::make_pair(ICON_PF_ENTER, FSUI_VSTR("Select")),
				std::make_pair(ICON_PF_ESC, FSUI_VSTR("Cancel")),
			});
	}
}

void ImGuiFullscreen::GetInputDialogHelpText(SmallStringBase& dest)
{
	if (IsGamepadInputSource())
	{
		const bool circleOK = ImGui::GetIO().ConfigNavSwapGamepadButtons;
		const auto glyphs = GetGamepadGlyphs();
		CreateFooterTextString(dest, std::array{
										 std::make_pair(ICON_PF_KEYBOARD, FSUI_VSTR("Enter Value")),
										 std::make_pair(glyphs.confirm(circleOK), FSUI_VSTR("Select")),
										 std::make_pair(glyphs.cancel(circleOK), FSUI_VSTR("Cancel")),
									 });
	}
	else
	{
		CreateFooterTextString(dest, std::array{
										 std::make_pair(ICON_PF_KEYBOARD, FSUI_VSTR("Enter Value")),
										 std::make_pair(ICON_PF_ENTER, FSUI_VSTR("Select")),
										 std::make_pair(ICON_PF_ESC, FSUI_VSTR("Cancel")),
									 });
	}
}

void FullscreenUI::ApplyLayoutSettings(const SettingsInterface* bsi)
{
	ImGuiIO& io = ImGui::GetIO();
#define GET_SETTINGS_VALUE(type, section, key, default) \
	(bsi ? bsi->Get##type##Value(section, key, default) : Host::GetBase##type##SettingValue(section, key, default))

	SmallString swap_mode = GET_SETTINGS_VALUE(SmallString, "UI", "SwapOKFullscreenUI", "auto");

	SmallString sdl2_nintendo_mode = GET_SETTINGS_VALUE(SmallString, "UI", "SDL2NintendoLayout", "false");
	SmallString glyph_mode = GET_SETTINGS_VALUE(SmallString, "UI", "FullscreenUIGlyphStyle", "auto");

	const auto parse_glyph_layout = [](const SmallString& mode) -> InputLayout {
		if (mode == "xbox")
			return InputLayout::Xbox;
		if (mode == "playstation")
			return InputLayout::Playstation;
		if (mode == "nintendo")
			return InputLayout::Nintendo;
		return InputLayout::Unknown;
	};

	switch (parse_glyph_layout(glyph_mode))
	{
		case InputLayout::Xbox:
			InputManager::SetGamepadIconPreference(InputLayout::Xbox);
			break;
		case InputLayout::Playstation:
			InputManager::SetGamepadIconPreference(InputLayout::Playstation);
			break;
		case InputLayout::Nintendo:
			InputManager::SetGamepadIconPreference(InputLayout::Nintendo);
			break;
		default:
			InputManager::SetGamepadIconPreference(InputLayout::Unknown);
			break;
	}

	const InputLayout layout = ImGuiFullscreen::GetGamepadLayout();

	if ((sdl2_nintendo_mode == "true" || sdl2_nintendo_mode == "auto") && layout == InputLayout::Nintendo)
	{
		ImGuiManager::SwapGamepadNorthWest(true);

		if (swap_mode == "auto")
		{
			io.ConfigNavSwapGamepadButtons = true;
			return;
		}
	}
	else
		ImGuiManager::SwapGamepadNorthWest(false);

	if (swap_mode == "true")
		io.ConfigNavSwapGamepadButtons = true;
	else if (swap_mode == "false")
		io.ConfigNavSwapGamepadButtons = false;
	else if (swap_mode == "auto")
	{
		if (layout == InputLayout::Nintendo)
		{
			io.ConfigNavSwapGamepadButtons = true;
			return;
		}

		if (Host::LocaleCircleConfirm())
		{
			io.ConfigNavSwapGamepadButtons = true;
			return;
		}

		SmallString bios_selection = GET_SETTINGS_VALUE(SmallString, "Filenames", "BIOS", "");

		if (bios_selection != "")
		{
			u32 bios_version, bios_region;
			std::string bios_description, bios_zone;
			if (IsBIOS(Path::Combine(EmuFolders::Bios, bios_selection).c_str(), bios_version, bios_description, bios_region, bios_zone))
			{
				if (bios_region == 0 || bios_region == 4 || bios_region == 6)
				{
					io.ConfigNavSwapGamepadButtons = true;
					return;
				}
			}
		}

		io.ConfigNavSwapGamepadButtons = false;
		return;
	}
	else
		io.ConfigNavSwapGamepadButtons = false;
#undef GET_SETTINGS_VALUE
}

void FullscreenUI::LocaleChanged()
{
	ApplyLayoutSettings();
}

void FullscreenUI::GamepadLayoutChanged()
{
	ApplyLayoutSettings();
}

void FullscreenUI::PreferEnglishGameListChanged()
{
	s_prefer_english_titles = Host::GetBaseBoolSettingValue("UI", "PreferEnglishGameList", false);
}

void FullscreenUI::DrawSvgTexture(GSTexture* padded_texture, ImVec2 unpadded_size)
{
	if (padded_texture != GetPlaceholderTexture().get())
	{
		const ImVec2 padded_size(padded_texture->GetWidth(), padded_texture->GetHeight());
		const ImVec2 uv1 = unpadded_size / padded_size;
		ImGui::Image(reinterpret_cast<ImTextureID>(padded_texture->GetNativeHandle()), unpadded_size, ImVec2(0.0f, 0.0f), uv1);
	}
	else
	{
		ImGui::Image(reinterpret_cast<ImTextureID>(padded_texture->GetNativeHandle()), unpadded_size);
	}
}

void FullscreenUI::DrawCachedSvgTexture(const std::string& path, ImVec2 size, SvgScaling mode)
{
	DrawSvgTexture(GetCachedSvgTexture(path, size, mode), size);
}

void FullscreenUI::DrawCachedSvgTextureAsync(const std::string& path, ImVec2 size, SvgScaling mode)
{
	DrawSvgTexture(GetCachedSvgTextureAsync(path, size, mode), size);
}

void FullscreenUI::DrawListSvgTexture(ImDrawList* drawList, GSTexture* padded_texture, const ImVec2& p_min, const ImVec2& p_unpadded_max)
{
	const ImVec2 unpadded_size = p_unpadded_max - p_min;
	if (padded_texture != GetPlaceholderTexture().get())
	{
		const ImVec2 padded_size(padded_texture->GetWidth(), padded_texture->GetHeight());
		const ImVec2 uv1 = unpadded_size / padded_size;
		drawList->AddImage(reinterpret_cast<ImTextureID>(padded_texture->GetNativeHandle()), p_min, p_unpadded_max, ImVec2(0.0f, 0.0f), uv1);
	}
	else
	{
		drawList->AddImage(reinterpret_cast<ImTextureID>(padded_texture->GetNativeHandle()), p_min, p_unpadded_max);
	}
}

bool FullscreenUI::Initialize()
{
	if (s_initialized)
		return true;

	if (s_tried_to_initialize)
		return false;

	ImGuiFullscreen::SetTheme(Host::GetBaseStringSettingValue("UI", "FullscreenUITheme", "Dark"));
	ImGuiFullscreen::UpdateLayoutScale();
	ImGuiFullscreen::UpdateFontScale();
	ApplyLayoutSettings();
	PreferEnglishGameListChanged();

	if (!ImGuiFullscreen::Initialize("fullscreenui/placeholder.png") || !LoadResources())
	{
		DestroyResources();
		ImGuiFullscreen::Shutdown(true);
		s_tried_to_initialize = true;
		return false;
	}

	s_initialized = true;
	s_hotkey_list_cache = InputManager::GetHotkeyList();
	MTGS::SetRunIdle(true);

	LoadCustomBackground();

	if (VMManager::HasValidVM())
	{
		UpdateGameDetails(VMManager::GetDiscPath(), VMManager::GetDiscSerial(), VMManager::GetTitle(s_prefer_english_titles), VMManager::GetDiscCRC(),
			VMManager::GetCurrentCRC());
	}
	else
	{
		const bool open_main_window = s_current_main_window == MainWindowType::None;
		if (open_main_window)
			ReturnToMainWindow();
	}

	ForceKeyNavEnabled();
	return true;
}

bool FullscreenUI::IsInitialized()
{
	return s_initialized;
}

void FullscreenUI::ReloadSvgResources()
{
	LoadSvgResources();
}

bool FullscreenUI::HasActiveWindow()
{
	return s_initialized && (s_current_main_window != MainWindowType::None || AreAnyDialogsOpen());
}

bool FullscreenUI::AreAnyDialogsOpen()
{
	return (s_save_state_selector_open || s_about_window_open || s_cover_downloader_open ||
			s_input_binding_type != InputBindingInfo::Type::Unknown || ImGuiFullscreen::IsChoiceDialogOpen() ||
			ImGuiFullscreen::IsFileSelectorOpen());
}

void FullscreenUI::CheckForConfigChanges(const Pcsx2Config& old_config)
{
	if (!IsInitialized())
		return;

	ImGuiFullscreen::SetTheme(Host::GetBaseStringSettingValue("UI", "FullscreenUITheme", "Dark"));

	MTGS::RunOnGSThread([]() {
		LoadCustomBackground();
	});

	if (old_config.Achievements.Enabled && !EmuConfig.Achievements.Enabled)
	{
		MTGS::RunOnGSThread([]() {
			if (s_current_main_window == MainWindowType::Achievements || s_current_main_window == MainWindowType::Leaderboards)
			{
				ReturnToPreviousWindow();
			}
		});
		MTGS::WaitGS(false, false, false);
	}

	if (old_config.FullpathToBios() != EmuConfig.FullpathToBios())
	{
		MTGS::RunOnGSThread([]() {
			ApplyLayoutSettings();
		});
	}
}

void FullscreenUI::OnVMStarted()
{
	if (!IsInitialized())
		return;

	MTGS::RunOnGSThread([]() {
		if (!IsInitialized())
			return;

#ifdef ENABLE_VR
		ResetVRQuickMenuState();
#endif
		s_current_main_window = MainWindowType::None;
		QueueResetFocus(FocusResetType::WindowChanged);
	});
}

void FullscreenUI::OnVMDestroyed()
{
	if (!IsInitialized())
		return;

	MTGS::RunOnGSThread([]() {
		if (!IsInitialized())
			return;

		s_pause_menu_was_open = false;
		s_was_paused_on_quick_menu_open = false;
		s_current_pause_submenu = PauseSubMenu::None;
#ifdef ENABLE_VR
		ResetVRQuickMenuState();
		VRDisarmRestartAfterGameCloses();
#endif
		ReturnToMainWindow();
	});
}

void FullscreenUI::GameChanged(std::string path, std::string serial, std::string title, u32 disc_crc, u32 crc)
{
	if (!IsInitialized())
		return;

	MTGS::RunOnGSThread([path = std::move(path), serial = std::move(serial), title = std::move(title), disc_crc, crc]() {
		if (!IsInitialized())
			return;

		UpdateGameDetails(std::move(path), std::move(serial), std::move(title), disc_crc, crc);
	});
}

void FullscreenUI::UpdateGameDetails(std::string path, std::string serial, std::string title, u32 disc_crc, u32 crc)
{
	if (!serial.empty())
		s_current_game_subtitle = fmt::format("{} / {:08X}", serial, crc);
	else
		s_current_game_subtitle = {};

	s_current_game_title = std::move(title);
	s_current_disc_serial = std::move(serial);
	s_current_disc_path = std::move(path);
	s_current_disc_crc = disc_crc;
}

void FullscreenUI::PauseForMenuOpen(bool set_pause_menu_open)
{
	s_was_paused_on_quick_menu_open = (VMManager::GetState() == VMState::Paused);
	if (Host::GetBoolSettingValue("UI", "PauseOnMenu", true) && !s_was_paused_on_quick_menu_open)
		Host::RunOnCPUThread([]() { VMManager::SetPaused(true); });

	s_pause_menu_was_open |= set_pause_menu_open;
}

void FullscreenUI::OpenPauseMenu()
{
	if (!VMManager::HasValidVM())
		return;

	if (SaveStateSelectorUI::IsOpen())
	{
		SaveStateSelectorUI::Close();
		return;
	}

	MTGS::RunOnGSThread([]() {
		if (!ImGuiManager::InitializeFullscreenUI() || s_current_main_window != MainWindowType::None)
			return;

		OpenPauseMenuOnGSThread();
	});
}

void FullscreenUI::OpenPauseMenuOnGSThread()
{
	PauseForMenuOpen(true);
	ForceKeyNavEnabled();
	s_current_main_window = MainWindowType::PauseMenu;
	s_current_pause_submenu = PauseSubMenu::None;
	QueueResetFocus(FocusResetType::WindowChanged);
}

#ifdef ENABLE_VR
namespace FullscreenUI
{
static VR::QuickMenuPad::PauseHotkeyOver VRPauseHotkeyOver()
{
	using Over = VR::QuickMenuPad::PauseHotkeyOver;
	switch (s_current_main_window)
	{
		case MainWindowType::None: return Over::Nothing;
		case MainWindowType::PauseMenu: return Over::PauseMenu;
		case MainWindowType::VRQuickMenu: return Over::QuickMenu;
		case MainWindowType::Settings: return Over::Settings;
		default: return Over::OtherWindow;
	}
}

static bool VRPauseHotkeyDialogOpen()
{
	return FullscreenUI::AreAnyDialogsOpen() || ImGuiFullscreen::IsMessageBoxDialogOpen() ||
		   ImGuiFullscreen::IsInputDialogOpen() || s_vr_dialog_open ||
		   ImGuiDrawnModal::AnyDrawnModalOpen() || s_achievements_login_open;
}
}

void FullscreenUI::OpenOrClosePauseMenu(std::function<bool()> can_open)
{
	if (!VMManager::HasValidVM())
		return;

	if (SaveStateSelectorUI::IsOpen())
	{
		SaveStateSelectorUI::Close();
		return;
	}

	MTGS::RunOnGSThread([can_open = std::move(can_open)]() {
		if (!ImGuiManager::InitializeFullscreenUI())
			return;
		const VR::QuickMenuPad::PausePress press =
			VR::QuickMenuPad::DecidePausePress(VRPauseHotkeyOver(), VRPauseHotkeyDialogOpen());
		if (VR::QuickMenuPad::PausePressNeedsCanPause(press) && !can_open())
		{
			Console.WriteLn("(VR) Pause menu hotkey: open refused (the online lock or the hardcore cooldown).");
			return;
		}
		switch (press)
		{
			case VR::QuickMenuPad::PausePress::Open:
				Console.WriteLn("(VR) Pause menu hotkey: open.");
				OpenPauseMenuOnGSThread();
				break;
			case VR::QuickMenuPad::PausePress::Close:
				if (s_current_main_window == MainWindowType::Settings)
					Console.WriteLn("(VR) Pause menu hotkey: closing the settings window to the game.");
				else
					Console.WriteLn("(VR) Pause menu hotkey: close.");
				ClosePauseMenu();
				break;
			case VR::QuickMenuPad::PausePress::CloseQuickMenu:
				Console.WriteLn("(VR) Pause menu hotkey: closing the quick menu to the game.");
				RequestVRQuickMenuClose(VRQuickClose::Resume);
				break;
			case VR::QuickMenuPad::PausePress::Ignore:
				Console.WriteLn("(VR) Pause menu hotkey: ignored (another menu or a dialog is open).");
				break;
		}
	});
}
#endif

void FullscreenUI::OpenVRQuickMenu()
{
	if (!VMManager::HasValidVM() || !ImGuiManager::InitializeFullscreenUI() || s_current_main_window != MainWindowType::None)
		return;
	const bool online = VMManager::IsNetworkAdapterOnForGame() || VMManager::IsOnlineLocked();
	if (!online)
		PauseForMenuOpen(true);
	else
		s_was_paused_on_quick_menu_open = (VMManager::GetState() == VMState::Paused);
	ForceKeyNavEnabled();
	s_current_main_window = MainWindowType::VRQuickMenu;
	s_current_pause_submenu = PauseSubMenu::None;
	QueueResetFocus(FocusResetType::WindowChanged);
#ifdef ENABLE_VR
	ResetVRQuickMenuState();
	RequestVRMenuSnapshot();
#endif
	Console.WriteLn("(VR) UiPanel: quick menu open (%s).", online ? "online: not paused, the pad is masked" : "paused");
}

void FullscreenUI::ToggleVRQuickMenu()
{
	if (IsVRQuickMenuOpen())
	{
#ifdef ENABLE_VR
		RequestVRQuickMenuClose(VRQuickClose::SystemButton);
#else
		ClosePauseMenu();
#endif
		return;
	}
	OpenVRQuickMenu();
}

bool FullscreenUI::IsVRQuickMenuOpen()
{
	return s_initialized && s_current_main_window == MainWindowType::VRQuickMenu;
}

void FullscreenUI::CloseVRUi()
{
	if (!IsInitialized())
		return;
	const bool quick = (s_current_main_window == MainWindowType::VRQuickMenu);
#ifdef ENABLE_VR
	if (quick)
	{
		RequestVRQuickMenuClose(VRQuickClose::SystemButton);
		return;
	}
#endif
	if (quick || s_current_main_window == MainWindowType::PauseMenu)
	{
		ClosePauseMenu();
		Console.WriteLn("(VR) UiPanel: %s closed (system button).", quick ? "quick menu" : "pause menu");
	}
}

void FullscreenUI::ClosePauseMenu()
{
#ifdef ENABLE_VR
	VRDisarmRestartAfterGameCloses();
#endif
	if (VRQuickMenuBlocksLeave())
		return;
	if (!IsInitialized() || !VMManager::HasValidVM())
		return;

	if (VMManager::GetState() == VMState::Paused && !s_was_paused_on_quick_menu_open)
		Host::RunOnCPUThread([]() { VMManager::SetPaused(false); });

	s_current_main_window = MainWindowType::None;
	s_current_pause_submenu = PauseSubMenu::None;
	s_pause_menu_was_open = false;
	QueueResetFocus(FocusResetType::WindowChanged);
}

void FullscreenUI::OpenPauseSubMenu(PauseSubMenu submenu)
{
#ifdef ENABLE_VR
	if (submenu != PauseSubMenu::Exit)
		VRDisarmRestartAfterGameCloses();
#endif
	if (VRQuickMenuBlocksLeave())
		return;
	s_current_main_window = MainWindowType::PauseMenu;
	s_current_pause_submenu = submenu;
	QueueResetFocus(FocusResetType::WindowChanged);
}

void FullscreenUI::Shutdown(bool clear_state)
{
	if (clear_state)
	{
		CancelAllHddOperations();
		CloseSaveStateSelector();
		CloseCoverDownloaderWindow();
		s_cover_image_map.clear();
		s_game_list_sorted_entries = {};
		s_game_list_directories_cache = {};
		s_game_cheat_unlabelled_count = 0;
		s_enabled_game_cheat_cache = {};
		s_game_cheats_list = {};
		s_enabled_game_patch_cache = {};
		s_game_patch_list = {};
		s_graphics_adapter_list_cache = {};
		s_current_game_title = {};
		s_current_game_subtitle = {};
		s_current_disc_serial = {};
		s_current_disc_path = {};
		s_current_disc_crc = 0;

		s_current_main_window = MainWindowType::None;
		s_current_pause_submenu = PauseSubMenu::None;
		s_pause_menu_was_open = false;
		s_was_paused_on_quick_menu_open = false;
		s_about_window_open = false;
#ifdef ENABLE_VR
		ResetVRQuickMenuState();
#endif
	}
	s_hotkey_list_cache = {};

	s_custom_background_texture.reset();
	s_custom_background_path.clear();
	s_custom_background_enabled = false;

	DestroyResources();
	ImGuiFullscreen::Shutdown(clear_state);
	s_initialized = false;
	s_tried_to_initialize = false;
}

#ifdef ENABLE_VR
static void NotePageShown(FullscreenUI::MainWindowType w)
{
	const char* shown = nullptr;
	switch (w)
	{
		case FullscreenUI::MainWindowType::Landing: shown = "the landing page"; break;
		case FullscreenUI::MainWindowType::GameList: shown = "the game list"; break;
		case FullscreenUI::MainWindowType::StartGame: shown = "the start game page"; break;
		case FullscreenUI::MainWindowType::Exit: shown = "the exit page"; break;
		case FullscreenUI::MainWindowType::GameListSettings: shown = "the game list settings"; break;
		case FullscreenUI::MainWindowType::Settings: shown = "the settings"; break;
		case FullscreenUI::MainWindowType::Achievements: shown = VMManager::HasValidVM() ? nullptr : "the achievements"; break;
		case FullscreenUI::MainWindowType::Leaderboards: shown = VMManager::HasValidVM() ? nullptr : "the leaderboards"; break;
		default: break;
	}
	if (VMManager::HasValidVM() && w == FullscreenUI::MainWindowType::Settings)
		shown = nullptr;
	static const char* s_page_last = nullptr;
	if (const char* line = VR::BigPicture::PageLine(VR::LaunchRequestedVR(), s_page_last, shown))
		Console.WriteLn("(VR) Big Picture page: %s.", line);
}
#endif

#ifdef ENABLE_VR
namespace FullscreenUI
{
	static void ApplyGameHandsRow(bool game_hands)
	{
		VR::HandCapture::Global().SetEnabled(game_hands);
		if (game_hands)
			VR::NearField::SetProfileHands(VR::NearField::Hands::Game);
		const std::string path = VMManager::GetCurrentGameSettingsPath();
		if (!Pcsx2Config::VROptions::SaveGameHandsToGameSettings(path, game_hands))
			Console.Warning("(VR) Game Hands: the game's settings file could not be written; the choice lasts this session.");
		Host::RunOnCPUThread([]() { VMManager::ReloadGameSettings(); });
	}

	static void DrawPadMotionRow(SettingsInterface* bsi, float height)
	{
		namespace PS = VR::PadXRSettings;
		bool on = PS::ReadPadMotion([bsi](const char* section, const char* key, bool def) { return bsi->GetBoolValue(section, key, def); });
		const PS::QuickRow row = PS::QuickMenuRow(on);
		const std::string title = fmt::format("{} {}", ICON_FA_GAMEPAD, row.title);
		if (ImGuiFullscreen::ToggleButton(title.c_str(), row.summary.c_str(), &on, true, height))
		{
			PS::WritePadMotion([bsi](const char* section, const char* key, bool value) { bsi->SetBoolValue(section, key, value); }, on);
			SetSettingsChanged(bsi);
		}
	}

	static void DrawPadTurnRows(SettingsInterface* bsi, float height)
	{
		namespace PS = VR::PadXRSettings;
		const bool in_effect = VR::PadXR::SnapTurnWantedNow();
		const auto pad = PS::ReadGamepadTurn([bsi](const char* section, const char* key, const char* def) { return bsi->GetStringValue(section, key, def); });
		const PS::QuickRow style = PS::GamepadTurnRow(pad, in_effect);
		if (MenuButton(fmt::format("{} {}##padxr-gamepad-turn", ICON_FA_GAMEPAD, style.title).c_str(), style.summary.c_str(), true, height))
		{
			PS::WriteGamepadTurn([bsi](const char* section, const char* key, const char* value) { bsi->SetStringValue(section, key, value); },
				PS::NextGamepadTurn(pad));
			SetSettingsChanged(bsi);
		}
		const int deg = PS::ReadSnapDegrees([bsi](const char* section, const char* key, int def) { return bsi->GetIntValue(section, key, def); });
		const PS::QuickRow angle = PS::SnapAngleRow(deg, in_effect);
		if (MenuButton(fmt::format("{} {}##padxr-snap-angle", ICON_FA_ARROWS_ROTATE, angle.title).c_str(), angle.summary.c_str(), true, height))
		{
			PS::WriteSnapDegrees([bsi](const char* section, const char* key, int value) { bsi->SetIntValue(section, key, value); },
				PS::NextSnapDegrees(deg));
			SetSettingsChanged(bsi);
		}
	}

}
#endif

void FullscreenUI::Render()
{
	if (!s_initialized)
		return;

	static std::string s_last_background_path;
	std::string current_path = Host::GetBaseStringSettingValue("UI", "FSUIBackgroundPath");
	if (s_last_background_path != current_path)
	{
		s_last_background_path = current_path;
		LoadCustomBackground();
	}

	for (std::unique_ptr<GSTexture>& tex : s_cleanup_textures)
		g_gs_device->Recycle(tex.release());
	s_cleanup_textures.clear();
	ImGuiFullscreen::UploadAsyncTextures();

	ImGuiFullscreen::BeginLayout();

	const bool should_draw_background = (s_current_main_window == MainWindowType::Landing ||
		s_current_main_window == MainWindowType::StartGame ||
		s_current_main_window == MainWindowType::Exit ||
		s_current_main_window == MainWindowType::GameList ||
		s_current_main_window == MainWindowType::GameListSettings ||
		s_current_main_window == MainWindowType::Settings) &&
			!VMManager::HasValidVM() && s_custom_background_enabled && s_custom_background_texture;

	ImVec4 original_background_color;
	if (should_draw_background)
	{
		original_background_color = ImGuiFullscreen::UIBackgroundColor;
		DrawCustomBackground();
	}

	if (s_current_main_window == MainWindowType::None && (EmuConfig.Achievements.Overlays || EmuConfig.Achievements.LBOverlays))
		Achievements::DrawGameOverlays();

#ifdef ENABLE_VR
	NotePageShown(s_current_main_window);
#endif
	switch (s_current_main_window)
	{
		case MainWindowType::Landing:
			DrawLandingWindow();
			break;
		case MainWindowType::StartGame:
			DrawStartGameWindow();
			break;
		case MainWindowType::Exit:
			DrawExitWindow();
			break;
		case MainWindowType::GameList:
			DrawGameListWindow();
			break;
		case MainWindowType::GameListSettings:
			DrawGameListSettingsWindow();
			break;
		case MainWindowType::Settings:
			DrawSettingsWindow();
			break;
		case MainWindowType::PauseMenu:
			DrawPauseMenu(s_current_main_window);
			break;
		case MainWindowType::VRQuickMenu:
			DrawVRQuickMenu();
			break;
		case MainWindowType::Achievements:
			Achievements::DrawAchievementsWindow();
			break;
		case MainWindowType::Leaderboards:
			Achievements::DrawLeaderboardsWindow();
			break;
		default:
			break;
	}

	if (s_save_state_selector_open)
	{
		if (s_save_state_selector_resuming)
			DrawResumeStateSelector();
		else
			DrawSaveStateSelector(s_save_state_selector_loading);
	}

	if (s_about_window_open)
		DrawAboutWindow();

	if (s_cover_downloader_open)
		DrawCoverDownloaderWindow();

	if (s_achievements_login_open || ImGui::IsPopupOpen("RetroAchievements"))
		DrawAchievementsLoginWindow();

	if (s_input_binding_type != InputBindingInfo::Type::Unknown)
		DrawInputBindingWindow();

	ImGuiFullscreen::EndLayout();

	if (s_settings_changed.load(std::memory_order_relaxed))
	{
		Host::CommitBaseSettingChanges();
		Host::RunOnCPUThread([]() { VMManager::ApplySettings(); });
		s_settings_changed.store(false, std::memory_order_release);
	}
	if (s_game_settings_changed.load(std::memory_order_relaxed))
	{
		if (s_game_settings_interface)
		{
			Error error;
			s_game_settings_interface->RemoveEmptySections();

			if (s_game_settings_interface->IsEmpty())
			{
				if (FileSystem::FileExists(s_game_settings_interface->GetFileName().c_str()) &&
					!FileSystem::DeleteFilePath(s_game_settings_interface->GetFileName().c_str(), &error))
				{
					ImGuiFullscreen::OpenInfoMessageDialog(
						FSUI_STR("Error"), fmt::format(FSUI_FSTR("An error occurred while deleting empty game settings:\n{}"),
											   error.GetDescription()));
				}
			}
			else
			{
				if (!s_game_settings_interface->Save(&error))
				{
					ImGuiFullscreen::OpenInfoMessageDialog(
						FSUI_STR("Error"),
						fmt::format(FSUI_FSTR("An error occurred while saving game settings:\n{}"), error.GetDescription()));
				}
			}

			if (VMManager::HasValidVM())
				Host::RunOnCPUThread([]() { VMManager::ReloadGameSettings(); });
		}
		s_game_settings_changed.store(false, std::memory_order_release);
	}

	if (should_draw_background)
		ImGuiFullscreen::UIBackgroundColor = original_background_color;

	ImGuiFullscreen::ResetCloseMenuIfNeeded();
}

void FullscreenUI::InvalidateCoverCache()
{
	if (!IsInitialized())
		return;

	MTGS::RunOnGSThread([]() { s_cover_image_map.clear(); });
}

void FullscreenUI::ReturnToPreviousWindow()
{
	if (VRQuickMenuBlocksLeave())
		return;
	if (VMManager::HasValidVM() && s_pause_menu_was_open)
	{
		s_current_main_window = MainWindowType::PauseMenu;
		QueueResetFocus(FocusResetType::WindowChanged);
	}
	else
	{
		ReturnToMainWindow();
	}
}

void FullscreenUI::ReturnToMainWindow()
{
	if (VRQuickMenuBlocksLeave())
		return;
	ClosePauseMenu();

	if (VMManager::HasValidVM())
	{
		s_current_main_window = MainWindowType::None;
		return;
	}

	const bool game_list = ShouldDefaultToGameList();
	if (game_list)
		SwitchToGameList();
	else
		SwitchToLanding();
}

bool FullscreenUI::LoadResources()
{
	return LoadSvgResources();
}

bool FullscreenUI::LoadSvgResources()
{
	s_banner_texture = LoadSvgTexture("icons/AppBanner.svg", LayoutScale(500.0f, 76.0f), SvgScaling::Fit);

	for (u32 i = static_cast<u32>(GameDatabaseSchema::Compatibility::Nothing);
		 i <= static_cast<u32>(GameDatabaseSchema::Compatibility::Perfect); i++)
	{
		s_game_compatibility_textures[i - 1] = LoadSvgTexture(fmt::format("icons/star-{}.svg", i - 1).c_str(), LayoutScale(64.0f, 16.0f), SvgScaling::Fit);
	}

	return true;
}

void FullscreenUI::DestroyResources()
{
	s_banner_texture.reset();
	for (auto& tex : s_game_compatibility_textures)
		tex.reset();
	for (auto& tex : s_cleanup_textures)
		g_gs_device->Recycle(tex.release());
}

ImGuiFullscreen::FileSelectorFilters FullscreenUI::GetOpenFileFilters()
{
	return {"*.bin", "*.iso", "*.cue", "*.mdf", "*.chd", "*.cso", "*.zso", "*.gz", "*.elf", "*.irx", "*.gs", "*.gs.xz", "*.gs.zst", "*.dump"};
}

ImGuiFullscreen::FileSelectorFilters FullscreenUI::GetDiscImageFilters()
{
	return {"*.bin", "*.iso", "*.cue", "*.mdf", "*.chd", "*.cso", "*.zso", "*.gz"};
}

ImGuiFullscreen::FileSelectorFilters FullscreenUI::GetAudioFileFilters()
{
	return {"*.wav"};
}

ImGuiFullscreen::FileSelectorFilters FullscreenUI::GetImageFileFilters()
{
	return {"*.png", "*.jpg", "*.jpeg", "*.bmp"};
}

void FullscreenUI::DoVMInitialize(const VMBootParameters& boot_params, bool switch_to_landing_on_failure)
{
	auto hardcore_disable_callback = [switch_to_landing_on_failure](
											   std::string reason, VMBootRestartCallback restart_callback) {
		MTGS::RunOnGSThread([reason = std::move(reason),
								restart_callback = std::move(restart_callback),
								switch_to_landing_on_failure]() {
			const auto callback = [restart_callback = std::move(restart_callback),
									  switch_to_landing_on_failure](bool confirmed) {
				if (confirmed)
					Host::RunOnCPUThread(restart_callback);
				else if (switch_to_landing_on_failure)
					SwitchToLanding();
			};

			ImGuiFullscreen::OpenConfirmMessageDialog(
				Achievements::GetHardcoreModeDisableTitle(),
				Achievements::GetHardcoreModeDisableText(reason.c_str()),
				std::move(callback), true,
				fmt::format(ICON_FA_CHECK " {}", TRANSLATE_SV("Achievements", "Yes")),
				fmt::format(ICON_FA_XMARK " {}", TRANSLATE_SV("Achievements", "No")));
		});
	};

	auto done_callback = [switch_to_landing_on_failure](VMBootResult result, const Error& error) {
		if (result != VMBootResult::StartupSuccess)
		{
			ImGuiFullscreen::OpenInfoMessageDialog(
				FSUI_ICONSTR(ICON_FA_TRIANGLE_EXCLAMATION, "Startup Error"), error.GetDescription());

			if (switch_to_landing_on_failure)
				MTGS::RunOnGSThread(SwitchToLanding);

			return;
		}

		VMManager::SetState(VMState::Running);
	};

	VMManager::InitializeAsync(boot_params, std::move(hardcore_disable_callback), std::move(done_callback));
}

void FullscreenUI::DoStartPath(const std::string& path, std::optional<s32> state_index, std::optional<bool> fast_boot)
{
	VMBootParameters params;
	params.filename = path;
	params.state_index = state_index;
	params.fast_boot = fast_boot;

	Host::RunOnCPUThread([params = std::move(params)]() {
		DoVMInitialize(std::move(params), false);
	});
}

void FullscreenUI::DoStartFile()
{
	auto callback = [](const std::string& path) {
		if (!path.empty())
			DoStartPath(path);

		CloseFileSelector();
	};

	OpenFileSelector(FSUI_ICONSTR(ICON_FA_FOLDER_OPEN, "Select Disc Image"), false, std::move(callback), GetOpenFileFilters());
}

void FullscreenUI::DoStartBIOS()
{
	Host::RunOnCPUThread([]() {
		if (VMManager::HasValidVM())
			return;

		VMBootParameters params;
		DoVMInitialize(std::move(params), true);
	});

	s_current_main_window = MainWindowType::None;
}

void FullscreenUI::DoStartDisc(const std::string& drive)
{
	Host::RunOnCPUThread([drive]() {
		if (VMManager::HasValidVM())
			return;

		VMBootParameters params;
		params.filename = std::move(drive);
		params.source_type = CDVD_SourceType::Disc;
		DoVMInitialize(std::move(params), true);
	});
}

void FullscreenUI::DoStartDisc()
{
	std::vector<std::string> devices(GetOpticalDriveList());
	if (devices.empty())
	{
		ShowToast(std::string(), FSUI_STR("Could not find any CD/DVD-ROM devices. Please ensure you have a drive connected and sufficient "
										  "permissions to access it."));
		return;
	}

	if (devices.size() == 1)
	{
		DoStartDisc(devices.front());
		return;
	}

	ImGuiFullscreen::ChoiceDialogOptions options;
	for (std::string& drive : devices)
		options.emplace_back(std::move(drive), false);
	OpenChoiceDialog(
		FSUI_ICONSTR(ICON_FA_COMPACT_DISC, "Select Disc Drive"), false, std::move(options), [](s32, const std::string& path, bool) {
			DoStartDisc(path);
			CloseChoiceDialog();
		});
}

void FullscreenUI::DoToggleFrameLimit()
{
	Host::RunOnCPUThread([]() {
		if (!VMManager::HasValidVM())
			return;

		VMManager::SetLimiterMode(
			(VMManager::GetLimiterMode() != LimiterModeType::Unlimited) ? LimiterModeType::Unlimited : LimiterModeType::Nominal);
	});
}

void FullscreenUI::DoToggleSoftwareRenderer()
{
	Host::RunOnCPUThread([]() {
		if (!VMManager::HasValidVM())
			return;

		MTGS::ToggleSoftwareRendering();
	});
}

void FullscreenUI::RequestShutdown(bool save_state)
{
	ConfirmShutdownIfMemcardBusy([save_state](bool result) {
		if (result)
			DoShutdown(save_state);

		ClosePauseMenu();
	});
}

void FullscreenUI::DoShutdown(bool save_state)
{
#ifdef ENABLE_VR
	VRArmRestartAfterGameCloses();
#endif
	Host::RunOnCPUThread([save_state]() { Host::RequestVMShutdown(false, save_state, save_state); });
}

void FullscreenUI::RequestReset()
{
	ConfirmShutdownIfMemcardBusy([](bool result) {
		if (result)
			DoReset();

		ClosePauseMenu();
	});
}

void FullscreenUI::DoReset()
{
	Host::RunOnCPUThread([]() {
		if (!VMManager::HasValidVM())
			return;

		VMManager::Reset();
	});
}

void FullscreenUI::DoChangeDiscFromFile()
{
	auto callback = [](const std::string& path) {
		if (!path.empty())
		{
			if (!VMManager::IsDiscFileName(path))
			{
				ShowToast({}, fmt::format(FSUI_FSTR("{} is not a valid disc image."), Path::GetFileName(path)));
			}
			else
			{
				Host::RunOnCPUThread([path]() { VMManager::ChangeDisc(CDVD_SourceType::Iso, std::move(path)); });
			}
		}

		CloseFileSelector();
		ReturnToPreviousWindow();
		ClosePauseMenu();
	};

	OpenFileSelector(FSUI_ICONSTR(ICON_FA_COMPACT_DISC, "Select Disc Image"), false, std::move(callback), GetDiscImageFilters(),
		std::string(Path::GetDirectory(s_current_disc_path)));
}

void FullscreenUI::RequestChangeDisc()
{
	ConfirmShutdownIfMemcardBusy([](bool result) {
		if (result)
			DoChangeDiscFromFile();
		else
			ClosePauseMenu();
	});
}

void FullscreenUI::DoRequestExit()
{
	Host::RunOnCPUThread([]() { Host::RequestExitApplication(true); });
}

void FullscreenUI::DoDesktopMode()
{
	Host::RunOnCPUThread([]() { Host::RequestExitBigPicture(); });
}

void FullscreenUI::DoToggleFullscreen()
{
	Host::RunOnCPUThread([]() { Host::SetFullscreen(!Host::IsFullscreen()); });
}

void FullscreenUI::ConfirmShutdownIfMemcardBusy(std::function<void(bool)> callback)
{
	if (!MemcardBusy::IsBusy())
	{
		callback(true);
		return;
	}

	OpenConfirmMessageDialog(FSUI_ICONSTR(ICON_PF_MEMORY_CARD, "WARNING: Memory Card Busy"),
		FSUI_STR("Your memory card is still saving data.\n\n"
			"WARNING: Shutting down now can IRREVERSIBLY CORRUPT YOUR MEMORY CARD.\n\n"
			"You are strongly advised to select 'No' and let the save finish.\n\n"
			"Do you want to shutdown anyway and IRREVERSIBLY CORRUPT YOUR MEMORY CARD?"),
		std::move(callback), false);
}

bool FullscreenUI::ShouldDefaultToGameList()
{
	const bool ini = Host::GetBaseBoolSettingValue("UI", "FullscreenUIDefaultToGameList", false);
#ifdef ENABLE_VR
	const bool list = VR::BigPicture::FirstPageIsGameList(VR::LaunchRequestedVR(), VR::GetLaunchSeat(), ini);
	return list;
#else
	return ini;
#endif
}

void FullscreenUI::LoadCustomBackground()
{
	std::string path = Host::GetBaseStringSettingValue("UI", "FSUIBackgroundPath");

	if (path.empty())
	{
		s_custom_background_texture.reset();
		s_custom_background_path.clear();
		s_custom_background_enabled = false;
		return;
	}

	if (s_custom_background_path == path && s_custom_background_texture)
	{
		s_custom_background_enabled = true;
		return;
	}

	if (!Path::IsAbsolute(path))
		path = Path::Combine(EmuFolders::DataRoot, path);

	if (!FileSystem::FileExists(path.c_str()))
	{
		Console.Warning("Custom background file not found: %s", path.c_str());
		s_custom_background_texture.reset();
		s_custom_background_path.clear();
		s_custom_background_enabled = false;
		return;
	}

	if (StringUtil::EndsWithNoCase(path, ".gif"))
	{
		Console.Warning("GIF files aren't supported as backgrounds: %s", path.c_str());
		s_custom_background_texture.reset();
		s_custom_background_path.clear();
		s_custom_background_enabled = false;
		return;
	}

	if (StringUtil::EndsWithNoCase(path, ".webp"))
	{
		Console.Warning("WebP files aren't supported as backgrounds: %s", path.c_str());
		s_custom_background_texture.reset();
		s_custom_background_path.clear();
		s_custom_background_enabled = false;
		return;
	}

	s_custom_background_texture = LoadTexture(path.c_str());
	if (s_custom_background_texture)
	{
		s_custom_background_path = std::move(path);
		s_custom_background_enabled = true;
	}
	else
	{
		Console.Error("Failed to load custom background: %s", path.c_str());
		s_custom_background_path.clear();
		s_custom_background_enabled = false;
	}
}

void FullscreenUI::DrawCustomBackground()
{
	if (!s_custom_background_enabled || !s_custom_background_texture)
		return;

	const ImGuiIO& io = ImGui::GetIO();
	const ImVec2 display_size = io.DisplaySize;

	const u8 alpha = static_cast<u8>(Host::GetBaseFloatSettingValue("UI", "FSUIBackgroundOpacity", 100.0f) * 2.55f);
	const std::string mode = Host::GetBaseStringSettingValue("UI", "FSUIBackgroundMode", "fit");

	const float tex_width = static_cast<float>(s_custom_background_texture->GetWidth());
	const float tex_height = static_cast<float>(s_custom_background_texture->GetHeight());

	const ImVec4 transparent_bg = ImVec4(UIBackgroundColor.x, UIBackgroundColor.y, UIBackgroundColor.z, 0.0f);
	ImGuiFullscreen::UIBackgroundColor = transparent_bg;

	ImDrawList* bg_draw_list = ImGui::GetBackgroundDrawList();
	const ImU32 col = IM_COL32(255, 255, 255, alpha);
	const ImTextureID tex_id = reinterpret_cast<ImTextureID>(s_custom_background_texture->GetNativeHandle());

	if (mode == "stretch")
	{
		bg_draw_list->AddImage(tex_id, ImVec2(0.0f, 0.0f), display_size, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), col);
	}
	else if (mode == "fill")
	{
		const float display_aspect = display_size.x / display_size.y;
		const float tex_aspect = tex_width / tex_height;

		float scale;
		if (tex_aspect > display_aspect)
		{
			scale = display_size.y / tex_height;
		}
		else
		{
			scale = display_size.x / tex_width;
		}

		const float scaled_width = tex_width * scale;
		const float scaled_height = tex_height * scale;
		const float offset_x = (display_size.x - scaled_width) * 0.5f;
		const float offset_y = (display_size.y - scaled_height) * 0.5f;

		bg_draw_list->AddImage(tex_id,
			ImVec2(offset_x, offset_y),
			ImVec2(offset_x + scaled_width, offset_y + scaled_height),
			ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), col);
	}
	else if (mode == "center")
	{
		const float offset_x = (display_size.x - tex_width) * 0.5f;
		const float offset_y = (display_size.y - tex_height) * 0.5f;

		bg_draw_list->AddImage(tex_id,
			ImVec2(offset_x, offset_y),
			ImVec2(offset_x + tex_width, offset_y + tex_height),
			ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), col);
	}
	else if (mode == "tile")
	{
		constexpr int MAX_TILE_QUADS = 16384;

		float tile_width = tex_width;
		float tile_height = tex_height;
		int tiles_x = static_cast<int>(std::ceil(display_size.x / tile_width));
		int tiles_y = static_cast<int>(std::ceil(display_size.y / tile_height));

		const int total_tiles = tiles_x * tiles_y;
		if (total_tiles > MAX_TILE_QUADS)
		{
			const float scale = std::sqrt(static_cast<float>(total_tiles) / static_cast<float>(MAX_TILE_QUADS));
			tile_width *= scale;
			tile_height *= scale;
			tiles_x = static_cast<int>(std::ceil(display_size.x / tile_width));
			tiles_y = static_cast<int>(std::ceil(display_size.y / tile_height));
		}

		for (int y = 0; y < tiles_y; y++)
		{
			for (int x = 0; x < tiles_x; x++)
			{
				const float tile_x = static_cast<float>(x) * tile_width;
				const float tile_y = static_cast<float>(y) * tile_height;
				const float tile_max_x = std::min(tile_x + tile_width, display_size.x);
				const float tile_max_y = std::min(tile_y + tile_height, display_size.y);

				const float uv_max_x = (tile_max_x - tile_x) / tile_width;
				const float uv_max_y = (tile_max_y - tile_y) / tile_height;

				bg_draw_list->AddImage(tex_id,
					ImVec2(tile_x, tile_y),
					ImVec2(tile_max_x, tile_max_y),
					ImVec2(0.0f, 0.0f), ImVec2(uv_max_x, uv_max_y), col);
			}
		}
	}
	else
	{
		const float display_aspect = display_size.x / display_size.y;
		const float tex_aspect = tex_width / tex_height;

		float scale;
		if (tex_aspect > display_aspect)
		{
			scale = display_size.x / tex_width;
		}
		else
		{
			scale = display_size.y / tex_height;
		}

		const float scaled_width = tex_width * scale;
		const float scaled_height = tex_height * scale;
		const float offset_x = (display_size.x - scaled_width) * 0.5f;
		const float offset_y = (display_size.y - scaled_height) * 0.5f;

		bg_draw_list->AddImage(tex_id,
			ImVec2(offset_x, offset_y),
			ImVec2(offset_x + scaled_width, offset_y + scaled_height),
			ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), col);
	}
}

void FullscreenUI::SwitchToLanding()
{
	s_current_main_window = MainWindowType::Landing;
	QueueResetFocus(FocusResetType::WindowChanged);
}

void FullscreenUI::DrawLandingTemplate(ImVec2* menu_pos, ImVec2* menu_size)
{
	const ImGuiIO& io = ImGui::GetIO();
	const ImVec2 heading_size =
		ImVec2(io.DisplaySize.x, LayoutScale(LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY) +
									 (LayoutScale(LAYOUT_MENU_BUTTON_Y_PADDING) * 2.0f) + LayoutScale(2.0f));
	*menu_pos = ImVec2(0.0f, heading_size.y);
	*menu_size = ImVec2(io.DisplaySize.x, io.DisplaySize.y - heading_size.y - LayoutScale(LAYOUT_FOOTER_HEIGHT));

	if (BeginFullscreenWindow(ImVec2(0.0f, 0.0f), heading_size, "landing_heading", UIPrimaryColor))
	{
		const std::pair<ImFont*, float> heading_font = g_large_font;
		ImDrawList* const dl = ImGui::GetWindowDrawList();
		SmallString heading_str;

		ImGui::PushFont(heading_font.first, heading_font.second);
		ImGui::PushStyleColor(ImGuiCol_Text, UIPrimaryTextColor);

		{
			const ImVec2 logo_pos = LayoutScale(LAYOUT_MENU_BUTTON_X_PADDING, LAYOUT_MENU_BUTTON_Y_PADDING);
			const ImVec2 logo_size = LayoutScale(LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY, LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY);
			dl->AddImage(reinterpret_cast<ImTextureID>(GetCachedTexture("icons/AppIconLarge.png")->GetNativeHandle()),
				logo_pos, logo_pos + logo_size);
			const ImVec2 branding_pos(logo_pos.x + logo_size.x + LayoutScale(LAYOUT_MENU_BUTTON_X_PADDING), logo_pos.y);
			ImGuiFullscreen::AddTextWithShadow(dl, heading_font, branding_pos, ImGui::GetColorU32(ImGuiCol_Text), "PenguinScreen2");
		}

		ImVec2 time_pos;
		{
			const auto utc_now = std::chrono::system_clock::now();
			const auto utc_time_t = std::chrono::system_clock::to_time_t(utc_now);
			std::tm tm_local = {};
#ifdef _MSC_VER
			localtime_s(&tm_local, &utc_time_t);
#else
			localtime_r(&utc_time_t, &tm_local);
#endif
			char buf[256];
			std::strftime(buf, sizeof(buf), "%X", &tm_local);
			heading_str.assign(buf);

			const ImVec2 time_size = heading_font.first->CalcTextSizeA(heading_font.second, FLT_MAX, 0.0f, heading_str.c_str());
			time_pos = ImVec2(heading_size.x - LayoutScale(LAYOUT_MENU_BUTTON_X_PADDING) - time_size.x,
				LayoutScale(LAYOUT_MENU_BUTTON_Y_PADDING));
			ImGuiFullscreen::AddTextWithShadow(
				dl, heading_font, time_pos, ImGui::GetColorU32(ImGuiCol_Text), heading_str.c_str(), heading_str.end_ptr());
			ImGui::RenderTextClipped(time_pos, time_pos + time_size, heading_str.c_str(), heading_str.end_ptr(), &time_size);
		}

		if (Achievements::IsActive())
		{
			const auto lock = Achievements::GetLock();
			const char* username = Achievements::GetLoggedInUserName();
			if (username)
			{
				const ImVec2 name_size = heading_font.first->CalcTextSizeA(heading_font.second, FLT_MAX, 0.0f, username);
				const ImVec2 name_pos =
					ImVec2(time_pos.x - name_size.x - LayoutScale(LAYOUT_MENU_BUTTON_X_PADDING), time_pos.y);
				ImGuiFullscreen::AddTextWithShadow(dl, heading_font, name_pos, ImGui::GetColorU32(ImGuiCol_Text), username, nullptr);
				ImGui::RenderTextClipped(name_pos, name_pos + name_size, username, nullptr, &name_size);

				std::string badge_path = Achievements::GetLoggedInUserBadgePath();
				if (!badge_path.empty()) [[likely]]
				{
					const ImVec2 badge_size =
						LayoutScale(LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY, LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY);
					const ImVec2 badge_pos =
						ImVec2(name_pos.x - badge_size.x - LayoutScale(LAYOUT_MENU_BUTTON_X_PADDING), time_pos.y);

					dl->AddImage(reinterpret_cast<ImTextureID>(GetCachedTextureAsync(badge_path)->GetNativeHandle()),
						badge_pos, badge_pos + badge_size);
				}
			}
		}

		ImGui::PopStyleColor();
		ImGui::PopFont();
	}
	EndFullscreenWindow();
}

void FullscreenUI::DrawLandingWindow()
{
	ImVec2 menu_pos, menu_size;
	DrawLandingTemplate(&menu_pos, &menu_size);

	ImGui::PushStyleColor(ImGuiCol_Text, UIBackgroundTextColor);

	if (BeginHorizontalMenu("landing_window", menu_pos, menu_size, 4))
	{
		ResetFocusHere();

		if (HorizontalMenuSvgItem("fullscreenui/media-cdrom.svg", FSUI_CSTR("Game List"),
				FSUI_CSTR("Launch a game from images scanned from your game directories.")))
		{
			SwitchToGameList();
		}

		if (HorizontalMenuSvgItem("fullscreenui/start-game.svg", FSUI_CSTR("Start Game"),
				FSUI_CSTR("Launch a game from a file, disc, or starts the console without any disc inserted.")))
		{
			s_current_main_window = MainWindowType::StartGame;
			QueueResetFocus(FocusResetType::WindowChanged);
		}

		if (HorizontalMenuSvgItem("fullscreenui/applications-system.svg", FSUI_CSTR("Settings"),
				FSUI_CSTR("Changes settings for the application.")))
		{
			SwitchToSettings();
		}

		if (HorizontalMenuSvgItem("fullscreenui/exit.svg", FSUI_CSTR("Exit"),
				FSUI_CSTR("Return to desktop mode, or exit the application.")) ||
			(!AreAnyDialogsOpen() && WantsToCloseMenu()))
		{
			s_current_main_window = MainWindowType::Exit;
			QueueResetFocus(FocusResetType::WindowChanged);
		}
	}
	ImGui::PopStyleColor();

	if (ImGui::Shortcut(ImGuiKey_GamepadBack) || ImGui::Shortcut(ImGuiKey_F1))
		OpenAboutWindow();
	if (ImGui::Shortcut(ImGuiKey_NavGamepadContextMenu) || ImGui::Shortcut(ImGuiKey_Space))
		SwitchToGameList();
	else if (ImGui::Shortcut(ImGuiKey_NavGamepadMenu) || ImGui::Shortcut(ImGuiKey_F11))
		DoToggleFullscreen();

	EndHorizontalMenu();

	if (IsGamepadInputSource())
	{
		const bool circleOK = ImGui::GetIO().ConfigNavSwapGamepadButtons;
		const bool swapNorthWest = ImGuiManager::IsGamepadNorthWestSwapped();
		const auto glyphs = GetGamepadGlyphs();
		SetFullscreenFooterText(std::array{
			std::make_pair(glyphs.select, FSUI_VSTR("About")),
			std::make_pair(glyphs.dpad_lr, FSUI_VSTR("Navigate")),
			std::make_pair(swapNorthWest ? glyphs.west : glyphs.north, FSUI_VSTR("Game List")),
			std::make_pair(swapNorthWest ? glyphs.north : glyphs.west, FSUI_VSTR("Toggle Fullscreen")),
			std::make_pair(glyphs.confirm(circleOK), FSUI_VSTR("Select")),
			std::make_pair(glyphs.cancel(circleOK), FSUI_VSTR("Exit")),
		});
	}
	else
	{
		SetFullscreenFooterText(std::array{
			std::make_pair(ICON_PF_F1, FSUI_VSTR("About")),
			std::make_pair(ICON_PF_F11, FSUI_VSTR("Toggle Fullscreen")),
			std::make_pair(ICON_PF_ARROW_LEFT ICON_PF_ARROW_RIGHT, FSUI_VSTR("Navigate")),
			std::make_pair(ICON_PF_SPACE, FSUI_VSTR("Game List")),
			std::make_pair(ICON_PF_ENTER, FSUI_VSTR("Select")),
			std::make_pair(ICON_PF_ESC, FSUI_VSTR("Exit")),
		});
	}
}

void FullscreenUI::DrawStartGameWindow()
{
	ImVec2 menu_pos, menu_size;
	DrawLandingTemplate(&menu_pos, &menu_size);

	ImGui::PushStyleColor(ImGuiCol_Text, UIBackgroundTextColor);

	if (BeginHorizontalMenu("start_game_window", menu_pos, menu_size, 4))
	{
		ResetFocusHere();

		if (HorizontalMenuSvgItem("fullscreenui/start-file.svg", FSUI_CSTR("Start File"),
				FSUI_CSTR("Launch a game by selecting a file/disc image.")))
		{
			DoStartFile();
		}

		if (HorizontalMenuSvgItem("fullscreenui/drive-cdrom.svg", FSUI_CSTR("Start Disc"),
				FSUI_CSTR("Start a game from a disc in your PC's DVD drive.")))
		{
			DoStartDisc();
		}

		if (HorizontalMenuSvgItem("fullscreenui/start-bios.svg", FSUI_CSTR("Start BIOS"),
				FSUI_CSTR("Start the console without any disc inserted.")))
		{
			DoStartBIOS();
		}

		if (HorizontalMenuSvgItem("fullscreenui/back-icon.svg", FSUI_CSTR("Back"),
				FSUI_CSTR("Return to the previous menu.")) ||
			(!AreAnyDialogsOpen() && WantsToCloseMenu()))
		{
			s_current_main_window = MainWindowType::Landing;
			QueueResetFocus(FocusResetType::WindowChanged);
		}
	}

	ImGui::PopStyleColor();

	if (ImGui::Shortcut(ImGuiKey_NavGamepadMenu) || ImGui::Shortcut(ImGuiKey_F1))
		OpenSaveStateSelector(true);

	EndHorizontalMenu();

	if (IsGamepadInputSource())
	{
		const bool circleOK = ImGui::GetIO().ConfigNavSwapGamepadButtons;
		const bool swapNorthWest = ImGuiManager::IsGamepadNorthWestSwapped();
		const auto glyphs = GetGamepadGlyphs();
		SetFullscreenFooterText(std::array{
			std::make_pair(glyphs.dpad_lr, FSUI_VSTR("Navigate")),
			std::make_pair(swapNorthWest ? glyphs.north : glyphs.west, FSUI_VSTR("Load Global State")),
			std::make_pair(glyphs.confirm(circleOK), FSUI_VSTR("Select")),
			std::make_pair(glyphs.cancel(circleOK), FSUI_VSTR("Back")),
		});
	}
	else
	{
		SetFullscreenFooterText(std::array{
			std::make_pair(ICON_PF_ARROW_LEFT ICON_PF_ARROW_RIGHT, FSUI_VSTR("Navigate")),
			std::make_pair(ICON_PF_F1, FSUI_VSTR("Load Global State")),
			std::make_pair(ICON_PF_ENTER, FSUI_VSTR("Select")),
			std::make_pair(ICON_PF_ESC, FSUI_VSTR("Back")),
		});
	}
}

void FullscreenUI::DrawExitWindow()
{
	ImVec2 menu_pos, menu_size;
	DrawLandingTemplate(&menu_pos, &menu_size);

	ImGui::PushStyleColor(ImGuiCol_Text, UIBackgroundTextColor);

	if (BeginHorizontalMenu("exit_window", menu_pos, menu_size, (Host::InNoGUIMode()) ? 2 : 3))
	{
		ResetFocusHere();

		if (HorizontalMenuSvgItem("fullscreenui/back-icon.svg", FSUI_CSTR("Back"),
				FSUI_CSTR("Return to the previous menu.")) ||
			WantsToCloseMenu())
		{
			s_current_main_window = MainWindowType::Landing;
			QueueResetFocus(FocusResetType::WindowChanged);
		}

		if (HorizontalMenuSvgItem("fullscreenui/exit.svg", FSUI_CSTR("Exit PenguinScreen2"),
				FSUI_CSTR("Completely exits the application, returning you to your desktop.")))
		{
			DoRequestExit();
		}

		if (!Host::InNoGUIMode())
		{
			if (HorizontalMenuSvgItem("fullscreenui/desktop-mode.svg", FSUI_CSTR("Desktop Mode"),
					FSUI_CSTR("Exits Big Picture mode, returning to the desktop interface.")))
			{
				DoDesktopMode();
			}
		}
	}
	EndHorizontalMenu();

	ImGui::PopStyleColor();

	if (IsGamepadInputSource())
	{
		const bool circleOK = ImGui::GetIO().ConfigNavSwapGamepadButtons;
		const auto glyphs = GetGamepadGlyphs();
		SetFullscreenFooterText(std::array{
			std::make_pair(glyphs.dpad_lr, FSUI_VSTR("Navigate")),
			std::make_pair(glyphs.confirm(circleOK), FSUI_VSTR("Select")),
			std::make_pair(glyphs.cancel(circleOK), FSUI_VSTR("Back")),
		});
	}
	else
	{
		SetFullscreenFooterText(std::array{
			std::make_pair(ICON_PF_ARROW_LEFT ICON_PF_ARROW_RIGHT, FSUI_VSTR("Navigate")),
			std::make_pair(ICON_PF_ENTER, FSUI_VSTR("Select")),
			std::make_pair(ICON_PF_ESC, FSUI_VSTR("Back")),
		});
	}
}

static void DrawShadowedText(
	ImDrawList* dl, std::pair<ImFont*, float> font, const ImVec2& pos, u32 col, const char* text, const char* text_end = nullptr, float wrap_width = 0.0f)
{
	ImGuiFullscreen::AddTextWithShadow(dl, font, pos, col, text, text_end, wrap_width);
}

#ifdef ENABLE_VR
static void DrawVRWrappedRow(const std::string& text, const char* id, float min_height)
{
	const float bar_w = LayoutScale(3.0f);
	const float bar_gap = LayoutScale(8.0f);
	const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x - ImGui::GetStyle().FramePadding.x * 2.0f - bar_w - bar_gap);
	const float text_h = g_medium_font.first->CalcTextSizeA(g_medium_font.second, FLT_MAX, width, text.c_str()).y;
	ImVec2 min, max;
	bool visible, hovered;
	MenuButtonFrame(id, true, std::max(min_height, ImGuiFullscreen::LayoutUnscale(text_h)), &visible, &hovered, &min, &max, 0,
		0.0f);
	if (!visible)
		return;
	ImDrawList* dl = ImGui::GetWindowDrawList();
	if (hovered)
		dl->AddRectFilled(min, ImVec2(min.x + bar_w, max.y), ImGui::GetColorU32(ImGuiCol_ButtonHovered));
	const ImVec2 text_pos(min.x + bar_w + bar_gap, min.y);
	const ImVec4 clip(text_pos.x, min.y, max.x, max.y);
	ImGuiFullscreen::AddTextWithShadow(dl, g_medium_font, text_pos, ImGui::GetColorU32(ImGuiCol_TextDisabled), text.c_str(), nullptr,
		width, &clip);
}

static bool DrawVRModLine(const char* id, const VR::ModsMenu::LineText& t, bool on, bool enabled, float min_height)
{
	const float toggle_width = LayoutScale(50.0f);
	const float toggle_height = LayoutScale(25.0f);
	const float toggle_gap = LayoutScale(8.0f);
	const float row_gap = LayoutScale(4.0f);
	const float text_w = std::max(1.0f, ImGui::GetContentRegionAvail().x - ImGui::GetStyle().FramePadding.x * 2.0f - toggle_width - toggle_gap);
	const auto height_of = [text_w](const std::pair<ImFont*, float>& font, const std::string& s) {
		return s.empty() ? 0.0f : font.first->CalcTextSizeA(font.second, FLT_MAX, text_w, s.c_str()).y;
	};
	const float name_h = height_of(g_large_font, t.name);
	const float desc_h = height_of(g_medium_font, t.description);
	const float sub_h = height_of(g_medium_font, t.subtext);
	const float content = name_h + (desc_h > 0.0f ? row_gap + desc_h : 0.0f) + (sub_h > 0.0f ? row_gap + sub_h : 0.0f);
	ImVec2 min, max;
	bool visible, hovered;
	const bool pressed = MenuButtonFrame(id, enabled, std::max(min_height, ImGuiFullscreen::LayoutUnscale(std::max(content, toggle_height))),
		&visible, &hovered, &min, &max, ImGuiButtonFlags_PressedOnClick);
	if (!visible)
		return false;
	ImDrawList* dl = ImGui::GetWindowDrawList();
	const ImVec4 clip(min.x, min.y, min.x + text_w, max.y);
	const ImVec4 text_col = ImGui::GetStyleColorVec4(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
	float y = min.y;
	ImGuiFullscreen::AddTextWithShadow(dl, g_large_font, ImVec2(min.x, y), ImGui::GetColorU32(text_col), t.name.c_str(), nullptr, text_w, &clip);
	y += name_h;
	if (desc_h > 0.0f)
	{
		y += row_gap;
		ImGuiFullscreen::AddTextWithShadow(dl, g_medium_font, ImVec2(min.x, y), ImGui::GetColorU32(MulAlpha(text_col, 0.85f)),
			t.description.c_str(), nullptr, text_w, &clip);
		y += desc_h;
	}
	if (sub_h > 0.0f)
	{
		y += row_gap;
		ImGuiFullscreen::AddTextWithShadow(dl, g_medium_font, ImVec2(min.x, y), ImGui::GetColorU32(MulAlpha(text_col, 0.60f)),
			t.subtext.c_str(), nullptr, text_w, &clip);
	}
	const float radius = toggle_height * 0.5f;
	const float tv = on ? 1.0f : 0.0f;
	const ImVec2 toggle_pos(max.x - toggle_width, min.y + (max.y - min.y - toggle_height) * 0.5f);
	const ImU32 col_bg = enabled ? ImGui::GetColorU32(ImLerp(HEX_TO_IMVEC4(0x8C8C8C, 0xff), ImGuiFullscreen::UISecondaryStrongColor, tv)) :
								   ImGui::GetColorU32(ImGuiFullscreen::UIDisabledColor);
	const ImU32 col_knob = enabled ? IM_COL32(255, 255, 255, 255) : IM_COL32(200, 200, 200, 200);
	dl->AddRectFilled(toggle_pos, ImVec2(toggle_pos.x + toggle_width, toggle_pos.y + toggle_height), col_bg, radius);
	dl->AddCircleFilled(ImVec2(toggle_pos.x + radius + tv * (toggle_width - radius * 2.0f), toggle_pos.y + radius), radius - 1.5f, col_knob, 32);
	return pressed;
}

static bool DrawVRViewLine(const char* id, const VR::ViewTier::MenuRow& row, float min_height)
{
	const float row_gap = LayoutScale(4.0f);
	const float text_w = std::max(1.0f, ImGui::GetContentRegionAvail().x - ImGui::GetStyle().FramePadding.x * 2.0f);
	const std::string name = row.in_use ? fmt::format("{} {}", ICON_FA_CHECK, row.text) : row.text;
	const auto height_of = [text_w](const std::pair<ImFont*, float>& font, const std::string& s) {
		return s.empty() ? 0.0f : font.first->CalcTextSizeA(font.second, FLT_MAX, text_w, s.c_str()).y;
	};
	const std::string* lines[] = {&row.description, &row.display_line, &row.note};
	float content = height_of(g_large_font, name);
	for (const std::string* l : lines)
		content += l->empty() ? 0.0f : row_gap + height_of(g_medium_font, *l);
	ImVec2 min, max;
	bool visible, hovered;
	const bool pressed = MenuButtonFrame(id, row.selectable, std::max(min_height, ImGuiFullscreen::LayoutUnscale(content)), &visible,
		&hovered, &min, &max, ImGuiButtonFlags_PressedOnClick);
	if (!visible)
		return false;
	ImDrawList* dl = ImGui::GetWindowDrawList();
	const ImVec4 clip(min.x, min.y, min.x + text_w, max.y);
	const ImVec4 text_col = ImGui::GetStyleColorVec4(row.selectable ? ImGuiCol_Text : ImGuiCol_TextDisabled);
	float y = min.y;
	ImGuiFullscreen::AddTextWithShadow(dl, g_large_font, ImVec2(min.x, y), ImGui::GetColorU32(text_col), name.c_str(), nullptr, text_w, &clip);
	y += height_of(g_large_font, name);
	const float alphas[] = {0.85f, 0.85f, 1.0f};
	for (size_t i = 0; i < std::size(lines); i++)
	{
		if (lines[i]->empty())
			continue;
		y += row_gap;
		ImGuiFullscreen::AddTextWithShadow(dl, g_medium_font, ImVec2(min.x, y), ImGui::GetColorU32(MulAlpha(text_col, alphas[i])),
			lines[i]->c_str(), nullptr, text_w, &clip);
		y += height_of(g_medium_font, *lines[i]);
	}
	return pressed;
}
#endif

static bool VRGameShapeCurved(SettingsInterface* bsi, bool game_running)
{
	auto lock = Host::GetSettingsLock();
	const SettingsInterface* game = game_running ? Host::Internal::GetGameSettingsLayer() : nullptr;
	const SettingsInterface* from = (game && game->ContainsValue("VR", "ScreenShape")) ? game : bsi;
	return from->GetSmallStringValue("VR", "ScreenShape", "flat") == "curved";
}

static void DrawVRHeadCameraRow(SettingsInterface* bsi, u32 disc_crc, bool shape_curved, float h)
{
	const Pcsx2Config::VROptions::QuickMenuHeadCameraRowState hc_state =
		Pcsx2Config::VROptions::QuickMenuHeadCameraRow(disc_crc, shape_curved ? "curved" : "flat");
	const bool hc_enabled = (hc_state == Pcsx2Config::VROptions::QuickMenuHeadCameraRowState::Curved);
	bool head_camera;
	{
		auto lock = Host::GetSettingsLock();
		const SettingsInterface* game = (disc_crc != 0) ? Host::Internal::GetGameSettingsLayer() : nullptr;
		const SettingsInterface* from = (game && game->ContainsValue("VR", "HeadCamera")) ? game : bsi;
		head_camera = from->GetBoolValue("VR", "HeadCamera", true);
	}
	const std::string_view hc_reason =
		(hc_state == Pcsx2Config::VROptions::QuickMenuHeadCameraRowState::NoGame) ?
			FSUI_VSTR("No game is running: this row sets the running game's head camera.") :
			(hc_state == Pcsx2Config::VROptions::QuickMenuHeadCameraRowState::Flat) ?
			FSUI_VSTR("The screen is flat: choose Curved under Screen Shape to set head-look for this game.") :
			std::string_view();
	const std::string hc_summary = hc_reason.empty() ?
		std::string(Pcsx2Config::VROptions::QuickMenuRowLabel("HeadCamera")) :
		fmt::format("{}. {}", Pcsx2Config::VROptions::QuickMenuRowLabel("HeadCamera"), hc_reason);
	if (ImGuiFullscreen::ToggleButton(FSUI_ICONSTR(ICON_FA_VIDEO, "Head Camera"), hc_summary.c_str(), &head_camera,
			hc_enabled, h) && hc_enabled)
	{
		const std::string path = VMManager::GetCurrentGameSettingsPath();
		if (!Pcsx2Config::VROptions::SaveHeadCameraToGameSettings(path, head_camera))
			Console.Warning("(VR) Head Camera: the game's settings file could not be written.");
		Host::RunOnCPUThread([]() { VMManager::ReloadGameSettings(); });
	}
}

static void DrawVRStereoRow(SettingsInterface* bsi, float h)
{
	FullscreenUI::DrawToggleSetting(bsi, FSUI_ICONSTR(ICON_FA_GLASSES, "Stereo"), Pcsx2Config::VROptions::QuickMenuRowLabel("StereoMode"),
		"VR", "StereoMode", true, true, false, h);
}

void FullscreenUI::DrawVRQuickMenu()
{
	ImDrawList* dl = ImGui::GetBackgroundDrawList();
	const ImVec2 display_size(ImGui::GetIO().DisplaySize);
	dl->AddRectFilled(
		ImVec2(0.0f, 0.0f), display_size, IM_COL32(UIBackgroundColor.x * 255, UIBackgroundColor.y * 255, UIBackgroundColor.z * 255, 200));

	const ImVec2 window_size(LayoutScale(640.0f), std::max(0.0f, display_size.y - LayoutScale(LAYOUT_FOOTER_HEIGHT)));
	const ImVec2 window_pos((display_size.x - window_size.x) * 0.5f, 0.0f);
	if (BeginFullscreenWindow(window_pos, window_size, "vr_quick_menu", ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f,
			ImVec2(10.0f, 10.0f), ImGuiWindowFlags_NoBackground))
	{
		const bool reset_was_queued = ImGuiFullscreen::IsFocusResetQueued();
		const bool just_focused = ResetFocusHere();
#ifdef ENABLE_VR
		if (reset_was_queued && !ImGuiFullscreen::IsFocusResetQueued())
			ImGui::SetScrollY(0.0f);
		if (s_vr_quick_page == VRQuickPage::Mods)
		{
			DrawVRModsPage(just_focused);
			EndFullscreenWindow();
			return;
		}
		if (!s_vr_snapshot_pending &&
			Common::Timer::ConvertValueToSeconds(Common::Timer::GetCurrentValue() - s_vr_snapshot_time) >= 1.0)
			RequestVRMenuSnapshot();
		if (s_vr_quick_page == VRQuickPage::View)
		{
			DrawVRViewPage(just_focused);
			EndFullscreenWindow();
			return;
		}
		BeginMenuButtons(0, 0.0f, ImGuiFullscreen::LAYOUT_MENU_BUTTON_X_PADDING, ImGuiFullscreen::LAYOUT_MENU_BUTTON_Y_PADDING,
			ImGuiFullscreen::LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY);
#else
		BeginMenuButtons(10, 1.0f, ImGuiFullscreen::LAYOUT_MENU_BUTTON_X_PADDING, ImGuiFullscreen::LAYOUT_MENU_BUTTON_Y_PADDING,
			ImGuiFullscreen::LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY);
#endif

#ifdef ENABLE_VR
		const bool to_pause_menu = (VR::QuickMenuPad::BackFrom(s_vr_quick_entry, false) == VR::QuickMenuPad::Back::PauseMenu);
		const bool resume_runs_the_game = (VMManager::GetState() == VMState::Paused) && !s_was_paused_on_quick_menu_open;
		const std::string resume_title = (s_vr_view_picked && resume_runs_the_game) ?
											 std::string(FSUI_ICONSTR(ICON_FA_PLAY, "Resume to see it")) :
											 std::string(FSUI_ICONSTR(ICON_FA_PLAY, "Resume"));
		if (just_focused)
			ImGui::SetFocusID(ImGui::GetID((to_pause_menu && !s_vr_view_picked) ? FSUI_ICONSTR(ICON_PF_BACKWARD, "Back To Pause Menu") :
																				resume_title.c_str()),
				ImGui::GetCurrentWindow());
		if (to_pause_menu && ActiveButton(FSUI_ICONSTR(ICON_PF_BACKWARD, "Back To Pause Menu"), false))
		{
			EndMenuButtons();
			EndFullscreenWindow();
			VRQuickMenuBackToPauseMenu();
			return;
		}
#else
		if (just_focused)
			ImGui::SetFocusID(ImGui::GetID(FSUI_ICONSTR(ICON_FA_PLAY, "Resume")), ImGui::GetCurrentWindow());
#endif

#ifdef ENABLE_VR
		const bool resume_pressed = ActiveButton(resume_title.c_str(), false);
#else
		const bool resume_pressed = ActiveButton(FSUI_ICONSTR(ICON_FA_PLAY, "Resume"), false);
#endif
		if (resume_pressed || WantsToCloseMenu())
		{
#ifdef ENABLE_VR
			if (!resume_pressed && to_pause_menu)
			{
				EndMenuButtons();
				EndFullscreenWindow();
				VRQuickMenuBackToPauseMenu();
				return;
			}
			RequestVRQuickMenuClose(VRQuickClose::Resume);
			EndMenuButtons();
			EndFullscreenWindow();
			return;
#else
			ClosePauseMenu();
#endif
		}

#ifdef ENABLE_VR
		if (VR::WantsVR() && ActiveButton(FSUI_ICONSTR(ICON_FA_ARROWS_ROTATE, "Recenter"), false))
			VR::XRCompositor::RequestUiRecentre();
		if (!s_vr_view_rows.empty() && !s_current_disc_serial.empty() && s_current_disc_crc != 0)
		{
			const std::string value = fmt::format("{} {}", s_vr_view_entry.value, ICON_FA_CHEVRON_RIGHT);
			if (MenuButtonWithValue(FSUI_ICONSTR(ICON_FA_EYE, "View"), s_vr_view_entry.summary.c_str(), value.c_str(), true,
					ImGuiFullscreen::LAYOUT_MENU_BUTTON_HEIGHT))
			{
				s_vr_quick_page = VRQuickPage::View;
				QueueResetFocus(FocusResetType::WindowChanged);
			}
		}
#endif

		SettingsInterface* bsi = GetEditingSettingsInterface(false);
		const float h = ImGuiFullscreen::LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY;
		if (Pcsx2Config::VROptions::PinFlatScreenDistance(*bsi))
			SetSettingsChanged(bsi);
		DrawFloatRangeSetting(bsi, FSUI_ICONSTR(ICON_FA_TV, "Flat Screen Distance"), Pcsx2Config::VROptions::QuickMenuRowLabel("FlatScreenDistance"),
			"VR", "FlatScreenDistance", 2.0f, 0.5f, 10.0f, "%.1f m", 1.0f, true, h);
		DrawFloatRangeSetting(bsi, FSUI_ICONSTR(ICON_FA_TV, "Flat Screen Height"), Pcsx2Config::VROptions::QuickMenuRowLabel("ScreenHeight"), "VR", "ScreenHeight",
			1.4f, 0.3f, 6.0f, "%.1f m", 1.0f, true, h);
		DrawFloatRangeSetting(bsi, FSUI_ICONSTR(ICON_FA_TV, "Curved Screen Distance"), Pcsx2Config::VROptions::QuickMenuRowLabel("ScreenDistance"),
			"VR", "ScreenDistance", 2.0f, 0.5f, 10.0f, "%.1f m", 1.0f, true, h);
		DrawFloatRangeSetting(bsi, FSUI_ICONSTR(ICON_FA_ARROWS_UP_DOWN, "Screen Vertical Offset"),
			Pcsx2Config::VROptions::QuickMenuRowLabel("ScreenVerticalOffset"), "VR", "ScreenVerticalOffset", 0.0f, -1.0f, 1.0f, "%.2f m", 1.0f, true, h);
		{
			const bool shape_row_enabled = (s_current_disc_crc != 0);
			const std::string shape_summary = fmt::format("{}. {}", Pcsx2Config::VROptions::QuickMenuRowLabel("ScreenShape"),
				shape_row_enabled ?
					FSUI_VSTR("Flat turns head-look off, Curved turns it on. For games whose profile does not set a shape.") :
					FSUI_VSTR("No game is running: this row sets the running game's shape. The global shape is on the VR settings page."));
			const bool shape_curved = VRGameShapeCurved(bsi, shape_row_enabled);
			if (MenuButtonWithValue(FSUI_ICONSTR(ICON_FA_TV, "Screen Shape"), shape_summary.c_str(),
					shape_curved ? FSUI_CSTR("Curved") : FSUI_CSTR("Flat"), shape_row_enabled, h))
			{
				ImGuiFullscreen::ChoiceDialogOptions cd_options;
				cd_options.emplace_back(FSUI_STR("Flat (turns head-look off)"), !shape_curved);
				cd_options.emplace_back(FSUI_STR("Curved (turns head-look on)"), shape_curved);
				OpenChoiceDialog(FSUI_ICONSTR(ICON_FA_TV, "Screen Shape"), false, std::move(cd_options),
					[](s32 index, const std::string& title, bool checked) {
						const std::string path = VMManager::GetCurrentGameSettingsPath();
						if ((index == 0 || index == 1) && !path.empty())
						{
							const char* value = (index == 1) ? "curved" : "flat";
							if (!Pcsx2Config::VROptions::SaveShapeToGameSettings(path, value))
								Console.Warning("(VR) Screen Shape: the game's settings file could not be written.");
							Host::RunOnCPUThread([]() { VMManager::ReloadGameSettings(); });
						}
						CloseChoiceDialog();
					});
			}
			DrawFloatRangeSetting(bsi, FSUI_ICONSTR(ICON_FA_TV, "Screen Curve"), Pcsx2Config::VROptions::QuickMenuRowLabel("ScreenArcDeg"),
				"VR", "ScreenArcDeg", 100.0f, 0.0f, 270.0f, "%.0f deg", 1.0f, true, h);
			DrawVRStereoRow(bsi, h);
			DrawVRHeadCameraRow(bsi, s_current_disc_crc, shape_curved, h);
		}
#ifdef ENABLE_VR
		if (VR::HandCapture::Global().HasRecipe() && !s_current_disc_serial.empty() && s_current_disc_crc != 0)
		{
			bool game_hands = VR::HandCapture::Global().Enabled();
			if (ImGuiFullscreen::ToggleButton(FSUI_ICONSTR(ICON_FA_GAMEPAD, "Game Hands"),
					Pcsx2Config::VROptions::QuickMenuRowLabel("GameHands"), &game_hands, true, h))
				ApplyGameHandsRow(game_hands);
		}
#endif

#ifdef ENABLE_VR
		DrawPadMotionRow(bsi, h);
		DrawPadTurnRows(bsi, h);
#endif

		const bool paused = (VMManager::GetState() == VMState::Paused);
		const VMManager::ResumeRow resume_row = VMManager::GetResumeRow(paused);
		if (resume_row == VMManager::ResumeRow::Crashed)
		{
			ActiveButton(FSUI_ICONSTR(ICON_FA_TRIANGLE_EXCLAMATION, "The game has crashed: Close Game, or load a state"), false, false);
		}
		else if (ActiveButton(resume_row == VMManager::ResumeRow::Unpause ? FSUI_ICONSTR(ICON_FA_PLAY, "Unpause Game") : FSUI_ICONSTR(ICON_FA_PAUSE, "Pause Game"), false))
		{
			s_was_paused_on_quick_menu_open = !paused;
			Host::RunOnCPUThread([pause = !paused]() { VMManager::SetPaused(pause); });
		}

#ifdef ENABLE_VR
		{
			const size_t held = s_vr_mods_model.Changes().size();
			const std::string mods = held ? fmt::format("{} Mods ({} change{} held)", ICON_FA_PUZZLE_PIECE, held, held == 1 ? "" : "s") :
											fmt::format("{} Mods", ICON_FA_PUZZLE_PIECE);
			if (ActiveButton(mods.c_str(), false))
			{
				s_vr_quick_page = VRQuickPage::Mods;
				QueueResetFocus(FocusResetType::WindowChanged);
			}
		}
#endif

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_POWER_OFF, "Close Game"), false))
		{
#ifdef ENABLE_VR
			RequestVRQuickMenuClose(VRQuickClose::CloseGame);
#else
			OpenPauseSubMenu(PauseSubMenu::Exit);
#endif
		}

#ifdef ENABLE_VR
		MenuHeading("This game");
		if (!s_vr_readout_ready)
			ActiveButton("Reading this game's VR options...", false, false, h);
		for (size_t i = 0; i < s_vr_readout.size(); i++)
			DrawVRWrappedRow(s_vr_readout[i].text, fmt::format("##vr-this-game-{}", i).c_str(), h);
#endif

		EndMenuButtons();
	}
	EndFullscreenWindow();
}

#ifdef ENABLE_VR
void FullscreenUI::ResetVRQuickMenuState()
{
	s_vr_quick_page = VRQuickPage::Main;
	s_vr_quick_entry = VR::QuickMenuPad::Entry::Direct;
	s_vr_mods_model.Discard();
	s_vr_readout.clear();
	s_vr_view_rows.clear();
	s_vr_view_entry = {};
	s_vr_view_picked = false;
	s_vr_readout_ready = false;
	s_vr_snapshot_seq++;
	s_vr_snapshot_pending = false;
	if (s_vr_dialog_open)
	{
		s_vr_dialog_open = false;
		if (ImGuiFullscreen::IsMessageBoxDialogOpen())
			ImGuiFullscreen::CloseMessageDialog();
	}
}

static VR::OptionsReadout::Facts GatherVRMenuFacts()
{
	VR::OptionsReadout::Facts f;
	f.vr_on = VR::WantsVR();
	f.running = VMManager::HasValidVM();
	const Pcsx2Config::VROptions& c = EmuConfig.VR;
	{
		auto lock = Host::GetSettingsLock();
		const SettingsInterface* game = Host::Internal::GetGameSettingsLayer();
		const auto in_game = [game](const char* key) { return game && game->ContainsValue("VR", key); };
		f.stereo_mode = {c.StereoMode, in_game("StereoMode")};
		f.stereo_use_profile = {c.StereoUseProfile, in_game("StereoUseProfile")};
		f.head_camera = {c.HeadCamera, in_game("HeadCamera")};
		f.game_fov = {c.GameFov, in_game("GameFov")};
		f.follows_patch_aspect = {c.ScreenFollowsPatchAspect, in_game("ScreenFollowsPatchAspect")};
		f.stereo_separation = {c.StereoSeparation, in_game("StereoSeparation")};
		f.stereo_convergence = {c.StereoConvergence, in_game("StereoConvergence")};
		f.screen_distance = {c.ScreenDistance, in_game("ScreenDistance")};
		f.screen_height = {c.ScreenHeight, in_game("ScreenHeight")};
		f.screen_vertical_offset = {c.ScreenVerticalOffset, in_game("ScreenVerticalOffset")};
		f.screen_arc_deg = {c.ScreenArcDeg, in_game("ScreenArcDeg")};
		f.display_fit_fill = {c.DisplayFitFill, in_game("DisplayFitFill")};
		f.curve_fallback = {c.ScreenCurveFallback, in_game("ScreenCurveFallback")};
		bool game_hands = false;
		if (game && game->GetBoolValue("VR", "GameHands", &game_hands))
			f.game_hands_setting = game_hands;
	}
	const std::string serial = VMManager::GetDiscSerial();
	const VR::ProfileDB::Profile* p = serial.empty() ? nullptr : VR::ProfileDB::Lookup(serial, VMManager::GetDiscCRC());
	if (p)
	{
		f.has_profile = true;
		f.profile_name = p->name;
		f.profile_user = p->from_user_folder;
		f.p_stereo = p->stereo.has_value();
		if (p->stereo.has_value())
		{
			f.p_separation = p->stereo->separation;
			f.p_convergence = p->stereo->convergence;
		}
		f.p_camera = p->camera.has_value();
		f.p_fov = p->fov.has_value();
		f.p_projection = p->projection.has_value();
		f.has_view = VR::WorldProjection::LastDecision(&f.view, &f.view_offered);
		f.p_follow_head = p->screen_follow_head;
		if (p->screen_curve_fallback.has_value())
			f.p_curve_fallback = std::string(VR::ScreenCurve::FallbackName(p->screen_curve_fallback.value()));
		if (p->hands != VR::NearField::Hands::Off)
			f.p_hands = VR::NearField::HandsName(p->hands);
		f.p_game_hands_recipe = p->game_hands.has_value();
		f.p_hands_game = p->hands == VR::NearField::Hands::Game;
		f.p_controls = static_cast<u32>(p->controls.size());
		f.p_split = p->split.has_value();
	}
	return f;
}

void FullscreenUI::RequestVRMenuSnapshot()
{
	const u32 seq = ++s_vr_snapshot_seq;
	s_vr_snapshot_pending = true;
	s_vr_snapshot_time = Common::Timer::GetCurrentValue();
	Host::RunOnCPUThread([seq]() {
		VR::Mods::EnsureLoaded();
		std::vector<VR::Mods::Line> lines = VR::Mods::Lines();
		std::vector<VR::Mods::Mod> mods = VR::Mods::ModsOf(VMManager::GetDiscSerial());
		const VR::OptionsReadout::Facts facts = GatherVRMenuFacts();
		std::vector<VR::OptionsReadout::Row> rows = VR::OptionsReadout::Describe(facts);
		std::vector<VR::ViewTier::MenuRow> views;
		VR::ViewTier::EntryRow entry;
		if (facts.running && facts.has_profile && facts.has_view)
		{
			const bool narrow = VR::DisplayFit::Get().tight;
			views = VR::ViewTier::MenuRows(facts.view, facts.view_offered, narrow);
			entry = VR::ViewTier::Entry(facts.view, facts.view_offered, narrow);
		}
		MTGS::RunOnGSThread([seq, lines = std::move(lines), mods = std::move(mods), rows = std::move(rows), views = std::move(views),
								entry = std::move(entry)]() {
			if (!IsInitialized() || seq != s_vr_snapshot_seq)
				return;
			s_vr_mods_model.SetMods(mods);
			s_vr_mods_model.SetLines(lines);
			s_vr_readout = rows;
			s_vr_view_rows = views;
			s_vr_view_entry = entry;
			s_vr_readout_ready = true;
			s_vr_snapshot_pending = false;
		});
	});
}

static bool WriteVRModChanges(const std::vector<VR::ModsMenu::Change>& changes)
{
	const VR::ModsMenu::WriteOutcome w = VR::ModsMenu::WritePlayerCopies(FullscreenUI::s_vr_mods_model.Lines(), changes, EmuFolders::VRMods);
	if (!w.ok)
	{
		Console.WarningFmt("(VR) Mods menu: your switches were not saved: {}", w.refusal);
		FullscreenUI::s_vr_dialog_open = true;
		ImGuiFullscreen::OpenInfoMessageDialog("Mods", fmt::format("Your switches were not saved: {}", w.refusal),
			[]() { FullscreenUI::s_vr_dialog_open = false; });
		return false;
	}
	for (const std::string& path : w.written)
		Console.WriteLnFmt("(VR) Mods menu: wrote the player's copy {}", path);
	for (const std::string& path : w.removed)
		Console.WriteLnFmt("(VR) Mods menu: removed the player's copy of an older version {}", path);
	FullscreenUI::s_vr_mods_model.Discard();
	return true;
}

static bool WriteHeldVRModChanges()
{
	return WriteVRModChanges(FullscreenUI::s_vr_mods_model.Changes());
}

static VR::ModsMenu::GameId CurrentVRMenuGame()
{
	return {VMManager::HasValidVM(), FullscreenUI::s_current_disc_serial, FullscreenUI::s_current_disc_crc};
}

static std::string VRGameKey(const VR::ModsMenu::GameId& g)
{
	return g.running ? fmt::format("{}/{:08X}", g.serial, g.crc) : std::string();
}

void FullscreenUI::ReportVRRestartRefused(std::string text)
{
	if (!VMManager::HasValidVM())
		return;
	Console.WarningFmt("(VR) Mods menu: {}", text);
	if (s_current_main_window == MainWindowType::None)
	{
		s_current_main_window = MainWindowType::VRQuickMenu;
		s_vr_quick_page = VRQuickPage::Main;
		QueueResetFocus(FocusResetType::WindowChanged);
		RequestVRMenuSnapshot();
	}
	s_vr_dialog_open = true;
	ImGuiFullscreen::OpenInfoMessageDialog("Restart", std::move(text), []() { s_vr_dialog_open = false; });
}

void FullscreenUI::RequestVRQuickMenuClose(VRQuickClose via)
{
	const VR::ModsMenu::CloseDecision d = VR::ModsMenu::DecideClose(s_vr_mods_model);
	if (d.prompt)
	{
		if (ImGuiFullscreen::IsMessageBoxDialogOpen())
			return;
		Console.WriteLn("(VR) UiPanel: quick menu close held: changes need a restart (prompt shown).");
		const VR::ModsMenu::GameId asked = CurrentVRMenuGame();
		s_vr_dialog_open = true;
		const bool close_game = (via == VRQuickClose::CloseGame);
		ImGuiFullscreen::OpenConfirmMessageDialog("Restart", VR::ModsMenu::RestartPromptText(close_game), [asked, close_game](bool proceed) {
			s_vr_dialog_open = false;
			const VR::ModsMenu::PromptOutcome o = VR::ModsMenu::AnswerPrompt(s_vr_mods_model, proceed, asked, CurrentVRMenuGame(), close_game);
			if (o.discard)
			{
				Console.WriteLn("(VR) Mods menu: the prompt was answered after its game ended; nothing is saved.");
				s_vr_mods_model.Discard();
				return;
			}
			if (o.keep_open)
				return;
			if (o.write && !WriteVRModChanges(o.changes))
				return;
			if (o.close_game)
			{
				ResetVRQuickMenuState();
				OpenPauseSubMenu(PauseSubMenu::Exit);
				if (o.restart_after_close)
					VR::Relaunch::PendRestartAfterGameCloses(VRGameKey(asked));
				return;
			}
			if (!o.restart)
			{
				ResetVRQuickMenuState();
				ClosePauseMenu();
				return;
			}
			Console.WriteLn("(VR) Mods menu: restarting the whole emulator to apply the switches.");
			if (Host::RequestEmulatorRestart([](std::string text) {
					Host::RunOnCPUThread([text = std::move(text)]() {
						MTGS::RunOnGSThread([text]() {
							if (IsInitialized())
								ReportVRRestartRefused(text);
						});
					});
				}))
			{
				s_current_main_window = MainWindowType::None;
				s_current_pause_submenu = PauseSubMenu::None;
				s_pause_menu_was_open = false;
				ResetVRQuickMenuState();
				QueueResetFocus(FocusResetType::WindowChanged);
			}
			else
			{
				Host::AddKeyedOSDMessage("VRModsRestart", "Your switches are saved. Restart the emulator to apply them.", 10.0f);
				ResetVRQuickMenuState();
				ClosePauseMenu();
			}
		}, false, "Proceed", "Cancel");
		return;
	}
	if (d.write_now && !WriteHeldVRModChanges())
		return;
	s_vr_quick_page = VRQuickPage::Main;
	if (via == VRQuickClose::CloseGame)
	{
		OpenPauseSubMenu(PauseSubMenu::Exit);
		return;
	}
	ClosePauseMenu();
	if (via == VRQuickClose::SystemButton)
		Console.WriteLn("(VR) UiPanel: %s closed (system button).", "quick menu");
}

void FullscreenUI::DrawVRViewPage(bool just_focused)
{
	const float h = ImGuiFullscreen::LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY;
	BeginMenuButtons(0, 0.0f, ImGuiFullscreen::LAYOUT_MENU_BUTTON_X_PADDING, ImGuiFullscreen::LAYOUT_MENU_BUTTON_Y_PADDING,
		ImGuiFullscreen::LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY);
	if (just_focused)
	{
		size_t at = 0;
		for (size_t i = 0; i < s_vr_view_rows.size(); i++)
			at = s_vr_view_rows[i].in_use ? i : at;
		const std::string focus_id = s_vr_view_rows.empty() ? std::string(FSUI_ICONSTR(ICON_FA_ARROW_LEFT, "Back")) :
															  fmt::format("##vr-view-{}", at);
		ImGui::SetFocusID(ImGui::GetID(focus_id.c_str()), ImGui::GetCurrentWindow());
	}
	if (ActiveButton(FSUI_ICONSTR(ICON_FA_ARROW_LEFT, "Back"), false) || WantsToCloseMenu())
	{
		s_vr_quick_page = VRQuickPage::Main;
		QueueResetFocus(FocusResetType::WindowChanged);
	}
	MenuHeading("View for this game");
	const bool have_game = !s_current_disc_serial.empty() && s_current_disc_crc != 0;
	if (s_vr_view_rows.empty() || !have_game)
		ActiveButton("Reading this game's views...", false, false, h);
	for (size_t i = 0; have_game && i < s_vr_view_rows.size(); i++)
	{
		const VR::ViewTier::MenuRow& row = s_vr_view_rows[i];
		const std::string id = fmt::format("##vr-view-{}", i);
		if (DrawVRViewLine(id.c_str(), row, h) && row.selectable && !row.in_use)
		{
			const std::string path = VMManager::GetCurrentGameSettingsPath();
			INISettingsInterface gsi(path);
			gsi.Load();
			VR::ViewTier::WritePick(&gsi, row.tier);
			if (path.empty() || !gsi.Save())
				Console.Warning("(VR) View: the game's settings file could not be written; the choice lasts this session.");
			Console.WriteLnFmt("(VR) View: the player picked {} for this game.", VR::ViewTier::Name(row.tier));
			Host::RunOnCPUThread([tier = row.tier]() {
				VMManager::ReloadGameSettings();
				VR::WorldProjection::ApplyMenuPick(tier);
			});
			RequestVRMenuSnapshot();
			s_vr_view_picked = true;
			s_vr_quick_page = VRQuickPage::Main;
			QueueResetFocus(FocusResetType::WindowChanged);
			break;
		}
	}
	MenuHeading("What this view uses");
	SettingsInterface* bsi = GetEditingSettingsInterface(false);
	DrawVRStereoRow(bsi, h);
	DrawVRHeadCameraRow(bsi, s_current_disc_crc, VRGameShapeCurved(bsi, s_current_disc_crc != 0), h);
	EndMenuButtons();
}

void FullscreenUI::DrawVRModsPage(bool just_focused)
{
	const float h = ImGuiFullscreen::LAYOUT_MENU_BUTTON_HEIGHT;
	BeginMenuButtons(0, 0.0f, ImGuiFullscreen::LAYOUT_MENU_BUTTON_X_PADDING, ImGuiFullscreen::LAYOUT_MENU_BUTTON_Y_PADDING,
		ImGuiFullscreen::LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY);
	if (just_focused)
		ImGui::SetFocusID(ImGui::GetID(FSUI_ICONSTR(ICON_FA_ARROW_LEFT, "Back")), ImGui::GetCurrentWindow());
	if (ActiveButton(FSUI_ICONSTR(ICON_FA_ARROW_LEFT, "Back"), false) || WantsToCloseMenu())
	{
		if (VR::QuickMenuPad::BackFrom(s_vr_quick_entry, true) == VR::QuickMenuPad::Back::PauseMenu)
		{
			EndMenuButtons();
			VRQuickMenuBackToPauseMenu();
			return;
		}
		s_vr_quick_page = VRQuickPage::Main;
		QueueResetFocus(FocusResetType::WindowChanged);
	}
	MenuHeading(VR::ModsMenu::kPageTitle);
	const char* ellipsis = (g_large_font.first->IsGlyphInFont(0x2026) && g_medium_font.first->IsGlyphInFont(0x2026)) ? "\xE2\x80\xA6" : "...";
	const std::vector<VR::Mods::Line>& lines = s_vr_mods_model.Lines();
	if (!s_vr_mods_model.HasLines())
		ActiveButton("Reading this game's mods...", false, false);
	else if (lines.empty())
		ActiveButton("No mods are installed for this game.", false, false);
	for (const bool features : {false, true})
	{
		const bool any = std::any_of(lines.begin(), lines.end(), [features](const VR::Mods::Line& l) {
			return (l.kind == static_cast<u8>(VR::ModFiles::Kind::Feature)) == features;
		});
		if (!any)
			continue;
		MenuHeading(features ? "Emulator features" : "Mods");
		for (const VR::Mods::Line& l : lines)
		{
			if ((l.kind == static_cast<u8>(VR::ModFiles::Kind::Feature)) != features)
				continue;
			const bool shown = s_vr_mods_model.Shown(l.slug);
			const std::string grey = s_vr_mods_model.Greyed(l.slug);
			const VR::ModsMenu::LineText text = VR::ModsMenu::TextOf(s_vr_mods_model, l, ellipsis);
			const std::string id = fmt::format("##vrmod-{}", l.slug);
			if (DrawVRModLine(id.c_str(), text, shown, shown || grey.empty(), h))
			{
				const VR::ModsMenu::Proposal p = s_vr_mods_model.Toggle(l.slug);
				if (p.kind == VR::ModsMenu::Proposal::Kind::Confirm)
				{
					s_vr_dialog_open = true;
					ImGuiFullscreen::OpenConfirmMessageDialog("Mods", p.text, [p](bool yes) {
						s_vr_dialog_open = false;
						if (yes && s_current_main_window == MainWindowType::VRQuickMenu)
							s_vr_mods_model.Confirm(p);
					}, true, p.on ? "Switch on" : "Switch off", "Cancel");
				}
				else if (p.kind == VR::ModsMenu::Proposal::Kind::Refused)
				{
					s_vr_dialog_open = true;
					ImGuiFullscreen::OpenInfoMessageDialog("Mods", p.text, []() { s_vr_dialog_open = false; });
				}
				break;
			}
		}
	}
	EndMenuButtons();
}

void FullscreenUI::VRArmRestartAfterGameCloses()
{
	VR::Relaunch::GameShutdownRequested(VRGameKey(CurrentVRMenuGame()));
}

void FullscreenUI::VRDisarmRestartAfterGameCloses()
{
	VR::Relaunch::CancelRestartAfterGameCloses();
}

void FullscreenUI::OpenVRQuickMenuFromPauseMenu(VR::QuickMenuPad::Entry entry)
{
	if (!VMManager::HasValidVM() || s_current_main_window != MainWindowType::PauseMenu)
		return;
	ForceKeyNavEnabled();
	s_current_main_window = MainWindowType::VRQuickMenu;
	s_current_pause_submenu = PauseSubMenu::None;
	ResetVRQuickMenuState();
	s_vr_quick_entry = entry;
	s_vr_quick_page = (entry == VR::QuickMenuPad::Entry::PauseMenuMods) ? VRQuickPage::Mods : VRQuickPage::Main;
	QueueResetFocus(FocusResetType::WindowChanged);
	RequestVRMenuSnapshot();
	Console.WriteLn("(VR) UiPanel: quick menu open (from the pause menu, %s page).",
		(entry == VR::QuickMenuPad::Entry::PauseMenuMods) ? "Mods" : "main");
}

void FullscreenUI::VRQuickMenuBackToPauseMenu()
{
	OpenPauseSubMenu(PauseSubMenu::None);
	if (s_current_main_window == MainWindowType::PauseMenu)
		Console.WriteLn("(VR) UiPanel: quick menu: back to the pause menu.");
}

bool FullscreenUI::VRQuickMenuBlocksLeave()
{
	if (s_current_main_window != MainWindowType::VRQuickMenu)
		return false;
	const VR::ModsMenu::CloseDecision d = VR::ModsMenu::DecideClose(s_vr_mods_model);
	if (d.prompt)
	{
		Console.WriteLn("(VR) UiPanel: a window change over the quick menu was refused: its changes need a restart.");
		RequestVRQuickMenuClose(VRQuickClose::SystemButton);
		return true;
	}
	if (d.write_now && !WriteHeldVRModChanges())
		return true;
	ResetVRQuickMenuState();
	return false;
}
#else
bool FullscreenUI::VRQuickMenuBlocksLeave()
{
	return false;
}
#endif

void FullscreenUI::DrawPauseMenu(MainWindowType type)
{
	ImDrawList* dl = ImGui::GetBackgroundDrawList();
	const ImVec2 display_size(ImGui::GetIO().DisplaySize);
	const ImU32 text_color = IM_COL32(UIBackgroundTextColor.x * 255, UIBackgroundTextColor.y * 255, UIBackgroundTextColor.z * 255, 255);
	dl->AddRectFilled(
		ImVec2(0.0f, 0.0f), display_size, IM_COL32(UIBackgroundColor.x * 255, UIBackgroundColor.y * 255, UIBackgroundColor.z * 255, 200));

	{
		const float image_width = 60.0f;
		const float image_height = 90.0f;
		const std::string_view path_string(Path::GetFileName(s_current_disc_path));

		ImVec2 title_pos(LayoutScale(10.0f + image_width + 20.0f), LayoutScale(10.0f));
		ImVec2 path_pos(LayoutScale(10.0f + image_width + 20.0f), title_pos.y + g_large_font.second + LayoutScale(4.0f));
		ImVec2 subtitle_pos(LayoutScale(10.0f + image_width + 20.0f),
			(path_string.empty() ? title_pos.y + g_large_font.second : path_pos.y + g_medium_font.second) + LayoutScale(4.0f));

		float rp_height = 0.0f;
		{
			const auto lock = Achievements::GetLock();
			const std::string& rp = Achievements::IsActive() ? Achievements::GetRichPresenceString() : std::string();

			if (!rp.empty())
			{
				const float wrap_width = LayoutScale(350.0f);
				const ImVec2 rp_size = g_medium_font.first->CalcTextSizeA(
					g_medium_font.second, std::numeric_limits<float>::max(), wrap_width, rp.data(), rp.data() + rp.length());

				rp_height = rp_size.y - g_medium_font.second + LayoutScale(2.0f);

				const ImVec2 rp_pos(LayoutScale(10.0f + image_width + 20.0f),
					subtitle_pos.y + g_medium_font.second + LayoutScale(4.0f));

				DrawShadowedText(dl, g_medium_font, rp_pos, text_color, rp.data(), rp.data() + rp.length(), wrap_width);
			}
		}

		DrawShadowedText(dl, g_large_font, title_pos, text_color, s_current_game_title.c_str());
		if (!path_string.empty())
		{
			DrawShadowedText(dl, g_medium_font, path_pos, text_color, path_string.data(), path_string.data() + path_string.length());
		}
		DrawShadowedText(dl, g_medium_font, subtitle_pos, text_color, s_current_game_subtitle.c_str());

		const ImVec2 image_min(LayoutScale(10.0f), LayoutScale(10.0f));
		const ImVec2 image_max(image_min.x + LayoutScale(image_width), image_min.y + LayoutScale(image_height) + rp_height);
		{
			auto lock = GameList::GetLock();

			const GameList::Entry* entry = GameList::GetEntryForPath(s_current_disc_path.c_str());
			if (entry)
				DrawGameCover(entry, dl, image_min, image_max);
			else
				DrawFallbackCover(dl, image_min, image_max);
		}
	}

	{
		char buf[256];
		struct tm ltime;
		const std::time_t ctime(std::time(nullptr));
#ifdef _MSC_VER
		localtime_s(&ltime, &ctime);
#else
		localtime_r(&ctime, &ltime);
#endif
		std::strftime(buf, sizeof(buf), "%X", &ltime);

		const ImVec2 time_size(g_large_font.first->CalcTextSizeA(g_large_font.second, std::numeric_limits<float>::max(), -1.0f, buf));
		const ImVec2 time_pos(display_size.x - LayoutScale(10.0f) - time_size.x, LayoutScale(10.0f));
		DrawShadowedText(dl, g_large_font, time_pos, text_color, buf);

		if (!s_current_disc_serial.empty())
		{
			const std::time_t cached_played_time = GameList::GetCachedPlayedTimeForSerial(s_current_disc_serial);
			const std::time_t session_time = static_cast<std::time_t>(VMManager::GetSessionPlayedTime());
			const std::string played_time_str(GameList::FormatTimespan(cached_played_time + session_time, true));
			const std::string session_time_str(GameList::FormatTimespan(session_time, true));

			SmallString buf;
			buf.format(FSUI_FSTR("This Session: {}"), session_time_str);
			const ImVec2 session_size(g_medium_font.first->CalcTextSizeA(g_medium_font.second, std::numeric_limits<float>::max(), -1.0f, buf));
			const ImVec2 session_pos(
				display_size.x - LayoutScale(10.0f) - session_size.x, time_pos.y + g_large_font.second + LayoutScale(4.0f));
			DrawShadowedText(dl, g_medium_font, session_pos, text_color, buf);

			buf.format(FSUI_FSTR("All Time: {}"), played_time_str);
			const ImVec2 total_size(g_medium_font.first->CalcTextSizeA(g_medium_font.second, std::numeric_limits<float>::max(), -1.0f, buf));
			const ImVec2 total_pos(
				display_size.x - LayoutScale(10.0f) - total_size.x, session_pos.y + g_medium_font.second + LayoutScale(4.0f));
			DrawShadowedText(dl, g_medium_font, total_pos, text_color, buf);
		}
	}

	const ImVec2 window_size(LayoutScale(500.0f, LAYOUT_SCREEN_HEIGHT));
	const ImVec2 window_pos(0.0f, display_size.y - LayoutScale(LAYOUT_FOOTER_HEIGHT) - window_size.y);

	if (BeginFullscreenWindow(window_pos, window_size, "pause_menu", ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f,
			ImVec2(10.0f, 10.0f), ImGuiWindowFlags_NoBackground))
	{
		static constexpr u32 submenu_item_count[] = {
#ifdef ENABLE_VR
			13,
#else
			11,
#endif
			4,
			3,
		};

		const bool just_focused = ResetFocusHere();
		BeginMenuButtons(submenu_item_count[static_cast<u32>(s_current_pause_submenu)], 1.0f, ImGuiFullscreen::LAYOUT_MENU_BUTTON_X_PADDING,
			ImGuiFullscreen::LAYOUT_MENU_BUTTON_Y_PADDING, ImGuiFullscreen::LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY);

		if (!ImGui::IsPopupOpen(0u, ImGuiPopupFlags_AnyPopup))
		{
			const bool up_pressed = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, ImGuiInputFlags_Repeat, ImGuiKeyOwner_NoOwner) ||
									ImGui::IsKeyPressed(ImGuiKey_UpArrow, ImGuiInputFlags_Repeat, ImGuiKeyOwner_NoOwner);
			const bool down_pressed = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, ImGuiInputFlags_Repeat, ImGuiKeyOwner_NoOwner) ||
									  ImGui::IsKeyPressed(ImGuiKey_DownArrow, ImGuiInputFlags_Repeat, ImGuiKeyOwner_NoOwner);

			if (up_pressed || down_pressed)
			{
				const ImGuiID current_focus_id = ImGui::GetFocusID();
				ImGuiWindow* window = ImGui::GetCurrentWindow();
				ImGuiID first_id = 0;
				ImGuiID last_id = 0;

				switch (s_current_pause_submenu)
				{
					case PauseSubMenu::None:
						first_id = ImGui::GetID(FSUI_ICONSTR(ICON_FA_PLAY, "Resume Game"));
						last_id = ImGui::GetID(FSUI_ICONSTR(ICON_FA_POWER_OFF, "Close Game"));
						break;
					case PauseSubMenu::Exit:
						first_id = ImGui::GetID(FSUI_ICONSTR(ICON_PF_BACKWARD, "Back To Pause Menu"));
						last_id = ImGui::GetID(FSUI_ICONSTR(ICON_FA_POWER_OFF, "Exit Without Saving"));
						break;
					case PauseSubMenu::Achievements:
						first_id = ImGui::GetID(FSUI_ICONSTR(ICON_PF_BACKWARD, "Back To Pause Menu"));
						last_id = ImGui::GetID(FSUI_ICONSTR(ICON_FA_STOPWATCH, "Leaderboards"));
						break;
				}

				if (first_id != 0 && last_id != 0)
				{
					if (up_pressed && current_focus_id == first_id)
						ImGui::SetFocusID(last_id, window);
					else if (down_pressed && current_focus_id == last_id)
						ImGui::SetFocusID(first_id, window);
				}
			}
		}

		switch (s_current_pause_submenu)
		{
			case PauseSubMenu::None:
			{
				const bool can_load_state = s_current_disc_crc != 0 && !Achievements::IsHardcoreModeActive();
				const bool can_save_state = s_current_disc_crc != 0;

				if (just_focused)
					ImGui::SetFocusID(ImGui::GetID(FSUI_ICONSTR(ICON_FA_PLAY, "Resume Game")), ImGui::GetCurrentWindow());

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_PLAY, "Resume Game"), false) || WantsToCloseMenu())
					ClosePauseMenu();

#ifdef ENABLE_VR
				if (ActiveButton(FSUI_ICONSTR(ICON_FA_GLASSES, "VR Quick Menu"), false))
					OpenVRQuickMenuFromPauseMenu(VR::QuickMenuPad::Entry::PauseMenuMain);

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_PUZZLE_PIECE, "Mods"), false))
					OpenVRQuickMenuFromPauseMenu(VR::QuickMenuPad::Entry::PauseMenuMods);
#endif

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_FORWARD_FAST, "Toggle Frame Limit"), false))
				{
					ClosePauseMenu();
					DoToggleFrameLimit();
				}

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_ARROW_ROTATE_LEFT, "Load State"), false, can_load_state))
				{
					if (OpenSaveStateSelector(true))
						s_current_main_window = MainWindowType::None;
				}

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_DOWNLOAD, "Save State"), false, can_save_state))
				{
					if (OpenSaveStateSelector(false))
						s_current_main_window = MainWindowType::None;
				}

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_WRENCH, "Game Properties"), false, can_save_state))
				{
					SwitchToGameSettings();
				}

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_TROPHY, "Achievements"), false, Achievements::HasAchievementsOrLeaderboards()))
				{
					if (!Achievements::HasLeaderboards())
						OpenAchievementsWindow();
					else
						OpenPauseSubMenu(PauseSubMenu::Achievements);
				}

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_CAMERA, "Save Screenshot"), false))
				{
					GSQueueSnapshot(std::string());
					ClosePauseMenu();
				}

				if (ActiveButton(GSIsHardwareRenderer() ? (FSUI_ICONSTR(ICON_FA_PAINTBRUSH, "Switch To Software Renderer")) :
														  (FSUI_ICONSTR(ICON_FA_PAINTBRUSH, "Switch To Hardware Renderer")),
						false))
				{
					ClosePauseMenu();
					DoToggleSoftwareRenderer();
				}

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_COMPACT_DISC, "Change Disc"), false))
				{
					s_current_main_window = MainWindowType::None;
					RequestChangeDisc();
				}

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_SLIDERS, "Settings"), false))
					SwitchToSettings();

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_POWER_OFF, "Close Game"), false))
				{
					if (!can_save_state)
						RequestShutdown(false);
					else
						OpenPauseSubMenu(PauseSubMenu::Exit);
				}
			}
			break;

			case PauseSubMenu::Exit:
			{
				if (just_focused)
				{
					ImGui::SetFocusID(ImGui::GetID(FSUI_ICONSTR(ICON_FA_POWER_OFF, "Exit Without Saving")), ImGui::GetCurrentWindow());
				}

				if (ActiveButton(FSUI_ICONSTR(ICON_PF_BACKWARD, "Back To Pause Menu"), false) || WantsToCloseMenu())
					OpenPauseSubMenu(PauseSubMenu::None);

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_ARROWS_SPIN, "Reset System"), false))
				{
					RequestReset();
				}

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_FLOPPY_DISK, "Exit And Save State"), false))
					RequestShutdown(true);

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_POWER_OFF, "Exit Without Saving"), false))
					RequestShutdown(false);
			}
			break;

			case PauseSubMenu::Achievements:
			{
				if (just_focused)
					ImGui::SetFocusID(ImGui::GetID(FSUI_ICONSTR(ICON_PF_BACKWARD, "Back To Pause Menu")), ImGui::GetCurrentWindow());

				if (ActiveButton(FSUI_ICONSTR(ICON_PF_BACKWARD, "Back To Pause Menu"), false) || WantsToCloseMenu())
					OpenPauseSubMenu(PauseSubMenu::None);

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_TROPHY, "Achievements"), false))
					OpenAchievementsWindow();

				if (ActiveButton(FSUI_ICONSTR(ICON_FA_STOPWATCH, "Leaderboards"), false))
					OpenLeaderboardsWindow();
			}
			break;
		}

		EndMenuButtons();

		EndFullscreenWindow();
	}

	if (Achievements::HasAchievementsOrLeaderboards())
		Achievements::DrawPauseMenuOverlays();

	if (IsGamepadInputSource())
	{
		const bool circleOK = ImGui::GetIO().ConfigNavSwapGamepadButtons;
		const auto glyphs = GetGamepadGlyphs();
		SetFullscreenFooterText(std::array{
			std::make_pair(glyphs.dpad_ud, FSUI_VSTR("Change Selection")),
			std::make_pair(glyphs.confirm(circleOK), FSUI_VSTR("Select")),
			std::make_pair(glyphs.cancel(circleOK), FSUI_VSTR("Return To Game")),
		});
	}
	else
	{
		SetFullscreenFooterText(std::array{
			std::make_pair(ICON_PF_ARROW_UP ICON_PF_ARROW_DOWN, FSUI_VSTR("Change Selection")),
			std::make_pair(ICON_PF_ENTER, FSUI_VSTR("Select")),
			std::make_pair(ICON_PF_ESC, FSUI_VSTR("Return To Game")),
		});
	}
}

void FullscreenUI::InitializePlaceholderSaveStateListEntry(SaveStateListEntry* li, s32 slot)
{
	li->title = fmt::format("{}##game_slot_{}", TinyString::from_format(FSUI_FSTR("Save Slot {0}"), slot), slot);
	li->summary = FSUI_STR("No save present in this slot.");
	li->path = {};
	li->timestamp = 0;
	li->slot = slot;
	li->preview_texture = {};
}

bool FullscreenUI::InitializeSaveStateListEntry(
	SaveStateListEntry* li, const std::string& title, const std::string& serial, u32 crc, s32 slot, bool backup)
{
	std::string filename(VMManager::GetSaveStateFileName(serial.c_str(), crc, slot, backup));
	FILESYSTEM_STAT_DATA sd;
	if (filename.empty() || !FileSystem::StatFile(filename.c_str(), &sd))
	{
		InitializePlaceholderSaveStateListEntry(li, slot);
		return false;
	}

	li->title = fmt::format("{}##game_slot_{}", TinyString::from_format(FSUI_FSTR("{0} Slot {1}"), backup ? "Backup Save" : "Save", slot), slot);
	li->summary = fmt::format(FSUI_FSTR("Saved {}"), TimeToPrintableString(sd.ModificationTime));
	li->slot = slot;
	li->timestamp = sd.ModificationTime;
	li->path = std::move(filename);

	li->preview_texture.reset();

	u32 screenshot_width, screenshot_height;
	std::vector<u32> screenshot_pixels;
	if (SaveState_ReadScreenshot(li->path, &screenshot_width, &screenshot_height, &screenshot_pixels))
	{
		li->preview_texture =
			std::unique_ptr<GSTexture>(g_gs_device->CreateTexture(screenshot_width, screenshot_height, 1, GSTexture::Format::Color));
		if (!li->preview_texture || !li->preview_texture->Update(GSVector4i(0, 0, screenshot_width, screenshot_height),
										screenshot_pixels.data(), sizeof(u32) * screenshot_width))
		{
			Console.Error("Failed to upload save state image to GPU");
			if (li->preview_texture)
				g_gs_device->Recycle(li->preview_texture.release());
		}
	}

	return true;
}

void FullscreenUI::ClearSaveStateEntryList()
{
	for (SaveStateListEntry& entry : s_save_state_selector_slots)
	{
		if (entry.preview_texture)
			s_cleanup_textures.push_back(std::move(entry.preview_texture));
	}
	s_save_state_selector_slots.clear();
}

u32 FullscreenUI::PopulateSaveStateListEntries(const std::string& title, const std::string& serial, u32 crc)
{
	ClearSaveStateEntryList();

	for (s32 i = 1; i <= VMManager::NUM_SAVE_STATE_SLOTS; i++)
	{
		SaveStateListEntry li;
		if (InitializeSaveStateListEntry(&li, title, serial, crc, i) || !s_save_state_selector_loading)
			s_save_state_selector_slots.push_back(std::move(li));

		if (s_save_state_selector_loading)
		{
			SaveStateListEntry bli;
			if (InitializeSaveStateListEntry(&bli, title, serial, crc, i, true))
				s_save_state_selector_slots.push_back(std::move(bli));
		}
	}

	return static_cast<u32>(s_save_state_selector_slots.size());
}

bool FullscreenUI::OpenLoadStateSelectorForGame(const std::string& game_path)
{
	auto lock = GameList::GetLock();
	const GameList::Entry* entry = GameList::GetEntryForPath(game_path.c_str());
	if (entry)
	{
		s_save_state_selector_loading = true;
		if (PopulateSaveStateListEntries(entry->title.c_str(), entry->serial.c_str(), entry->crc) > 0)
		{
			s_save_state_selector_open = true;
			s_save_state_selector_resuming = false;
			s_save_state_selector_game_path = game_path;
			return true;
		}
	}

	ShowToast({}, FSUI_STR("No save states found."), 5.0f);
	return false;
}

bool FullscreenUI::OpenSaveStateSelector(bool is_loading)
{
	s_save_state_selector_game_path = {};
	s_save_state_selector_loading = is_loading;
	s_save_state_selector_resuming = false;
	if (PopulateSaveStateListEntries(s_current_game_title.c_str(), s_current_disc_serial.c_str(), s_current_disc_crc) > 0)
	{
		s_save_state_selector_open = true;
		return true;
	}

	ShowToast({}, FSUI_STR("No save states found."), 5.0f);
	return false;
}

void FullscreenUI::CloseSaveStateSelector()
{
	ClearSaveStateEntryList();
	s_save_state_selector_open = false;
	s_save_state_selector_submenu_index = -1;
	s_save_state_selector_loading = false;
	s_save_state_selector_resuming = false;
	s_save_state_selector_game_path = {};
}

void FullscreenUI::DrawSaveStateSelector(bool is_loading)
{
	ImGuiIO& io = ImGui::GetIO();

	ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
	ImGui::SetNextWindowSize(io.DisplaySize - LayoutScale(0.0f, LAYOUT_FOOTER_HEIGHT));

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);

	const char* window_title = is_loading ? FSUI_CSTR("Load State") : FSUI_CSTR("Save State");
	ImGui::OpenPopup(window_title);

	bool is_open = true;
	const bool valid = ImGui::BeginPopupModal(window_title, &is_open,
		ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar |
			ImGuiWindowFlags_NoBackground);
	if (!valid || !is_open)
	{
		if (valid)
			ImGui::EndPopup();

		ImGui::PopStyleVar(5);
		if (!is_open)
		{
			CloseSaveStateSelector();
			ReturnToPreviousWindow();
		}
		return;
	}

	const ImVec2 heading_size =
		ImVec2(io.DisplaySize.x, LayoutScale(LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY) +
									 (LayoutScale(LAYOUT_MENU_BUTTON_Y_PADDING) * 2.0f) + LayoutScale(2.0f));

	ImGui::PushStyleColor(ImGuiCol_ChildBg, ModAlpha(UIPrimaryColor, 0.9f));

	if (ImGui::BeginChild("state_titlebar", heading_size, ImGuiChildFlags_NavFlattened, 0))
	{
		BeginNavBar();
		if (NavButton(ICON_PF_BACKWARD, true, true))
		{
			CloseSaveStateSelector();
			ReturnToPreviousWindow();
		}

		NavTitle(is_loading ? FSUI_CSTR("Load State") : FSUI_CSTR("Save State"));
		EndNavBar();
		ImGui::EndChild();
	}

	ImGui::PopStyleColor();
	ImGui::PushStyleColor(ImGuiCol_ChildBg, ModAlpha(UIBackgroundColor, 0.9f));
	ImGui::SetCursorPos(ImVec2(0.0f, heading_size.y));

	bool close_handled = false;
	if (s_save_state_selector_open &&
		ImGui::BeginChild("state_list", ImVec2(io.DisplaySize.x, io.DisplaySize.y - LayoutScale(LAYOUT_FOOTER_HEIGHT) - heading_size.y),
			ImGuiChildFlags_NavFlattened, 0))
	{
		BeginMenuButtons();

		const ImGuiStyle& style = ImGui::GetStyle();

		const float title_spacing = LayoutScale(10.0f);
		const float summary_spacing = LayoutScale(4.0f);
		const float item_spacing = LayoutScale(20.0f);
		const float item_width_with_spacing = std::floor(LayoutScale(LAYOUT_SCREEN_WIDTH / 4.0f));
		const float item_width = item_width_with_spacing - item_spacing;
		const float image_width = item_width - (style.FramePadding.x * 2.0f);
		const float image_height = image_width / 1.33f;
		const ImVec2 image_size(image_width, image_height);
		const float item_height = (style.FramePadding.y * 2.0f) + image_height + title_spacing + g_large_font.second + summary_spacing +
								  g_medium_font.second;
		const ImVec2 item_size(item_width, item_height);
		const u32 grid_count_x = std::floor(ImGui::GetWindowWidth() / item_width_with_spacing);
		const float start_x =
			(static_cast<float>(ImGui::GetWindowWidth()) - (item_width_with_spacing * static_cast<float>(grid_count_x))) * 0.5f;

		u32 grid_x = 0;
		for (u32 i = 0; i < s_save_state_selector_slots.size();)
		{
			if (i == 0)
				ResetFocusHere();

			if (static_cast<s32>(i) == s_save_state_selector_submenu_index)
			{
				SaveStateListEntry& entry = s_save_state_selector_slots[i];

				ImGuiFullscreen::PushResetLayout();
				ImGui::PushFont(g_large_font.first, g_large_font.second);
				ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, LayoutScale(10.0f));
				ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, LayoutScale(LAYOUT_MENU_BUTTON_X_PADDING, LAYOUT_MENU_BUTTON_Y_PADDING));
				ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
				ImGui::PushStyleColor(ImGuiCol_Text, UIPrimaryTextColor);
				ImGui::PushStyleColor(ImGuiCol_TitleBg, UIPrimaryDarkColor);
				ImGui::PushStyleColor(ImGuiCol_TitleBgActive, UIPrimaryColor);
				ImGui::PushStyleColor(ImGuiCol_PopupBg, UIPopupBackgroundColor);

				const float width = LayoutScale(600.0f);
				const float title_height =
					g_large_font.second + ImGui::GetStyle().FramePadding.y * 2.0f + ImGui::GetStyle().WindowPadding.y * 2.0f;
				const float height =
					title_height + LayoutScale(LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY + (LAYOUT_MENU_BUTTON_Y_PADDING * 2.0f)) * 3.0f;
				ImGui::SetNextWindowSize(ImVec2(width, height));
				ImGui::SetNextWindowPos(ImGui::GetIO().DisplaySize * 0.5f, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
				ImGui::OpenPopup(entry.title.c_str());

				bool submenu_open = !WantsToCloseMenu();
				close_handled ^= submenu_open;

				bool closed = false;
				if (ImGui::BeginPopupModal(
						entry.title.c_str(), &is_open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove))
				{
					ImGui::PushStyleColor(ImGuiCol_Text, UIBackgroundTextColor);

					BeginMenuButtons();

					if (ActiveButton(
							is_loading ? FSUI_ICONSTR(ICON_FA_FOLDER_OPEN, "Load State") : FSUI_ICONSTR(ICON_FA_FOLDER_OPEN, "Save State"),
							false, is_loading ? !Achievements::IsHardcoreModeActive() : true, LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY))
					{
						if (is_loading)
							DoLoadState(std::move(entry.path), entry.slot, false);
						else
							DoSaveState(entry.slot);

						CloseSaveStateSelector();
						ReturnToMainWindow();
						closed = true;
					}

					if (ActiveButton(FSUI_ICONSTR(ICON_FA_TRASH, "Delete Save"), false, true, LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY))
					{
						if (!FileSystem::FileExists(entry.path.c_str()))
						{
							ShowToast({}, fmt::format(FSUI_FSTR("{} does not exist."), ImGuiFullscreen::RemoveHash(entry.title)));
							is_open = true;
						}
						else if (FileSystem::DeleteFilePath(entry.path.c_str()))
						{
							ShowToast({}, fmt::format(FSUI_FSTR("{} deleted."), ImGuiFullscreen::RemoveHash(entry.title)));
							if (s_save_state_selector_loading)
								s_save_state_selector_slots.erase(s_save_state_selector_slots.begin() + i);
							else
								InitializePlaceholderSaveStateListEntry(&entry, entry.slot);

							if (s_save_state_selector_slots.empty())
							{
								CloseSaveStateSelector();
								ReturnToMainWindow();
								closed = true;
							}
							else
							{
								is_open = false;
							}
						}
						else
						{
							ShowToast({}, fmt::format(FSUI_FSTR("Failed to delete {}."), ImGuiFullscreen::RemoveHash(entry.title)));
							is_open = false;
						}
					}

					if (ActiveButton(FSUI_ICONSTR(ICON_FA_SQUARE_XMARK, "Close Menu"), false, true, LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY))
					{
						is_open = false;
					}

					EndMenuButtons();

					ImGui::PopStyleColor();
					ImGui::EndPopup();
				}
				if (!is_open)
				{
					s_save_state_selector_submenu_index = -1;
					if (!closed)
						QueueResetFocus(FocusResetType::WindowChanged);
				}

				ImGui::PopStyleColor(4);
				ImGui::PopStyleVar(3);
				ImGui::PopFont();
				ImGuiFullscreen::PopResetLayout();

				if (closed || i >= s_save_state_selector_slots.size())
					break;
			}

			ImGuiWindow* window = ImGui::GetCurrentWindow();
			if (window->SkipItems)
			{
				i++;
				continue;
			}

			if (grid_x == grid_count_x)
			{
				grid_x = 0;
				ImGui::SetCursorPosX(start_x);
				ImGui::SetCursorPosY(ImGui::GetCursorPosY() + item_spacing);
			}
			else
			{
				ImGui::SameLine(start_x + static_cast<float>(grid_x) * (item_width + item_spacing));
			}

			const SaveStateListEntry& entry = s_save_state_selector_slots[i];
			const ImGuiID id = window->GetID(static_cast<int>(i));
			const ImVec2 pos(window->DC.CursorPos);
			ImRect bb(pos, pos + item_size);
			ImGui::ItemSize(item_size);
			if (ImGui::ItemAdd(bb, id))
			{
				bool held;
				bool hovered;
				bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held, 0);
				if (hovered)
				{
					const ImU32 col = ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered, 0.7f);

					const float t = std::min<float>(std::abs(std::sin(ImGui::GetTime() * 0.75) * 1.1), 1.0f);
					ImGui::PushStyleColor(ImGuiCol_Border, ImGui::GetColorU32(ImGuiCol_Border, t));

					ImGuiFullscreen::DrawMenuButtonFrame(bb.Min, bb.Max, col, true, 0.0f);

					ImGui::PopStyleColor();
				}

				bb.Min += style.FramePadding;
				bb.Max -= style.FramePadding;

				const GSTexture* const screenshot = entry.preview_texture ? entry.preview_texture.get() : GetPlaceholderTexture().get();
				const ImRect image_rect(CenterImage(ImRect(bb.Min, bb.Min + image_size),
					ImVec2(static_cast<float>(screenshot->GetWidth()), static_cast<float>(screenshot->GetHeight()))));

				ImGui::GetWindowDrawList()->AddImage(reinterpret_cast<ImTextureID>(screenshot->GetNativeHandle()),
					image_rect.Min, image_rect.Max, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32(255, 255, 255, 255));

				const ImVec2 title_pos(bb.Min.x, bb.Min.y + image_height + title_spacing);
				const ImRect title_bb(title_pos, ImVec2(bb.Max.x, title_pos.y + g_large_font.second));
				ImGui::PushFont(g_large_font.first, g_large_font.second);
				ImGuiFullscreen::RenderTextClippedWithShadow(
					title_bb.Min, title_bb.Max, entry.title.c_str(), nullptr, nullptr, ImVec2(0.0f, 0.0f), &title_bb);
				ImGui::PopFont();

				if (!entry.summary.empty())
				{
					const ImVec2 summary_pos(bb.Min.x, title_pos.y + g_large_font.second + summary_spacing);
					const ImRect summary_bb(summary_pos, ImVec2(bb.Max.x, summary_pos.y + g_medium_font.second));
					ImGui::PushFont(g_medium_font.first, g_medium_font.second);
					ImGuiFullscreen::RenderTextClippedWithShadow(
						summary_bb.Min, summary_bb.Max, entry.summary.c_str(), nullptr, nullptr, ImVec2(0.0f, 0.0f), &summary_bb);
					ImGui::PopFont();
				}

				if (pressed)
				{
					if (is_loading)
						DoLoadState(entry.path, entry.slot, false);
					else
						DoSaveState(entry.slot);

					CloseSaveStateSelector();
					ReturnToMainWindow();
					break;
				}
				else if (hovered && (ImGui::IsItemClicked(ImGuiMouseButton_Right) || ImGui::Shortcut(ImGuiKey_NavGamepadMenu) ||
										ImGui::Shortcut(ImGuiKey_F1)))
				{
					s_save_state_selector_submenu_index = static_cast<s32>(i);
				}
			}

			grid_x++;
			i++;
		}

		EndMenuButtons();
		ImGui::EndChild();
	}

	ImGui::PopStyleColor();

	ImGui::EndPopup();
	ImGui::PopStyleVar(5);

	if (!close_handled && WantsToCloseMenu())
	{
		CloseSaveStateSelector();
		ReturnToPreviousWindow();
	}
	else
	{
		if (IsGamepadInputSource())
		{
			const bool circleOK = ImGui::GetIO().ConfigNavSwapGamepadButtons;
			const bool swapNorthWest = ImGuiManager::IsGamepadNorthWestSwapped();
			const auto glyphs = GetGamepadGlyphs();
			SetFullscreenFooterText(std::array{
				std::make_pair(glyphs.dpad, FSUI_VSTR("Select State")),
				std::make_pair(swapNorthWest ? glyphs.north : glyphs.west, FSUI_VSTR("Options")),
				std::make_pair(glyphs.confirm(circleOK), FSUI_VSTR("Load/Save State")),
				std::make_pair(glyphs.cancel(circleOK), FSUI_VSTR("Cancel")),
			});
		}
		else
		{
			SetFullscreenFooterText(std::array{
				std::make_pair(ICON_PF_ARROW_UP ICON_PF_ARROW_DOWN ICON_PF_ARROW_LEFT ICON_PF_ARROW_RIGHT, FSUI_VSTR("Select State")),
				std::make_pair(ICON_PF_F1, FSUI_VSTR("Options")),
				std::make_pair(ICON_PF_ENTER, FSUI_VSTR("Load/Save State")),
				std::make_pair(ICON_PF_ESC, FSUI_VSTR("Cancel")),
			});
		}
	}
}

bool FullscreenUI::OpenLoadStateSelectorForGameResume(const GameList::Entry* entry)
{
	SaveStateListEntry slentry;
	if (!InitializeSaveStateListEntry(&slentry, entry->title, entry->serial, entry->crc, -1))
		return false;

	CloseSaveStateSelector();
	s_save_state_selector_slots.push_back(std::move(slentry));
	s_save_state_selector_game_path = entry->path;
	s_save_state_selector_loading = true;
	s_save_state_selector_open = true;
	s_save_state_selector_resuming = true;
	return true;
}

void FullscreenUI::DrawResumeStateSelector()
{
	ImGui::SetNextWindowSize(LayoutScale(800.0f, 600.0f));
	ImGui::SetNextWindowPos(ImGui::GetIO().DisplaySize * 0.5f, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::OpenPopup(FSUI_CSTR("Load Resume State"));

	ImGui::PushFont(g_large_font.first, g_large_font.second);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, LayoutScale(10.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, LayoutScale(20.0f, 20.0f));

	bool is_open = true;
	if (ImGui::BeginPopupModal(FSUI_CSTR("Load Resume State"), &is_open, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar))
	{
		const SaveStateListEntry& entry = s_save_state_selector_slots.front();
		ImGui::TextWrapped(FSUI_CSTR("A resume save state created at %s was found.\n\nDo you want to load this save and continue?"),
			TimeToPrintableString(entry.timestamp).c_str());

		const GSTexture* image = entry.preview_texture ? entry.preview_texture.get() : GetPlaceholderTexture().get();
		const float image_height = LayoutScale(250.0f);
		const float image_width = image_height * (static_cast<float>(image->GetWidth()) / static_cast<float>(image->GetHeight()));
		const ImVec2 pos(ImGui::GetCursorScreenPos() +
						 ImVec2((ImGui::GetCurrentWindow()->WorkRect.GetWidth() - image_width) * 0.5f, LayoutScale(20.0f)));
		const ImRect image_bb(pos, pos + ImVec2(image_width, image_height));
		ImGui::GetWindowDrawList()->AddImage(reinterpret_cast<ImTextureID>(entry.preview_texture ? entry.preview_texture->GetNativeHandle() :
																								   GetPlaceholderTexture()->GetNativeHandle()),
			image_bb.Min, image_bb.Max);

		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + image_height + LayoutScale(40.0f));

		BeginMenuButtons();

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_PLAY, "Load State"), false))
		{
			DoStartPath(s_save_state_selector_game_path, -1);
			is_open = false;
		}

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_COMPACT_DISC, "Default Boot"), false))
		{
			DoStartPath(s_save_state_selector_game_path);
			is_open = false;
		}

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_TRASH, "Delete State"), false))
		{
			if (FileSystem::DeleteFilePath(entry.path.c_str()))
			{
				DoStartPath(s_save_state_selector_game_path);
				is_open = false;
			}
			else
			{
				ShowToast(std::string(), FSUI_STR("Failed to delete save state."));
			}
		}

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_SQUARE_XMARK, "Cancel"), false) || WantsToCloseMenu())
		{
			ImGui::CloseCurrentPopup();
			is_open = false;
		}
		EndMenuButtons();

		ImGui::EndPopup();
	}

	ImGui::PopStyleVar(2);
	ImGui::PopFont();

	if (!is_open)
	{
		ClearSaveStateEntryList();
		s_save_state_selector_open = false;
		s_save_state_selector_loading = false;
		s_save_state_selector_resuming = false;
		s_save_state_selector_game_path = {};
	}
	else
	{
		SetStandardSelectionFooterText(false);
	}
}

void FullscreenUI::DoLoadState(std::string path, std::optional<s32> slot, bool backup)
{
	std::string boot_path = s_save_state_selector_game_path;
	Host::RunOnCPUThread([boot_path = std::move(boot_path), path = std::move(path), slot, backup]() {
		if (VMManager::HasValidVM())
		{
			Error error;
			if (!VMManager::LoadState(path.c_str(), &error))
			{
				ReportStateLoadError(error.GetDescription(), slot, backup);
				return;
			}

			if (!boot_path.empty() && VMManager::GetDiscPath() != boot_path)
				VMManager::ChangeDisc(CDVD_SourceType::Iso, std::move(boot_path));
		}
		else
		{
			VMBootParameters params;
			params.filename = std::move(boot_path);
			params.save_state = std::move(path);
			DoVMInitialize(params, false);
		}
	});
}

void FullscreenUI::DoSaveState(s32 slot)
{
	Host::RunOnCPUThread([slot]() {
		VMManager::SaveStateToSlot(slot, true, [slot](const std::string& error) {
			ReportStateSaveError(error, slot);
		});
	});
}

void FullscreenUI::PopulateGameListEntryList()
{
	const int sort = Host::GetBaseIntSettingValue("UI", "FullscreenUIGameSort", 0);
	const bool reverse = Host::GetBaseBoolSettingValue("UI", "FullscreenUIGameSortReverse", false);
	static int s_last_sort = -1;
	static bool s_last_reverse = false;
	static bool s_last_prefer_eng = false;
	static std::vector<const GameList::Entry*> s_last_unsorted_entries;

	const u32 count = GameList::GetEntryCount();
	bool needs_update = sort != s_last_sort || reverse != s_last_reverse || s_last_prefer_eng != s_prefer_english_titles;
	needs_update |= count != s_last_unsorted_entries.size();
	if (!needs_update)
	{
		for (u32 i = 0; i < count; i++)
		{
			if (GameList::GetEntryByIndex(i) != s_last_unsorted_entries[i])
			{
				needs_update = true;
				break;
			}
		}
	}

	if (!needs_update)
		return;

	s_last_sort = sort;
	s_last_reverse = reverse;
	s_last_prefer_eng = s_prefer_english_titles;

	s_game_list_sorted_entries.resize(count);
	s_last_unsorted_entries.resize(count);
	for (u32 i = 0; i < count; i++)
	{
		s_game_list_sorted_entries[i] = GameList::GetEntryByIndex(i);
		s_last_unsorted_entries[i] = s_game_list_sorted_entries[i];
	}

	std::sort(s_game_list_sorted_entries.begin(), s_game_list_sorted_entries.end(),
		[sort, reverse](const GameList::Entry* lhs, const GameList::Entry* rhs) {
			switch (sort)
			{
				case 0:
				{
					if (lhs->type != rhs->type)
						return reverse ? (lhs->type > rhs->type) : (lhs->type < rhs->type);
				}
				break;

				case 1:
				{
					if (lhs->serial != rhs->serial)
						return reverse ? (lhs->serial > rhs->serial) : (lhs->serial < rhs->serial);
				}
				break;

				case 2:
					break;

				case 3:
				{
					const std::string_view lhs_title(Path::GetFileTitle(lhs->path));
					const std::string_view rhs_title(Path::GetFileTitle(rhs->path));
					const int res =
						StringUtil::Strncasecmp(lhs_title.data(), rhs_title.data(), std::min(lhs_title.size(), rhs_title.size()));
					if (res != 0)
						return reverse ? (res > 0) : (res < 0);
				}
				break;

				case 4:
				{
					if (lhs->crc != rhs->crc)
						return reverse ? (lhs->crc > rhs->crc) : (lhs->crc < rhs->crc);
				}
				break;

				case 5:
				{
					if (lhs->total_played_time != rhs->total_played_time)
					{
						return reverse ? (lhs->total_played_time > rhs->total_played_time) :
										 (lhs->total_played_time < rhs->total_played_time);
					}
				}
				break;

				case 6:
				{
					if (lhs->last_played_time != rhs->last_played_time)
					{
						return reverse ? (lhs->last_played_time < rhs->last_played_time) : (lhs->last_played_time > rhs->last_played_time);
					}
				}
				break;

				case 7:
				{
					if (lhs->total_size != rhs->total_size)
					{
						return reverse ? (lhs->total_size > rhs->total_size) : (lhs->total_size < rhs->total_size);
					}
				}
				break;
			}

			const int res = Host::LocaleSensitiveCompare(lhs->GetTitleSort(s_prefer_english_titles), rhs->GetTitleSort(s_prefer_english_titles));
			return reverse ? (res > 0) : (res < 0);
		});
}

void FullscreenUI::DrawGameListWindow()
{
	auto game_list_lock = GameList::GetLock();
	PopulateGameListEntryList();

	ImGuiIO& io = ImGui::GetIO();
	const ImVec2 heading_size =
		ImVec2(io.DisplaySize.x, LayoutScale(LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY) +
									 (LayoutScale(LAYOUT_MENU_BUTTON_Y_PADDING) * 2.0f) + LayoutScale(2.0f));

	const float bg_alpha = VMManager::HasValidVM() ? 0.90f : 1.0f;

	if (BeginFullscreenWindow(ImVec2(0.0f, 0.0f), heading_size, "gamelist_view", MulAlpha(UIPrimaryColor, bg_alpha)))
	{
		static constexpr float ITEM_WIDTH = 25.0f;
		static constexpr const char* icons[] = {ICON_FA_BORDER_ALL, ICON_FA_LIST};
		static constexpr const char* titles[] = {FSUI_NSTR("Game Grid"), FSUI_NSTR("Game List")};
		static constexpr u32 count = std::size(titles);

		BeginNavBar();

		if (NavButton(ICON_PF_BACKWARD, true, true))
			SwitchToLanding();

		NavTitle(Host::TranslateToCString(TR_CONTEXT, titles[static_cast<u32>(s_game_list_view)]));
		RightAlignNavButtons(count, ITEM_WIDTH, LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY);

		for (u32 i = 0; i < count; i++)
		{
			if (NavButton(icons[i], static_cast<GameListView>(i) == s_game_list_view, true, ITEM_WIDTH,
					LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY))
			{
				s_game_list_view = static_cast<GameListView>(i);
			}
		}

		EndNavBar();
	}

	EndFullscreenWindow();

	if (ImGui::IsKeyPressed(ImGuiKey_NavGamepadContextMenu, false) || ImGui::IsKeyPressed(ImGuiKey_F1, false))
	{
		s_game_list_view = (s_game_list_view == GameListView::Grid) ? GameListView::List : GameListView::Grid;
	}
	else if (ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false) || ImGui::IsKeyPressed(ImGuiKey_F2))
	{
		s_current_main_window = MainWindowType::GameListSettings;
		QueueResetFocus(FocusResetType::WindowChanged);
	}
	else if (ImGui::IsKeyPressed(ImGuiKey_GamepadBack, false) || ImGui::IsKeyPressed(ImGuiKey_F4, false))
	{
		OpenCoverDownloaderWindow();
	}

	switch (s_game_list_view)
	{
		case GameListView::Grid:
			DrawGameGrid(heading_size);
			break;
		case GameListView::List:
			DrawGameList(heading_size);
			break;
		default:
			break;
	}

	if (VMManager::GetState() != VMState::Shutdown)
	{
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
		ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
		ImGui::SetNextWindowPos(ImVec2(0, 0));
		ImGui::SetNextWindowBgAlpha(0.25f);
		ImGui::Begin("##dummy", nullptr, ImGuiWindowFlags_NoDecoration);
		ImGui::End();
		ImGui::PopStyleColor();
	}

	if (IsGamepadInputSource())
	{
		const bool circleOK = ImGui::GetIO().ConfigNavSwapGamepadButtons;
		const bool swapNorthWest = ImGuiManager::IsGamepadNorthWestSwapped();
		const auto glyphs = GetGamepadGlyphs();
		SetFullscreenFooterText(std::array{
			std::make_pair(glyphs.dpad, FSUI_VSTR("Select Game")),
			std::make_pair(glyphs.select, FSUI_VSTR("Cover Downloader")),
			std::make_pair(glyphs.start, FSUI_VSTR("Settings")),
			std::make_pair(swapNorthWest ? glyphs.west : glyphs.north, FSUI_VSTR("Change View")),
			std::make_pair(swapNorthWest ? glyphs.north : glyphs.west, FSUI_VSTR("Launch Options")),
			std::make_pair(glyphs.confirm(circleOK), FSUI_VSTR("Start Game")),
			std::make_pair(glyphs.cancel(circleOK), FSUI_VSTR("Back")),
		});
	}
	else
	{
		SetFullscreenFooterText(std::array{
			std::make_pair(ICON_PF_ARROW_UP ICON_PF_ARROW_DOWN ICON_PF_ARROW_LEFT ICON_PF_ARROW_RIGHT, FSUI_VSTR("Select Game")),
			std::make_pair(ICON_PF_F1, FSUI_VSTR("Change View")),
			std::make_pair(ICON_PF_F2, FSUI_VSTR("Settings")),
			std::make_pair(ICON_PF_F3, FSUI_VSTR("Launch Options")),
			std::make_pair(ICON_PF_F4, FSUI_VSTR("Cover Downloader")),
			std::make_pair(ICON_PF_ENTER, FSUI_VSTR("Start Game")),
			std::make_pair(ICON_PF_ESC, FSUI_VSTR("Back")),
		});
	}
}

std::string_view FullscreenUI::TrimString(const std::pair<ImFont*, float>& font, std::string_view str, float available_space)
{
	const char* beg = str.data();
	const char* end = beg + str.size();
	float full_width = font.first->CalcTextSizeA(font.second, INFINITY, 0, beg, end).x;
	if (full_width <= available_space)
		return str;
	float ellipsis_width = ImGui::CalcTextSize(g_ellipsis).x;
	const char* trimmed = end;
	font.first->CalcTextSizeA(font.second, available_space - ellipsis_width, 0, beg, end, &trimmed);
	return std::string_view(beg, trimmed);
}

void FullscreenUI::DrawGameList(const ImVec2& heading_size)
{
	ImGui::PushStyleColor(ImGuiCol_WindowBg, UIBackgroundColor);

	if (!BeginFullscreenColumns(nullptr, heading_size.y, true, true))
	{
		EndFullscreenColumns();
		ImGui::PopStyleColor();
		return;
	}

	if (!AreAnyDialogsOpen() && WantsToCloseMenu())
		SwitchToLanding();

	const GameList::Entry* selected_entry = nullptr;

	if (BeginFullscreenColumnWindow(0.0f, -530.0f, "game_list_entries"))
	{
		const ImVec2 image_size(LayoutScale(LAYOUT_MENU_BUTTON_HEIGHT * 0.68f, LAYOUT_MENU_BUTTON_HEIGHT));

		ResetFocusHere();

		BeginMenuButtons();

		std::string summary;

		for (const GameList::Entry* entry : s_game_list_sorted_entries)
		{
			ImRect bb;
			bool visible, hovered;
			bool pressed = MenuButtonFrame(entry->path.c_str(), true, LAYOUT_MENU_BUTTON_HEIGHT, &visible, &hovered, &bb.Min, &bb.Max);
			if (!visible)
				continue;

			summary.clear();
			if (entry->serial.empty())
				fmt::format_to(std::back_inserter(summary), "{} - ", GameList::RegionToString(entry->region, true));
			else
				fmt::format_to(std::back_inserter(summary), "{} - {} - ", entry->serial, GameList::RegionToString(entry->region, true));

			const std::string_view filename(Path::GetFileName(entry->path));
			summary.append(filename);

			DrawGameCover(entry, ImGui::GetWindowDrawList(), bb.Min, bb.Min + image_size);

			const float midpoint = bb.Min.y + GetLineHeight(g_large_font) + LayoutScale(4.0f);
			const float text_start_x = bb.Min.x + image_size.x + LayoutScale(15.0f);
			const ImRect title_bb(ImVec2(text_start_x, bb.Min.y), ImVec2(bb.Max.x, midpoint));
			const ImRect summary_bb(ImVec2(text_start_x, midpoint), bb.Max);
			const std::string& title = entry->GetTitle(s_prefer_english_titles);

			ImGui::PushFont(g_large_font.first, g_large_font.second);
			ImGui::RenderTextClipped(title_bb.Min, title_bb.Max, title.c_str(), title.c_str() + title.size(), nullptr,
				ImVec2(0.0f, 0.0f), &title_bb);
			ImGui::PopFont();

			if (!summary.empty())
			{
				ImGui::PushFont(g_medium_font.first, g_medium_font.second);
				ImGui::RenderTextClipped(
					summary_bb.Min, summary_bb.Max, summary.c_str(), nullptr, nullptr, ImVec2(0.0f, 0.0f), &summary_bb);
				ImGui::PopFont();
			}

			if (pressed)
				HandleGameListActivate(entry);

			if (hovered)
				selected_entry = entry;

			if (selected_entry &&
				(ImGui::IsItemClicked(ImGuiMouseButton_Right) || ImGui::Shortcut(ImGuiKey_NavGamepadMenu) ||
					ImGui::Shortcut(ImGuiKey_F3)))
			{
				HandleGameListOptions(selected_entry);
			}
		}

		EndMenuButtons();
	}
	EndFullscreenColumnWindow();

	if (BeginFullscreenColumnWindow(-530.0f, 0.0f, "game_list_info", UIPrimaryDarkColor))
	{
		const float img_padding_y = LayoutScale(20.0f);
		const float text_spacing_y = LayoutScale(8.0f);
		const float title_padding_below_y = LayoutScale(12.0f);

		const float title_detail_height =
			LayoutScale(LAYOUT_LARGE_FONT_SIZE) + text_spacing_y +
			LayoutScale(LAYOUT_MEDIUM_FONT_SIZE) + text_spacing_y +
			title_padding_below_y +
			7.0f * (LayoutScale(LAYOUT_MEDIUM_FONT_SIZE) + text_spacing_y) +
			LayoutScale(12.0f);

		const ImGuiWindow* window = ImGui::GetCurrentWindow();
		const float window_height = std::trunc(window->InnerRect.GetHeight() - 2.0f * std::max(window->WindowPadding.y, window->WindowBorderSize));

		const float free_height = window_height - title_detail_height;
		const float img_height = std::min(free_height - 2.0f * img_padding_y, LayoutScale(400.0f));

		const ImVec2 image_size = ImVec2(LayoutScale(275.0f), img_height);
		ImGui::SetCursorPos(ImVec2(LayoutScale(128.0f), img_padding_y));

		if (selected_entry)
			DrawGameCover(selected_entry, image_size);
		else
			DrawFallbackCover(image_size);

		const float work_width = window->WorkRect.GetWidth();
		const float start_x = LayoutScale(50.0f);
		const float text_y = img_height + 2.0f * img_padding_y;
		float text_width;

		PushPrimaryColor();
		ImGui::SetCursorPos(ImVec2(start_x, text_y));
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, text_spacing_y));
		ImGui::PushTextWrapPos(LayoutScale(490.0f));
		ImGui::BeginGroup();

		if (selected_entry)
		{
			ImGui::PushFont(g_large_font.first, g_large_font.second);
			const std::string_view full_title(selected_entry->GetTitle(s_prefer_english_titles));
			std::string_view title = TrimString(g_large_font, full_title, work_width);
			text_width = ImGui::CalcTextSize(title.data(), title.data() + title.length(), false, work_width).x;
			if (title.length() != full_title.length())
				text_width += ImGui::CalcTextSize(g_ellipsis).x;
			ImGui::SetCursorPosX((work_width - text_width) / 2.0f);
			ImGui::TextWrapped(
				"%.*s%s", static_cast<int>(title.size()), title.data(), (title.length() == full_title.length()) ? "" : g_ellipsis);
			ImGui::PopFont();

			ImGui::PushFont(g_medium_font.first, g_medium_font.second);

			text_width = ImGui::CalcTextSize(selected_entry->serial.c_str(), nullptr, false, work_width).x;
			ImGui::SetCursorPosX((work_width - text_width) / 2.0f);
			ImGui::TextWrapped("%s", selected_entry->serial.c_str());
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() + title_padding_below_y);

			ImGui::TextWrapped("%s", SmallString::from_format(FSUI_FSTR("File: {}"), Path::GetFileName(selected_entry->path)).c_str());

			ImGui::TextUnformatted(TinyString::from_format(FSUI_FSTR("CRC: {:08X}"), selected_entry->crc));

			{
				std::string flag_texture(fmt::format("icons/flags/{}.svg", GameList::RegionToFlagFilename(selected_entry->region)));
				ImGui::TextUnformatted(FSUI_CSTR("Region: "));
				ImGui::SameLine();
				DrawCachedSvgTextureAsync(flag_texture, LayoutScale(23.0f, 16.0f), SvgScaling::Fit);
				ImGui::SameLine();
				ImGui::Text(" (%s)", GameList::RegionToString(selected_entry->region, true));
			}

			ImGui::TextUnformatted(FSUI_CSTR("Compatibility: "));
			ImGui::SameLine();
			if (selected_entry->compatibility_rating != GameDatabaseSchema::Compatibility::Unknown)
			{
				DrawSvgTexture(s_game_compatibility_textures[static_cast<u32>(selected_entry->compatibility_rating) - 1].get(), LayoutScale(64.0f, 16.0f));
				ImGui::SameLine();
			}
			ImGui::Text(" (%s)", GameList::EntryCompatibilityRatingToString(selected_entry->compatibility_rating, true));

			ImGui::TextUnformatted(
				SmallString::from_format(FSUI_FSTR("Time Played: {}"), GameList::FormatTimespan(selected_entry->total_played_time)));
			ImGui::TextUnformatted(
				SmallString::from_format(FSUI_FSTR("Last Played: {}"), GameList::FormatTimestamp(selected_entry->last_played_time)));

			ImGui::TextUnformatted(
				SmallString::from_format(FSUI_FSTR("Size: {:.2f} MB"), static_cast<float>(selected_entry->total_size) / 1048576.0f));

			ImGui::PopFont();
		}
		else
		{
			const char* title = FSUI_CSTR("No Game Selected");
			ImGui::PushFont(g_large_font.first, g_large_font.second);
			text_width = ImGui::CalcTextSize(title, nullptr, false, work_width).x;
			ImGui::SetCursorPosX((work_width - text_width) / 2.0f);
			ImGui::TextWrapped("%s", title);
			ImGui::PopFont();
		}

		ImGui::EndGroup();
		ImGui::PopTextWrapPos();
		ImGui::PopStyleVar();
		PopPrimaryColor();
	}
	EndFullscreenColumnWindow();
	EndFullscreenColumns();

	ImGui::PopStyleColor();
}

void FullscreenUI::DrawGameGrid(const ImVec2& heading_size)
{
	ImGuiIO& io = ImGui::GetIO();
	if (!BeginFullscreenWindow(
			ImVec2(0.0f, heading_size.y),
			ImVec2(io.DisplaySize.x, io.DisplaySize.y - heading_size.y - LayoutScale(LAYOUT_FOOTER_HEIGHT)), "game_grid",
			UIBackgroundColor))
	{
		EndFullscreenWindow();
		return;
	}

	if (!AreAnyDialogsOpen() && WantsToCloseMenu())
		SwitchToLanding();

	ResetFocusHere();
	BeginMenuButtons();

	const ImGuiStyle& style = ImGui::GetStyle();

	const float title_spacing = LayoutScale(10.0f);
	const float item_spacing = LayoutScale(20.0f);
	const float item_width_with_spacing = std::floor(LayoutScale(LAYOUT_SCREEN_WIDTH / 5.0f));
	const float item_width = item_width_with_spacing - item_spacing;
	const float image_width = item_width - (style.FramePadding.x * 2.0f);
	const float image_height = image_width * 1.33f;
	const ImVec2 image_size(image_width, image_height);
	const float item_height = (style.FramePadding.y * 2.0f) + image_height + title_spacing + g_medium_font.second;
	const ImVec2 item_size(item_width, item_height);
	const u32 grid_count_x = std::floor(ImGui::GetWindowWidth() / item_width_with_spacing);
	const float start_x =
		(static_cast<float>(ImGui::GetWindowWidth()) - (item_width_with_spacing * static_cast<float>(grid_count_x))) * 0.5f;

	SmallString draw_title;

	u32 grid_x = 0;
	for (const GameList::Entry* entry : s_game_list_sorted_entries)
	{
		ImGuiWindow* window = ImGui::GetCurrentWindow();
		if (window->SkipItems)
			continue;

		if (grid_x == grid_count_x)
		{
			grid_x = 0;
			ImGui::SetCursorPosX(start_x);
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() + item_spacing);
		}
		else
		{
			ImGui::SameLine(start_x + static_cast<float>(grid_x) * (item_width + item_spacing));
		}

		const ImGuiID id = window->GetID(entry->path.c_str(), entry->path.c_str() + entry->path.length());
		const ImVec2 pos(window->DC.CursorPos);
		ImRect bb(pos, pos + item_size);
		ImGui::ItemSize(item_size);
		if (ImGui::ItemAdd(bb, id))
		{
			bool held;
			bool hovered;
			bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held, 0);
			if (hovered)
			{
				const ImU32 col = ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered, 0.7f);

				const float t = std::min<float>(std::abs(std::sin(ImGui::GetTime() * 0.75) * 1.1), 1.0f);
				ImGui::PushStyleColor(ImGuiCol_Border, ImGui::GetColorU32(ImGuiCol_Border, t));

				ImGuiFullscreen::DrawMenuButtonFrame(bb.Min, bb.Max, col, true, LayoutScale(ImGuiFullscreen::LAYOUT_FRAME_ROUNDING));

				ImGui::PopStyleColor();
			}

			bb.Min += style.FramePadding;
			bb.Max -= style.FramePadding;

			DrawGameCover(entry, ImGui::GetWindowDrawList(), bb.Min, bb.Min + image_size);

			const bool show_titles = Host::GetBaseBoolSettingValue("UI", "FullscreenUIShowGameGridTitles", true);

			if (show_titles)
			{
				const ImRect title_bb(ImVec2(bb.Min.x, bb.Min.y + image_height + title_spacing), bb.Max);
				const std::string_view full_title(entry->GetTitle(s_prefer_english_titles));
				const std::string_view title = TrimString(g_medium_font, full_title, title_bb.GetWidth());
				draw_title.clear();
				fmt::format_to(std::back_inserter(draw_title), "{}{}", title, (title.length() == full_title.length()) ? "" : g_ellipsis);
				ImGui::PushFont(g_medium_font.first, g_medium_font.second);
				ImGuiFullscreen::RenderTextClippedWithShadow(
					title_bb.Min, title_bb.Max, draw_title.c_str(), draw_title.c_str() + draw_title.length(), nullptr, ImVec2(0.5f, 0.0f), &title_bb);
				ImGui::PopFont();
			}

			if (pressed)
			{
				HandleGameListActivate(entry);
			}
			else if (hovered && (ImGui::IsItemClicked(ImGuiMouseButton_Right) || ImGui::Shortcut(ImGuiKey_NavGamepadMenu) ||
									ImGui::Shortcut(ImGuiKey_F3)))
			{
				HandleGameListOptions(entry);
			}
		}

		grid_x++;
	}

	EndMenuButtons();
	EndFullscreenWindow();
}

void FullscreenUI::HandleGameListActivate(const GameList::Entry* entry)
{
	if (!OpenLoadStateSelectorForGameResume(entry))
		DoStartPath(entry->path);
}

void FullscreenUI::HandleGameListOptions(const GameList::Entry* entry)
{
	ImGuiFullscreen::ChoiceDialogOptions options = {
		{FSUI_ICONSTR(ICON_FA_WRENCH, "Game Properties"), false},
		{FSUI_ICONSTR(ICON_FA_PLAY, "Resume Game"), false},
		{FSUI_ICONSTR(ICON_FA_ARROW_ROTATE_LEFT, "Load State"), false},
		{FSUI_ICONSTR(ICON_PF_STAR, "Default Boot"), false},
		{FSUI_ICONSTR(ICON_FA_FORWARD_FAST, "Fast Boot"), false},
		{FSUI_ICONSTR(ICON_FA_COMPACT_DISC, "Full Boot"), false},
	};

	const time_t entry_played_time = GameList::GetCachedPlayedTimeForSerial(entry->serial);
	if (entry_played_time)
		options.emplace_back(FSUI_ICONSTR(ICON_FA_STOPWATCH, "Reset Play Time"), false);
	options.emplace_back(FSUI_ICONSTR(ICON_FA_SQUARE_XMARK, "Close Menu"), false);

	const bool has_resume_state = VMManager::HasSaveStateInSlot(entry->serial.c_str(), entry->crc, -1);
	OpenChoiceDialog(entry->GetTitle(s_prefer_english_titles).c_str(), false, std::move(options),
		[has_resume_state, entry_path = entry->path, entry_serial = entry->serial, entry_title = entry->title, entry_played_time]
		(s32 index, const std::string& title, bool checked) {
			switch (index)
			{
				case 0:
					SwitchToGameSettings(entry_path);
					break;
				case 1:
					DoStartPath(entry_path, has_resume_state ? std::optional<s32>(-1) : std::optional<s32>());
					break;
				case 2:
					OpenLoadStateSelectorForGame(entry_path);
					break;
				case 3:
					DoStartPath(entry_path);
					break;
				case 4:
					DoStartPath(entry_path, std::nullopt, true);
					break;
				case 5:
					DoStartPath(entry_path, std::nullopt, false);
					break;
				case 6:
					{
						if (!entry_played_time)
							break;

						OpenConfirmMessageDialog(FSUI_ICONSTR(ICON_FA_STOPWATCH, "Confirm Reset"),
							fmt::format(FSUI_FSTR("Are you sure you want to reset the play time for '{}' ({})?\n\n"
												  "Your current play time is {}.\n\nThis action cannot be undone."),
											entry_title.empty() ? FSUI_STR("empty title") : entry_title,
											entry_serial.empty() ? FSUI_STR("no serial") : entry_serial,
											GameList::FormatTimespan(entry_played_time, true)),
							[entry_serial](bool result) {
								if (result)
									GameList::ClearPlayedTimeForSerial(entry_serial);
							}, false);
					}
					break;
				default:
					break;
			}

			CloseChoiceDialog();
		});
}

void FullscreenUI::DrawGameListSettingsWindow()
{
	ImGuiIO& io = ImGui::GetIO();
	const ImVec2 heading_size =
		ImVec2(io.DisplaySize.x, LayoutScale(LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY) +
									 (LayoutScale(LAYOUT_MENU_BUTTON_Y_PADDING) * 2.0f) + LayoutScale(2.0f));

	const float bg_alpha = VMManager::HasValidVM() ? 0.90f : 1.0f;

	if (BeginFullscreenWindow(ImVec2(0.0f, 0.0f), heading_size, "gamelist_view", MulAlpha(UIPrimaryColor, bg_alpha)))
	{
		BeginNavBar();

		if (NavButton(ICON_PF_BACKWARD, true, true))
		{
			s_current_main_window = MainWindowType::GameList;
			QueueResetFocus(FocusResetType::WindowChanged);
		}

		NavTitle(FSUI_CSTR("Game List Settings"));
		EndNavBar();
	}

	EndFullscreenWindow();

	if (!BeginFullscreenWindow(
			ImVec2(0.0f, heading_size.y),
			ImVec2(io.DisplaySize.x, io.DisplaySize.y - heading_size.y - LayoutScale(LAYOUT_FOOTER_HEIGHT)),
			"settings_parent", UIBackgroundColor, 0.0f, ImVec2(ImGuiFullscreen::LAYOUT_MENU_WINDOW_X_PADDING, 0.0f)))
	{
		EndFullscreenWindow();
		return;
	}

	if (ImGui::IsWindowFocused() && WantsToCloseMenu())
	{
		s_current_main_window = MainWindowType::GameList;
		QueueResetFocus(FocusResetType::WindowChanged);
	}

	auto lock = Host::GetSettingsLock();
	SettingsInterface* bsi = GetEditingSettingsInterface(false);

	BeginMenuButtons();

	MenuHeading(FSUI_CSTR("Search Directories"));
	if (MenuButton(FSUI_ICONSTR(ICON_FA_FOLDER_PLUS, "Add Search Directory"), FSUI_CSTR("Adds a new directory to the game search list.")))
	{
		OpenFileSelector(FSUI_ICONSTR(ICON_FA_FOLDER_PLUS, "Add Search Directory"), true, [](const std::string& dir) {
			if (!dir.empty())
			{
				auto lock = Host::GetSettingsLock();
				SettingsInterface* bsi = Host::Internal::GetBaseSettingsLayer();

				bsi->AddToStringList("GameList", "RecursivePaths", dir.c_str());
				bsi->RemoveFromStringList("GameList", "Paths", dir.c_str());
				SetSettingsChanged(bsi);
				PopulateGameListDirectoryCache(bsi);
				Host::RefreshGameListAsync(false);
			}

			CloseFileSelector();
		});
	}

	for (const auto& it : s_game_list_directories_cache)
	{
		if (MenuButton(it.first.c_str(), it.second ? FSUI_CSTR("Scanning Subdirectories") : FSUI_CSTR("Not Scanning Subdirectories")))
		{
			ImGuiFullscreen::ChoiceDialogOptions options = {
				{FSUI_ICONSTR(ICON_FA_FOLDER_OPEN, "Open in File Browser"), false},
				{it.second ? (FSUI_ICONSTR(ICON_FA_FOLDER_MINUS, "Disable Subdirectory Scanning")) :
							 (FSUI_ICONSTR(ICON_FA_FOLDER_PLUS, "Enable Subdirectory Scanning")),
					false},
				{FSUI_ICONSTR(ICON_FA_TRASH, "Remove From List"), false},
				{FSUI_ICONSTR(ICON_FA_SQUARE_XMARK, "Close Menu"), false},
			};

			OpenChoiceDialog(SmallString::from_format(ICON_FA_FOLDER " {}", it.first).c_str(), false, std::move(options),
				[dir = it.first, recursive = it.second](s32 index, const std::string& title, bool checked) {
					if (index < 0)
						return;

					if (index == 0)
					{
						ExitFullscreenAndOpenURL(Path::CreateFileURL(dir));
					}
					else if (index == 1)
					{
						{
							auto lock = Host::GetSettingsLock();
							SettingsInterface* bsi = Host::Internal::GetBaseSettingsLayer();
							if (!recursive)
							{
								bsi->RemoveFromStringList("GameList", "Paths", dir.c_str());
								bsi->AddToStringList("GameList", "RecursivePaths", dir.c_str());
							}
							else
							{
								bsi->RemoveFromStringList("GameList", "RecursivePaths", dir.c_str());
								bsi->AddToStringList("GameList", "Paths", dir.c_str());
							}

							SetSettingsChanged(bsi);
							PopulateGameListDirectoryCache(bsi);
						}

						Host::RefreshGameListAsync(false);
					}
					else if (index == 2)
					{
						auto lock = Host::GetSettingsLock();
						SettingsInterface* bsi = Host::Internal::GetBaseSettingsLayer();
						bsi->RemoveFromStringList("GameList", "Paths", dir.c_str());
						bsi->RemoveFromStringList("GameList", "RecursivePaths", dir.c_str());
						SetSettingsChanged(bsi);
						PopulateGameListDirectoryCache(bsi);
						Host::RefreshGameListAsync(false);
					}

					CloseChoiceDialog();
				});
		}
	}

	static constexpr const char* view_types[] = {
		FSUI_NSTR("Game Grid"),
		FSUI_NSTR("Game List"),
	};
	static constexpr const char* sort_types[] = {
		FSUI_NSTR("Type"),
		FSUI_NSTR("Serial"),
		FSUI_NSTR("Title"),
		FSUI_NSTR("File Title"),
		FSUI_NSTR("CRC"),
		FSUI_NSTR("Time Played"),
		FSUI_NSTR("Last Played"),
		FSUI_NSTR("Size"),
	};

	MenuHeading(FSUI_CSTR("List Settings"));
	{
		DrawIntListSetting(bsi, FSUI_ICONSTR(ICON_FA_BORDER_ALL, "Default View"), FSUI_CSTR("Sets which view the game list will open to."),
			"UI", "DefaultFullscreenUIGameView", 0, view_types, std::size(view_types), true);
		DrawIntListSetting(bsi, FSUI_ICONSTR(ICON_FA_SORT, "Sort By"), FSUI_CSTR("Determines which field the game list will be sorted by."),
			"UI", "FullscreenUIGameSort", 0, sort_types, std::size(sort_types), true);
		DrawToggleSetting(bsi, FSUI_ICONSTR(ICON_FA_ARROW_DOWN_A_Z, "Sort Reversed"),
			FSUI_CSTR("Reverses the game list sort order from the default (usually ascending to descending)."), "UI",
			"FullscreenUIGameSortReverse", false);
		DrawToggleSetting(bsi, FSUI_ICONSTR(ICON_FA_TAG, "Show Titles"),
			FSUI_CSTR("Shows Titles for Games when in Game Grid View Mode"), "UI",
			"FullscreenUIShowGameGridTitles", true);
	}

	MenuHeading(FSUI_CSTR("Operations"));
	{
		if (MenuButton(
				FSUI_ICONSTR(ICON_FA_MAGNIFYING_GLASS, "Scan For New Games"), FSUI_CSTR("Identifies any new files added to the game directories.")))
		{
			Host::RefreshGameListAsync(false);
		}
		if (MenuButton(FSUI_ICONSTR(ICON_FA_ARROW_ROTATE_RIGHT, "Rescan All Games"),
				FSUI_CSTR("Forces a full rescan of all games previously identified.")))
		{
			Host::RefreshGameListAsync(true);
		}
	}

	EndMenuButtons();

	EndFullscreenWindow();

	SetStandardSelectionFooterText(true);
}

void FullscreenUI::SwitchToGameList()
{
	s_current_main_window = MainWindowType::GameList;
	s_game_list_view = static_cast<GameListView>(Host::GetBaseIntSettingValue("UI", "DefaultFullscreenUIGameView", 0));
	{
		auto lock = Host::GetSettingsLock();
		PopulateGameListDirectoryCache(Host::Internal::GetBaseSettingsLayer());
	}
	QueueResetFocus(FocusResetType::WindowChanged);
}

GSTexture* FullscreenUI::GetGameListCover(const GameList::Entry* entry)
{
	auto cover_it = s_cover_image_map.find(entry->path);
	if (cover_it == s_cover_image_map.end())
	{
		std::string cover_path(GameList::GetCoverImagePathForEntry(entry));
		cover_it = s_cover_image_map.emplace(entry->path, std::move(cover_path)).first;
	}

	return (!cover_it->second.empty()) ? GetCachedTextureAsync(cover_it->second.c_str()) : nullptr;
}

GSTexture* FullscreenUI::GetTextureForGameListEntryType(GameList::EntryType type, const ImVec2& size, SvgScaling mode)
{
	switch (type)
	{
		case GameList::EntryType::ELF:
			return GetCachedSvgTexture("fullscreenui/applications-system.svg", size, mode);

		case GameList::EntryType::PS1Disc:
		case GameList::EntryType::PS2Disc:
		default:
			return GetCachedSvgTexture("fullscreenui/media-cdrom.svg", size, mode);
	}
}

void FullscreenUI::DrawGameCover(const GameList::Entry* entry, const ImVec2& size)
{
	const GSTexture* cover_texture = GetGameListCover(entry);

	pxAssert(ImGui::GetCurrentContext()->Style.ImageBorderSize == 0);
	const ImVec2 origin = ImGui::GetCursorPos();

	if (cover_texture)
	{
		const ImRect image_rect(CenterImage(size,
			ImVec2(static_cast<float>(cover_texture->GetWidth()), static_cast<float>(cover_texture->GetHeight()))));

		ImGui::SetCursorPos(origin + image_rect.Min);
		ImGui::Image(reinterpret_cast<ImTextureID>(cover_texture->GetNativeHandle()), image_rect.GetSize());
	}
	else
	{
		const float min_size = std::min(size.x, size.y);
		const ImVec2 image_square(min_size, min_size);
		GSTexture* const icon_texture = GetTextureForGameListEntryType(entry->type, image_square);

		const ImRect image_rect(CenterImage(size, image_square));

		ImGui::SetCursorPos(origin + image_rect.Min);
		DrawSvgTexture(icon_texture, image_square);
	}
	ImGui::SetCursorPos(origin);
	ImGui::Dummy(size);
}

void FullscreenUI::DrawGameCover(const GameList::Entry* entry, ImDrawList* draw_list, const ImVec2& min, const ImVec2& max)
{
	const GSTexture* cover_texture = GetGameListCover(entry);

	if (cover_texture)
	{
		const ImRect image_rect(CenterImage(ImRect(min, max),
			ImVec2(static_cast<float>(cover_texture->GetWidth()), static_cast<float>(cover_texture->GetHeight()))));

		draw_list->AddImage(reinterpret_cast<ImTextureID>(cover_texture->GetNativeHandle()),
			image_rect.Min, image_rect.Max);
	}
	else
	{
		const float min_size = std::min(max.x - min.x, max.y - min.y);
		const ImVec2 image_square(min_size, min_size);

		const ImRect image_rect(CenterImage(ImRect(min, max), image_square));

		DrawListSvgTexture(draw_list, GetTextureForGameListEntryType(entry->type, image_square, SvgScaling::Fit),
			image_rect.Min, image_rect.Max);
	}
}

void FullscreenUI::DrawFallbackCover(const ImVec2& size)
{
	pxAssert(ImGui::GetCurrentContext()->Style.ImageBorderSize == 0);
	const ImVec2 origin = ImGui::GetCursorPos();

	const float min_size = std::min(size.x, size.y);
	const ImVec2 image_square(min_size, min_size);
	GSTexture* const icon_texture = GetTextureForGameListEntryType(GameList::EntryType::PS2Disc, image_square);

	const ImRect image_rect(CenterImage(size, image_square));

	ImGui::SetCursorPos(origin + image_rect.Min);
	DrawSvgTexture(icon_texture, image_square);

	ImGui::SetCursorPos(origin);
	ImGui::Dummy(size);
}

void FullscreenUI::DrawFallbackCover(ImDrawList* draw_list, const ImVec2& min, const ImVec2& max)
{
	const float min_size = std::min(max.x - min.x, max.y - min.y);
	const ImVec2 image_square(min_size, min_size);

	const ImRect image_rect(CenterImage(ImRect(min, max), image_square));

	DrawListSvgTexture(draw_list, GetTextureForGameListEntryType(GameList::EntryType::PS2Disc, image_square, SvgScaling::Fit),
		image_rect.Min, image_rect.Max);
}

void FullscreenUI::ExitFullscreenAndOpenURL(const std::string_view url)
{
	Host::RunOnCPUThread([url = std::string(url)]() {
		if (Host::IsFullscreen())
			Host::SetFullscreen(false);

		Host::OpenURL(url);
	});
}

void FullscreenUI::CopyTextToClipboard(std::string title, const std::string_view text)
{
	if (Host::CopyTextToClipboard(text))
		ShowToast(std::string(), std::move(title));
	else
		ShowToast(std::string(), FSUI_STR("Failed to copy text to clipboard."));
}

void FullscreenUI::OpenAboutWindow()
{
	s_about_window_open = true;
}

void FullscreenUI::DrawAboutWindow()
{
	ImGui::SetNextWindowSize(LayoutScale(1000.0f, 600.0f));
	ImGui::SetNextWindowPos(ImGui::GetIO().DisplaySize * 0.5f, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::OpenPopup(FSUI_CSTR("About PenguinScreen2"));

	ImGui::PushFont(g_large_font.first, g_large_font.second);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, LayoutScale(ImGuiFullscreen::LAYOUT_WINDOW_ROUNDING));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, LayoutScale(30.0f, 30.0f));

	if (ImGui::BeginPopupModal(FSUI_CSTR("About PenguinScreen2"), &s_about_window_open, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize))
	{
		const ImVec2 image_size = LayoutScale(500.0f, 76.0f);
		const ImRect image_bb(ImGui::GetCursorScreenPos(), ImGui::GetCursorScreenPos() + ImVec2(ImGui::GetCurrentWindow()->WorkRect.GetWidth(), image_size.y));
		const ImRect image_rect(CenterImage(image_bb, image_size));
		const float start_y = ImGui::GetCursorPosY();

		DrawListSvgTexture(ImGui::GetWindowDrawList(), s_banner_texture.get(), image_rect.Min, image_rect.Max);

		ImGui::SetCursorPosY(start_y + image_size.y + LayoutScale(2.0f));
		static const std::string version_text = fmt::format(FSUI_FSTR("Version: {}"), BuildVersion::GitRev);
		const float version_center_x =
			ImGui::GetCursorPosX() + ((ImGui::GetCurrentWindow()->WorkRect.GetWidth() - ImGui::CalcTextSize(version_text.c_str()).x) * 0.5f);
		ImGui::SetCursorPosX(version_center_x);
		ImGui::TextUnformatted(version_text.c_str());

		const float indent = LayoutScale(12.0f);
		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + indent);
		ImGui::TextWrapped("%s", FSUI_CSTR(
									 "PenguinScreen2 plays PlayStation 2 games in VR, built on PCSX2 — a free and open-source PlayStation 2 (PS2) emulator. Its purpose is to emulate the PS2's hardware, using a "
									 "combination of MIPS CPU Interpreters, Recompilers and a Virtual Machine which manages hardware states and PS2 system memory. "
									 "This allows you to play PS2 games on your PC, with many additional features and benefits."));
		ImGui::NewLine();

		ImGui::TextWrapped("%s",
			FSUI_CSTR("PlayStation 2 and PS2 are registered trademarks of Sony Interactive Entertainment. This application is not "
					  "affiliated in any way with Sony Interactive Entertainment."));

		BeginMenuButtons();

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_GLOBE, "Website"), false))
			ExitFullscreenAndOpenURL(PCSX2_WEBSITE_URL);

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_PERSON_BOOTH, "Support Forums"), false))
			ExitFullscreenAndOpenURL(PCSX2_FORUMS_URL);

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_BUG, "GitHub Repository"), false))
			ExitFullscreenAndOpenURL(PCSX2_GITHUB_URL);

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_NEWSPAPER, "License"), false))
			ExitFullscreenAndOpenURL(PCSX2_LICENSE_URL);

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_SQUARE_XMARK, "Close"), false) || WantsToCloseMenu())
		{
			ImGui::CloseCurrentPopup();
			s_about_window_open = false;
		}
		else
		{
			SetStandardSelectionFooterText(true);
		}

		EndMenuButtons();

		ImGui::EndPopup();
	}

	ImGui::PopStyleVar(2);
	ImGui::PopFont();
}

void FullscreenUI::OpenCoverDownloaderWindow()
{
	s_cover_downloader_open = true;
	s_cover_downloader_urls_buffer.fill('\0');
	{
		std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
		s_cover_downloader_use_title_filenames = false;
		s_cover_downloader_downloading = false;
		s_cover_downloader_has_error = false;
	}
	QueueResetFocus(FocusResetType::PopupOpened);
}

void FullscreenUI::CloseCoverDownloaderWindow()
{
	if (s_cover_downloader_thread)
	{
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			s_cover_downloader_downloading = false;
		}
		if (s_cover_downloader_thread->joinable())
		{
			s_cover_downloader_thread->join();
		}
		s_cover_downloader_thread.reset();
	}

	s_cover_downloader_open = false;
	s_cover_downloader_urls_buffer.fill('\0');
	{
		std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
		s_cover_downloader_use_title_filenames = false;
		s_cover_downloader_has_error = false;
	}
}

void FullscreenUI::CoverDownloaderThreadFunc(const std::vector<std::string>& urls)
{
	class CoverDownloaderProgressCallback : public ProgressCallback
	{
	public:
		CoverDownloaderProgressCallback() = default;
		~CoverDownloaderProgressCallback() = default;

		void PushState() override {}
		void PopState() override {}

		bool IsCancelled() const override
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			return !s_cover_downloader_downloading;
		}

		bool IsCancellable() const override
		{
			return true;
		}

		void SetCancellable(bool cancellable) override
		{
		}

		void SetTitle(const char* title) override
		{
		}

		void SetStatusText(const char* text) override
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			s_cover_downloader_status = text;
		}

		void SetProgressRange(u32 range) override
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			s_cover_downloader_progress_max = range;
			s_cover_downloader_progress_value = 0;
		}

		void SetProgressValue(u32 value) override
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			s_cover_downloader_progress_value = value;
		}

		void IncrementProgressValue() override
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			s_cover_downloader_progress_value++;
		}

		void SetProgressState(ProgressState state) override
		{
		}

		void DisplayError(const char* message) override
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			s_cover_downloader_status = fmt::format(FSUI_FSTR("Error: {}"), message);
			s_cover_downloader_has_error = true;
		}

		void DisplayWarning(const char* message) override
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			s_cover_downloader_status = fmt::format(FSUI_FSTR("Warning: {}"), message);
			s_cover_downloader_has_error = false;
		}

		void DisplayInformation(const char* message) override
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			s_cover_downloader_status = message;
			s_cover_downloader_has_error = false;
		}

		void DisplayDebugMessage(const char* message) override
		{
		}

		void ModalError(const char* message) override
		{
			DisplayError(message);
		}

		bool ModalConfirmation(const char* message) override
		{
			return false;
		}

		void ModalInformation(const char* message) override
		{
			DisplayInformation(message);
		}
	};

	CoverDownloaderProgressCallback callback;
	bool use_title_filenames;
	{
		std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
		use_title_filenames = s_cover_downloader_use_title_filenames;
	}
	GameList::DownloadCovers(urls, !use_title_filenames, &callback);

	{
		std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
		if (s_cover_downloader_has_error && !s_cover_downloader_status.empty())
		{
			std::string error_message = s_cover_downloader_status;
			MTGS::RunOnGSThread([error_message]() {
				ShowToast(FSUI_STR("Download Failed"), error_message, 5.0f);
			});
		}
		MTGS::RunOnGSThread([]() {
			s_cover_image_map.clear();
		});
		s_cover_downloader_downloading = false;
	}
}

void FullscreenUI::DrawCoverDownloaderWindow()
{
	if (!s_cover_downloader_open)
		return;

	ImGui::SetNextWindowSize(LayoutScale(700.0f, 0.0f));
	ImGui::SetNextWindowPos(
		(ImGui::GetIO().DisplaySize - LayoutScale(0.0f, ImGuiFullscreen::LAYOUT_FOOTER_HEIGHT)) * 0.5f,
		ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::OpenPopup(FSUI_ICONSTR(ICON_FA_DOWNLOAD, "Cover Downloader"));

	ImGui::PushFont(g_large_font.first, g_large_font.second);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, LayoutScale(20.0f, 20.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, LayoutScale(10.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
		LayoutScale(ImGuiFullscreen::LAYOUT_MENU_BUTTON_X_PADDING, ImGuiFullscreen::LAYOUT_MENU_BUTTON_Y_PADDING));
	ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
	ImGui::PushStyleColor(ImGuiCol_Text, UIPrimaryTextColor);
	ImGui::PushStyleColor(ImGuiCol_TitleBg, UIPrimaryDarkColor);
	ImGui::PushStyleColor(ImGuiCol_TitleBgActive, UIPrimaryColor);
	ImGui::PushStyleColor(ImGuiCol_PopupBg, UIPopupBackgroundColor);

	bool is_open = !WantsToCloseMenu();
	const u32 flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar;

	if (ImGui::BeginPopupModal(FSUI_ICONSTR(ICON_FA_DOWNLOAD, "Cover Downloader"), &is_open, flags))
	{
		ImGui::PushStyleColor(ImGuiCol_Text, UIBackgroundTextColor);
		BeginMenuButtons();
		ResetFocusHere();

		ImGui::TextWrapped("%s", FSUI_CSTR("PenguinScreen2 can automatically download covers for games which do not currently have a cover set. We do not host any cover images, the user must provide their own source for images."));
		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + LayoutScale(8.0f));
		ImGui::TextWrapped("%s", FSUI_CSTR("Enter one or more cover image URL templates below. Variables such as ${serial} and ${title} are supported. See the Qt Cover Downloader for more information."));

		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + LayoutScale(10.0f));


		bool is_downloading;
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			is_downloading = s_cover_downloader_downloading;
		}

		{
			ImGui::TextUnformatted(FSUI_CSTR("URLs:"));
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() + LayoutScale(4.0f));

			const float text_box_height = LayoutScale(55.0f);
			ImGui::SetNextItemWidth(-1.0f);

			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, LayoutScale(8.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, LayoutScale(12.0f, 10.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, LayoutScale(1.0f));
			ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.2f, 0.2f, 0.2f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.25f, 0.25f, 0.25f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.3f, 0.3f, 0.3f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.4f, 0.4f, 0.4f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));

			if (is_downloading)
				ImGui::BeginDisabled();
			ImGui::InputTextMultiline("##urls", s_cover_downloader_urls_buffer.data(), s_cover_downloader_urls_buffer.size(),
				ImVec2(-1.0f, text_box_height), ImGuiInputTextFlags_AllowTabInput);
			if (is_downloading)
				ImGui::EndDisabled();

			ImGui::PopStyleColor(5);
			ImGui::PopStyleVar(3);
		}

		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + LayoutScale(10.0f));

		{
			bool use_title;
			{
				std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
				use_title = s_cover_downloader_use_title_filenames;
			}

			if (ToggleButton(FSUI_ICONSTR(ICON_FA_FILE_SIGNATURE, "Use Title File Names"),
					FSUI_CSTR("Saves covers using the game's title instead of serial number."),
					&use_title, !is_downloading))
			{
				std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
				s_cover_downloader_use_title_filenames = use_title;
			}
		}

		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);

			if (s_cover_downloader_downloading)
			{
				ImGui::SetCursorPosY(ImGui::GetCursorPosY() + LayoutScale(10.0f));

				if (!s_cover_downloader_status.empty())
					ImGui::TextUnformatted(s_cover_downloader_status.c_str());
				else
					ImGui::TextUnformatted(FSUI_CSTR("Downloading covers..."));

				if (s_cover_downloader_progress_max > 0)
				{
					const float progress = static_cast<float>(s_cover_downloader_progress_value) /
					                       static_cast<float>(s_cover_downloader_progress_max);
					const int percent = static_cast<int>(std::round(progress * 100.0f));
					ImGui::ProgressBar(progress, ImVec2(-1.0f, LayoutScale(30.0f)), fmt::format("{}%", percent).c_str());
				}
				else
				{
					const float fraction = std::fmod(ImGui::GetTime(), 2.0f) * 0.5f;
					ImGui::ProgressBar(fraction, ImVec2(-1.0f, LayoutScale(30.0f)));
				}
			}
		}

		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + LayoutScale(20.0f));

		const bool has_urls = (s_cover_downloader_urls_buffer[0] != '\0');
		bool start_enabled;
		{
			std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
			start_enabled = !s_cover_downloader_downloading && has_urls;
		}

		if (is_downloading)
		{
			if (ActiveButton(FSUI_ICONSTR(ICON_FA_STOP, "Stop"), false))
			{
				{
					std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
					s_cover_downloader_downloading = false;
				}
				if (s_cover_downloader_thread && s_cover_downloader_thread->joinable())
					s_cover_downloader_thread->join();
				s_cover_downloader_thread.reset();
			}
		}
		else
		{
			if (ActiveButton(FSUI_ICONSTR(ICON_FA_PLAY, "Start"), false, start_enabled))
			{
				std::vector<std::string> urls;
				std::string urls_text(s_cover_downloader_urls_buffer.data());
				for (const auto& line : StringUtil::SplitString(urls_text, '\n', true))
				{
					if (!line.empty())
						urls.push_back(std::string(line));
				}

				if (s_cover_downloader_thread && s_cover_downloader_thread->joinable())
				{
					s_cover_downloader_thread->join();
					s_cover_downloader_thread.reset();
				}

				bool should_start_download = false;
				{
					std::lock_guard<std::mutex> lock(s_cover_downloader_mutex);
					if (!s_cover_downloader_downloading)
					{
						s_cover_downloader_progress_max = 0;
						s_cover_downloader_progress_value = 0;
						s_cover_downloader_status.clear();
						s_cover_downloader_has_error = false;
						s_cover_downloader_downloading = true;
						should_start_download = true;
					}
				}

				if (should_start_download)
					s_cover_downloader_thread = std::make_unique<std::thread>(CoverDownloaderThreadFunc, urls);
			}
		}

		if (ActiveButton(FSUI_ICONSTR(ICON_FA_XMARK, "Close"), false))
		{
			is_open = false;
		}

		EndMenuButtons();
		ImGui::PopStyleColor(1);

		ImGui::EndPopup();
	}
	else
	{
		is_open = false;
	}

	ImGui::PopStyleColor(4);
	ImGui::PopStyleVar(4);
	ImGui::PopFont();

	if (!is_open)
	{
		ImGui::CloseCurrentPopup();
		s_cover_downloader_open = false;
		CloseCoverDownloaderWindow();
	}
}

bool FullscreenUI::OpenAchievementsWindow()
{
	if (!VMManager::HasValidVM() || !Achievements::IsActive())
		return false;

	MTGS::RunOnGSThread([]() {
		if (!ImGuiManager::InitializeFullscreenUI())
			return;

		SwitchToAchievementsWindow();
	});

	return true;
}

bool FullscreenUI::IsAchievementsWindowOpen()
{
	return (s_current_main_window == MainWindowType::Achievements);
}

void FullscreenUI::SwitchToAchievementsWindow()
{
	if (VRQuickMenuBlocksLeave())
		return;
	if (!VMManager::HasValidVM())
		return;

	if (!Achievements::HasAchievements())
	{
		ShowToast(std::string(), FSUI_STR("This game has no achievements."));
		return;
	}

	if (!Achievements::PrepareAchievementsWindow())
		return;

	if (s_current_main_window != MainWindowType::PauseMenu)
	{
		PauseForMenuOpen(false);
		ForceKeyNavEnabled();
	}

	s_current_main_window = MainWindowType::Achievements;
	QueueResetFocus(FocusResetType::WindowChanged);
}

bool FullscreenUI::OpenLeaderboardsWindow()
{
	if (!VMManager::HasValidVM() || !Achievements::IsActive())
		return false;

	MTGS::RunOnGSThread([]() {
		if (!ImGuiManager::InitializeFullscreenUI())
			return;

		SwitchToLeaderboardsWindow();
	});

	return true;
}

bool FullscreenUI::IsLeaderboardsWindowOpen()
{
	return (s_current_main_window == MainWindowType::Leaderboards);
}

void FullscreenUI::SwitchToLeaderboardsWindow()
{
	if (VRQuickMenuBlocksLeave())
		return;
	if (!VMManager::HasValidVM())
		return;

	if (!Achievements::HasLeaderboards())
	{
		ShowToast(std::string(), FSUI_STR("This game has no leaderboards."));
		return;
	}

	if (!Achievements::PrepareLeaderboardsWindow())
		return;

	if (s_current_main_window != MainWindowType::PauseMenu)
	{
		PauseForMenuOpen(false);
		ForceKeyNavEnabled();
	}

	s_current_main_window = MainWindowType::Leaderboards;
	QueueResetFocus(FocusResetType::WindowChanged);
}

void FullscreenUI::ReportStateLoadError(const std::string& message, std::optional<s32> slot, bool backup)
{
	MTGS::RunOnGSThread([message, slot, backup]() {
		const bool prompt_on_error = Host::GetBaseBoolSettingValue("UI", "PromptOnStateLoadSaveFailure", true);
		if (!prompt_on_error || !ImGuiManager::InitializeFullscreenUI())
		{
			SaveState_ReportLoadErrorOSD(message, slot, backup);
			return;
		}

		std::string title;
		if (slot.has_value())
		{
			if (backup)
				title = fmt::format(FSUI_FSTR("Failed to Load State From Backup Slot {}"), *slot);
			else
				title = fmt::format(FSUI_FSTR("Failed to Load State From Slot {}"), *slot);
		}
		else
		{
			title = FSUI_STR("Failed to Load State");
		}

		ImGuiFullscreen::InfoMessageDialogCallback callback;
		if (VMManager::GetState() == VMState::Running)
		{
			Host::RunOnCPUThread([]() { VMManager::SetPaused(true); });
			callback = []() {
				Host::RunOnCPUThread([]() { VMManager::SetPaused(false); });
			};
		}

		ImGuiFullscreen::OpenInfoMessageDialog(
			fmt::format("{} {}", ICON_FA_TRIANGLE_EXCLAMATION, title),
			std::move(message), std::move(callback));
	});
}

void FullscreenUI::ReportStateSaveError(const std::string& message, std::optional<s32> slot)
{
	MTGS::RunOnGSThread([message, slot]() {
		const bool prompt_on_error = Host::GetBaseBoolSettingValue("UI", "PromptOnStateLoadSaveFailure", true);
		if (!prompt_on_error || !ImGuiManager::InitializeFullscreenUI())
		{
			SaveState_ReportSaveErrorOSD(message, slot);
			return;
		}

		std::string title;
		if (slot.has_value())
			title = fmt::format(FSUI_FSTR("Failed to Save State To Slot {}"), *slot);
		else
			title = FSUI_STR("Failed to Save State");

		ImGuiFullscreen::InfoMessageDialogCallback callback;
		if (VMManager::GetState() == VMState::Running)
		{
			Host::RunOnCPUThread([]() { VMManager::SetPaused(true); });
			callback = []() {
				Host::RunOnCPUThread([]() { VMManager::SetPaused(false); });
			};
		}

		ImGuiFullscreen::OpenInfoMessageDialog(
			fmt::format("{} {}", ICON_FA_TRIANGLE_EXCLAMATION, title),
			std::move(message), std::move(callback));
	});
}

#if 0
TRANSLATE_NOOP("FullscreenUI", "Error");
TRANSLATE_NOOP("FullscreenUI", "Could not find any CD/DVD-ROM devices. Please ensure you have a drive connected and sufficient permissions to access it.");
TRANSLATE_NOOP("FullscreenUI", "Your memory card is still saving data.\n\nWARNING: Shutting down now can IRREVERSIBLY CORRUPT YOUR MEMORY CARD.\n\nYou are strongly advised to select 'No' and let the save finish.\n\nDo you want to shutdown anyway and IRREVERSIBLY CORRUPT YOUR MEMORY CARD?");
TRANSLATE_NOOP("FullscreenUI", "No save present in this slot.");
TRANSLATE_NOOP("FullscreenUI", "No save states found.");
TRANSLATE_NOOP("FullscreenUI", "Failed to delete save state.");
TRANSLATE_NOOP("FullscreenUI", "empty title");
TRANSLATE_NOOP("FullscreenUI", "no serial");
TRANSLATE_NOOP("FullscreenUI", "Failed to copy text to clipboard.");
TRANSLATE_NOOP("FullscreenUI", "Download Failed");
TRANSLATE_NOOP("FullscreenUI", "This game has no achievements.");
TRANSLATE_NOOP("FullscreenUI", "This game has no leaderboards.");
TRANSLATE_NOOP("FullscreenUI", "Failed to Load State");
TRANSLATE_NOOP("FullscreenUI", "Failed to Save State");
TRANSLATE_NOOP("FullscreenUI", "Game List");
TRANSLATE_NOOP("FullscreenUI", "Launch a game from images scanned from your game directories.");
TRANSLATE_NOOP("FullscreenUI", "Start Game");
TRANSLATE_NOOP("FullscreenUI", "Launch a game from a file, disc, or starts the console without any disc inserted.");
TRANSLATE_NOOP("FullscreenUI", "Settings");
TRANSLATE_NOOP("FullscreenUI", "Changes settings for the application.");
TRANSLATE_NOOP("FullscreenUI", "Exit");
TRANSLATE_NOOP("FullscreenUI", "Return to desktop mode, or exit the application.");
TRANSLATE_NOOP("FullscreenUI", "Start File");
TRANSLATE_NOOP("FullscreenUI", "Launch a game by selecting a file/disc image.");
TRANSLATE_NOOP("FullscreenUI", "Start Disc");
TRANSLATE_NOOP("FullscreenUI", "Start a game from a disc in your PC's DVD drive.");
TRANSLATE_NOOP("FullscreenUI", "Start BIOS");
TRANSLATE_NOOP("FullscreenUI", "Start the console without any disc inserted.");
TRANSLATE_NOOP("FullscreenUI", "Back");
TRANSLATE_NOOP("FullscreenUI", "Return to the previous menu.");
TRANSLATE_NOOP("FullscreenUI", "Exit PenguinScreen2");
TRANSLATE_NOOP("FullscreenUI", "Completely exits the application, returning you to your desktop.");
TRANSLATE_NOOP("FullscreenUI", "Desktop Mode");
TRANSLATE_NOOP("FullscreenUI", "Exits Big Picture mode, returning to the desktop interface.");
TRANSLATE_NOOP("FullscreenUI", "Load State");
TRANSLATE_NOOP("FullscreenUI", "Save State");
TRANSLATE_NOOP("FullscreenUI", "Load Resume State");
TRANSLATE_NOOP("FullscreenUI", "A resume save state created at %s was found.\n\nDo you want to load this save and continue?");
TRANSLATE_NOOP("FullscreenUI", "Region: ");
TRANSLATE_NOOP("FullscreenUI", "Compatibility: ");
TRANSLATE_NOOP("FullscreenUI", "No Game Selected");
TRANSLATE_NOOP("FullscreenUI", "Game List Settings");
TRANSLATE_NOOP("FullscreenUI", "Search Directories");
TRANSLATE_NOOP("FullscreenUI", "Adds a new directory to the game search list.");
TRANSLATE_NOOP("FullscreenUI", "Scanning Subdirectories");
TRANSLATE_NOOP("FullscreenUI", "Not Scanning Subdirectories");
TRANSLATE_NOOP("FullscreenUI", "List Settings");
TRANSLATE_NOOP("FullscreenUI", "Sets which view the game list will open to.");
TRANSLATE_NOOP("FullscreenUI", "Determines which field the game list will be sorted by.");
TRANSLATE_NOOP("FullscreenUI", "Reverses the game list sort order from the default (usually ascending to descending).");
TRANSLATE_NOOP("FullscreenUI", "Shows Titles for Games when in Game Grid View Mode");
TRANSLATE_NOOP("FullscreenUI", "Operations");
TRANSLATE_NOOP("FullscreenUI", "Identifies any new files added to the game directories.");
TRANSLATE_NOOP("FullscreenUI", "Forces a full rescan of all games previously identified.");
TRANSLATE_NOOP("FullscreenUI", "About PenguinScreen2");
TRANSLATE_NOOP("FullscreenUI", "PenguinScreen2 plays PlayStation 2 games in VR, built on PCSX2 — a free and open-source PlayStation 2 (PS2) emulator. Its purpose is to emulate the PS2's hardware, using a combination of MIPS CPU Interpreters, Recompilers and a Virtual Machine which manages hardware states and PS2 system memory. This allows you to play PS2 games on your PC, with many additional features and benefits.");
TRANSLATE_NOOP("FullscreenUI", "PlayStation 2 and PS2 are registered trademarks of Sony Interactive Entertainment. This application is not affiliated in any way with Sony Interactive Entertainment.");
TRANSLATE_NOOP("FullscreenUI", "PenguinScreen2 can automatically download covers for games which do not currently have a cover set. We do not host any cover images, the user must provide their own source for images.");
TRANSLATE_NOOP("FullscreenUI", "Enter one or more cover image URL templates below. Variables such as ${serial} and ${title} are supported. See the Qt Cover Downloader for more information.");
TRANSLATE_NOOP("FullscreenUI", "URLs:");
TRANSLATE_NOOP("FullscreenUI", "Saves covers using the game's title instead of serial number.");
TRANSLATE_NOOP("FullscreenUI", "Downloading covers...");
TRANSLATE_NOOP("FullscreenUI", "An error occurred while deleting empty game settings:\n{}");
TRANSLATE_NOOP("FullscreenUI", "An error occurred while saving game settings:\n{}");
TRANSLATE_NOOP("FullscreenUI", "{} is not a valid disc image.");
TRANSLATE_NOOP("FullscreenUI", "This Session: {}");
TRANSLATE_NOOP("FullscreenUI", "All Time: {}");
TRANSLATE_NOOP("FullscreenUI", "Save Slot {0}");
TRANSLATE_NOOP("FullscreenUI", "{0} Slot {1}");
TRANSLATE_NOOP("FullscreenUI", "Saved {}");
TRANSLATE_NOOP("FullscreenUI", "{} does not exist.");
TRANSLATE_NOOP("FullscreenUI", "{} deleted.");
TRANSLATE_NOOP("FullscreenUI", "Failed to delete {}.");
TRANSLATE_NOOP("FullscreenUI", "File: {}");
TRANSLATE_NOOP("FullscreenUI", "CRC: {:08X}");
TRANSLATE_NOOP("FullscreenUI", "Time Played: {}");
TRANSLATE_NOOP("FullscreenUI", "Last Played: {}");
TRANSLATE_NOOP("FullscreenUI", "Size: {:.2f} MB");
TRANSLATE_NOOP("FullscreenUI", "Are you sure you want to reset the play time for '{}' ({})?\n\nYour current play time is {}.\n\nThis action cannot be undone.");
TRANSLATE_NOOP("FullscreenUI", "Version: {}");
TRANSLATE_NOOP("FullscreenUI", "Error: {}");
TRANSLATE_NOOP("FullscreenUI", "Warning: {}");
TRANSLATE_NOOP("FullscreenUI", "Failed to Load State From Backup Slot {}");
TRANSLATE_NOOP("FullscreenUI", "Failed to Load State From Slot {}");
TRANSLATE_NOOP("FullscreenUI", "Failed to Save State To Slot {}");
TRANSLATE_NOOP("FullscreenUI", "Game Grid");
TRANSLATE_NOOP("FullscreenUI", "Type");
TRANSLATE_NOOP("FullscreenUI", "Serial");
TRANSLATE_NOOP("FullscreenUI", "Title");
TRANSLATE_NOOP("FullscreenUI", "File Title");
TRANSLATE_NOOP("FullscreenUI", "CRC");
TRANSLATE_NOOP("FullscreenUI", "Time Played");
TRANSLATE_NOOP("FullscreenUI", "Last Played");
TRANSLATE_NOOP("FullscreenUI", "Size");
TRANSLATE_NOOP("FullscreenUI", "Change Selection");
TRANSLATE_NOOP("FullscreenUI", "Select");
TRANSLATE_NOOP("FullscreenUI", "Cancel");
TRANSLATE_NOOP("FullscreenUI", "Parent Directory");
TRANSLATE_NOOP("FullscreenUI", "Enter Value");
TRANSLATE_NOOP("FullscreenUI", "About");
TRANSLATE_NOOP("FullscreenUI", "Navigate");
TRANSLATE_NOOP("FullscreenUI", "Toggle Fullscreen");
TRANSLATE_NOOP("FullscreenUI", "Load Global State");
TRANSLATE_NOOP("FullscreenUI", "Return To Game");
TRANSLATE_NOOP("FullscreenUI", "Select State");
TRANSLATE_NOOP("FullscreenUI", "Options");
TRANSLATE_NOOP("FullscreenUI", "Load/Save State");
TRANSLATE_NOOP("FullscreenUI", "Select Game");
TRANSLATE_NOOP("FullscreenUI", "Cover Downloader");
TRANSLATE_NOOP("FullscreenUI", "Change View");
TRANSLATE_NOOP("FullscreenUI", "Launch Options");
TRANSLATE_NOOP("FullscreenUI", "Startup Error");
TRANSLATE_NOOP("FullscreenUI", "Select Disc Image");
TRANSLATE_NOOP("FullscreenUI", "Select Disc Drive");
TRANSLATE_NOOP("FullscreenUI", "WARNING: Memory Card Busy");
TRANSLATE_NOOP("FullscreenUI", "Resume Game");
TRANSLATE_NOOP("FullscreenUI", "Close Game");
TRANSLATE_NOOP("FullscreenUI", "Back To Pause Menu");
TRANSLATE_NOOP("FullscreenUI", "Exit Without Saving");
TRANSLATE_NOOP("FullscreenUI", "Leaderboards");
TRANSLATE_NOOP("FullscreenUI", "Toggle Frame Limit");
TRANSLATE_NOOP("FullscreenUI", "Game Properties");
TRANSLATE_NOOP("FullscreenUI", "Achievements");
TRANSLATE_NOOP("FullscreenUI", "Save Screenshot");
TRANSLATE_NOOP("FullscreenUI", "Switch To Software Renderer");
TRANSLATE_NOOP("FullscreenUI", "Switch To Hardware Renderer");
TRANSLATE_NOOP("FullscreenUI", "Change Disc");
TRANSLATE_NOOP("FullscreenUI", "Reset System");
TRANSLATE_NOOP("FullscreenUI", "Exit And Save State");
TRANSLATE_NOOP("FullscreenUI", "Delete Save");
TRANSLATE_NOOP("FullscreenUI", "Close Menu");
TRANSLATE_NOOP("FullscreenUI", "Default Boot");
TRANSLATE_NOOP("FullscreenUI", "Delete State");
TRANSLATE_NOOP("FullscreenUI", "Fast Boot");
TRANSLATE_NOOP("FullscreenUI", "Full Boot");
TRANSLATE_NOOP("FullscreenUI", "Reset Play Time");
TRANSLATE_NOOP("FullscreenUI", "Confirm Reset");
TRANSLATE_NOOP("FullscreenUI", "Add Search Directory");
TRANSLATE_NOOP("FullscreenUI", "Open in File Browser");
TRANSLATE_NOOP("FullscreenUI", "Disable Subdirectory Scanning");
TRANSLATE_NOOP("FullscreenUI", "Enable Subdirectory Scanning");
TRANSLATE_NOOP("FullscreenUI", "Remove From List");
TRANSLATE_NOOP("FullscreenUI", "Default View");
TRANSLATE_NOOP("FullscreenUI", "Sort By");
TRANSLATE_NOOP("FullscreenUI", "Sort Reversed");
TRANSLATE_NOOP("FullscreenUI", "Show Titles");
TRANSLATE_NOOP("FullscreenUI", "Scan For New Games");
TRANSLATE_NOOP("FullscreenUI", "Rescan All Games");
TRANSLATE_NOOP("FullscreenUI", "Website");
TRANSLATE_NOOP("FullscreenUI", "Support Forums");
TRANSLATE_NOOP("FullscreenUI", "GitHub Repository");
TRANSLATE_NOOP("FullscreenUI", "License");
TRANSLATE_NOOP("FullscreenUI", "Close");
TRANSLATE_NOOP("FullscreenUI", "Use Title File Names");
TRANSLATE_NOOP("FullscreenUI", "Stop");
TRANSLATE_NOOP("FullscreenUI", "Start");
#endif
