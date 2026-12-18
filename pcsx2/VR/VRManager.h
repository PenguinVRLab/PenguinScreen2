// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include <string>
#include <string_view>

class GSTexture;

namespace VR
{
	std::string GetRuntimeInfoReport();

	void UpdateSettings();

	void ApplySceneStereo();

	void ClearSpatialControls();

	bool WantsVR();

	bool EffectiveVREnabled(bool cfg_enable);

	void SetLaunchRequestedVR(bool requested);

	bool LaunchRequestedVR();

	void SetLaunchSeat(int seat);
	void SetSeatCastTarget(int seat);
	void SetSeatCastMask(unsigned seat_mask);
	unsigned SeatCastMask();
	int SeatCastTarget();
	bool SeatCastArmed();
	bool ParseCastList(std::string_view text, unsigned* seat_mask, std::string* why);
	int GetLaunchSeat();
	void SetLaunchSeatRuntimeDirs(std::string dirs);
	std::string ResolveSeatRuntimeDir(int seat);
	void SetLaunchSeatRuntimeJsons(std::string jsons);
	std::string ResolveSeatRuntimeJson(int seat);

	void SetStereoRenderArmed(bool armed);

	bool StereoRenderArmed();

	constexpr bool StereoGateOpen(bool cfg_enable, bool launch_armed, bool render_armed, bool stereo_mode,
		bool profile_ok)
	{
		return (cfg_enable || launch_armed) && stereo_mode && profile_ok && (launch_armed || render_armed);
	}

	void OnGameEnded();

	enum class SessionStatus
	{
		DisabledInConfig,
		NotLaunchedForVR,
		Inactive,
		Active,
	};
	SessionStatus GetSessionStatus();

	bool IsSessionActive();

	void EnsureFrameSubmitted();

	void EndOfFrame(GSTexture* current);

	void NoteGameVsync(bool new_frame);
}
