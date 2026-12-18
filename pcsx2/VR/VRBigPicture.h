// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

namespace VR::BigPicture
{
	bool StartsInBigPicture(bool vr_launch, bool bigpicture_flag, bool ini_start_big_picture, bool nogui, bool batch);

	bool ImpliedByVR(bool vr_launch, bool bigpicture_flag, bool ini_start_big_picture, bool nogui, bool batch);

	bool SeatGetsGameList(int launch_seat);

	bool OpensOnGameList(bool vr_list, bool ini_default_to_game_list);

	bool CastSeatRuns(bool cast_armed, bool game_running);

	bool FirstPageIsGameList(bool vr_launch, int seat, bool ini_default_to_game_list);

	bool VrListFor(bool vr_launch, int seat);

	bool StopsCastSeatAtGameEnd();

	struct IdlePresent
	{
		bool present = false;
		bool throttle_by_hand = false;
	};
	IdlePresent DecideIdlePresent(bool has_window, bool vr_session_active);

	struct GameEnd
	{
		bool clear_profile = false;
		bool drop_screen_layer = false;
		bool world_projection_off = false;
	};
	GameEnd DecideGameEnd(bool vr_launch, bool gs_stays_open);

	struct GameEndSteps
	{
		void (*clear_profile)() = nullptr;
		void (*world_projection_off)() = nullptr;
		void (*gs_game_end)() = nullptr;
		void (*run_on_gs_thread)(void (*call)()) = nullptr;
		bool (*gs_open)() = nullptr;
	};
	void RunGameEnd(const GameEnd& e, const GameEndSteps& steps);

	const char* PageLine(bool vr_launch, const char*& last, const char* shown);
}
