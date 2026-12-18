// SPDX-FileCopyrightText: 2026 Patrick Carey
// SPDX-License-Identifier: GPL-3.0+

#include "Input/PortClaims.h"

#include "Config.h"
#include "Input/InputManager.h"
#include "SIO/Pad/Pad.h"
#include "SIO/Pad/PadBase.h"
#include "USB/USB.h"

#include "common/MemorySettingsInterface.h"

static_assert(PortClaims::NUM_USB_PORTS == USB::NUM_PORTS);
static_assert(PortClaims::NUM_PADS <= Pad::NUM_CONTROLLER_PORTS);

static PortClaims::Claims s_claims;

static bool IsHeldInput(InputBindingInfo::Type type)
{
	return (type == InputBindingInfo::Type::Button || type == InputBindingInfo::Type::Axis || type == InputBindingInfo::Type::HalfAxis);
}

const PortClaims::Claims& PortClaims::Get()
{
	return s_claims;
}

bool PortClaims::Set(const Claims& claims)
{
	if (s_claims == claims)
		return false;

	s_claims = claims;
	return true;
}

void PortClaims::Clear()
{
	s_claims = {};
}

bool PortClaims::IsPadClaimed(u32 unified_slot)
{
	return (unified_slot < NUM_PADS && s_claims.pads[unified_slot].claimed);
}

bool PortClaims::IsUSBPortClaimed(u32 port)
{
	return (port < NUM_USB_PORTS && s_claims.usb[port].claimed);
}

SettingsInterface& PortClaims::NoSettings()
{
	static MemorySettingsInterface s_none;
	return s_none;
}

void PortClaims::ApplyToConfig(Pcsx2Config& config)
{
	for (u32 i = 0; i < NUM_PADS; i++)
	{
		if (IsPadClaimed(i))
			config.Pad.Ports[i].Type = s_claims.pads[i].type;
	}

	if (IsPadClaimed(0))
		config.Pad.MultitapPort0_Enabled = false;
	if (IsPadClaimed(1))
		config.Pad.MultitapPort1_Enabled = false;

	for (u32 i = 0; i < NUM_USB_PORTS; i++)
	{
		if (IsUSBPortClaimed(i))
		{
			config.USB.Ports[i].DeviceType = s_claims.usb[i].device_type;
			config.USB.Ports[i].DeviceSubtype = s_claims.usb[i].device_subtype;
		}
	}
}

void PortClaims::ReleaseChangedPorts(const Claims& before, const Claims& after)
{
	for (u32 i = 0; i < NUM_PADS; i++)
	{
		PadBase* pad = (before.pads[i] == after.pads[i]) ? nullptr : Pad::GetPad(static_cast<u8>(i));
		const Pad::ControllerInfo* info = pad ? Pad::GetControllerInfo(pad->GetType()) : nullptr;
		if (!info)
			continue;

		for (const InputBindingInfo& bi : info->bindings)
		{
			if (IsHeldInput(bi.bind_type))
				pad->Set(bi.bind_index, 0.0f);
		}
	}

	for (u32 i = 0; i < NUM_USB_PORTS; i++)
	{
		if (before.usb[i] == after.usb[i])
			continue;

		for (const InputBindingInfo& bi : USB::GetDeviceBindings(i))
		{
			if (IsHeldInput(bi.bind_type))
				USB::SetDeviceBindValue(i, bi.bind_index, 0.0f);
		}
	}
}
