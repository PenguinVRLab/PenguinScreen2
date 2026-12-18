// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/SeatProjector.h"
#include "VR/SeatCast.h"
#include "seatkit/sk_seatproj_spv.h"

namespace VR::SeatProjector
{
	void ViewsFromLocated(const float orientation[2][4], const float position[2][3], const float fov[2][4], View out[2])
	{
		for (int e = 0; e < 2; e++)
		{
			out[e].pose.orientation = {orientation[e][0], orientation[e][1], orientation[e][2], orientation[e][3]};
			out[e].pose.position = {position[e][0], position[e][1], position[e][2]};
			out[e].fov = {fov[e][0], fov[e][1], fov[e][2], fov[e][3]};
		}
	}

	void KeepOrAdopt(View kept[2], const View drawn[2], bool released)
	{
		if (!released)
			return;
		kept[0] = drawn[0];
		kept[1] = drawn[1];
	}

	vrsp_cylinder ToCylinder(const SeatScreen::Layer& l)
	{
		vrsp_cylinder c;
		c.pose.orientation = {l.quat[0], l.quat[1], l.quat[2], l.quat[3]};
		c.pose.position = {l.pos[0], l.pos[1], l.pos[2]};
		c.radius = l.radius;
		c.central_angle = l.central_angle;
		c.aspect_ratio = l.aspect_ratio;
		c.eye_mask = (l.eye == 1) ? 1u : (l.eye == 2) ? 2u : 3u;
		c.source = (l.eye == 2) ? 1 : 0;
		return c;
	}

	Plan Build(const SeatScreen::Plan& screen, u32 image_w, u32 image_h, const View views[2], int sc_w, int sc_h)
	{
		Plan p;
		vrsp_list_clear(&p.list);
		if (image_w == 0 || image_h == 0 || screen.count == 0 || sc_w <= 0 || sc_h <= 0)
			return p;
		if (screen.stereo && SeatCast::EyeWidth(image_w, true) > 0)
		{
			const s32 eye_w = static_cast<s32>(SeatCast::EyeWidth(image_w, true));
			p.source_count = 2;
			p.sources[0] = {0, 0, eye_w, static_cast<s32>(image_h)};
			p.sources[1] = {eye_w + 2 * static_cast<s32>(SeatCast::kEyeGuardCols), 0, eye_w, static_cast<s32>(image_h)};
		}
		else
		{
			p.source_count = 1;
			p.sources[0] = {0, 0, static_cast<s32>(image_w), static_cast<s32>(image_h)};
		}
		for (u32 i = 0; i < screen.count && i < 2; i++)
		{
			const vrsp_cylinder c = ToCylinder(screen.layers[i]);
			const int err = vrsp_list_add(&p.list, &c);
			if (err != VRSP_OK && p.list_error == VRSP_OK)
				p.list_error = err;
		}
		for (int eye = 0; eye < 2; eye++)
		{
			Eye& e = p.eyes[eye];
			e.declared = views[eye].fov;
			e.rect = {0, 0, sc_w, sc_h};
			if (vrsp_pack_eye(&p.list, eye, &views[eye].pose, &e.declared, e.rect, &e.u) == VRSP_OK)
				e.draw = (e.u.meta[1] > 0);
		}
		return p;
	}

	StageWords PipelineStageWords(int stage)
	{
		const u32* spv[2] = {sk_seatproj_vert_spv, sk_seatproj_frag_spv};
		const size_t spv_words[2] = {SK_SEATPROJ_VERT_SPV_WORDS, SK_SEATPROJ_FRAG_SPV_WORDS};
		if (stage != kVertexStage && stage != kFragmentStage)
			return {};
		return {spv[stage], spv_words[stage]};
	}
}
