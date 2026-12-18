// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/SplitState.h"
#include "VR/VRManager.h"
#include "VR/VRProfileDB.h"

#include "Host.h"
#include "Memory.h"
#include "VMManager.h"
#include "Config.h"

#include "common/Console.h"

#include "seatkit/sk_debounce.h"

#include <atomic>
#include <cstring>
#include <mutex>

namespace VR::SplitState::Machine
{
	struct Event
	{
		bool publish = false;
		bool active = false;
		bool announce = false;
	};
	struct RowEvent
	{
		bool publish = false;
		bool active = false;
		bool announce = false;
		int row = -1;
	};
	sk_debounce Fresh();
	Event Off(sk_debounce& d);
	Event NoProbe(sk_debounce& d, bool split_capable);
	Event Probe(sk_debounce& d, bool hit);
	RowEvent Rows(sk_debounce& d, const sk_layout_rows& rows, bool hit, int players);
	void Invalidate(sk_debounce& d);
}

namespace VR::SplitState::Machine
{
	namespace
	{
		const sk_layout_rows& TwoPlayerRow()
		{
			static const sk_layout_rows rows = [] {
				sk_layout_rows r;
				std::memset(&r, 0, sizeof(r));
				r.struct_size = static_cast<uint32_t>(sizeof(r));
				r.count = 1;
				r.row[0].players = 2;
				r.row[0].layout_word = -1;
				r.row[0].layout = SK_LAYOUT_HORIZONTAL;
				r.row[0].present = SK_SPLIT_FOCUS;
				r.row[0].stereo_on = 1;
				for (int s = 0; s <= SK_MAX_SEATS; s++)
					r.row[0].seat_views[s] = -1;
				return r;
			}();
			return rows;
		}

		bool Step(sk_debounce& d, int gate)
		{
			const sk_probe_sample s{gate, -1, -1};
			sk_layout_snapshot snap;
			return sk_debounce_step(&d, &TwoPlayerRow(), &s, 0u, &snap) != 0;
		}
	}

	sk_debounce Fresh()
	{
		sk_debounce d;
		sk_debounce_init(&d);
		return d;
	}

	Event Off(sk_debounce& d)
	{
		Event e;
		e.publish = true;
		e.announce = d.memo_valid && d.current_row != -1;
		sk_debounce_init(&d);
		return e;
	}

	Event NoProbe(sk_debounce& d, bool split_capable)
	{
		const bool was_valid = d.memo_valid != 0, was_split = d.current_row != -1;
		Step(d, -1);
		Event e;
		if (was_valid && was_split)
			e.publish = e.announce = true;
		else if (!was_valid)
		{
			e.publish = true;
			e.announce = split_capable;
		}
		return e;
	}

	Event Probe(sk_debounce& d, bool hit)
	{
		Event e;
		if (Step(d, hit ? 1 : 0))
		{
			e.publish = true;
			e.active = d.current_row >= 0;
			e.announce = true;
		}
		return e;
	}

	RowEvent Rows(sk_debounce& d, const sk_layout_rows& rows, bool hit, int players)
	{
		RowEvent e;
		sk_probe_sample smp{hit ? 1 : 0, players, -1};
		sk_layout_snapshot snap;
		if (sk_debounce_step(&d, &rows, &smp, 0u, &snap) != 0)
		{
			e.publish = true;
			e.active = d.current_row >= 0;
			e.row = d.current_row;
			e.announce = true;
		}
		return e;
	}

	void Invalidate(sk_debounce& d)
	{
		sk_debounce_invalidate(&d);
	}
}

namespace VR::SplitState
{
	Snapshot SnapshotFor(const ProfileDB::SplitParams& sp, int row)
	{
		Snapshot snap;
		snap.split_active = true;
		if (row >= 0 && static_cast<size_t>(row) < sp.layouts.size())
		{
			const ProfileDB::SplitParams::LayoutRow& r = sp.layouts[static_cast<size_t>(row)];
			snap.views = r.players;
			for (int i = 0; i < 4; i++)
			{
				const bool valid = i < r.players;
				snap.rect_x[i] = valid ? r.rects[i].x : 0.0f;
				snap.rect_y[i] = valid ? r.rects[i].y : 0.0f;
				snap.rect_w[i] = valid ? r.rects[i].w : 0.0f;
				snap.rect_h[i] = valid ? r.rects[i].h : 0.0f;
			}
			snap.local_view = r.local_view;
		}
		else
		{
			for (int i = 0; i < 2; i++)
			{
				snap.rect_x[i] = sp.rects[i].x;
				snap.rect_y[i] = sp.rects[i].y;
				snap.rect_w[i] = sp.rects[i].w;
				snap.rect_h[i] = sp.rects[i].h;
			}
			snap.local_view = sp.local_view;
		}
		snap.local_pad_port = sp.local_pad_port;
		snap.mode = (sp.mode == ProfileDB::SplitParams::Mode::Duo) ? 1 :
		            (sp.mode == ProfileDB::SplitParams::Mode::Local) ? 2 : 0;
		snap.side_scale = sp.side_scale;
		snap.side_angle_deg = sp.side_angle_deg;
		snap.stereo_on = sp.stereo_on;
		return snap;
	}

	bool RowsOf(const ProfileDB::SplitParams& sp, sk_layout_rows* out)
	{
		std::memset(out, 0, sizeof(*out));
		out->struct_size = static_cast<uint32_t>(sizeof(*out));
		if (sp.layouts.empty() || sp.layouts.size() > SK_MAX_LAYOUT_ROWS)
			return false;
		for (size_t i = 0; i < sp.layouts.size(); i++)
		{
			const ProfileDB::SplitParams::LayoutRow& r = sp.layouts[i];
			sk_layout_row& k = out->row[i];
			k.players = r.players;
			k.layout_word = -1;
			k.layout = r.kind;
			k.has_rects = 1;
			for (int v = 0; v < 4; v++)
				k.rects[v] = sk_rect_f{r.rects[v].x, r.rects[v].y, r.rects[v].w, r.rects[v].h};
			k.local_view = r.local_view;
			k.local_pad_port = sp.local_pad_port;
			for (int s = 0; s <= SK_MAX_SEATS; s++)
				k.seat_views[s] = -1;
			k.multitap = r.multitap;
			k.present = SK_SPLIT_FOCUS;
			k.stereo_on = sp.stereo_on ? 1 : 0;
			k.side_scale = sp.side_scale;
			k.side_angle_deg = sp.side_angle_deg;
		}
		out->count = static_cast<int>(sp.layouts.size());
		return true;
	}
}

namespace VR::SplitState
{
	namespace
	{
		std::mutex s_mutex;
		Snapshot s_published;
		std::atomic<bool> s_active_cheap{false};
		std::atomic<float> s_sep_scale{1.0f};

		sk_debounce s_debounce = Machine::Fresh();

		void Publish(bool active, const ProfileDB::SplitParams* sp, bool announce = true, int row = -1)
		{
			Snapshot snap;
			if (active && sp)
				snap = SnapshotFor(*sp, row);
			snap.split_active = active;
			{
				std::lock_guard<std::mutex> lock(s_mutex);
				s_published = snap;
			}
			const bool was_active = s_active_cheap.exchange(active, std::memory_order_acq_rel);
			float scale = 1.0f;
			if (active && sp)
				scale = snap.rect_w[snap.local_view < 4 ? snap.local_view : 0];
			s_sep_scale.store(scale > 0.0f ? scale : 1.0f, std::memory_order_release);
			if (announce)
			{
				if (active || was_active)
					Host::AddKeyedOSDMessage("VRSplitState",
						active ? "VR split-screen: SPLIT (two screens)" :
						         "VR split-screen: back to one screen",
						Host::OSD_INFO_DURATION);
				Console.WriteLn("(VR) SplitState: %s", active ? "SPLIT" : "MIRROR");
				if (active && row >= 0)
					Console.WriteLn("(VR) SplitState: layouts row %d, %u views, wearer on view %u.", row,
						static_cast<unsigned>(snap.views), static_cast<unsigned>(snap.local_view));
			}
		}
	}

	void Apply()
	{
		const Pcsx2Config::VROptions& cfg = EmuConfig.VR;
		if (!EffectiveVREnabled(cfg.Enable))
		{
			const Machine::Event e = Machine::Off(s_debounce);
			Publish(false, nullptr, e.announce);
			return;
		}

		ProfileDB::EnsureLoaded();
		const std::string serial = VMManager::GetDiscSerial();
		const ProfileDB::Profile* profile =
			serial.empty() ? nullptr : ProfileDB::Lookup(serial, VMManager::GetDiscCRC());
		const ProfileDB::SplitParams* sp =
			(profile && profile->split.has_value()) ? &profile->split.value() : nullptr;

		if (!sp || sp->mode == ProfileDB::SplitParams::Mode::Mirror || !sp->active.has_value())
		{
			const Machine::Event e = Machine::NoProbe(s_debounce, sp != nullptr);
			if (e.publish)
				Publish(false, nullptr, e.announce);
			return;
		}

		const auto read = [](const ProfileDB::SplitParams::Probe& probe) -> u32 {
			switch (probe.width)
			{
				case 1: return memRead8(probe.ee_address);
				case 2: return memRead16(probe.ee_address);
				default: return memRead32(probe.ee_address);
			}
		};
		if (!sp->layouts.empty() && sp->players.has_value())
		{
			sk_layout_rows rows;
			RowsOf(*sp, &rows);
			const int players = static_cast<int>(read(sp->players.value()));
			const Machine::RowEvent e = Machine::Rows(s_debounce, rows, sp->ActiveHit(read), players);
			if (e.publish)
				Publish(e.active, sp, true, e.row);
			return;
		}
		const Machine::Event e = Machine::Probe(s_debounce, sp->ActiveHit(read));
		if (e.publish)
			Publish(e.active, sp);
	}

	void InvalidateMemo()
	{
		Machine::Invalidate(s_debounce);
	}

	bool Active()
	{
		return s_active_cheap.load(std::memory_order_acquire);
	}

	float SepScale()
	{
		return s_sep_scale.load(std::memory_order_acquire);
	}

	Snapshot Get()
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		return s_published;
	}
}

