// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Defs.h"
#include "VR/DisplayFit.h"
#include "VR/SplitState.h"

#include "seatkit/sk_transition.h"

namespace VR::SplitTransition
{
	inline constexpr const char* kKindKey = "SplitTransition";
	inline constexpr const char* kSecondsKey = "SplitTransitionSeconds";

	struct Choice
	{
		sk_trans_choice sk{};
		double duration_s = 0.0;
	};

	Choice Choose(const char* name, double duration_s, u32 features);

	enum class Path : u8
	{
		Whole,
		Split,
		Transition,
	};

	inline Path OldPath(bool split_active) { return split_active ? Path::Split : Path::Whole; }

	struct Clock
	{
		bool split = false;
		s64 edge_ns = 0;
	};

	struct Frame
	{
		bool split_active = false;
		s64 now_ns = 0;
		bool can_transition = false;
		sk_trans_screen from{};
		sk_trans_screen to{};
		int n_others = 0;
		sk_trans_screen others[SK_TRANS_MAX_OTHERS]{};
		double from_height_m = 0.0;
		int seat = 1;
	};

	struct Plan
	{
		Path path = Path::Whole;
		sk_trans_out out{};
	};

	Plan Step(Clock& clock, const Choice& choice, const Frame& f);

	struct CropPx
	{
		s32 x = 0, y = 0, w = 0, h = 0;
		bool ok = false;
	};
	CropPx ViewportCrop(float rect_x, float rect_y, float rect_w, float rect_h, s32 full_w, s32 full_h);

	struct FramePx
	{
		u32 w = 0, h = 0;
	};

	CropPx SplitLayerCrop(const SplitState::Snapshot& snap, int viewport, bool projector, FramePx proj_frame, FramePx swapchain);

	struct FrameIn
	{
		s64 now_ns = 0;
		bool projector = false;
		FramePx swapchain;
		float aspect = 1.0f;
		bool curved_geometry = false;
		float distance_m = 0.0f;
		float arc_deg = 0.0f;
		float height_m = 0.0f;
	};

	Frame MakeFrame(const SplitState::Snapshot& snap, const FrameIn& in);

	struct LayerBuild
	{
		bool projector = false;
		FramePx proj_frame;
		FramePx swapchain;
		DisplayFit::Screen reference;
		DisplayFit::Screen fitted;
	};
	template <class State>
	LayerBuild LayerBuildOf(const State& s, bool projector, const DisplayFit::Screen& reference, const DisplayFit::Fit& fit)
	{
		LayerBuild b;
		b.projector = projector;
		b.proj_frame = {.w = s.proj_frame_w, .h = s.proj_frame_h};
		b.swapchain = {.w = s.swapchain_width, .h = s.swapchain_height};
		b.reference = reference;
		b.fitted = DisplayFit::Apply(reference, fit);
		return b;
	}

	CropPx SplitLayerCropOf(const SplitState::Snapshot& snap, int viewport, const LayerBuild& b);

	FrameIn FrameInOf(const LayerBuild& b, s64 now_ns);

	enum class ViewportDraw : u8
	{
		SplitLayer,
		TransitionLayers,
		Nothing,
	};
	struct ViewportChoice
	{
		ViewportDraw draw = ViewportDraw::Nothing;
		int viewport = 0;
	};
	ViewportChoice ChooseViewportDraw(const Plan& plan, int viewport, int local_view);

	template <class SplitFn, class TxFn>
	void DrawViewport(const Plan& plan, const SplitState::Snapshot& snap, int viewport, SplitFn&& split_layer, TxFn&& tx_layers)
	{
		const ViewportChoice c = ChooseViewportDraw(plan, viewport, snap.local_view);
		if (c.draw == ViewportDraw::SplitLayer)
			split_layer(c.viewport);
		else if (c.draw == ViewportDraw::TransitionLayers)
			tx_layers();
	}
}
