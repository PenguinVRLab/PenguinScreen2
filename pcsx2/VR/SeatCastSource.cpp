// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/SeatCastSource.h"

#include "seatkit/sk_castplan.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace VR::SeatCastSource
{
	void FitToCap(u32 w, u32 h, u32 max_w, u32 max_h, u32* out_w, u32* out_h)
	{
		sk_cast_fit_to_cap(w, h, max_w, max_h, out_w, out_h);
	}

	namespace
	{
		constexpr int kCastSeat = 2;

		sk_cast_inputs ToSeatKit(const Inputs& in, unsigned seat_mask, size_t budget)
		{
			sk_cast_inputs k;
			std::memset(&k, 0, sizeof(k));
			k.struct_size = static_cast<uint32_t>(sizeof(k));
			k.mode = SK_MODE_SPLIT;
			k.armed_seat_mask = in.cast_armed ? (seat_mask & 0x1Cu) : 0u;
			k.running_seat_mask = k.armed_seat_mask;
			k.game_running = in.game_running ? 1 : 0;
			k.has_frame = in.has_frame ? 1 : 0;
			k.frame_w = in.frame_w;
			k.frame_h = in.frame_h;
			k.layered = in.layered ? 1 : 0;
			k.screen_aspect = in.screen_aspect;
			k.view_w = in.view_w;
			k.view_h = in.view_h;
			k.max_eye_w = in.max_eye_w;
			k.max_eye_h = in.max_eye_h;
			k.max_image_w[kCastSeat] = in.max_target_w;
			for (int s = kCastSeat + 1; s <= SK_MAX_SEATS; s++)
				k.max_image_w[s] = in.max_target_w;
			k.budget_bytes = budget;
			sk_layout_snapshot& l = k.layout;
			const int views = (in.views >= 2 && in.views <= 4) ? in.views : 2;
			const int local = (views == 2) ? ((in.local_view != 0) ? 1 : 0) : ((in.local_view < views) ? in.local_view : 0);
			l.split_active = in.split_active ? 1 : 0;
			l.players = in.split_active ? views : 0;
			l.views = in.split_active ? views : 0;
			for (int v = 0; v < views; v++)
				l.rect[v] = sk_rect_f{in.rect_x[v], in.rect_y[v], in.rect_w[v], in.rect_h[v]};
			l.local_view = local;
			for (int s = 0; s <= SK_MAX_SEATS; s++)
				l.view_of_seat[s] = -1;
			l.view_of_seat[1] = local;
			bool by_player = in.has_seat_players;
			if (by_player)
			{
				for (int s = kCastSeat; s <= SK_MAX_SEATS; s++)
				{
					if (!(k.armed_seat_mask & (1u << s)))
						continue;
					const int p = in.player_of_seat[s];
					l.view_of_seat[s] = (p >= 0 && p < views && p != local) ? p : -1;
				}
			}
			else
			{
				int v = 0;
				for (int s = kCastSeat; s <= SK_MAX_SEATS; s++)
				{
					if (!(k.armed_seat_mask & (1u << s)))
						continue;
					if (v == local)
						v++;
					if (v < views)
						l.view_of_seat[s] = v++;
				}
			}
			l.stereo_on = in.split_stereo_on ? 1 : 0;
			return k;
		}

		SeatWhy SeatWhyOf(int w)
		{
			switch (w)
			{
				case SK_CAST_SENT: return SeatWhy::Sent;
				case SK_CAST_NOT_ARMED: return SeatWhy::NotArmed;
				case SK_CAST_NO_VIEW_ROW: return SeatWhy::NoView;
				case SK_CAST_EMPTY_CROP: return SeatWhy::EmptyCrop;
				default: return SeatWhy::Other;
			}
		}

		Kind KindOf(int k)
		{
			switch (k)
			{
				case SK_CAST_WHOLE_MONO: return Kind::WholeMono;
				case SK_CAST_WHOLE_STEREO: return Kind::WholeStereo;
				case SK_CAST_CROP: return Kind::Crop;
				default: return Kind::None;
			}
		}

		Why WhyOf(int w)
		{
			switch (w)
			{
				case SK_CAST_SENT: return Why::Sent;
				case SK_CAST_NO_GAME: return Why::NoGame;
				case SK_CAST_NO_FRAME: return Why::NoFrame;
				case SK_CAST_EMPTY_CROP: return Why::EmptyCrop;
				default: return Why::NotArmed;
			}
		}

		Rect RectOf(const sk_rect_i& r) { return Rect{r.x0, r.y0, r.x1, r.y1}; }
	}

	Plan Decide(const Inputs& in_arg)
	{
		Inputs in = in_arg;
		if (in.has_seat_players && in.cast_seat >= 2 && in.cast_seat <= SK_MAX_SEATS)
			in.player_of_seat[kCastSeat] = in_arg.player_of_seat[in.cast_seat];
		const sk_cast_inputs k = ToSeatKit(in, 1u << kCastSeat, 0);
		sk_cast_plan sp;
		sk_cast_decide(&k, &sp);
		const sk_cast_part& part = sp.shared ? sp.part[0] : sp.part[kCastSeat];
		Plan p;
		p.why = WhyOf(part.why);
		if (part.kind == SK_CAST_NONE || part.why != SK_CAST_SENT)
			return p;
		p.kind = KindOf(part.kind);
		p.eyes = part.eyes;
		p.eye_w = part.eye_w;
		p.eye_h = part.eye_h;
		p.target_w = sp.target_w;
		p.target_h = sp.target_h;
		for (u32 e = 0; e < p.eyes && e < 2; e++)
		{
			const sk_cast_stretch& st = sp.stretch[e];
			p.layer[e] = st.layer;
			p.src[e] = RectOf(st.src);
			for (int c = 0; c < 4; c++)
				p.srcf[e][c] = st.srcf[c];
			p.dst[e] = RectOf(st.dst);
		}
		if (p.eyes == 2 && sp.stretch_count >= 4)
		{
			for (u32 g = 0; g < 2; g++)
			{
				const sk_cast_stretch& st = sp.stretch[2 + g];
				p.guard_layer[g] = st.layer;
				p.guard_src[g] = RectOf(st.src);
				p.guard_dst[g] = RectOf(st.dst);
			}
		}
		p.viewport = static_cast<u8>(part.viewport);
		p.seat_capped = part.seat_capped != 0;
		p.display_aspect = part.display_aspect;
		return p;
	}

	std::string SeatsPlanLine(const SeatsPlan& p, u32 seat_mask, u32 views)
	{
		char buf[160];
		std::snprintf(buf, sizeof(buf), "(VR) SeatCast: seats plan %u picture(s), target %ux%u, %u views", p.pictures,
			p.target_w, p.target_h, views);
		std::string line = buf;
		for (int seat = 2; seat <= 4; seat++)
		{
			if (!(seat_mask & (1u << seat)))
				continue;
			int at = p.shared ? 0 : seat;
			const SeatPart& sp = p.part[at];
			if (sp.kind == Kind::None)
			{
				const char* why = sp.why == SeatWhy::NoView ? "no view at this player count" :
				                  sp.why == SeatWhy::NotArmed ? "not armed" :
				                  sp.why == SeatWhy::EmptyCrop ? "empty crop" : WhyName(p.why0);
				std::snprintf(buf, sizeof(buf), "; seat %d: none (%s)", seat, why);
			}
			else
				std::snprintf(buf, sizeof(buf), "; seat %d: %s %ux%ux%u view %u%s", seat, KindName(sp.kind), sp.eyes,
					sp.eye_w, sp.eye_h, static_cast<unsigned>(sp.viewport), sp.budget_capped ? " (budget)" : "");
			line += buf;
		}
		return line + ".";
	}

	size_t DefaultBudgetBytes()
	{
		return SK_CAST_DEFAULT_BUDGET_BYTES;
	}

	SeatsPlan DecideSeats(const Inputs& in)
	{
		const sk_cast_inputs k = ToSeatKit(in, in.seat_mask, in.budget_bytes);
		sk_cast_plan sp;
		SeatsPlan out;
		out.pictures = static_cast<u32>(sk_cast_decide(&k, &sp));
		out.shared = sp.shared != 0;
		out.why0 = WhyOf(sp.part[sp.shared ? 0 : kCastSeat].why);
		if (out.pictures == 0)
		{
			for (int s = 0; s <= SK_MAX_SEATS; s++)
				out.part[s].why = SeatWhyOf(sp.part[s].why);
			return out;
		}
		out.target_w = sp.target_w;
		out.target_h = sp.target_h;
		out.n_stretch = std::min<u32>(sp.stretch_count, 12u);
		for (u32 i = 0; i < out.n_stretch; i++)
		{
			const sk_cast_stretch& st = sp.stretch[i];
			out.stretch[i].layer = st.layer;
			out.stretch[i].src = RectOf(st.src);
			out.stretch[i].dst = RectOf(st.dst);
			for (int c = 0; c < 4; c++)
				out.stretch[i].f[c] = st.srcf[c];
		}
		for (int s = 0; s <= SK_MAX_SEATS; s++)
		{
			const sk_cast_part& part = sp.part[s];
			SeatPart& o = out.part[s];
			o.kind = KindOf(part.kind);
			o.why = SeatWhyOf(part.why);
			if (part.kind == SK_CAST_NONE || part.kind == SK_CAST_NO_VIEW || part.why != SK_CAST_SENT)
			{
				o.kind = Kind::None;
				continue;
			}
			o.eyes = part.eyes;
			o.eye_w = part.eye_w;
			o.eye_h = part.eye_h;
			o.in_target = RectOf(part.in_target);
			o.viewport = static_cast<u8>(part.viewport);
			o.seat_capped = part.seat_capped != 0;
			o.budget_capped = part.budget_capped != 0;
			o.display_aspect = part.display_aspect;
		}
		return out;
	}

	u32 Stretches(const Plan& p, Stretch out[4])
	{
		u32 n = 0;
		for (u32 e = 0; e < p.eyes && e < 2; e++)
		{
			out[n] = Stretch{p.layer[e], p.src[e], p.dst[e]};
			for (int k = 0; k < 4; k++)
				out[n].f[k] = p.srcf[e][k];
			n++;
		}
		for (u32 e = 0; p.eyes == 2 && e < 2; e++)
		{
			if (p.guard_src[e].Width() <= 0 || p.guard_dst[e].Width() <= 0)
				continue;
			out[n] = Stretch{p.guard_layer[e], p.guard_src[e], p.guard_dst[e]};
			out[n].f[0] = static_cast<float>(out[n].src.x0); out[n].f[1] = static_cast<float>(out[n].src.y0);
			out[n].f[2] = static_cast<float>(out[n].src.x1); out[n].f[3] = static_cast<float>(out[n].src.y1);
			n++;
		}
		return n;
	}

	const char* KindName(Kind k)
	{
		switch (k)
		{
			case Kind::WholeMono:
				return "whole mono";
			case Kind::WholeStereo:
				return "whole stereo";
			case Kind::Crop:
				return "crop";
			case Kind::None:
			default:
				return "none";
		}
	}

	const char* WhyName(Why w)
	{
		switch (w)
		{
			case Why::Sent:
				return "sent";
			case Why::NoGame:
				return "no game";
			case Why::NoFrame:
				return "no frame";
			case Why::EmptyCrop:
				return "empty crop";
			case Why::NotArmed:
			default:
				return "not armed";
		}
	}
}

