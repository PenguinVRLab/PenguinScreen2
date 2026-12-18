// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/SeatScreen.h"
#include "VR/SeatCast.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>

namespace VR::SeatScreen
{
	Primary PrimaryShows(const PrimaryInputs& in)
	{
		Primary r;
		if (in.wp_declared)
		{
			r.surface = Surface::WorldProjection;
			r.stereo = (in.wp_eyes == 2);
		}
		else if (in.split_active && (in.l0 || in.l1))
		{
			r.surface = Surface::Split;
			r.stereo = in.stereo && in.split_stereo_on && in.l0 && in.l1;
		}
		else if (in.l0 || in.l1)
		{
			r.surface = Surface::Screen;
			r.stereo = in.stereo && in.l0 && in.l1;
		}
		return r;
	}

	namespace
	{
		std::atomic<u64> s_describe_count{0};
	}

	Screen Describe(const DescribeInputs& in)
	{
		const u64 n = s_describe_count.fetch_add(1, std::memory_order_relaxed) + 1;
		Screen s;
		s.known = true;
		s.described_at = n;
		s.crop = in.shown.split_active;
		s.arc_deg = (in.primary_mode != ScreenCurve::Mode::Flat && !(in.arc_deg >= ScreenCurve::kCurveThresholdDeg)) ?
		                ScreenCurve::kCurveThresholdDeg : in.arc_deg;
		s.height_m = in.height_m;
		s.distance_m = in.distance_m;
		s.voffset_m = in.voffset_m;
		s.aspect = in.aspect;
		s.follow_head = in.follow_head;
		s.curve_fallback = in.curve_fallback;
		s.force_fallback = in.force_fallback;
		s.primary_mode = in.primary_mode;
		s.primary_cylinder = in.primary_cylinder;
		s.curvature = (in.primary_mode != ScreenCurve::Mode::Flat) ? std::clamp(in.curvature, 0.0f, 1.0f) : 1.0f;
		s.flat_distance_m = in.flat_distance_m;
		const Primary shown = PrimaryShows(in.shown);
		s.primary_surface = shown.surface;
		s.primary_stereo = shown.stereo;
		return s;
	}

	u64 DescribeCount()
	{
		return s_describe_count.load(std::memory_order_relaxed);
	}

	Held HeldAfter(const Held& previous, const Held& consumed, bool released)
	{
		return released ? consumed : previous;
	}

	SeatInputs InputsFor(const Held& held, bool seat_cylinder, bool seat_projector)
	{
		SeatInputs in;
		in.screen = held.screen;
		in.seat_cylinder = seat_cylinder;
		in.seat_projector = seat_projector;
		in.side_by_side = held.side_by_side;
		in.image_w = held.width;
		in.image_h = held.height;
		in.display_aspect = held.display_aspect;
		return in;
	}

	namespace
	{

		void PlaceCylinder(Layer& l, const Screen& s, float shape_aspect, bool follow, const SeatRecenter::Anchor& an)
		{
			if (follow)
			{
				l.quat[0] = 0.0f; l.quat[1] = 0.0f; l.quat[2] = 0.0f; l.quat[3] = 1.0f;
				l.pos[0] = 0.0f; l.pos[1] = s.voffset_m; l.pos[2] = 0.0f;
			}
			else
			{
				const float kAnchorX = an.x, kAnchorY = an.y, kAnchorZ = an.z, kAnchorYaw = an.yaw;
				l.quat[0] = 0.0f; l.quat[1] = std::sin(kAnchorYaw * 0.5f); l.quat[2] = 0.0f; l.quat[3] = std::cos(kAnchorYaw * 0.5f);
				l.pos[0] = kAnchorX; l.pos[1] = kAnchorY + s.voffset_m; l.pos[2] = kAnchorZ;
			}
			l.radius = s.distance_m;
			l.central_angle = s.arc_deg * (3.14159265f / 180.0f);
			if (s.curvature < 1.0f)
			{
				const ScreenCurve::BlendCylinder b = ScreenCurve::BlendedCylinder(s.curvature, s.distance_m, s.arc_deg,
					s.flat_distance_m, s.height_m, shape_aspect);
				l.radius = b.radius_m;
				l.central_angle = b.central_angle_rad;
				const float yaw = follow ? 0.0f : an.yaw;
				l.pos[0] += b.centre_back_m * std::sin(yaw);
				l.pos[2] += b.centre_back_m * std::cos(yaw);
			}
			l.aspect_ratio = shape_aspect;
		}

		void PlaceQuad(Layer& l, const Screen& s, float aspect, bool crop, float crop_aspect, bool follow,
			const SeatRecenter::Anchor& an)
		{
			if (follow)
			{
				l.quat[0] = 0.0f; l.quat[1] = 0.0f; l.quat[2] = 0.0f; l.quat[3] = 1.0f;
				l.pos[0] = 0.0f; l.pos[1] = s.voffset_m + 0.0f; l.pos[2] = -s.distance_m;
			}
			else
			{
				const float kAnchorX = an.x, kAnchorY = an.y, kAnchorZ = an.z, kAnchorYaw = an.yaw;
				l.quat[0] = 0.0f; l.quat[1] = std::sin(kAnchorYaw * 0.5f); l.quat[2] = 0.0f; l.quat[3] = std::cos(kAnchorYaw * 0.5f);
				l.pos[0] = kAnchorX - s.distance_m * std::sin(kAnchorYaw);
				l.pos[1] = kAnchorY + s.voffset_m;
				l.pos[2] = kAnchorZ - s.distance_m * std::cos(kAnchorYaw);
			}
			if (crop)
			{
				const float mirror_width = s.height_m * aspect;
				l.quad_w = mirror_width * 1.0f;
				l.quad_h = l.quad_w / crop_aspect;
			}
			else
			{
				l.quad_w = s.height_m * aspect;
				l.quad_h = s.height_m;
			}
		}

		float PixelAspect(u32 w, u32 h) { return (h > 0) ? static_cast<float>(w) / static_cast<float>(h) : 1.0f; }
	}

	Plan Decide(const SeatInputs& in)
	{
		Plan p;
		if (in.image_w == 0 || in.image_h == 0)
			return p;
		const bool sbs = in.side_by_side && SeatCast::EyeWidth(in.image_w, true) > 0;
		const u32 eye_w = SeatCast::EyeWidth(in.image_w, sbs);
		const float frame_aspect = (in.display_aspect > 0.0f && std::isfinite(in.display_aspect)) ?
		                               in.display_aspect : PixelAspect(eye_w, in.image_h);
		p.stereo = sbs;
		p.count = sbs ? 2u : 1u;
		for (u32 e = 0; e < p.count; e++)
		{
			Layer& l = p.layers[e];
			l.eye = sbs ? static_cast<int>(e + 1) : 0;
			l.rect_x = (e == 0) ? 0 : static_cast<s32>(eye_w + 2 * SeatCast::kEyeGuardCols);
			l.rect_y = 0;
			l.rect_w = static_cast<s32>(eye_w);
			l.rect_h = static_cast<s32>(in.image_h);
		}

		const Screen& s = in.screen;
		if (!s.known)
		{
			p.aspect = frame_aspect;
			for (u32 e = 0; e < p.count; e++)
			{
				Layer& l = p.layers[e];
				l.pos[2] = -kOldDistanceM;
				l.quad_w = kOldHeightM * frame_aspect;
				l.quad_h = kOldHeightM;
			}
			return p;
		}

		const bool p1_curved = (s.primary_mode != ScreenCurve::Mode::Flat);
		const bool forced_projector = (s.force_fallback == ScreenCurve::Force::Projector);
		if (!p1_curved)
		{
			p.rule = ScreenCurve::Mode::Flat;
			p.shape = Shape::Quad;
			p.mode = ScreenCurve::Mode::Flat;
		}
		else if (in.seat_cylinder && !forced_projector)
		{
			p.rule = ScreenCurve::Mode::NativeCylinder;
			p.shape = Shape::Cylinder;
			p.mode = ScreenCurve::Mode::NativeCylinder;
		}
		else
		{
			p.rule = ScreenCurve::Mode::Projector;
			if (in.seat_projector)
			{
				p.shape = Shape::Projector;
				p.mode = ScreenCurve::Mode::Projector;
			}
			else
			{
				p.shape = Shape::Quad;
				p.mode = ScreenCurve::Mode::Flat;
				p.no_projector = true;
			}
		}
		p.follow_head = s.follow_head;
		const float screen_aspect = (s.aspect > 0.0f && std::isfinite(s.aspect)) ? s.aspect : frame_aspect;
		p.aspect = s.crop ? frame_aspect : screen_aspect;
		for (u32 e = 0; e < p.count; e++)
		{
			Layer& l = p.layers[e];
			if (p.shape == Shape::Quad)
				PlaceQuad(l, s, screen_aspect, s.crop, frame_aspect, s.follow_head, in.anchor);
			else
				PlaceCylinder(l, s, p.aspect, s.follow_head, in.anchor);
		}
		return p;
	}

	float ShownHeight(ScreenCurve::Mode mode, float height_m, float distance_m, float arc_deg, float aspect)
	{
		if (mode == ScreenCurve::Mode::Flat || !(aspect > 0.0f))
			return height_m;
		return distance_m * (arc_deg * (3.14159265f / 180.0f)) / aspect;
	}

	LineFacts PrimaryFacts(const Screen& s)
	{
		LineFacts f;
		f.mode = s.primary_mode;
		f.arc_deg = s.arc_deg;
		f.height_m = ShownHeight(s.primary_mode, s.height_m, s.distance_m, s.arc_deg, s.aspect);
		f.distance_m = s.distance_m;
		f.voffset_m = s.voffset_m;
		f.aspect = s.aspect;
		f.cylinder = s.primary_cylinder;
		f.curve_fallback = s.curve_fallback;
		f.force_fallback = s.force_fallback;
		f.stereo = s.primary_stereo;
		f.surface = s.primary_surface;
		return f;
	}

	LineFacts SeatFacts(const SeatInputs& in, const Plan& p)
	{
		LineFacts f;
		const Screen& s = in.screen;
		f.mode = p.mode;
		f.arc_deg = s.known ? s.arc_deg : 0.0f;
		f.distance_m = s.known ? s.distance_m : kOldDistanceM;
		f.voffset_m = s.known ? s.voffset_m : 0.0f;
		f.aspect = p.aspect;
		f.height_m = (p.count > 0 && p.shape == Shape::Quad) ? p.layers[0].quad_h :
		                                                        ShownHeight(p.mode, s.height_m, f.distance_m, f.arc_deg, p.aspect);
		f.cylinder = in.seat_cylinder;
		f.curve_fallback = s.curve_fallback;
		f.force_fallback = s.force_fallback;
		f.stereo = p.stereo;
		f.surface = (p.count == 0) ? Surface::None : (s.crop ? Surface::Split : Surface::Screen);
		return f;
	}

	bool ShowsSomething(const LineFacts& f)
	{
		return f.surface != Surface::None && f.aspect > 0.0f;
	}

	void FactsFromCylinder(LineFacts& f, float radius, float central_angle, float aspect_ratio, float offset_y)
	{
		f.arc_deg = central_angle * (180.0f / 3.14159265f);
		f.distance_m = radius;
		f.aspect = aspect_ratio;
		f.height_m = (aspect_ratio > 0.0f) ? radius * central_angle / aspect_ratio : 0.0f;
		f.voffset_m = offset_y;
	}

	void FactsFromQuad(LineFacts& f, float width, float height, float dx, float dy, float dz, float qx, float qy, float qz,
		float qw, float voffset)
	{
		f.height_m = height;
		f.aspect = (height > 0.0f) ? width / height : 0.0f;
		const float n = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
		const float ix = (n > 0.0f) ? -qx / n : 0.0f, iy = (n > 0.0f) ? -qy / n : 0.0f, iz = (n > 0.0f) ? -qz / n : 0.0f;
		const float iw = (n > 0.0f) ? qw / n : 1.0f;
		const float vx = dx, vy = dy - voffset, vz = dz;
		const float tx = 2.0f * (iy * vz - iz * vy), ty = 2.0f * (iz * vx - ix * vz), tz = 2.0f * (ix * vy - iy * vx);
		const float ly = vy + iw * ty + (iz * tx - ix * tz);
		const float lz = vz + iw * tz + (ix * ty - iy * tx);
		f.distance_m = -lz;
		f.voffset_m = voffset + ly;
	}

	const char* SurfaceName(Surface s)
	{
		switch (s)
		{
			case Surface::Screen: return "the screen";
			case Surface::Split: return "the split";
			case Surface::WorldProjection: return "world projection";
			case Surface::None:
			default: return "nothing";
		}
	}

	std::string FormatLine(const char* who, const LineFacts& f)
	{
		char buf[512];
		std::snprintf(buf, sizeof(buf),
			"%s shows %s (arc %.0f deg, height %.2f m, distance %.2f m, offset %.2f m, aspect %.3f; cylinder layer %s; "
			"curveFallback=%s, forceFallback=%s), %s, on %s.",
			who ? who : "?", ScreenCurve::ModeName(f.mode), f.arc_deg, f.height_m, f.distance_m, f.voffset_m, f.aspect,
			f.cylinder ? "advertised" : "not advertised", ScreenCurve::FallbackName(f.curve_fallback),
			ScreenCurve::ForceName(f.force_fallback), f.stereo ? "stereo" : "mono", SurfaceName(f.surface));
		return std::string(buf);
	}
}
