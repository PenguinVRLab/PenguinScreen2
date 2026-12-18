// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Defs.h"
#include "VR/SeatScreen.h"

#include <cstddef>
#include <string>
#include <vector>

namespace VR::SeatCast
{
	static constexpr u32 kMaxWidth = 1280;
	static constexpr u32 kMaxHeight = 2048;
	static constexpr u32 kEyeGuardCols = 1;
	constexpr u32 EyeWidth(u32 image_w, bool side_by_side)
	{
		return !side_by_side ? image_w : (image_w > 2 * kEyeGuardCols ? (image_w - 2 * kEyeGuardCols) / 2 : 0);
	}
	static constexpr size_t kMaxFrameBytes = static_cast<size_t>(kMaxWidth * 2 + 2 * kEyeGuardCols + 64) * 4 * kMaxHeight;

	enum class Layout : u8
	{
		Mono,
		SideBySide,
	};

	struct Frame
	{
		u32 width = 0;
		u32 height = 0;
		u32 stride = 0;
		u64 seq = 0;
		const u8* pixels = nullptr;
		Layout layout = Layout::Mono;
		float display_aspect = 0.0f;
		SeatScreen::Screen screen;
	};

#ifdef ENABLE_VR_SEATS
	bool Publish(const void* pixels, u32 width, u32 height, u32 stride, Layout layout, float display_aspect,
		const SeatScreen::Screen& screen);

	bool ConsumeLatest(int seat, u64 last_seq, u8* dst, size_t dst_size, Frame* out);

	void Shutdown();

#else
	inline bool Publish(const void*, u32, u32, u32, Layout, float, const SeatScreen::Screen&) { return false; }
	inline bool ConsumeLatest(int, u64, u8*, size_t, Frame*) { return false; }
	inline void Shutdown() {}
#endif
}
