// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/PredictGuard.h"

#include <openxr/openxr.h>

#include <vector>

namespace VR::XRExtensions
{
	inline constexpr const char* kVulkanEnable2 = "XR_KHR_vulkan_enable2";
	inline constexpr const char* kVulkanEnable = "XR_KHR_vulkan_enable";
	inline constexpr const char* kFrameController = "XR_VALVE_frame_controller_interaction";
	inline constexpr const char* kRuntimeClock = PredictGuard::kClockExtension;

	struct Offered
	{
		bool vulkan_enable2 = false;
		bool cylinder = false;
		bool hand_tracking = false;
		bool frame_controller = false;
		bool hand_interaction = false;
		bool runtime_clock = false;
		bool color_scale_bias = false;
	};

	inline std::vector<const char*> ToEnable(const Offered& o)
	{
		std::vector<const char*> out;
		out.push_back(o.vulkan_enable2 ? kVulkanEnable2 : kVulkanEnable);
		if (o.cylinder)
			out.push_back(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
		if (o.hand_tracking)
			out.push_back(XR_EXT_HAND_TRACKING_EXTENSION_NAME);
		if (o.frame_controller)
			out.push_back(kFrameController);
		if (o.hand_interaction)
			out.push_back(XR_EXT_HAND_INTERACTION_EXTENSION_NAME);
		if (o.runtime_clock)
			out.push_back(kRuntimeClock);
		if (o.color_scale_bias)
			out.push_back(XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME);
		return out;
	}
}
