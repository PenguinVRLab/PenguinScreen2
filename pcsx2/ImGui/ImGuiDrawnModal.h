// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "imgui.h"
#include "imgui_internal.h"

#include <cstring>

namespace ImGuiDrawnModal
{
	static constexpr const char* kProgressDialogPrefix = "##progress_dialog_";

	inline bool AnyDrawnModalOpen()
	{
		const ImGuiContext* g = ImGui::GetCurrentContext();
		if (!g)
			return false;
		for (int n = g->OpenPopupStack.Size - 1; n >= 0; n--)
		{
			const ImGuiWindow* popup = g->OpenPopupStack.Data[n].Window;
			if (!popup || !(popup->Flags & ImGuiWindowFlags_Modal))
				continue;
			if (!(popup->Active || popup->WasActive) || popup->Hidden)
				continue;
			if (popup->Name && std::strncmp(popup->Name, kProgressDialogPrefix, std::strlen(kProgressDialogPrefix)) == 0)
				continue;
			return true;
		}
		return false;
	}
}
