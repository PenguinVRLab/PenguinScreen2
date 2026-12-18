// SPDX-FileCopyrightText: 2026 Patrick Carey
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "seatkit/sk_tier.h"

#include <cstdio>
#include <string>

namespace VR::SplitTier
{
	struct Inputs
	{
		int seat = 1;
		bool split_active = false;
		bool has_view = true;
		bool player1_chose_curved = false;
		bool seat_can_curve = false;
	};

	inline sk_tier_inputs SeatKitInputsOf(const Inputs& in)
	{
		sk_tier_inputs t = {};
		t.struct_size = sizeof(t);
		t.mode = SK_MODE_SPLIT;
		t.seat = in.seat;
		t.split_active = in.split_active ? 1 : 0;
		t.has_view = in.has_view ? 1 : 0;
		t.player_has_camera_lever = 0;
		t.player_has_fov_lever = 0;
		t.head_pose_valid = 0;
		t.curved_available = (in.player1_chose_curved && in.seat_can_curve) ? 1 : 0;
		return t;
	}

	inline sk_tier Choose(const Inputs& in)
	{
		const sk_tier_inputs t = SeatKitInputsOf(in);
		return sk_tier_choose(&t);
	}

	inline bool DrawsCurved(sk_tier t) { return t == SK_TIER_CURVED; }

	inline std::string Line(int seat, sk_tier t, bool player1_chose_curved)
	{
		char buf[96];
		std::snprintf(buf, sizeof(buf), "(VR) SeatTier: seat %d tier %s (player 1 shape %s)", seat, sk_tier_name(t),
			player1_chose_curved ? "curved" : "flat");
		return std::string(buf);
	}

	struct ChangeLog
	{
		int last_tier[5] = {-1, -1, -1, -1, -1};
		int last_shape[5] = {-1, -1, -1, -1, -1};

		bool Changed(int seat, sk_tier t, bool player1_chose_curved)
		{
			if (seat < 1 || seat > 4)
				return false;
			const int shape = player1_chose_curved ? 1 : 0;
			if (last_tier[seat] == static_cast<int>(t) && last_shape[seat] == shape)
				return false;
			last_tier[seat] = static_cast<int>(t);
			last_shape[seat] = shape;
			return true;
		}

		void Reset()
		{
			for (int i = 0; i < 5; i++)
			{
				last_tier[i] = -1;
				last_shape[i] = -1;
			}
		}
	};
}
