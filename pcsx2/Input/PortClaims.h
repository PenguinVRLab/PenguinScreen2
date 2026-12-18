// SPDX-FileCopyrightText: 2026 Patrick Carey
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Defs.h"

#include <array>

class SettingsInterface;
struct Pcsx2Config;

namespace Pad
{
	enum class ControllerType : u8;
}

namespace PortClaims
{
	static constexpr u32 NUM_PADS = 2;
	static constexpr u32 NUM_USB_PORTS = 2;

	struct PadClaim
	{
		bool claimed = false;
		Pad::ControllerType type{};

		bool operator==(const PadClaim&) const = default;
	};

	struct USBClaim
	{
		bool claimed = false;
		s32 device_type = -1;
		u32 device_subtype = 0;

		bool operator==(const USBClaim&) const = default;
	};

	struct Claims
	{
		std::array<PadClaim, NUM_PADS> pads;
		std::array<USBClaim, NUM_USB_PORTS> usb;

		bool operator==(const Claims&) const = default;
	};

	const Claims& Get();

	bool Set(const Claims& claims);

	void Clear();

	bool IsPadClaimed(u32 unified_slot);
	bool IsUSBPortClaimed(u32 port);

	SettingsInterface& NoSettings();

	void ApplyToConfig(Pcsx2Config& config);

	void ReleaseChangedPorts(const Claims& before, const Claims& after);
}
