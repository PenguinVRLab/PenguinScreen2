// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0
#pragma once

#include "VR/DisplayFit.h"
#include "common/Pcsx2Defs.h"

#include "seatkit/sk_recenter.h"

#include <cmath>
#include <cstdio>
#include <string>

namespace VR::PadXR
{
	bool SeatToPort(u32 seat, u32* port);
}

namespace VR::SeatRecenter
{
	inline constexpr int kMaxSeats = 4;
	inline constexpr int kMaxPorts = 8;

	enum class Asker : int
	{
		None = 0,
		Chord = 1,
		Hotkey = 2,
	};

	inline const char* AskerName(Asker a)
	{
		switch (a)
		{
			case Asker::Chord: return "the pad chord (L1+R1+L3+R3)";
			case Asker::Hotkey: return "the recenter hotkey";
			default: return "nothing";
		}
	}

	inline int PortOfSeat(int seat)
	{
		u32 port = 0;
		return (seat >= 1 && VR::PadXR::SeatToPort(static_cast<u32>(seat - 1), &port)) ? static_cast<int>(port) : -1;
	}
	inline constexpr unsigned SeatBit(int seat) { return (seat >= 1 && seat <= kMaxSeats) ? (1u << seat) : 0u; }

	struct Seats
	{
		bool live[kMaxSeats + 1] = {};
	};

	unsigned ChordRecenters(int port, const Seats& seats);
	unsigned HotkeyRecenters(const Seats& seats);

	struct ChordEdges
	{
		bool held[kMaxPorts] = {};
	};
	bool ChordEdge(ChordEdges& e, int port, bool l1, bool r1, bool l3, bool r3);

	struct Anchor
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
		float yaw = 0.0f;
		float pitch = 0.0f;
	};

	struct Head
	{
		float qx = 0.0f, qy = 0.0f, qz = 0.0f, qw = 1.0f;
		float px = 0.0f, py = 0.0f, pz = 0.0f;
		bool orientation_valid = false;
		bool position_valid = false;
	};

	bool Reanchor(Anchor& a, const Head& h, const DisplayFit::Fit& fit);

	std::string FormatLine(int seat, Asker asker, const Anchor& a);
}

namespace VR::SeatRecenter
{
	inline unsigned LiveMask(const Seats& seats)
	{
		unsigned m = 0u;
		for (int seat = 1; seat <= kMaxSeats; seat++)
			if (seats.live[seat])
				m |= SeatBit(seat);
		return m;
	}

	inline unsigned HotkeyRecenters(const Seats& seats)
	{
		return sk_recenter_hotkey(LiveMask(seats));
	}

	inline unsigned ChordRecenters(int port, const Seats& seats)
	{
		sk_playermap map;
		sk_playermap_default(&map, 0x1Eu);
		sk_porttable ports;
		sk_porttable_four_ports(&ports);
		for (int p = 1; p <= SK_MAX_PLAYERS; p++)
			ports.native_port_of_player[p] = PortOfSeat(p);
		return sk_recenter_chord(&map, &ports, port, LiveMask(seats));
	}

	inline bool ChordEdge(ChordEdges& e, int port, bool l1, bool r1, bool l3, bool r3)
	{
		static_assert(kMaxPorts == SK_MAX_NATIVE_PORTS, "the chord edge's port range is SeatKit's");
		sk_chord_edges k;
		for (int i = 0; i < kMaxPorts; i++)
			k.held[i] = e.held[i] ? 1u : 0u;
		const int fire = sk_recenter_chord_edge(&k, port, l1, r1, l3, r3);
		for (int i = 0; i < kMaxPorts; i++)
			e.held[i] = k.held[i] != 0;
		return fire != 0;
	}

	inline bool Reanchor(Anchor& a, const Head& h, const DisplayFit::Fit& fit)
	{
		if (!h.orientation_valid)
			return false;
		const float pitch = DisplayFit::RecenterPitch(DisplayFit::ForwardY(h.qx, h.qy, h.qz, h.qw), fit);
		sk_pose head;
		head.orientation[0] = h.qx;
		head.orientation[1] = h.qy;
		head.orientation[2] = h.qz;
		head.orientation[3] = h.qw;
		head.position[0] = h.px;
		head.position[1] = h.py;
		head.position[2] = h.pz;
		head.orientation_valid = 1;
		head.position_valid = h.position_valid ? 1 : 0;
		sk_anchor k{a.x, a.y, a.z, a.yaw, a.pitch};
		if (!sk_reanchor(&k, &head, pitch))
			return false;
		a.x = k.x;
		a.y = k.y;
		a.z = k.z;
		a.yaw = k.yaw;
		a.pitch = k.pitch;
		return true;
	}

	inline std::string FormatLine(int seat, Asker asker, const Anchor& a)
	{
		char buf[256];
		std::snprintf(buf, sizeof(buf),
			"Seat recenter: seat %d (pad port %d) by %s: screen anchor (%.2f, %.2f, %.2f) yaw %.1f deg pitch %.1f deg.", seat,
			PortOfSeat(seat) + 1, AskerName(asker), a.x, a.y, a.z, a.yaw * (180.0f / 3.14159265f),
			a.pitch * (180.0f / 3.14159265f));
		return buf;
	}
}

