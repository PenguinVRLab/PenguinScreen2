// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRGestureMember.h"

#include <algorithm>

namespace VR::PadXR::Gestures
{
	std::string GestureMember::Configure(const ProfileDB::PadXRMemberSpec& s)
	{
		Reset();
		std::string why = Gestures::Configure(s, &m_b);
		if (why.empty() && s.kind != m_desc.id)
			why = "the spec is for " + s.kind + ", not " + std::string(m_desc.id);
		if (why.empty())
			Configured();
		return why;
	}

	void GestureMember::Reset()
	{
		ResetDetector();
		m_running = false;
		m_count = 0;
		m_tx = m_end = 0;
		m_withhold = 0;
		m_neutral_stick = false;
	}

	void GestureMember::Tick(const TickContext& ctx, Outputs& out)
	{
		const PadXRGestures::Result r = Detect(ctx);
		if (r.cancel)
			m_running = false;
		if (r.fired)
		{
			bool incomplete = false;
			m_count = PadXRGestures::ToTransactions(r.plan, m_b.tx_per_second, &m_steps, &incomplete);
			m_end = 0;
			for (size_t i = 0; i < m_count; i++)
				m_end = std::max(m_end, m_steps[i].start + m_steps[i].count);
			m_tx = 0;
			m_withhold = r.plan.withhold_mask;
			m_neutral_stick = r.plan.neutral_left_stick;
			m_running = m_end > 0;
			m_plans++;
		}
		for (u8 i = 0; i < r.cue_count && i < r.cues.size(); i++)
			out.cue(Cue{r.cues[i].hand, r.cues[i].locus, r.cues[i].amplitude, r.cues[i].ms});
	}

	void GestureMember::Transaction(const TransactionContext& ctx, Outputs& out)
	{
		if (!m_running)
			return;
		for (size_t i = 0; i < m_count; i++)
			if (m_steps[i].start == m_tx)
				out.press(m_steps[i].bit, m_steps[i].count);
		for (int b = 0; b < kButtonBits; b++)
			if (m_withhold & (1u << b))
				out.own(b, false);
		if (m_neutral_stick)
		{
			out.stickOwnByte(Axis::LX, 0x7F);
			out.stickOwnByte(Axis::LY, 0x7F);
		}
		if (++m_tx >= m_end)
			m_running = false;
	}

	Factory FactoryOf(std::string_view kind)
	{
		if (kind == kSwing)
			return &NewSwingMember;
		if (kind == kShake)
			return &NewShakeMember;
		if (kind == kCarry)
			return &NewCarryMember;
		if (kind == kReach)
			return &NewReachMember;
		return nullptr;
	}
}
