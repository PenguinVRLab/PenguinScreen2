// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/DisplayFit.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>

namespace VR::DisplayFit
{
	namespace
	{
		constexpr float kPi = 3.14159265358979323846f;
		constexpr float kDegToRad = kPi / 180.0f;
		constexpr float kRadToDeg = 180.0f / kPi;
		constexpr float kPitchLimit = 89.0f * kDegToRad;

		std::atomic<float> s_yaw_scale{1.0f};
		std::atomic<float> s_pitch_scale{1.0f};
		std::atomic<bool> s_tight{false};
		std::atomic<std::uint64_t> s_world_target{0};

		bool Usable(const Screen& s)
		{
			if (!(s.aspect > 0.0f) || !std::isfinite(s.aspect))
				return false;
			if (s.curved)
				return s.arc_deg > 0.0f && std::isfinite(s.arc_deg);
			return s.height_m > 0.0f && s.distance_m > 0.0f && std::isfinite(s.height_m) && std::isfinite(s.distance_m);
		}
	}

	float VerticalDeg(const Screen& s)
	{
		if (!Usable(s))
			return 0.0f;
		if (s.curved)
			return 2.0f * std::atan((s.arc_deg * kDegToRad) / (2.0f * s.aspect)) * kRadToDeg;
		return 2.0f * std::atan(s.height_m / (2.0f * s.distance_m)) * kRadToDeg;
	}

	float HorizontalDeg(const Screen& s)
	{
		if (!Usable(s))
			return 0.0f;
		if (s.curved)
			return s.arc_deg;
		return 2.0f * std::atan((s.height_m * s.aspect) / (2.0f * s.distance_m)) * kRadToDeg;
	}

	Fit Compute(float display_vfov_deg, const Screen& reference, float fill)
	{
		Fit f;
		constexpr float cut = kTightVerticalFovDeg;
		if (!(fill > 0.0f) || !(display_vfov_deg > 0.0f) || !std::isfinite(display_vfov_deg) || display_vfov_deg >= cut)
			return f;
		f.tight = true;
		const float v_ref = VerticalDeg(reference);
		const float h_ref = HorizontalDeg(reference);
		const float sized_vfov_deg = std::max(display_vfov_deg, kMinFitVerticalFovDeg);
		const float target = std::min(fill, 1.0f) * sized_vfov_deg;
		if (!(v_ref > target) || !(h_ref > 0.0f))
			return f;
		f.pitch_scale = target / v_ref;
		f.yaw_scale = HorizontalDeg(Apply(reference, f)) / h_ref;
		return f;
	}

	Screen Apply(const Screen& reference, const Fit& fit)
	{
		if (fit.IsIdentity() || !Usable(reference))
			return reference;
		Screen out = reference;
		const float half = 0.5f * fit.pitch_scale * VerticalDeg(reference) * kDegToRad;
		if (reference.curved)
			out.arc_deg = 2.0f * reference.aspect * std::tan(half) * kRadToDeg;
		else
			out.height_m = 2.0f * reference.distance_m * std::tan(half);
		return out;
	}

	bool PlayCurved(bool camera_configured, bool whole_game_curved, bool cylinder_drawable)
	{
		return cylinder_drawable && (camera_configured || whole_game_curved);
	}

	FrameFit FrameFitOf(float display_vfov_deg, const ScreenPair& reference, float fill, bool drawn_curved, bool play_curved)
	{
		FrameFit out;
		out.drawn_reference = drawn_curved ? reference.curved : reference.flat;
		if (drawn_curved && std::isfinite(reference.drawn_curved_arc_deg))
			out.drawn_reference.arc_deg = reference.drawn_curved_arc_deg;
		out.drawn_fit = Compute(display_vfov_deg, out.drawn_reference, fill);
		out.drawn_fitted = Apply(out.drawn_reference, out.drawn_fit);
		out.flat_shown = Apply(reference.flat, Compute(display_vfov_deg, reference.flat, fill));
		out.curved_shown = Apply(reference.curved, Compute(display_vfov_deg, reference.curved, fill));
		out.play_reference = play_curved ? reference.curved : reference.flat;
		out.head = Compute(display_vfov_deg, out.play_reference, fill);
		out.blend_flat_height_m = out.flat_shown.height_m;
		out.screen_hfov_deg = out.head.tight ? HorizontalDeg(out.play_reference) : HorizontalDeg(out.drawn_reference);
		return out;
	}

	float PresentedHfovOf(const FrameFit& frame, bool split, bool wp_mode, float display_hfov_union_deg, bool glasses_route)
	{
		if (split)
			return std::numeric_limits<float>::quiet_NaN();
		return (wp_mode && display_hfov_union_deg > 0.0f && !glasses_route) ? display_hfov_union_deg : frame.screen_hfov_deg;
	}

	void HeadToReference(float& yaw_rad, float& pitch_rad, const Fit& fit)
	{
		if (fit.IsIdentity() || !(fit.yaw_scale > 0.0f) || !(fit.pitch_scale > 0.0f))
			return;
		yaw_rad = std::clamp(yaw_rad / fit.yaw_scale, -kPi, kPi);
		pitch_rad = std::clamp(pitch_rad / fit.pitch_scale, -kPitchLimit, kPitchLimit);
	}

	void HeadForOp(float& yaw_rad, float& pitch_rad, const Fit& fit, bool fitted)
	{
		if (fitted)
			HeadToReference(yaw_rad, pitch_rad, fit);
	}

	float RecenterPitch(float forward_y, const Fit& fit)
	{
		if (!fit.tight || !std::isfinite(forward_y))
			return 0.0f;
		const float limit = kMaxRecenterPitchDeg * kDegToRad;
		return std::clamp(std::asin(std::clamp(forward_y, -1.0f, 1.0f)), -limit, limit);
	}

	float ForwardY(float qx, float qy, float qz, float qw)
	{
		return 2.0f * (qw * qx - qy * qz);
	}

	Placement PlaceAhead(float yaw_rad, float pitch_rad, float distance_m)
	{
		const float sy = std::sin(yaw_rad * 0.5f), cy = std::cos(yaw_rad * 0.5f);
		const float sp = std::sin(pitch_rad * 0.5f), cp = std::cos(pitch_rad * 0.5f);
		Placement p;
		p.qx = cy * sp;
		p.qy = sy * cp;
		p.qz = -sy * sp;
		p.qw = cy * cp;
		const float cpitch = std::cos(pitch_rad);
		p.dx = -distance_m * std::sin(yaw_rad) * cpitch;
		p.dy = distance_m * std::sin(pitch_rad);
		p.dz = -distance_m * std::cos(yaw_rad) * cpitch;
		return p;
	}

	namespace
	{
		std::atomic<std::uint32_t> s_glasses_route_entries{0};
	}
	void EnterGlassesRoute() { s_glasses_route_entries.fetch_add(1, std::memory_order_relaxed); }

	namespace
	{
		std::atomic<bool> s_launched_as_glasses{false};
	}
	void SetLaunchedAsGlasses(bool on) { s_launched_as_glasses.store(on, std::memory_order_relaxed); }
	bool LaunchedAsGlasses() { return s_launched_as_glasses.load(std::memory_order_relaxed); }
	bool GlassesRouteOf(bool launched_as_glasses, const Fit& head)
	{
		(void)head;
		return launched_as_glasses;
	}
	std::uint32_t GlassesRouteEntries() { return s_glasses_route_entries.load(std::memory_order_relaxed); }
	void ResetGlassesRouteEntries() { s_glasses_route_entries.store(0, std::memory_order_relaxed); }

	WorldTarget WorldTargetOf(const FrameFit& frame, bool play_curved)
	{
		EnterGlassesRoute();
		if (!frame.head.tight)
			return {};
		const Screen& shown = play_curved ? frame.curved_shown : frame.flat_shown;
		WorldTarget t;
		t.tan_x = std::tan(0.5f * std::min(HorizontalDeg(shown), 170.0f) * kDegToRad);
		t.tan_y = std::tan(0.5f * VerticalDeg(shown) * kDegToRad);
		return t.On() ? t : WorldTarget{};
	}

	void HeadForWorld(float& yaw_rad, float& pitch_rad, float gain)
	{
		EnterGlassesRoute();
		if (gain == 1.0f || !(gain > 0.0f) || !std::isfinite(gain))
			return;
		constexpr float yaw_limit = 175.0f * kDegToRad, pitch_limit = 80.0f * kDegToRad;
		yaw_rad = std::clamp(yaw_rad * gain, -yaw_limit, yaw_limit);
		pitch_rad = std::clamp(pitch_rad * gain, -pitch_limit, pitch_limit);
	}

	void PublishWorldTarget(const WorldTarget& target)
	{
		EnterGlassesRoute();
		s_world_target.store((static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(target.tan_x)) << 32) |
								 std::bit_cast<std::uint32_t>(target.tan_y),
			std::memory_order_relaxed);
	}

	WorldTarget GetWorldTarget()
	{
		const std::uint64_t v = s_world_target.load(std::memory_order_relaxed);
		return {std::bit_cast<float>(static_cast<std::uint32_t>(v >> 32)), std::bit_cast<float>(static_cast<std::uint32_t>(v))};
	}

	void Publish(const Fit& fit)
	{
		s_yaw_scale.store(fit.yaw_scale, std::memory_order_relaxed);
		s_pitch_scale.store(fit.pitch_scale, std::memory_order_relaxed);
		s_tight.store(fit.tight, std::memory_order_relaxed);
	}

	Fit Get()
	{
		Fit f;
		f.tight = s_tight.load(std::memory_order_relaxed);
		f.yaw_scale = s_yaw_scale.load(std::memory_order_relaxed);
		f.pitch_scale = s_pitch_scale.load(std::memory_order_relaxed);
		return f;
	}

	void Reset()
	{
		Publish(Fit{});
		if (GetWorldTarget().On())
			PublishWorldTarget(WorldTarget{});
	}
}
