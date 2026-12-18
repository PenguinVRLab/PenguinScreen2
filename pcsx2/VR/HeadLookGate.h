// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0
#pragma once

#include "common/Pcsx2Defs.h"

namespace VR::HeadLook
{
	enum class SessionMode : u8
	{
		OnePlayer = 0,
		SplitShared = 1,
		SplitSplit = 2,
	};

	constexpr SessionMode ModeOf(bool cast_armed, bool game_split)
	{
		if (!cast_armed)
			return SessionMode::OnePlayer;
		return game_split ? SessionMode::SplitSplit : SessionMode::SplitShared;
	}

	constexpr bool Allowed(SessionMode mode, int seat)
	{
		if (seat < 1 || seat > 4)
			return false;
		switch (mode)
		{
			case SessionMode::OnePlayer:
				return true;
			case SessionMode::SplitShared:
				return false;
			case SessionMode::SplitSplit:
				return false;
		}
		return false;
	}

	constexpr const char* HeldReason(SessionMode mode, int seat)
	{
		if (Allowed(mode, seat))
			return nullptr;
		return mode == SessionMode::SplitShared ? "split/shared screen: no head-look for any player" :
		                                          "split/split screen: no head-look yet";
	}

	SessionMode SessionModeNow();
	bool AllowedNow(int seat);
}
