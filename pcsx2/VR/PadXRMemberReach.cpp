// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRGestureMember.h"

namespace VR::PadXR::Gestures
{
	namespace
	{
		MemberDesc ReachDesc()
		{
			MemberDesc d = PadXRGestures::Describe(PadXRGestures::Gesture::Reach);
			d.res[static_cast<size_t>(Res::LeftStick)] = Claim::Own;
			return d;
		}

		class ReachMember final : public GestureMember
		{
		public:
			ReachMember() : GestureMember(ReachDesc()) {}

		protected:
			PadXRGestures::Result Detect(const TickContext& ctx) override
			{
				return m_b.reach.Step(ctx.input, ctx.wall_ms);
			}
			void ResetDetector() override { m_b.reach.Reset(); }
		};
	}

	std::unique_ptr<Member> NewReachMember() { return std::make_unique<ReachMember>(); }
}
