// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "VR/WorldProjectionCore.h"
#include "VR/ViewTier.h"

#include "common/Pcsx2Types.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace VR::ProfileDB
{
	struct Profile;
}

namespace VR::WorldProjection
{
	enum class WhyNot : std::uint8_t
	{
		Declarable = 0,
		NoVisit,
		StaleVisit,
		NoView,
		Refused,
	};

	struct GateTally
	{
		static constexpr int kMaxGates = 16;
		static constexpr std::uint32_t kWindow = 300;

		struct Gate
		{
			std::uint32_t address = 0;
			std::uint32_t equals = 0;
			std::uint8_t width = 4;
			bool not_equals = false;
			bool chain = false;
			std::uint32_t held = 0;
			std::uint32_t first_fail = 0;
			std::uint32_t last_value = 0;
		};

		int count = 0;
		Gate gates[kMaxGates];
		std::uint32_t reads = 0;
		std::uint32_t declarable = 0;
		std::uint32_t why[5] = {0, 0, 0, 0, 0};

		void Begin(int n, const std::uint32_t* address, const std::uint32_t* equals, const std::uint8_t* width,
			const bool* not_equals, const bool* chain)
		{
			*this = GateTally{};
			count = n < kMaxGates ? n : kMaxGates;
			for (int i = 0; i < count; i++)
			{
				gates[i].address = address[i];
				gates[i].equals = equals[i];
				gates[i].width = width[i];
				gates[i].not_equals = not_equals[i];
				gates[i].chain = chain[i];
			}
		}

		void Restart()
		{
			reads = declarable = 0;
			for (std::uint32_t& w : why)
				w = 0;
			for (int i = 0; i < count; i++)
				gates[i].held = gates[i].first_fail = gates[i].last_value = 0;
		}

		void Add(const bool* held, const std::uint32_t* value, bool is_declarable, WhyNot why_not)
		{
			reads++;
			if (is_declarable)
				declarable++;
			bool all = true;
			for (int i = 0; i < count; i++)
			{
				const bool h = held[i];
				if (h)
				{
					gates[i].held++;
					continue;
				}
				if (all)
				{
					gates[i].first_fail++;
					gates[i].last_value = value[i];
				}
				all = false;
			}
			if (all && !is_declarable)
				why[static_cast<int>(why_not)]++;
		}

		bool Full() const { return reads >= kWindow; }

		std::string Line() const
		{
			std::string s;
			char b[96];
			std::snprintf(b, sizeof(b), "(VR) world projection gates: %u of the last %u reads declarable; held", declarable,
				reads);
			s += b;
			for (int i = 0; i < count; i++)
			{
				std::snprintf(b, sizeof(b), " g%d@%08X %u", i + 1, gates[i].address, gates[i].held);
				s += b;
			}
			s += "; first fail";
			bool any = false;
			for (int i = 0; i < count; i++)
			{
				if (gates[i].first_fail == 0)
					continue;
				if (gates[i].chain)
					std::snprintf(b, sizeof(b), " g%d@%08X %u last=chain", i + 1, gates[i].address, gates[i].first_fail);
				else
					std::snprintf(b, sizeof(b), " g%d@%08X %u last=0x%0*X want%s0x%0*X", i + 1, gates[i].address,
						gates[i].first_fail, gates[i].width * 2, gates[i].last_value, gates[i].not_equals ? "!=" : "=",
						gates[i].width * 2, gates[i].equals);
				s += b;
				any = true;
			}
			if (!any)
				s += " none";
			const std::uint32_t w = why[1] + why[2] + why[3] + why[4];
			std::snprintf(b, sizeof(b), "; all held, not declarable %u (no visit %u, stale visit %u, no view %u, refused %u).",
				w, why[1], why[2], why[3], why[4]);
			s += b;
			return s;
		}
	};

	inline std::string HoldLine(const DeclareHold& h)
	{
		char b[448];
		std::snprintf(b, sizeof(b),
			"(VR) world projection hold: H %u K %u; %u reads, %u declared, flips %u (unheld flips %u); held %u, dropped %u, "
			"waited %u; no view: camera %u, rotation %u, reference %u, frustum %u; as read: declarable %u, gate off %u, "
			"refused %u, rolled %u, no fresh visit %u.",
			h.frames, h.enter, h.reads, h.declared, h.flips, h.raw_flips, h.held, h.dropped, h.waited,
			h.no_view[static_cast<int>(NoViewWhy::Camera)], h.no_view[static_cast<int>(NoViewWhy::Rotation)],
			h.no_view[static_cast<int>(NoViewWhy::Reference)], h.no_view[static_cast<int>(NoViewWhy::Frustum)],
			h.raw_declarable, h.not_gates, h.not_refused, h.not_rolled, h.not_visit);
		return b;
	}

	struct RestTally
	{
		static constexpr std::uint32_t kWindow = 300;
		static constexpr int kAgeBins = 16;
		std::uint32_t reads = 0;
		std::vector<float> lean_ok, lean_bad;
		float yaw_lo = 0.0f, yaw_hi = 0.0f, pitch_lo = 0.0f, pitch_hi = 0.0f;
		float roll_ok = 0.0f, roll_bad = 0.0f, turn_bad = 0.0f;
		std::uint32_t age_ok[4] = {}, age_bad[4] = {};
		std::uint32_t by_age_ok[kAgeBins] = {}, by_age_bad[kAgeBins] = {};
		float by_age_ok_max[kAgeBins] = {}, by_age_bad_min[kAgeBins] = {};

		void Add(const Pose& p)
		{
			reads++;
			if (!p.rest_k.checked)
				return;
			const std::uint32_t age = p.ee_vsync >= p.visit_vsync ? p.ee_vsync - p.visit_vsync : 3u;
			const int a = age > 3u ? 3 : static_cast<int>(age);
			const int f = (p.ee_vsync < p.visit_vsync || age >= static_cast<std::uint32_t>(kAgeBins - 1)) ?
				kAgeBins - 1 : static_cast<int>(age);
			const float roll = std::fabs(p.rest_k.roll_deg);
			if (p.rest_k.ok)
			{
				lean_ok.push_back(p.rest_k.lean_deg);
				roll_ok = std::fmax(roll_ok, roll);
				age_ok[a]++;
				by_age_ok_max[f] = by_age_ok[f]++ == 0 ? p.rest_k.lean_deg : std::fmax(by_age_ok_max[f], p.rest_k.lean_deg);
				return;
			}
			by_age_bad_min[f] = by_age_bad[f]++ == 0 ? p.rest_k.lean_deg : std::fmin(by_age_bad_min[f], p.rest_k.lean_deg);
			if (lean_bad.empty())
			{
				yaw_lo = yaw_hi = p.rest_k.lean_yaw_deg;
				pitch_lo = pitch_hi = p.rest_k.lean_pitch_deg;
			}
			lean_bad.push_back(p.rest_k.lean_deg);
			yaw_lo = std::fmin(yaw_lo, p.rest_k.lean_yaw_deg);
			yaw_hi = std::fmax(yaw_hi, p.rest_k.lean_yaw_deg);
			pitch_lo = std::fmin(pitch_lo, p.rest_k.lean_pitch_deg);
			pitch_hi = std::fmax(pitch_hi, p.rest_k.lean_pitch_deg);
			roll_bad = std::fmax(roll_bad, roll);
			turn_bad = std::fmax(turn_bad, p.rest_k.turn_deg);
			age_bad[a]++;
		}
		bool Full() const { return reads >= kWindow; }
		void Restart() { *this = RestTally{}; }

		static float Quantile(std::vector<float> v, float q)
		{
			if (v.empty())
				return 0.0f;
			std::sort(v.begin(), v.end());
			return v[static_cast<size_t>(q * static_cast<float>(v.size() - 1) + 0.5f)];
		}

		std::string Line() const
		{
			char b[512];
			std::snprintf(b, sizeof(b),
				"(VR) world projection rest check: %u reads, %zu checked, %zu passed, %zu refused; lean deg passed p50 %.3f "
				"p90 %.3f max %.3f, refused p50 %.3f p90 %.3f max %.3f (yaw part %.3f..%.3f, pitch part %.3f..%.3f); |roll| "
				"deg passed max %.2f, refused max %.2f; turn deg refused max %.2f; age passed 0/1/2/3+ %u/%u/%u/%u, refused "
				"0/1/2/3+ %u/%u/%u/%u.",
				reads, lean_ok.size() + lean_bad.size(), lean_ok.size(), lean_bad.size(), Quantile(lean_ok, 0.5f),
				Quantile(lean_ok, 0.9f), Quantile(lean_ok, 1.0f), Quantile(lean_bad, 0.5f), Quantile(lean_bad, 0.9f),
				Quantile(lean_bad, 1.0f), yaw_lo, yaw_hi, pitch_lo, pitch_hi, roll_ok, roll_bad, turn_bad, age_ok[0],
				age_ok[1], age_ok[2], age_ok[3], age_bad[0], age_bad[1], age_bad[2], age_bad[3]);
			return b;
		}

		std::string StepsLine(std::uint32_t max_age) const
		{
			const int m = max_age >= static_cast<std::uint32_t>(kAgeBins - 1) ? kAgeBins - 2 : static_cast<int>(max_age);
			auto num = [](std::uint32_t n, float v) {
				char t[24];
				if (n == 0)
					std::snprintf(t, sizeof(t), "none");
				else
					std::snprintf(t, sizeof(t), "%.3f", v);
				return std::string(t);
			};
			std::uint32_t old_ok = 0, old_bad = 0;
			float old_ok_max = 0.0f, old_bad_min = 0.0f;
			for (int i = m + 1; i < kAgeBins; i++)
			{
				if (by_age_ok[i])
				{
					old_ok_max = old_ok == 0 ? by_age_ok_max[i] : std::fmax(old_ok_max, by_age_ok_max[i]);
					old_ok += by_age_ok[i];
				}
				if (by_age_bad[i])
				{
					old_bad_min = old_bad == 0 ? by_age_bad_min[i] : std::fmin(old_bad_min, by_age_bad_min[i]);
					old_bad += by_age_bad[i];
				}
			}
			char b[96];
			std::snprintf(b, sizeof(b), "(VR) world projection rest steps: %u reads, max age %d; refused lean deg min ", reads, m);
			std::string s = b;
			s += num(static_cast<std::uint32_t>(lean_bad.size()), Quantile(lean_bad, 0.0f));
			s += "; by visit age:";
			for (int i = 0; i <= m + 1; i++)
			{
				const bool older = i == m + 1;
				const std::uint32_t n_ok = older ? old_ok : by_age_ok[i], n_bad = older ? old_bad : by_age_bad[i];
				const float v_ok = older ? old_ok_max : by_age_ok_max[i], v_bad = older ? old_bad_min : by_age_bad_min[i];
				if (older)
					s += " older";
				else
				{
					std::snprintf(b, sizeof(b), " %d", i);
					s += b;
				}
				std::snprintf(b, sizeof(b), " passed %u max ", n_ok);
				s += b;
				s += num(n_ok, v_ok);
				std::snprintf(b, sizeof(b), " refused %u min ", n_bad);
				s += b;
				s += num(n_bad, v_bad);
				s += older ? "." : ",";
			}
			return s;
		}
	};

	void OnSettingsOrGame(const std::string& serial, const ProfileDB::Profile* profile);

	bool LastDecision(ViewTier::Decision* d, ViewTier::Set* offered);

	ViewTier::Tier TierInUse();

	void ApplyMenuPick(ViewTier::Tier t);

	const char* CameraGateInUse(bool head_camera_on, bool vm_running, bool pose_valid);

	DisplayFit::Fit HeadFitInUse();

	float HeadGainInUse();

	VisitPlan PlanVisitNow(bool projector, const VisitFacts& facts = VisitFacts{});

	void OnEeVsync();

	void OnStateLoaded();

	void OnReset();

	void OnGameEnded();

	void OnRendererSwitch();

	bool GsActive();

	bool EeEnabled();

	void OnGsDraw(u32 frame_fbp, u32 display_fbp);

	void OnGsPresent(u32 display_fbp);

	Presented LastPresent();
}
