// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRGestureMembers.h"

#include "VR/PadXRCore.h"

#include <charconv>
#include <system_error>
#include <cstdlib>
#include <cmath>
#include <initializer_list>
#include <string>

namespace VR::PadXR::Gestures
{
	namespace
	{
		namespace G = VR::PadXRGestures;
		using KV = std::vector<std::pair<std::string, std::string>>;

		bool ParseFloat(std::string_view v, float* out)
		{
			if (v.empty())
				return false;
			const std::string t(v);
			char* end = nullptr;
			const float f = std::strtof(t.c_str(), &end);
			if (end != t.c_str() + t.size() || !std::isfinite(f))
				return false;
			*out = f;
			return true;
		}

		bool ParseUint(std::string_view v, uint32_t* out)
		{
			uint32_t x = 0;
			const auto r = std::from_chars(v.data(), v.data() + v.size(), x);
			if (r.ec != std::errc() || r.ptr != v.data() + v.size())
				return false;
			*out = x;
			return true;
		}

		template <typename F>
		std::string Walk(const KV& kv, std::initializer_list<std::string_view> known, F take)
		{
			for (const auto& [k, v] : kv)
			{
				bool ok = false;
				for (std::string_view n : known)
					ok = ok || n == k;
				if (!ok)
					return "unknown key `" + k + "`";
				if (std::string why = take(k, v); !why.empty())
					return why;
			}
			return {};
		}

		std::string Num(std::string_view k, std::string_view v, float* dst, float lo = 0.0f)
		{
			float f = 0.0f;
			if (!ParseFloat(v, &f) || f < lo)
				return "`" + std::string(k) + "` is not a number >= " + std::to_string(static_cast<int>(lo));
			*dst = f;
			return {};
		}

		std::string Btn(std::string_view k, std::string_view v, int* dst)
		{
			const int b = ButtonBit(v);
			if (b < 0)
				return "`" + std::string(k) + "`: '" + std::string(v) + "' is not a pad button";
			*dst = b;
			return {};
		}

		std::string Count(std::string_view k, std::string_view v, uint32_t* dst)
		{
			uint32_t n = 0;
			if (!ParseUint(v, &n) || n < 1 || n > 255)
				return "`" + std::string(k) + "` is not a whole number of transactions 1..255";
			*dst = n;
			return {};
		}

		std::string Landing(std::string_view k, std::string_view v, G::TitlePress* tp)
		{
			if (k == "button")
				return Btn(k, v, &tp->bit);
			if (k == "transactions")
				return Count(k, v, &tp->transactions);
			if (k == "holdFirst")
				return Btn(k, v, &tp->hold_bit);
			if (k == "holdLead")
				return Count(k, v, &tp->hold_lead);
			return "unknown key `" + std::string(k) + "`";
		}

		std::string NeedLanding(const G::TitlePress& tp, const char* what)
		{
			if (tp.bit < 0)
				return std::string(what) + " has no `button`";
			if (tp.transactions == 0)
				return std::string(what) + " has no `transactions` (measured per title, never defaulted)";
			if (tp.hold_bit >= 0 && tp.hold_bit == tp.bit)
				return std::string(what) + ": `holdFirst` is the pressed button itself";
			return {};
		}

		std::string Zone(const KV& kv, G::Zone* z, bool with_landing, int* hand)
		{
			std::string why = Walk(kv,
				with_landing ? std::initializer_list<std::string_view>{"side", "height", "forward", "radius", "button",
								   "transactions", "holdFirst", "holdLead"} :
							   std::initializer_list<std::string_view>{"hand", "side", "height", "forward", "radius"},
				[&](std::string_view k, std::string_view v) -> std::string {
					if (k == "side")
						return Num(k, v, &z->side, -10.0f);
					if (k == "height")
						return Num(k, v, &z->height, -10.0f);
					if (k == "forward")
						return Num(k, v, &z->forward, -10.0f);
					if (k == "radius")
						return Num(k, v, &z->radius, 0.0f);
					if (k == "hand")
					{
						if (v == "left")
							*hand = VRInputSnapshot::LEFT;
						else if (v == "right")
							*hand = VRInputSnapshot::RIGHT;
						else
							return "zone `hand` is not left | right";
						return {};
					}
					return Landing(k, v, &z->press);
				});
			if (!why.empty())
				return why;
			if (!(z->radius > 0.0f))
				return "a zone has no `radius` > 0";
			return with_landing ? NeedLanding(z->press, "a zone") : std::string();
		}
	}

	bool IsMemberKind(std::string_view kind) { return kind == kReach || kind == kSwing || kind == kShake || kind == kCarry; }

	int ButtonBit(std::string_view name)
	{
		for (size_t i = 0; i < kButtonNames.size(); i++)
			if (name == kButtonNames[i])
				return static_cast<int>(i);
		return -1;
	}

	std::string Configure(const ProfileDB::PadXRMemberSpec& s, Built* out)
	{
		*out = Built{};
		out->kind = s.kind;
		auto rate = [&](std::string_view k, std::string_view v) { return Num(k, v, &out->tx_per_second, 1.0f); };
		if (s.kind == kSwing)
		{
			G::SwingDetector& d = out->swing;
			if (!s.zones.empty())
				return "`zones` is not a key of padGesture.swing";
			std::string why = Walk(s.values,
				{"button", "transactions", "holdFirst", "holdLead", "txPerSecond", "hand", "tipM", "speedOn", "speedOff",
					"travelM", "straightness", "pressMs", "cooldownMs", "maxGapMs"},
				[&](std::string_view k, std::string_view v) -> std::string {
					G::SwingParams& p = d.params;
					if (k == "txPerSecond")
						return rate(k, v);
					if (k == "hand")
					{
						if (v == "left")
							p.hand = VRInputSnapshot::LEFT;
						else if (v == "right")
							p.hand = VRInputSnapshot::RIGHT;
						else
							return "`hand` is not left | right";
						return {};
					}
					if (k == "tipM")
						return Num(k, v, &p.tipM);
					if (k == "speedOn")
						return Num(k, v, &p.speedOn);
					if (k == "speedOff")
						return Num(k, v, &p.speedOff);
					if (k == "travelM")
						return Num(k, v, &p.travelM);
					if (k == "straightness")
						return Num(k, v, &p.straightness);
					if (k == "pressMs")
						return Num(k, v, &p.pressMs);
					if (k == "cooldownMs")
						return Num(k, v, &p.cooldownMs);
					if (k == "maxGapMs")
						return Num(k, v, &p.maxGapMs, 1.0f);
					return Landing(k, v, &d.attack);
				});
			if (why.empty() && d.params.speedOff > d.params.speedOn)
				why = "`speedOff` is above `speedOn`";
			return why.empty() ? NeedLanding(d.attack, "padGesture.swing") : why;
		}
		if (s.kind == kShake)
		{
			G::ShakeDetector& d = out->shake;
			if (!s.zones.empty())
				return "`zones` is not a key of padGesture.shake";
			if (s.when.empty())
				return "`when` (the title's grabbed read) is required";
			G::TitlePress second;
			std::string why = Walk(s.values,
				{"button", "transactions", "holdFirst", "holdLead", "button2", "transactions2", "txPerSecond", "mode",
					"speed", "reversals", "reversalWindowMs", "reversalMinSpeed", "holdMs", "maxGapMs"},
				[&](std::string_view k, std::string_view v) -> std::string {
					G::ShakeParams& p = d.params;
					if (k == "txPerSecond")
						return rate(k, v);
					if (k == "mode")
						return v == "embodied" ? std::string() :
						       v == "assist"   ? std::string("mode `assist` is not available in this version") :
												 std::string("`mode` is not embodied");
					if (k == "button2")
						return Btn(k, v, &second.bit);
					if (k == "transactions2")
						return Count(k, v, &second.transactions);
					if (k == "speed")
						return Num(k, v, &p.speed);
					if (k == "reversals")
						return Count(k, v, &p.reversals);
					if (k == "reversalWindowMs")
						return Num(k, v, &p.reversalWindowMs);
					if (k == "reversalMinSpeed")
						return Num(k, v, &p.reversalMinSpeed);
					if (k == "holdMs")
						return Num(k, v, &p.holdMs);
					if (k == "maxGapMs")
						return Num(k, v, &p.maxGapMs, 1.0f);
					return Landing(k, v, &d.buttons[0]);
				});
			if (!why.empty())
				return why;
			d.params.mode = G::ShakeMode::Embodied;
			if (second.bit >= 0)
			{
				if (second.transactions == 0)
					second.transactions = d.buttons[0].transactions;
				d.buttons[1] = second;
			}
			else if (second.transactions != 0)
				return "`transactions2` without `button2`";
			return NeedLanding(d.buttons[0], "padGesture.shake");
		}
		if (s.kind == kCarry)
		{
			G::CarryDetector& d = out->carry;
			std::string why = Walk(s.values,
				{"button", "transactions", "holdFirst", "holdLead", "txPerSecond", "fireButton", "withinMs",
					"trackingGraceMs", "toRadiusM", "pressMs", "gripOn", "gripOff"},
				[&](std::string_view k, std::string_view v) -> std::string {
					G::CarryParams& p = d.params;
					if (k == "txPerSecond")
						return rate(k, v);
					if (k == "fireButton")
						return Btn(k, v, &d.fire_bit);
					if (k == "withinMs")
						return Num(k, v, &p.withinMs);
					if (k == "trackingGraceMs")
						return Num(k, v, &p.trackingGraceMs);
					if (k == "toRadiusM")
						return Num(k, v, &p.toRadiusM);
					if (k == "pressMs")
						return Num(k, v, &p.pressMs);
					if (k == "gripOn")
						return Num(k, v, &p.gripOn);
					if (k == "gripOff")
						return Num(k, v, &p.gripOff);
					return Landing(k, v, &d.reload);
				});
			if (!why.empty())
				return why;
			if (d.params.gripOff >= d.params.gripOn)
				return "`gripOff` is not below `gripOn`";
			if (s.zones.empty() || s.zones.size() > 2)
				return "`zones` needs one or two entries";
			for (G::Zone& src : d.source)
				src.radius = 0.0f;
			for (const KV& z : s.zones)
			{
				G::Zone zone;
				int hand = -1;
				if (why = Zone(z, &zone, false, &hand); !why.empty())
					return why;
				if (hand < 0)
					return "a carry zone has no `hand`";
				if (d.source[hand].radius > 0.0f)
					return "two carry zones for one hand";
				d.source[hand] = zone;
			}
			if (d.fire_bit >= 0 && d.fire_bit == d.reload.bit)
				return "`fireButton` is the reload button";
			return NeedLanding(d.reload, "padGesture.carry");
		}
		if (s.kind == kReach)
		{
			G::ReachDetector& d = out->reach;
			std::string why = Walk(s.values,
				{"txPerSecond", "exitMarginM", "gripOn", "gripOff", "pressDelayMs", "releaseMoveStick", "contact"},
				[&](std::string_view k, std::string_view v) -> std::string {
					G::ReachParams& p = d.params;
					if (k == "txPerSecond")
						return rate(k, v);
					if (k == "contact")
						return "contact mode is not built (no title's camera read or object table exists)";
					if (k == "releaseMoveStick")
					{
						if (v == "on")
							p.releaseMoveStick = true;
						else if (v == "off")
							p.releaseMoveStick = false;
						else
							return "`releaseMoveStick` is not on | off";
						return {};
					}
					if (k == "exitMarginM")
						return Num(k, v, &p.exitMarginM);
					if (k == "gripOn")
						return Num(k, v, &p.gripOn);
					if (k == "gripOff")
						return Num(k, v, &p.gripOff);
					return Num(k, v, &p.pressDelayMs);
				});
			if (!why.empty())
				return why;
			if (d.params.gripOff >= d.params.gripOn)
				return "`gripOff` is not below `gripOn`";
			if (d.params.releaseMoveStick && d.params.pressDelayMs > 0.0f && !(out->tx_per_second > 0.0f))
				return "`txPerSecond` is required: the press waits pressDelayMs on the game clock after the move stick is "
					   "released (or set releaseMoveStick: off)";
			if (s.zones.empty() || s.zones.size() > G::ReachDetector::kMaxZones)
				return "`zones` needs 1 to 8 entries";
			for (const KV& z : s.zones)
			{
				int unused = -1;
				if (why = Zone(z, &d.zones[d.zone_count], true, &unused); !why.empty())
					return why;
				d.zone_count++;
			}
			return {};
		}
		return "not a gesture member this core builds (padReach, padGesture.swing, padGesture.shake, padGesture.carry)";
	}

	std::string Validate(const ProfileDB::PadXRMemberSpec& s)
	{
		Built b;
		return Configure(s, &b);
	}
}
