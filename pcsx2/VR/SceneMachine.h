// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace VR::SceneMachine
{
	constexpr std::uint32_t DEBOUNCE_VSYNCS = 3;

	constexpr std::uint32_t MAX_HOLD_VSYNCS = 120;

	struct State
	{
		int published = -1;
		bool memo_valid = false;
		int pending = -1;
		std::uint32_t pending_count = 0;
		std::uint32_t hold_left = 0;
		bool holding = false;
		bool hold_open = false;
	};

	struct Decision
	{
		bool publish = false;
		int scene = -1;
		bool announce_base = false;
		bool hold_began = false;
		int held = -1;
	};

	inline void Invalidate(State& s)
	{
		s.published = -1;
		s.memo_valid = false;
		s.pending = -1;
		s.pending_count = 0;
		s.hold_left = 0;
		s.holding = false;
		s.hold_open = false;
	}

	inline void OnStateLoaded(State& s)
	{
		Invalidate(s);
	}

	template <typename Rules>
	inline std::uint32_t HoldOf(const Rules& rules, int match)
	{
		return (match >= 0) ? rules[static_cast<std::size_t>(match)].hold_vsyncs : 0u;
	}

	inline Decision Advance(State& s, int match, std::uint32_t match_hold)
	{
		Decision d;
		s.holding = false;

		int eff = match;
		if (s.memo_valid && s.published >= 0)
		{
			if (match == s.published)
			{
				s.hold_left = match_hold;
				s.hold_open = false;
			}
			else if (s.hold_left > 0)
			{
				if (!s.hold_open)
				{
					s.hold_open = true;
					d.hold_began = true;
					d.held = s.published;
				}
				s.hold_left--;
				if (match < 0)
				{
					eff = s.published;
					s.holding = true;
				}
			}
		}

		if (s.memo_valid)
		{
			if (eff == s.published)
			{
				s.pending = eff;
				s.pending_count = 0;
				return d;
			}
			if (eff != s.pending)
			{
				s.pending = eff;
				s.pending_count = 1;
				return d;
			}
			if (++s.pending_count < DEBOUNCE_VSYNCS)
				return d;
		}

		d.publish = true;
		d.scene = eff;
		d.announce_base = (eff < 0) && s.memo_valid;
		s.published = eff;
		s.memo_valid = true;
		s.pending = eff;
		s.pending_count = 0;
		s.hold_left = (eff >= 0) ? match_hold : 0;
		s.hold_open = false;
		return d;
	}

	template <typename Rule>
	struct Effects
	{
		bool publish = false;
		const Rule* compose = nullptr;
		bool osd_base = false;
		const Rule* held = nullptr;
		std::uint32_t held_vsyncs = 0;
	};

	template <typename Rule>
	inline std::string_view LabelOf(const Rule* rule)
	{
		if (!rule)
			return "base";
		return rule->label.empty() ? std::string_view("override") : std::string_view(rule->label);
	}

	template <typename Rules>
	inline auto Step(State& s, const Rules& rules, int match)
		-> Effects<std::remove_cv_t<std::remove_reference_t<decltype(rules[0])>>>
	{
		Effects<std::remove_cv_t<std::remove_reference_t<decltype(rules[0])>>> fx;
		const Decision d = Advance(s, match, HoldOf(rules, match));
		if (d.hold_began)
		{
			fx.held = &rules[static_cast<std::size_t>(d.held)];
			fx.held_vsyncs = fx.held->hold_vsyncs;
		}
		if (!d.publish)
			return fx;
		fx.publish = true;
		fx.compose = (d.scene >= 0) ? &rules[static_cast<std::size_t>(d.scene)] : nullptr;
		fx.osd_base = d.announce_base;
		return fx;
	}
}
