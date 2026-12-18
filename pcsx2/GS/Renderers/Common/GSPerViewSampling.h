// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include <cstdint>

namespace GSPerViewSampling
{
	struct Inputs
	{
		bool multiview = false;
		bool feedback_loop_layout = false;
		std::uint32_t tex_layers = 0;
		std::uint32_t rt_layers = 0;
		std::uint32_t ds_layers = 0;
		bool color_rov = false;
		bool depth_rov = false;
	};

	struct Bits
	{
		bool tex = false;
		bool rt = false;
		bool depth = false;

		constexpr bool operator==(const Bits& o) const { return tex == o.tex && rt == o.rt && depth == o.depth; }
		constexpr bool operator!=(const Bits& o) const { return !(*this == o); }
	};

	constexpr Bits Decide(const Inputs& in)
	{
		Bits b;
		b.tex = in.multiview && in.tex_layers > 1;
		b.rt = in.feedback_loop_layout && in.multiview && in.rt_layers > 1 && !in.color_rov;
		b.depth = in.feedback_loop_layout && in.multiview && in.ds_layers > 1 && !in.depth_rov;
		return b;
	}

	template <typename PS>
	constexpr void Apply(PS& ps, const Bits& b)
	{
		ps.tex_in_array = b.tex;
		ps.rt_in_array = b.rt;
		ps.depth_in_array = b.depth;
	}

	template <typename PS>
	constexpr Bits Of(const PS& ps)
	{
		Bits b;
		b.tex = ps.tex_in_array != 0;
		b.rt = ps.rt_in_array != 0;
		b.depth = ps.depth_in_array != 0;
		return b;
	}

	template <typename PS>
	constexpr PS AlphaSecondPass(const PS& from_config, const Bits& bound)
	{
		PS ps = from_config;
		Apply(ps, bound);
		return ps;
	}

	template <typename PS>
	constexpr PS AlphaSecondPass(const PS& from_config, const PS& first_pass)
	{
		return AlphaSecondPass(from_config, Of(first_pass));
	}

	template <typename Config, typename Device>
	constexpr Inputs FactsOf(const Config& config, const Device& device)
	{
		Inputs in;
		in.multiview = (config.rt && config.rt->GetArrayLayers() > 1) || (config.ds && config.ds->GetArrayLayers() > 1);
		in.feedback_loop_layout = device.UseFeedbackLoopLayout();
		in.tex_layers = config.tex ? config.tex->GetArrayLayers() : 0;
		in.rt_layers = config.rt ? config.rt->GetArrayLayers() : 0;
		in.ds_layers = config.ds ? config.ds->GetArrayLayers() : 0;
		in.color_rov = config.ps.HasColorROV();
		in.depth_rov = config.ps.HasDepthROV();
		return in;
	}

	constexpr Bits Stale(const Bits& before, const Bits& now)
	{
		return Bits{before.tex != now.tex, before.rt != now.rt, before.depth != now.depth};
	}
}
