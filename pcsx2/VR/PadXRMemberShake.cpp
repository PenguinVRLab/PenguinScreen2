// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRGestureMember.h"

namespace VR::PadXR::Gestures
{
	namespace
	{
		class ShakeMember final : public GestureMember
		{
		public:
			ShakeMember() : GestureMember(PadXRGestures::Describe(PadXRGestures::Gesture::Shake)) {}

		protected:
			PadXRGestures::Result Detect(const TickContext& ctx) override
			{
				PadXRGestures::Gate grabbed;
				return m_b.shake.Step(ctx.input, ctx.wall_ms, grabbed, 0, false);
			}
			void ResetDetector() override { m_b.shake.Reset(); }
		};
	}

	std::unique_ptr<Member> NewShakeMember() { return std::make_unique<ShakeMember>(); }
}
