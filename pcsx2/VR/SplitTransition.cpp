// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/SplitTransition.h"

namespace VR::SplitTransition
{
	Choice Choose(const char* name, double duration_s, u32 features)
	{
		Choice c;
		sk_trans_select(name, features, &c.sk);
		c.duration_s = (c.sk.kind->default_duration_s > 0.0) ? duration_s : 0.0;
		return c;
	}

	Plan Step(Clock& clock, const Choice& choice, const Frame& f)
	{
		Plan p;
		if (!f.split_active)
		{
			clock.split = false;
			p.path = Path::Whole;
			return p;
		}
		if (!clock.split)
		{
			clock.split = true;
			clock.edge_ns = f.now_ns;
		}
		p.path = Path::Split;
		if (!f.can_transition)
			return p;
		sk_trans_in in{};
		in.struct_size = sizeof(sk_trans_in);
		const s64 dt = f.now_ns - clock.edge_ns;
		in.t_s = dt > 0 ? static_cast<double>(dt) / 1e9 : 0.0;
		in.duration_s = choice.duration_s;
		in.from = f.from;
		in.to = f.to;
		in.n_others = f.n_others;
		for (int i = 0; i < f.n_others && i < SK_TRANS_MAX_OTHERS; i++)
			in.others[i] = f.others[i];
		in.from_height_m = f.from_height_m;
		in.card_distance_m = 0.0;
		in.seat = f.seat;
		in.card_player = 0;
		in.features = 0;
		in.start_edge = SK_TRANS_EDGE_DEBOUNCED;
		in.aborted = 0;
		p.out.struct_size = sizeof(sk_trans_out);
		if (!sk_trans_eval(&choice.sk, &in, &p.out))
			return p;
		if (!p.out.done)
			p.path = Path::Transition;
		return p;
	}

	CropPx ViewportCrop(float rect_x, float rect_y, float rect_w, float rect_h, s32 full_w, s32 full_h)
	{
		CropPx c;
		c.x = static_cast<s32>(rect_x * full_w);
		c.y = static_cast<s32>(rect_y * full_h);
		c.w = static_cast<s32>(rect_w * full_w);
		c.h = static_cast<s32>(rect_h * full_h);
		c.x += 1;
		c.y += 1;
		c.w -= 2;
		c.h -= 2;
		c.ok = !(c.w < 2 || c.h < 2);
		return c;
	}

	CropPx SplitLayerCrop(const SplitState::Snapshot& snap, int viewport, bool projector, FramePx proj_frame, FramePx swapchain)
	{
		const s32 full_w = static_cast<s32>(projector ? proj_frame.w : swapchain.w);
		const s32 full_h = static_cast<s32>(projector ? proj_frame.h : swapchain.h);
		return ViewportCrop(snap.rect_x[viewport],
			snap.rect_y[viewport], snap.rect_w[viewport], snap.rect_h[viewport], full_w, full_h);
	}

	Frame MakeFrame(const SplitState::Snapshot& snap, const FrameIn& in)
	{
		const bool projector = in.projector;
		Frame f;
		f.split_active = snap.split_active;
		f.now_ns = in.now_ns;
		f.can_transition = !projector;
		if (snap.split_active && !projector)
		{
			const s32 tx_full_w = static_cast<s32>(in.swapchain.w);
			const s32 tx_full_h = static_cast<s32>(in.swapchain.h);
			const int local_vp = snap.local_view < 2 ? snap.local_view : 0;
			const CropPx own = ViewportCrop(snap.rect_x[local_vp],
				snap.rect_y[local_vp], snap.rect_w[local_vp], snap.rect_h[local_vp], tx_full_w, tx_full_h);
			f.from = {{0.0, 0.0, static_cast<double>(tx_full_w), static_cast<double>(tx_full_h)}, in.aspect};
			f.to = {{static_cast<double>(own.x), static_cast<double>(own.y), static_cast<double>(own.w),
						static_cast<double>(own.h)},
				own.ok ? static_cast<double>(own.w) / static_cast<double>(own.h) : static_cast<double>(in.aspect)};
			const int other_vp = 1 - local_vp;
			const CropPx oth = ViewportCrop(snap.rect_x[other_vp],
				snap.rect_y[other_vp], snap.rect_w[other_vp], snap.rect_h[other_vp], tx_full_w, tx_full_h);
			if (snap.mode != 2 && oth.ok)
			{
				f.n_others = 1;
				f.others[0] = {{static_cast<double>(oth.x), static_cast<double>(oth.y), static_cast<double>(oth.w),
								   static_cast<double>(oth.h)},
					static_cast<double>(oth.w) / static_cast<double>(oth.h)};
			}
			f.from_height_m = in.curved_geometry ?
				sk_trans_cylinder_height(in.distance_m, in.arc_deg * (3.14159265 / 180.0), in.aspect) :
				static_cast<double>(in.height_m);
			f.seat = 1;
			if (!own.ok)
				f.can_transition = false;
		}
		return f;
	}

	CropPx SplitLayerCropOf(const SplitState::Snapshot& snap, int viewport, const LayerBuild& b)
	{
		return SplitLayerCrop(snap, viewport, b.projector, b.proj_frame, b.swapchain);
	}

	FrameIn FrameInOf(const LayerBuild& b, s64 now_ns)
	{
		FrameIn in;
		in.now_ns = now_ns;
		in.projector = b.projector;
		in.swapchain = b.swapchain;
		in.aspect = b.reference.aspect;
		in.curved_geometry = b.reference.curved;
		in.distance_m = b.reference.distance_m;
		in.arc_deg = b.fitted.arc_deg;
		in.height_m = b.fitted.height_m;
		return in;
	}

	ViewportChoice ChooseViewportDraw(const Plan& plan, int viewport, int local_view)
	{
		ViewportChoice c;
		c.viewport = viewport;
		if (plan.path != Path::Transition)
			c.draw = ViewportDraw::SplitLayer;
		else if (viewport != local_view)
			c.draw = ViewportDraw::Nothing;
		else
			c.draw = ViewportDraw::TransitionLayers;
		return c;
	}
}
