// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Defs.h"
#include "VR/SeatCast.h"

#include <cstddef>
#include <string>

namespace VR::SeatCastSource
{
	enum class Kind : u8
	{
		None,
		WholeMono,
		WholeStereo,
		Crop,
	};

	enum class Why : u8
	{
		Sent,
		NotArmed,
		NoGame,
		NoFrame,
		EmptyCrop,
	};

	struct Rect
	{
		s32 x0 = 0;
		s32 y0 = 0;
		s32 x1 = 0;
		s32 y1 = 0;
		s32 Width() const { return x1 - x0; }
		s32 Height() const { return y1 - y0; }
		bool operator==(const Rect& o) const { return x0 == o.x0 && y0 == o.y0 && x1 == o.x1 && y1 == o.y1; }
	};

	struct Inputs
	{
		bool cast_armed = false;
		bool game_running = false;
		bool has_frame = false;
		u32 frame_w = 0;
		u32 frame_h = 0;
		bool layered = false;
		bool split_active = false;
		bool split_stereo_on = true;
		u8 local_view = 0;
		u8 views = 2;
		float rect_x[4] = {0.0f, 0.0f, 0.0f, 0.0f};
		float rect_y[4] = {0.0f, 0.0f, 0.0f, 0.0f};
		float rect_w[4] = {1.0f, 1.0f, 1.0f, 1.0f};
		float rect_h[4] = {1.0f, 1.0f, 1.0f, 1.0f};
		u32 seat_mask = 1u << 2;
		size_t budget_bytes = 0;
		bool has_seat_players = false;
		s8 player_of_seat[5] = {-1, -1, -1, -1, -1};
		u8 cast_seat = 2;
		float screen_aspect = 0.0f;
		u32 max_eye_w = SeatCast::kMaxWidth;
		u32 max_eye_h = SeatCast::kMaxHeight;
		u32 max_target_w = 0;
		u32 view_w = 0;
		u32 view_h = 0;
	};

	struct Plan
	{
		Kind kind = Kind::None;
		Why why = Why::NotArmed;
		u32 eyes = 0;
		u32 eye_w = 0;
		u32 eye_h = 0;
		u32 target_w = 0;
		u32 target_h = 0;
		u32 layer[2] = {0, 0};
		Rect src[2];
		float srcf[2][4] = {};
		Rect dst[2];
		Rect guard_src[2];
		Rect guard_dst[2];
		u32 guard_layer[2] = {0, 0};
		u8 viewport = 0;
		bool seat_capped = false;
		float display_aspect = 0.0f;
	};

	Plan Decide(const Inputs& in);

	struct Stretch
	{
		u32 layer = 0;
		Rect src;
		Rect dst;
		float f[4] = {};
	};
	u32 Stretches(const Plan& p, Stretch out[4]);

	enum class SeatWhy : u8
	{
		Sent,
		NotArmed,
		NoView,
		EmptyCrop,
		Other,
	};
	struct SeatPart
	{
		Kind kind = Kind::None;
		SeatWhy why = SeatWhy::NotArmed;
		u32 eyes = 0;
		u32 eye_w = 0, eye_h = 0;
		Rect in_target;
		u8 viewport = 0;
		bool seat_capped = false;
		bool budget_capped = false;
		float display_aspect = 0.0f;
	};
	struct SeatsPlan
	{
		u32 pictures = 0;
		bool shared = false;
		Why why0 = Why::NotArmed;
		u32 target_w = 0, target_h = 0;
		u32 n_stretch = 0;
		Stretch stretch[12];
		SeatPart part[5];
	};
	SeatsPlan DecideSeats(const Inputs& in);
	std::string SeatsPlanLine(const SeatsPlan& p, u32 seat_mask, u32 views);
	size_t DefaultBudgetBytes();

	void FitToCap(u32 w, u32 h, u32 max_w, u32 max_h, u32* out_w, u32* out_h);

	const char* KindName(Kind k);

	const char* WhyName(Why w);
}
