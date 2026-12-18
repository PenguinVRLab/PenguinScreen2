// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRGestureMember.h"

namespace VR::PadXR::Gestures
{
	namespace
	{
		class SwingMember final : public GestureMember
		{
		public:
			SwingMember() : GestureMember(PadXRGestures::Describe(PadXRGestures::Gesture::Swing)) {}

		protected:
			PadXRGestures::Result Detect(const TickContext& ctx) override
			{
				const bool hand_free = ControlOwned(ctx.seat, m_b.swing.params.hand) == 0;
				return m_b.swing.Step(ctx.input, ctx.wall_ms, hand_free);
			}
			void ResetDetector() override { m_b.swing.Reset(); }
		};
	}

	std::unique_ptr<Member> NewSwingMember() { return std::make_unique<SwingMember>(); }
}
