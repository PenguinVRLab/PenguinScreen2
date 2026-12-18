// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/ScreenCurveMode.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace VR::ScreenCurve
{
	namespace
	{
		bool EqualsNoCase(std::string_view a, std::string_view b)
		{
			if (a.size() != b.size())
				return false;
			for (size_t i = 0; i < a.size(); i++)
			{
				if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
					return false;
			}
			return true;
		}
	}

	std::optional<Fallback> ParseFallback(std::string_view s)
	{
		if (EqualsNoCase(s, "flat"))
			return Fallback::Flat;
		if (EqualsNoCase(s, "facets"))
			return Fallback::Facets;
		if (EqualsNoCase(s, "projector"))
			return Fallback::Projector;
		return std::nullopt;
	}

	std::optional<Force> ParseForce(std::string_view s)
	{
		if (s.empty() || EqualsNoCase(s, "none"))
			return Force::None;
		if (EqualsNoCase(s, "facets"))
			return Force::Facets;
		if (EqualsNoCase(s, "projector"))
			return Force::Projector;
		return std::nullopt;
	}

	const char* FallbackName(Fallback f)
	{
		switch (f)
		{
			case Fallback::Flat: return "flat";
			case Fallback::Facets: return "facets";
			case Fallback::Projector: return "projector";
		}
		return "?";
	}

	const char* ForceName(Force f)
	{
		switch (f)
		{
			case Force::None: return "none";
			case Force::Facets: return "facets";
			case Force::Projector: return "projector";
		}
		return "?";
	}

	const char* ModeName(Mode m)
	{
		switch (m)
		{
			case Mode::Flat: return "flat";
			case Mode::NativeCylinder: return "native-cylinder";
			case Mode::Facets: return "facets";
			case Mode::Projector: return "projector";
		}
		return "?";
	}

	std::optional<Shape> ParseShape(std::string_view s)
	{
		if (EqualsNoCase(s, "flat"))
			return Shape::Flat;
		if (EqualsNoCase(s, "curved"))
			return Shape::Curved;
		return std::nullopt;
	}

	const char* ShapeName(Shape s)
	{
		return (s == Shape::Curved) ? "curved" : "flat";
	}

	const char* ShapeSourceName(ShapeSource s)
	{
		switch (s)
		{
			case ShapeSource::HeadLook: return "head-look armed";
			case ShapeSource::WorldProjection: return "world projection";
			case ShapeSource::Lever: return "camera lever armed";
			case ShapeSource::Setting: return "setting";
			case ShapeSource::ProjectionFallback: return "projection fallback";
			case ShapeSource::ProjectionOverride: return "projection override";
			case ShapeSource::SceneShape: return "profile scene shape";
		}
		return "?";
	}

	const char* SettingLayerName(SettingLayer l)
	{
		switch (l)
		{
			case SettingLayer::GamePage: return "game page";
			case SettingLayer::Profile: return "profile";
			case SettingLayer::Global: return "global";
		}
		return "?";
	}

	ShapeSetting ResolveShapeSetting(std::optional<Shape> game_page, std::optional<Shape> profile, Shape global)
	{
		ShapeSetting s;
		if (game_page.has_value())
		{
			s.shape = game_page.value();
			s.layer = SettingLayer::GamePage;
			return s;
		}
		if (profile.has_value())
		{
			s.shape = profile.value();
			s.layer = SettingLayer::Profile;
			return s;
		}
		s.shape = global;
		s.layer = SettingLayer::Global;
		return s;
	}

	ShapeDecision DecideShape(const ShapeInputs& in)
	{
		ShapeDecision d;
		const bool page_holds = (in.setting_layer == SettingLayer::GamePage);
		const bool scene_holds = in.setting_from_scene && in.setting_layer == SettingLayer::Profile;
		if (in.world_projection && page_holds)
		{
			d.source = ShapeSource::Setting;
			d.curved = (in.setting == Shape::Curved);
		}
		else if (in.world_projection && in.projection_fallback.has_value() && in.projection_override >= 0)
		{
			d.source = ShapeSource::ProjectionOverride;
			d.curved = (in.projection_override_shape == Shape::Curved);
		}
		else if (in.world_projection && in.projection_fallback.has_value() && !scene_holds)
		{
			d.source = ShapeSource::ProjectionFallback;
			d.curved = (in.projection_fallback.value() == Shape::Curved);
		}
		else if (scene_holds)
		{
			d.source = ShapeSource::SceneShape;
			d.curved = (in.setting == Shape::Curved);
		}
		else if (in.world_projection)
		{
			d.source = ShapeSource::WorldProjection;
			d.curved = false;
		}
		else
		{
			if (in.head_look_armed)
				d.source = ShapeSource::HeadLook;
			else if (in.lever_armed)
				d.source = ShapeSource::Lever;
			else
				d.source = ShapeSource::Setting;
			d.curved = (d.source != ShapeSource::Setting) || (in.setting == Shape::Curved);
		}
		d.arc_deg = in.arc_deg;
		if (d.curved && !(in.arc_deg >= kCurveThresholdDeg))
		{
			d.arc_deg = kCurveThresholdDeg;
			d.arc_clamped = true;
		}
		d.rung = Decide(d.curved ? d.arc_deg : 0.0f, in.has_cylinder_ext, in.fallback, in.force, in.facets_available);
		return d;
	}

	std::string SourcesLine(const ShapeInputs& in, const ShapeDecision& d)
	{
		std::string out = "(VR) Screen shape sources: ";
		out += d.curved ? "curved" : "flat";
		out += " from ";
		out += ShapeSourceName(d.source);
		out += "; head-look armed ";
		out += in.head_look_armed ? "1" : "0";
		out += ", camera lever armed ";
		out += in.lever_armed ? "1" : "0";
		out += ", projection view ";
		out += in.world_projection ? "1" : "0";
		out += ", projection fallback ";
		out += in.projection_fallback.has_value() ? ShapeName(in.projection_fallback.value()) : "none";
		out += ", override ";
		if (in.projection_override >= 0)
		{
			out += std::to_string(in.projection_override);
			out += " (";
			out += ShapeName(in.projection_override_shape);
			out += ")";
		}
		else
		{
			out += "none";
		}
		out += ", setting ";
		out += ShapeName(in.setting);
		out += " (";
		out += (in.setting_layer == SettingLayer::Profile && in.setting_from_scene) ? "profile scene" : SettingLayerName(in.setting_layer);
		out += "), scene ";
		out += in.scene.empty() ? "none" : in.scene;
		out += ".";
		return out;
	}

	ShownSize SizeOfShape(bool curved_geometry, float drawn_arc_deg, const ScreenSizes& sizes)
	{
		ShownSize out;
		out.height_m = sizes.flat_height_m;
		out.arc_deg = drawn_arc_deg;
		out.distance_m = curved_geometry ? sizes.curved_distance_m : sizes.flat_distance_m;
		return out;
	}

	bool PlayersOwnToggle(const ShapeSmoother& st, const SmoothInputs& in)
	{
		if (!st.started || in.source != ShapeSource::Setting || in.decided_curved == st.committed_curved)
			return false;
		if (st.player_change_waiting && in.setting_layer != SettingLayer::Profile && in.setting_layer == st.player_change_layer &&
			in.decided_curved == (st.player_change_shape == Shape::Curved))
			return true;
		const PlayerShapeKeys& was = st.last_player;
		switch (in.setting_layer)
		{
			case SettingLayer::GamePage:
				return in.player.game_page != was.game_page;
			case SettingLayer::Global:
				return in.player.global != was.global || (was.game_page.has_value() && !in.player.game_page.has_value());
			case SettingLayer::Profile:
				return false;
		}
		return false;
	}

	SmoothStep SmoothFrame(ShapeSmoother& st, const SmoothInputs& in)
	{
		if (st.player_change_waiting)
		{
			if (!in.emulator_paused && in.host_ns > st.last_ns)
				st.player_change_running_ns += in.host_ns - st.last_ns;
			if (st.player_change_running_ns > static_cast<std::int64_t>(kRememberedChangeMaxMs) * 1000000)
				st.player_change_waiting = false;
		}
		const bool at_once = PlayersOwnToggle(st, in);
		const bool camera_wins = (in.source == ShapeSource::HeadLook || in.source == ShapeSource::Lever);
		bool winning_key_changed = false;
		if (st.started)
		{
			const PlayerShapeKeys& was = st.last_player;
			if (in.setting_layer == SettingLayer::GamePage)
				winning_key_changed = in.player.game_page.has_value() && in.player.game_page != was.game_page;
			else if (in.setting_layer == SettingLayer::Global)
				winning_key_changed = !in.player.game_page.has_value() &&
					(in.player.global != was.global || was.game_page.has_value());
		}
		const SmoothStep s = Smooth(st, in.decided_curved, in.host_ns, in.hold_ns, in.blend_ns, at_once);
		if (camera_wins && winning_key_changed)
		{
			st.player_change_waiting = true;
			st.player_change_shape = in.player.game_page.value_or(in.player.global);
			st.player_change_layer = in.player.game_page.has_value() ? SettingLayer::GamePage : SettingLayer::Global;
			st.player_change_running_ns = 0;
		}
		else if (!camera_wins || s.event == SmoothEvent::Taken || s.event == SmoothEvent::TakenAtOnce)
		{
			st.player_change_waiting = false;
		}
		st.last_player = in.player;
		return s;
	}

	SmoothStep Smooth(ShapeSmoother& st, bool decided_curved, std::int64_t now_ns, std::int64_t hold_ns, std::int64_t blend_ns,
		bool at_once)
	{
		SmoothStep s;
		if (!st.started)
		{
			st = ShapeSmoother{};
			st.started = true;
			st.committed_curved = decided_curved;
			st.curvature = decided_curved ? 1.0f : 0.0f;
			st.last_ns = now_ns;
			s.committed_curved = st.committed_curved;
			s.curvature = st.curvature;
			s.event = SmoothEvent::First;
			return s;
		}
		const std::int64_t dt = (now_ns > st.last_ns) ? (now_ns - st.last_ns) : 0;
		st.last_ns = now_ns;
		if (decided_curved == st.committed_curved)
		{
			if (st.pending)
			{
				st.pending = false;
				st.dropped++;
				s.event = SmoothEvent::Dropped;
				s.held_ns = now_ns - st.pending_since_ns;
			}
		}
		else
		{
			if (!st.pending)
			{
				st.pending = true;
				st.pending_since_ns = now_ns;
				s.event = SmoothEvent::HoldStarted;
			}
			const std::int64_t held = now_ns - st.pending_since_ns;
			if (at_once || hold_ns <= 0 || held >= hold_ns)
			{
				st.pending = false;
				st.committed_curved = decided_curved;
				st.taken++;
				s.event = at_once ? SmoothEvent::TakenAtOnce : SmoothEvent::Taken;
				s.held_ns = held;
			}
		}
		const float target = st.committed_curved ? 1.0f : 0.0f;
		const float before = st.curvature;
		if (blend_ns <= 0)
			st.curvature = target;
		else if (st.curvature != target)
		{
			const float step = static_cast<float>(static_cast<double>(dt) / static_cast<double>(blend_ns));
			st.curvature = (target > st.curvature) ? std::min(target, st.curvature + step) : std::max(target, st.curvature - step);
		}
		if (before != target && st.curvature == target && s.event == SmoothEvent::None)
			s.event = SmoothEvent::BlendDone;
		s.committed_curved = st.committed_curved;
		s.curvature = st.curvature;
		s.blending = (st.curvature > 0.0f && st.curvature < 1.0f);
		return s;
	}

	bool ChangeEnded(const SmoothStep& step)
	{
		if (step.event == SmoothEvent::BlendDone)
			return true;
		if (step.event == SmoothEvent::Taken || step.event == SmoothEvent::TakenAtOnce)
			return !step.blending && step.curvature == (step.committed_curved ? 1.0f : 0.0f);
		return false;
	}

	DrawnShape DrawnRung(const ShapeInputs& in, const SmoothStep& step)
	{
		DrawnShape d;
		d.curvature = step.curvature;
		d.arc_deg = (in.arc_deg >= kCurveThresholdDeg) ? in.arc_deg : kCurveThresholdDeg;
		const bool cylinder = step.curvature > 0.0f;
		d.rung = Decide(cylinder ? d.arc_deg : 0.0f, in.has_cylinder_ext, in.fallback, in.force, in.facets_available);
		if (!cylinder)
			d.arc_deg = in.arc_deg;
		d.blend_drawn = cylinder && d.rung.mode != Mode::Flat;
		if (d.rung.mode == Mode::Flat)
			d.curvature = step.committed_curved ? 1.0f : 0.0f;
		return d;
	}

	float BlendTallDeg(const BlendCylinder& b, float aspect)
	{
		if (!(b.centre_distance_m > 0.0f) || !(aspect > 0.0f) || !(b.radius_m > 0.0f))
			return 0.0f;
		const float half_height = b.radius_m * b.central_angle_rad / (2.0f * aspect);
		return 2.0f * std::atan(half_height / b.centre_distance_m) * (180.0f / 3.14159265f);
	}

	BlendCylinder BlendedCylinder(float curvature, float curved_radius_m, float curved_arc_deg, float flat_distance_m,
		float flat_height_m, float aspect)
	{
		constexpr float kDegToRad = 3.14159265f / 180.0f;
		BlendCylinder c;
		if (!(curvature < 1.0f) || !(curved_radius_m > 0.0f))
		{
			c.radius_m = curved_radius_m;
			c.central_angle_rad = curved_arc_deg * kDegToRad;
			c.centre_back_m = 0.0f;
			c.centre_distance_m = curved_radius_m;
			return c;
		}
		const float t = std::max(curvature, 0.0f);
		const float w_flat = flat_height_m * aspect;
		const float w_curved = curved_radius_m * curved_arc_deg * kDegToRad;
		const float width = w_flat + (w_curved - w_flat) * t;
		const float centre = flat_distance_m + (curved_radius_m - flat_distance_m) * t;
		float radius = (t > 0.0f) ? (curved_radius_m / t) : kBlendMaxRadiusM;
		radius = std::min(radius, kBlendMaxRadiusM);
		radius = std::max(radius, centre);
		c.radius_m = radius;
		c.central_angle_rad = width / radius;
		c.centre_distance_m = centre;
		c.centre_back_m = radius - centre;
		return c;
	}

	std::string ShapeSmoothingLine(const SmoothStep& step, bool decided_curved, ShapeSource source, int hold_ms, int blend_ms)
	{
		const auto ms = [](std::int64_t ns) { return std::to_string(static_cast<long long>((ns + 500000) / 1000000)); };
		const char* want = decided_curved ? "curved" : "flat";
		std::string out = "(VR) Screen shape smoothing: ";
		switch (step.event)
		{
			case SmoothEvent::None:
			case SmoothEvent::First:
				return {};
			case SmoothEvent::HoldStarted:
				out += std::string(want) + " from " + ShapeSourceName(source) + " held (drawn " +
				       (step.committed_curved ? "curved" : "flat") + "; hold " + std::to_string(hold_ms) + " ms).";
				return out;
			case SmoothEvent::Dropped:
				out += std::string(step.committed_curved ? "flat" : "curved") + " dropped after " + ms(step.held_ns) +
				       " ms (under the " + std::to_string(hold_ms) + " ms hold); drawn " + (step.committed_curved ? "curved" : "flat") + ".";
				return out;
			case SmoothEvent::Taken:
				out += std::string(want) + " from " + ShapeSourceName(source) + " taken after " + ms(step.held_ns) + " ms; blending from " +
				       (decided_curved ? "flat" : "curved") + " over " + std::to_string(blend_ms) + " ms.";
				return out;
			case SmoothEvent::BlendDone:
				out += std::string("drawn ") + (step.committed_curved ? "curved" : "flat") + ".";
				return out;
			case SmoothEvent::TakenAtOnce:
				out += std::string(want) + " from " + ShapeSourceName(source) +
				       " taken at once (the player's own toggle: no hold); blending from " + (decided_curved ? "flat" : "curved") +
				       " over " + std::to_string(blend_ms) + " ms.";
				return out;
		}
		return {};
	}

	Decision Decide(float arc_deg, bool has_cylinder_ext, Fallback fallback, Force force, bool facets_available)
	{
		Decision d;
		if (!(arc_deg >= kCurveThresholdDeg))
			return d;
		if (has_cylinder_ext && force == Force::None)
		{
			d.mode = Mode::NativeCylinder;
			return d;
		}
		Fallback want = fallback;
		if (force == Force::Facets)
			want = Fallback::Facets;
		else if (force == Force::Projector)
			want = Fallback::Projector;
		if (want == Fallback::Facets)
		{
			if (facets_available)
			{
				d.mode = Mode::Facets;
				return d;
			}
			d.facets_unavailable = true;
			want = Fallback::Projector;
		}
		d.mode = (want == Fallback::Projector) ? Mode::Projector : Mode::Flat;
		return d;
	}
}
