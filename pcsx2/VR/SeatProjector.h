// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Defs.h"
#include "VR/SeatScreen.h"
#include "VR/screenproj/vr_screen_projector.h"

#include <cstddef>

namespace VR::SeatProjector
{
	struct View
	{
		vrsp_pose pose{};
		vrsp_fov fov{};
	};

	struct Source
	{
		s32 x = 0, y = 0, w = 0, h = 0;
	};

	struct Eye
	{
		bool draw = false;
		vrsp_eye_uniforms u{};
		vrsp_rect rect{};
		vrsp_fov declared{};
	};

	struct Plan
	{
		u32 source_count = 0;
		Source sources[2];
		vrsp_cylinder_list list{};
		int list_error = VRSP_OK;
		Eye eyes[2];
	};

	void ViewsFromLocated(const float orientation[2][4], const float position[2][3], const float fov[2][4], View out[2]);

	void KeepOrAdopt(View kept[2], const View drawn[2], bool released);

	vrsp_cylinder ToCylinder(const SeatScreen::Layer& l);

	Plan Build(const SeatScreen::Plan& screen, u32 image_w, u32 image_h, const View views[2], int sc_w, int sc_h);

	inline constexpr int kVertexStage = 0;
	inline constexpr int kFragmentStage = 1;

	struct StageWords
	{
		const u32* words = nullptr;
		size_t n_words = 0;
	};

	StageWords PipelineStageWords(int stage);

	inline constexpr u32 kVkVertexStageBit = 0x00000001u;
	inline constexpr u32 kVkFragmentStageBit = 0x00000010u;

	struct PipelineStage
	{
		int slot = 0;
		u32 vk_stage_bit = 0;
		StageWords words;
	};

	template <class Fn>
	void ForEachPipelineStage(Fn&& fn)
	{
		fn(PipelineStage{kVertexStage, kVkVertexStageBit, PipelineStageWords(kVertexStage)});
		fn(PipelineStage{kFragmentStage, kVkFragmentStageBit, PipelineStageWords(kFragmentStage)});
	}

	template <class ModuleInfo, class Module, class StageInfo, class CreateFn>
	void MakePipelineStages(const ModuleInfo& module_info, Module (&mods)[2], StageInfo (&stages)[2], CreateFn&& create)
	{
		ForEachPipelineStage([&](const PipelineStage& ps) {
			ModuleInfo mi = module_info;
			mi.codeSize = ps.words.n_words * sizeof(u32);
			mi.pCode = ps.words.words;
			if (!create(mi, &mods[ps.slot]))
				mods[ps.slot] = Module{};
			stages[ps.slot].stage = static_cast<decltype(stages[ps.slot].stage)>(ps.vk_stage_bit);
			stages[ps.slot].module = mods[ps.slot];
			stages[ps.slot].pName = "main";
		});
	}
}
