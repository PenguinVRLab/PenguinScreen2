// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "VR/VRBigPicture.h"
#include "VR/VRRelaunch.h"

#include <cstring>

namespace VR::BigPicture
{
	bool StartsInBigPicture(bool vr_launch, bool bigpicture_flag, bool ini_start_big_picture, bool nogui, bool batch)
	{
		return bigpicture_flag || ini_start_big_picture || (vr_launch && !nogui && !batch);
	}

	bool ImpliedByVR(bool vr_launch, bool bigpicture_flag, bool ini_start_big_picture, bool nogui, bool batch)
	{
		return StartsInBigPicture(vr_launch, bigpicture_flag, ini_start_big_picture, nogui, batch) &&
			   !(bigpicture_flag || ini_start_big_picture);
	}

	bool SeatGetsGameList(int launch_seat)
	{
		return launch_seat <= 1;
	}

	bool OpensOnGameList(bool vr_list, bool ini_default_to_game_list)
	{
		return vr_list || ini_default_to_game_list;
	}

	bool CastSeatRuns(bool cast_armed, bool game_running)
	{
		return cast_armed && game_running;
	}

	bool FirstPageIsGameList(bool vr_launch, int seat, bool ini_default_to_game_list)
	{
		return OpensOnGameList(VrListFor(vr_launch, seat), ini_default_to_game_list);
	}

	bool VrListFor(bool vr_launch, int seat)
	{
		return vr_launch && SeatGetsGameList(seat);
	}

	bool StopsCastSeatAtGameEnd()
	{
		return true;
	}

	IdlePresent DecideIdlePresent(bool has_window, bool vr_session_active)
	{
		IdlePresent d;
		d.present = has_window || vr_session_active;
		d.throttle_by_hand = !has_window && vr_session_active;
		return d;
	}

	GameEnd DecideGameEnd(bool vr_launch, bool gs_stays_open)
	{
		GameEnd e;
		e.clear_profile = vr_launch;
		e.drop_screen_layer = vr_launch && gs_stays_open;
		e.world_projection_off = vr_launch && gs_stays_open;
		return e;
	}

	void RunGameEnd(const GameEnd& e, const GameEndSteps& steps)
	{
		if (e.clear_profile)
			steps.clear_profile();
		if (e.world_projection_off && steps.gs_open())
			steps.world_projection_off();
		if (e.drop_screen_layer && steps.gs_open())
			steps.run_on_gs_thread(steps.gs_game_end);
		VR::Relaunch::ForgetRecordedBoot();
	}

	const char* PageLine(bool vr_launch, const char*& last, const char* shown)
	{
		const bool changed = shown && (!last || std::strcmp(last, shown) != 0);
		last = shown;
		return (vr_launch && changed) ? shown : nullptr;
	}
}
