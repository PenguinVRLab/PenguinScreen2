// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Defs.h"

struct sk_layout_rows;
namespace VR::ProfileDB
{
	struct SplitParams;
}

namespace VR::SplitState
{
	struct Snapshot
	{
		bool split_active = false;
		u8 views = 2;
		float rect_x[4] = {0.0f, 0.0f, 0.0f, 0.0f};
		float rect_y[4] = {0.0f, 0.0f, 0.0f, 0.0f};
		float rect_w[4] = {1.0f, 1.0f, 1.0f, 1.0f};
		float rect_h[4] = {1.0f, 1.0f, 1.0f, 1.0f};
		u8 local_view = 0;
		u8 local_pad_port = 0;
		u8 mode = 0;
		float side_scale = 0.4f;
		float side_angle_deg = 35.0f;
		bool stereo_on = true;
	};

	void Apply();

	void InvalidateMemo();

	Snapshot Get();

	Snapshot SnapshotFor(const ProfileDB::SplitParams& sp, int row);
	bool RowsOf(const ProfileDB::SplitParams& sp, sk_layout_rows* out);

	bool Active();

	float SepScale();
}
