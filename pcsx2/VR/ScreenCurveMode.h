// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace VR::ScreenCurve
{
	enum class Fallback
	{
		Flat,
		Facets,
		Projector,
	};

	enum class Force
	{
		None,
		Facets,
		Projector,
	};

	enum class Mode
	{
		Flat,
		NativeCylinder,
		Facets,
		Projector,
	};

	inline constexpr float kCurveThresholdDeg = 5.0f;

	std::optional<Fallback> ParseFallback(std::string_view s);
	std::optional<Force> ParseForce(std::string_view s);

	const char* FallbackName(Fallback f);
	const char* ForceName(Force f);
	const char* ModeName(Mode m);

	struct Decision
	{
		Mode mode = Mode::Flat;
		bool facets_unavailable = false;
	};

	enum class Shape
	{
		Flat,
		Curved,
	};

	enum class ShapeSource
	{
		HeadLook,
		WorldProjection,
		Lever,
		Setting,
		ProjectionFallback,
		ProjectionOverride,
		SceneShape,
	};

	std::optional<Shape> ParseShape(std::string_view s);
	const char* ShapeName(Shape s);
	const char* ShapeSourceName(ShapeSource s);

	enum class SettingLayer
	{
		GamePage,
		Profile,
		Global,
	};
	const char* SettingLayerName(SettingLayer l);

	struct ShapeSetting
	{
		Shape shape = Shape::Flat;
		SettingLayer layer = SettingLayer::Global;
	};

	ShapeSetting ResolveShapeSetting(std::optional<Shape> game_page, std::optional<Shape> profile, Shape global);

	struct ShapeInputs
	{
		Shape setting = Shape::Flat;
		SettingLayer setting_layer = SettingLayer::Global;
		bool setting_from_scene = false;
		std::string scene;
		std::optional<Shape> projection_fallback;
		int projection_override = -1;
		Shape projection_override_shape = Shape::Flat;
		bool head_look_armed = false;
		bool world_projection = false;
		bool lever_armed = false;
		float arc_deg = 0.0f;
		bool has_cylinder_ext = false;
		Fallback fallback = Fallback::Flat;
		Force force = Force::None;
		bool facets_available = false;
	};

	struct ShapeDecision
	{
		Decision rung;
		bool curved = false;
		ShapeSource source = ShapeSource::Setting;
		float arc_deg = 0.0f;
		bool arc_clamped = false;
	};

	ShapeDecision DecideShape(const ShapeInputs& in);

	std::string SourcesLine(const ShapeInputs& in, const ShapeDecision& d);

	struct ScreenSizes
	{
		float curved_distance_m = 2.0f;
		float curved_arc_deg = 100.0f;
		float flat_distance_m = 2.0f;
		float flat_height_m = 1.4f;
	};

	struct ShownSize
	{
		float distance_m = 2.0f;
		float height_m = 1.4f;
		float arc_deg = 0.0f;
	};
	ShownSize SizeOfShape(bool curved_geometry, float drawn_arc_deg, const ScreenSizes& sizes);

	inline constexpr int kShapeHoldMsDefault = 500;
	inline constexpr int kShapeHoldMsMax = 5000;
	inline constexpr int kShapeBlendMsDefault = 250;
	inline constexpr float kBlendMaxRadiusM = 100.0f;

	enum class SmoothEvent
	{
		None,
		First,
		HoldStarted,
		Dropped,
		Taken,
		BlendDone,
		TakenAtOnce,
	};

	struct PlayerShapeKeys
	{
		std::optional<Shape> game_page;
		Shape global = Shape::Flat;
	};

	struct ShapeSmoother
	{
		bool started = false;
		bool committed_curved = false;
		bool pending = false;
		std::int64_t pending_since_ns = 0;
		float curvature = 0.0f;
		std::int64_t last_ns = 0;
		std::uint64_t taken = 0;
		std::uint64_t dropped = 0;
		PlayerShapeKeys last_player;
		bool player_change_waiting = false;
		Shape player_change_shape = Shape::Flat;
		SettingLayer player_change_layer = SettingLayer::Global;
		std::int64_t player_change_running_ns = 0;
	};

	inline constexpr int kRememberedChangeMaxMs = 5000;

	struct SmoothStep
	{
		bool committed_curved = false;
		float curvature = 0.0f;
		bool blending = false;
		SmoothEvent event = SmoothEvent::None;
		std::int64_t held_ns = 0;
	};

	SmoothStep Smooth(ShapeSmoother& st, bool decided_curved, std::int64_t now_ns, std::int64_t hold_ns, std::int64_t blend_ns,
		bool at_once = false);

	struct SmoothInputs
	{
		bool decided_curved = false;
		ShapeSource source = ShapeSource::Setting;
		SettingLayer setting_layer = SettingLayer::Global;
		PlayerShapeKeys player;
		std::int64_t host_ns = 0;
		std::int64_t predicted_display_ns = 0;
		bool emulator_paused = false;
		std::int64_t hold_ns = static_cast<std::int64_t>(kShapeHoldMsDefault) * 1000000;
		std::int64_t blend_ns = static_cast<std::int64_t>(kShapeBlendMsDefault) * 1000000;
	};

	bool PlayersOwnToggle(const ShapeSmoother& st, const SmoothInputs& in);

	SmoothStep SmoothFrame(ShapeSmoother& st, const SmoothInputs& in);

	bool ChangeEnded(const SmoothStep& step);

	struct DrawnShape
	{
		Decision rung;
		float arc_deg = 0.0f;
		float curvature = 0.0f;
		bool blend_drawn = false;
	};
	DrawnShape DrawnRung(const ShapeInputs& in, const SmoothStep& step);

	struct BlendCylinder
	{
		float radius_m = 0.0f;
		float central_angle_rad = 0.0f;
		float centre_back_m = 0.0f;
		float centre_distance_m = 0.0f;
	};
	BlendCylinder BlendedCylinder(float curvature, float curved_radius_m, float curved_arc_deg, float flat_distance_m,
		float flat_height_m, float aspect);
	float BlendTallDeg(const BlendCylinder& b, float aspect);

	std::string ShapeSmoothingLine(const SmoothStep& step, bool decided_curved, ShapeSource source, int hold_ms, int blend_ms);

	Decision Decide(float arc_deg, bool has_cylinder_ext, Fallback fallback, Force force, bool facets_available = false);
}
