// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0
#pragma once

#include <cstdint>
#include <limits>

namespace VR::DisplayFit
{
	inline constexpr float kTightVerticalFovDeg = 60.0f;
	inline constexpr float kDefaultFill = 0.85f;
	inline constexpr float kMinFitVerticalFovDeg = 15.0f;

	struct Screen
	{
		bool curved = false;
		float arc_deg = 0.0f;
		float height_m = 1.4f;
		float distance_m = 2.0f;
		float aspect = 4.0f / 3.0f;
	};

	struct Fit
	{
		bool tight = false;
		float yaw_scale = 1.0f;
		float pitch_scale = 1.0f;
		bool IsIdentity() const { return yaw_scale == 1.0f && pitch_scale == 1.0f; }
	};

	float VerticalDeg(const Screen& s);
	float HorizontalDeg(const Screen& s);

	Fit Compute(float display_vfov_deg, const Screen& reference, float fill);
	Screen Apply(const Screen& reference, const Fit& fit);

	void HeadToReference(float& yaw_rad, float& pitch_rad, const Fit& fit);

	void HeadForOp(float& yaw_rad, float& pitch_rad, const Fit& fit, bool fitted);

	inline constexpr float kMaxRecenterPitchDeg = 60.0f;
	float RecenterPitch(float forward_y, const Fit& fit);
	float ForwardY(float qx, float qy, float qz, float qw);

	struct Placement
	{
		float qx = 0.0f, qy = 0.0f, qz = 0.0f, qw = 1.0f;
		float dx = 0.0f, dy = 0.0f, dz = 0.0f;
	};
	Placement PlaceAhead(float yaw_rad, float pitch_rad, float distance_m);

	struct ScreenPair
	{
		Screen flat;
		Screen curved;
		float drawn_curved_arc_deg = std::numeric_limits<float>::quiet_NaN();
	};

	bool PlayCurved(bool camera_configured, bool whole_game_curved, bool cylinder_drawable);

	struct FrameFit
	{
		Screen drawn_reference;
		Fit drawn_fit;
		Screen drawn_fitted;
		Screen flat_shown;
		Screen curved_shown;
		Screen play_reference;
		Fit head;
		float blend_flat_height_m = 0.0f;
		float screen_hfov_deg = 0.0f;
	};

	FrameFit FrameFitOf(float display_vfov_deg, const ScreenPair& reference, float fill, bool drawn_curved, bool play_curved);

	float PresentedHfovOf(const FrameFit& frame, bool split, bool wp_mode, float display_hfov_union_deg, bool glasses_route);

	void EnterGlassesRoute();

	void SetLaunchedAsGlasses(bool on);
	bool LaunchedAsGlasses();
	bool GlassesRouteOf(bool launched_as_glasses, const Fit& head);
	std::uint32_t GlassesRouteEntries();
	void ResetGlassesRouteEntries();

	struct WorldTarget
	{
		float tan_x = 0.0f;
		float tan_y = 0.0f;
		bool On() const { return tan_x > 0.0f && tan_y > 0.0f; }
	};
	WorldTarget WorldTargetOf(const FrameFit& frame, bool play_curved);

	void HeadForWorld(float& yaw_rad, float& pitch_rad, float gain);

	void PublishWorldTarget(const WorldTarget& target);
	WorldTarget GetWorldTarget();

	void Publish(const Fit& fit);
	Fit Get();
	void Reset();
}
