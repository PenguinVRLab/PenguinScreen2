// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/XRSwapchainFormat.h"

#include <cstdio>
#include <cstring>

namespace VR::XRSwapchainFormat
{
	bool HostIsLittleEndian() { return sk_host_is_little_endian() != 0; }

	Choice Choose(const int64_t* offered, size_t count, bool prefer_unorm, bool little_endian)
	{
		const sk_xrformat_choice k = sk_xrformat_choose(offered, count, prefer_unorm ? 1 : 0, little_endian ? 1 : 0);
		Choice c;
		c.format = k.format;
		c.rung = static_cast<Rung>(k.rung);
		c.srgb = k.srgb != 0;
		c.shader_encode_would_help = k.shader_encode_would_help != 0;
		return c;
	}

	const char* FormatName(int64_t format, char* buffer, size_t buffer_size)
	{
		return sk_xrformat_name(format, buffer, buffer_size);
	}

	const char* RungName(Rung rung) { return sk_xrformat_rung_name(static_cast<sk_rung>(rung)); }
}

