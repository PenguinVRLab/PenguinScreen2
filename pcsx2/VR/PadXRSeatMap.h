// SPDX-FileCopyrightText: 2026 Patrick Carey
// SPDX-License-Identifier: GPL-3.0
#pragma once

#include "common/Pcsx2Defs.h"

#include <array>
#include <string>
#include <string_view>

namespace VR::PadXR
{
	inline constexpr u32 kSeatMapSeats = 4;
	inline constexpr s8 kNoPort = -1;

	enum class SeatMapSource : u8
	{
		Default,
		Multitap,
		Pinned,
		MultitapOff,
	};

	struct SeatPortConfig
	{
		bool multitap_port1 = false;
		bool emu_multitap_port1 = false;
		bool has_pinned = false;
		std::array<s8, kSeatMapSeats> pinned{kNoPort, kNoPort, kNoPort, kNoPort};
		std::array<s8, kSeatMapSeats> pinned2{kNoPort, kNoPort, kNoPort, kNoPort};
		bool operator==(const SeatPortConfig&) const = default;
	};

	struct SeatPortMap
	{
		std::array<s8, kSeatMapSeats> port{kNoPort, kNoPort, kNoPort, kNoPort};
		std::array<s8, kSeatMapSeats> port2{kNoPort, kNoPort, kNoPort, kNoPort};
		SeatMapSource source = SeatMapSource::Default;
		bool multitap_port1 = false;
		bool operator==(const SeatPortMap&) const = default;
	};

	inline SeatPortMap ResolveSeatPorts(const SeatPortConfig& c)
	{
		SeatPortMap m;
		if (c.multitap_port1 && !c.emu_multitap_port1)
		{
			m.port = {0, 1, kNoPort, kNoPort};
			m.source = SeatMapSource::MultitapOff;
		}
		else
		if (c.has_pinned)
		{
			m.port = c.pinned;
			m.port2 = c.pinned2;
			m.source = SeatMapSource::Pinned;
			m.multitap_port1 = c.multitap_port1 && c.emu_multitap_port1;
		}
		else if (c.multitap_port1)
		{
			m.port = {0, 2, 3, 4};
			m.source = SeatMapSource::Multitap;
			m.multitap_port1 = c.emu_multitap_port1;
		}
		else
		{
			m.port = {0, 1, kNoPort, kNoPort};
			m.source = SeatMapSource::Default;
		}
		return m;
	}

	inline const char* SeatMapSourceName(SeatMapSource s)
	{
		switch (s)
		{
			case SeatMapSource::Multitap: return "multitap";
			case SeatMapSource::Pinned: return "seatPorts";
			case SeatMapSource::MultitapOff: return "multitap-off";
			default: return "default";
		}
	}

	inline int PlayerOfPort(s8 port, bool multitap_port1)
	{
		if (!multitap_port1)
			return (port == 0 || port == 1) ? port : -1;
		switch (port)
		{
			case 0: return 0;
			case 2: return 1;
			case 3: return 2;
			case 4: return 3;
			case 1: return 4;
			default: return -1;
		}
	}

	inline int PlayerOfSeat(const SeatPortMap& m, u32 seat)
	{
		if (seat >= kSeatMapSeats)
			return -1;
		return PlayerOfPort(m.port[seat], m.multitap_port1);
	}

	inline const char* PortLabel(s8 port)
	{
		static constexpr const char* kLabels[8] = {"1A", "2A", "1B", "1C", "1D", "2B", "2C", "2D"};
		return (port >= 0 && port < 8) ? kLabels[port] : "none";
	}

	inline bool ParsePortLabel(std::string_view s, s8* port)
	{
		if (s == "none")
		{
			*port = kNoPort;
			return true;
		}
		for (s8 p = 0; p < 8; p++)
		{
			const char* l = PortLabel(p);
			if (s.size() == 2 && s[0] == l[0] && (s[1] == l[1] || s[1] == l[1] + ('a' - 'A')))
			{
				*port = p;
				return true;
			}
		}
		return false;
	}

	inline bool ParseSeatPortsEntry(std::string_view s, s8* first, s8* second)
	{
		*second = kNoPort;
		const size_t plus = s.find('+');
		if (plus == std::string_view::npos)
			return ParsePortLabel(s, first);
		const std::string_view a = s.substr(0, plus), b = s.substr(plus + 1);
		if (b.find('+') != std::string_view::npos || a == "none" || b == "none")
			return false;
		return ParsePortLabel(a, first) && ParsePortLabel(b, second);
	}

	inline std::string CheckSeatPorts(const SeatPortConfig& c, bool has_local_pad_port, u8 local_pad_port)
	{
		SeatPortConfig declared = c;
		declared.emu_multitap_port1 = true;
		const SeatPortMap m = ResolveSeatPorts(declared);
		struct Use
		{
			u32 seat;
			s8 port;
		};
		std::array<Use, 2 * kSeatMapSeats> uses{};
		size_t n = 0;
		for (u32 seat = 0; seat < kSeatMapSeats; seat++)
		{
			if (m.port2[seat] != kNoPort && m.port[seat] == kNoPort)
				return std::string("seatPorts gives seat ") + std::to_string(seat + 1) + " a second port " +
					   PortLabel(m.port2[seat]) + " but no first one";
			if (m.port2[seat] != kNoPort && m.port2[seat] == m.port[seat])
				return std::string("seatPorts gives seat ") + std::to_string(seat + 1) + " port " + PortLabel(m.port[seat]) +
					   " twice";
		}
		for (u32 seat = 0; seat < kSeatMapSeats; seat++)
			if (m.port[seat] != kNoPort)
				uses[n++] = {seat, m.port[seat]};
		for (u32 seat = 0; seat < kSeatMapSeats; seat++)
			if (m.port2[seat] != kNoPort)
				uses[n++] = {seat, m.port2[seat]};
		for (size_t i = 0; i < n; i++)
		{
			const u32 seat = uses[i].seat;
			const s8 p = uses[i].port;
			if (p >= 2 && p <= 4 && !c.multitap_port1)
				return std::string("seatPorts gives seat ") + std::to_string(seat + 1) + " port " + PortLabel(p) +
					   ", a multitap slot, but the profile does not declare multitap: port1";
			if (p >= 5)
				return std::string("seatPorts gives seat ") + std::to_string(seat + 1) + " port " + PortLabel(p) +
					   ": a multitap on port 2 is not defined (only multitap: port1)";
			for (size_t j = 0; j < i; j++)
				if (uses[j].port == p && uses[j].seat != seat)
					return std::string("seatPorts gives seats ") + std::to_string(uses[j].seat + 1) + " and " +
						   std::to_string(seat + 1) + " the same port " + PortLabel(p);
		}
		if (has_local_pad_port && static_cast<s8>(local_pad_port) != m.port[0])
			return std::string("split.localPadPort ") + std::to_string(local_pad_port) + " (port " +
				   PortLabel(static_cast<s8>(local_pad_port)) + ") is not seat 1's port (" + PortLabel(m.port[0]) + ", map: " +
				   SeatMapSourceName(m.source) + ")";
		if (has_local_pad_port && c.multitap_port1)
		{
			SeatPortConfig off = c;
			off.emu_multitap_port1 = false;
			const SeatPortMap mo = ResolveSeatPorts(off);
			if (static_cast<s8>(local_pad_port) != mo.port[0])
				return std::string("split.localPadPort ") + std::to_string(local_pad_port) + " (port " +
					   PortLabel(static_cast<s8>(local_pad_port)) + ") is not seat 1's port with the multitap off (" +
					   PortLabel(mo.port[0]) + ", map: " + SeatMapSourceName(mo.source) + ")";
		}
		return {};
	}

	inline std::string CheckSplitLocalView(const SeatPortConfig& c, u8 local_pad_port, u8 local_view, int row = -1)
	{
		const s8 port = static_cast<s8>(local_pad_port);
		for (const bool tap : {c.multitap_port1, false})
		{
			const int want = PlayerOfPort(port, tap);
			if (want == static_cast<int>(local_view))
				continue;
			const std::string where =
				row < 0 ? std::string("split.localView ") : "split.layouts[" + std::to_string(row) + "].localView ";
			return where + std::to_string(local_view) + " is not the view of the wearer's player (" +
				   (want < 0 ? std::string("none") : std::to_string(want)) + ": localPadPort " +
				   std::to_string(local_pad_port) + " is port " + PortLabel(port) + (tap ? ", multitap on" : ", multitap off") +
				   "; viewport v is player v's)";
		}
		return {};
	}
}
