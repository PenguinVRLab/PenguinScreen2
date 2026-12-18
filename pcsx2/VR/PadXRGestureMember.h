// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/PadXR.h"
#include "VR/PadXRGestureMembers.h"

#include <memory>

namespace VR::PadXR::Gestures
{
	class GestureMember : public Member
	{
	public:
		const MemberDesc& Desc() const override { return m_desc; }
		std::string Configure(const ProfileDB::PadXRMemberSpec& s);
		void Tick(const TickContext& ctx, Outputs& out) override;
		void Transaction(const TransactionContext& ctx, Outputs& out) override;
		void Disarm(DisarmReason reason) override { Reset(); }
		void OnStateLoaded() override { Reset(); }
		u64 Plans() const { return m_plans; }
		bool Running() const { return m_running; }

	protected:
		explicit GestureMember(const MemberDesc& d) : m_desc(d) {}
		virtual PadXRGestures::Result Detect(const TickContext& ctx) = 0;
		virtual void ResetDetector() = 0;
		virtual void Configured() {}

		Built m_b;
		MemberDesc m_desc;

	private:
		void Reset();

		std::array<PadXRGestures::TxStep, PadXRGestures::kMaxSteps> m_steps{};
		size_t m_count = 0;
		u32 m_tx = 0;
		u32 m_end = 0;
		u16 m_withhold = 0;
		bool m_neutral_stick = false;
		bool m_running = false;
		u64 m_plans = 0;
	};

	std::unique_ptr<Member> NewSwingMember();
	std::unique_ptr<Member> NewShakeMember();
	std::unique_ptr<Member> NewCarryMember();
	std::unique_ptr<Member> NewReachMember();
	Factory FactoryOf(std::string_view kind);
}
