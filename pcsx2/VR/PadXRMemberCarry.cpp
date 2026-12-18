// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRGestureMember.h"

namespace VR::PadXR::Gestures
{
	namespace
	{
		class CarryMember final : public GestureMember
		{
		public:
			CarryMember() : GestureMember(PadXRGestures::Describe(PadXRGestures::Gesture::Carry)) {}

		protected:
			PadXRGestures::Result Detect(const TickContext& ctx) override
			{
				return m_b.carry.Step(ctx.input, ctx.wall_ms);
			}
			void ResetDetector() override { m_b.carry.Reset(); }
			void Configured() override
			{
				if (m_b.carry.fire_bit >= 0)
					m_desc.buttons[static_cast<size_t>(m_b.carry.fire_bit)] = Claim::Own;
			}
		};
	}

	std::unique_ptr<Member> NewCarryMember() { return std::make_unique<CarryMember>(); }
}
