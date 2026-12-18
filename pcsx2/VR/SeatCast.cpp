// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/SeatCast.h"

#include "common/Console.h"
#include "seatkit/sk_mailbox.h"
#include "common/Image.h"

#include <atomic>
#include <thread>

#include <cstring>
#include <type_traits>
#include <vector>

namespace VR::SeatCast
{
	namespace
	{
		struct Meta
		{
			Layout layout;
			SeatScreen::Screen screen;
		};
		static_assert(sizeof(Meta) <= SK_FRAME_META_MAX);
		static_assert(std::is_trivially_copyable_v<Meta>);
		static_assert(kMaxFrameBytes == SK_MAX_SEAT_FRAME_BYTES);
	}

	bool Publish(const void* pixels, u32 width, u32 height, u32 stride, Layout layout, float display_aspect,
		const SeatScreen::Screen& screen)
	{
		if (!pixels || !width || !height)
			return false;
		const Meta meta{layout, screen};
		sk_frame d = {};
		d.struct_size = sizeof(d);
		d.width = width;
		d.height = height;
		d.stride = stride;
		d.pixel_layout = (layout == Layout::SideBySide) ? SK_PIXELS_SIDE_BY_SIDE : SK_PIXELS_MONO;
		d.display_aspect = display_aspect;
		d.meta = &meta;
		d.meta_size = sizeof(meta);
		return sk_mailbox_publish(SK_BOX_SHARED, &d, pixels) != 0;
	}

	bool ConsumeLatest(int seat, u64 last_seq, u8* dst, size_t dst_size, Frame* out)
	{
		sk_frame f = {};
		if (!sk_mailbox_acquire(SK_BOX_SHARED, seat, last_seq, &f))
			return false;
		const size_t bytes = static_cast<size_t>(f.stride) * f.height;
		const bool fits = f.pixels && f.meta && f.meta_size == sizeof(Meta) && bytes <= dst_size;
		if (fits)
		{
			std::memcpy(dst, f.pixels, bytes);
			Meta meta;
			std::memcpy(&meta, f.meta, sizeof(meta));
			*out = Frame{};
			out->width = f.width;
			out->height = f.height;
			out->stride = f.stride;
			out->seq = f.seq;
			out->pixels = dst;
			out->layout = meta.layout;
			out->display_aspect = f.display_aspect;
			out->screen = meta.screen;
		}
		sk_mailbox_release(SK_BOX_SHARED, seat);
		return fits;
	}


	void Shutdown()
	{
		sk_mailbox_clear(-1);
	}
}
