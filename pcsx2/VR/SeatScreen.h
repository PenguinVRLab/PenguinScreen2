// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Defs.h"
#include "VR/ScreenCurveMode.h"
#include "VR/SeatRecenter.h"

#include <string>

namespace VR::SeatScreen
{
	enum class Surface : u8
	{
		None,
		Screen,
		Split,
		WorldProjection,
	};

	struct Screen
	{
		bool known = false;
		float arc_deg = 0.0f;
		float height_m = 1.4f;
		float distance_m = 2.0f;
		float voffset_m = 0.0f;
		float aspect = 4.0f / 3.0f;
		bool follow_head = false;
		ScreenCurve::Fallback curve_fallback = ScreenCurve::Fallback::Flat;
		ScreenCurve::Force force_fallback = ScreenCurve::Force::None;
		ScreenCurve::Mode primary_mode = ScreenCurve::Mode::Flat;
		bool primary_cylinder = false;
		Surface primary_surface = Surface::None;
		bool primary_stereo = false;
		bool crop = false;
		u64 described_at = 0;
		float curvature = 1.0f;
		float flat_distance_m = 2.0f;
	};

	struct PrimaryInputs
	{
		bool wp_declared = false;
		int wp_eyes = 1;
		bool split_active = false;
		bool stereo = false;
		bool split_stereo_on = true;
		bool l0 = false;
		bool l1 = false;
	};
	struct Primary
	{
		Surface surface = Surface::None;
		bool stereo = false;
	};
	Primary PrimaryShows(const PrimaryInputs& in);

	struct DescribeInputs
	{
		float arc_deg = 0.0f;
		float height_m = 1.4f;
		float distance_m = 2.0f;
		float voffset_m = 0.0f;
		float aspect = 4.0f / 3.0f;
		bool follow_head = false;
		ScreenCurve::Fallback curve_fallback = ScreenCurve::Fallback::Flat;
		ScreenCurve::Force force_fallback = ScreenCurve::Force::None;
		ScreenCurve::Mode primary_mode = ScreenCurve::Mode::Flat;
		bool primary_cylinder = false;
		float curvature = 1.0f;
		float flat_distance_m = 2.0f;
		PrimaryInputs shown;
	};
	Screen Describe(const DescribeInputs& in);
	u64 DescribeCount();

	struct Held
	{
		Screen screen;
		bool side_by_side = false;
		float display_aspect = 0.0f;
		u32 width = 0;
		u32 height = 0;
	};
	Held HeldAfter(const Held& previous, const Held& consumed, bool released);

	struct SeatInputs;
	SeatInputs InputsFor(const Held& held, bool seat_cylinder, bool seat_projector);

	enum class Shape : u8
	{
		Quad,
		Cylinder,
		Projector,
	};

	struct SeatInputs
	{
		Screen screen;
		bool seat_cylinder = false;
		bool seat_projector = false;
		bool side_by_side = false;
		u32 image_w = 0;
		u32 image_h = 0;
		float display_aspect = 0.0f;
		SeatRecenter::Anchor anchor;
	};

	struct Layer
	{
		int eye = 0;
		s32 rect_x = 0, rect_y = 0, rect_w = 0, rect_h = 0;
		float pos[3] = {0.0f, 0.0f, 0.0f};
		float quat[4] = {0.0f, 0.0f, 0.0f, 1.0f};
		float quad_w = 0.0f, quad_h = 0.0f;
		float radius = 0.0f, central_angle = 0.0f, aspect_ratio = 0.0f;
	};

	struct Plan
	{
		ScreenCurve::Mode rule = ScreenCurve::Mode::Flat;
		ScreenCurve::Mode mode = ScreenCurve::Mode::Flat;
		Shape shape = Shape::Quad;
		bool no_projector = false;
		bool facets_unavailable = false;
		bool follow_head = false;
		bool stereo = false;
		float aspect = 0.0f;
		u32 count = 0;
		Layer layers[2];
	};

	Plan Decide(const SeatInputs& in);

	inline constexpr float kOldHeightM = 1.2f;
	inline constexpr float kOldDistanceM = 2.0f;

	struct LineFacts
	{
		ScreenCurve::Mode mode = ScreenCurve::Mode::Flat;
		float arc_deg = 0.0f;
		float height_m = 0.0f;
		float distance_m = 0.0f;
		float voffset_m = 0.0f;
		float aspect = 0.0f;
		bool cylinder = false;
		ScreenCurve::Fallback curve_fallback = ScreenCurve::Fallback::Flat;
		ScreenCurve::Force force_fallback = ScreenCurve::Force::None;
		bool stereo = false;
		Surface surface = Surface::None;
	};
	LineFacts PrimaryFacts(const Screen& s);

	void FactsFromCylinder(LineFacts& f, float radius, float central_angle, float aspect_ratio, float offset_y);
	void FactsFromQuad(LineFacts& f, float width, float height, float dx, float dy, float dz, float qx, float qy, float qz,
		float qw, float voffset);
	LineFacts SeatFacts(const SeatInputs& in, const Plan& p);

	float ShownHeight(ScreenCurve::Mode mode, float height_m, float distance_m, float arc_deg, float aspect);

	std::string FormatLine(const char* who, const LineFacts& f);

	const char* SurfaceName(Surface s);

	bool ShowsSomething(const LineFacts& f);
}
