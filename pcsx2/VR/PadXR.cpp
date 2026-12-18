// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXR.h"

#include "VR/GuestRam.h"
#include "VR/PadXRHeadsetPad.h"
#include "VR/PadXRGestureMember.h"
#include "VR/SeatRecenter.h"
#include "VR/PadLook.h"

#include "common/MemoryInterface.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>

#ifndef PADXR_STANDALONE
#include "Config.h"
#include "Host.h"
#include "Memory.h"
#include "Recording/InputRecording.h"
#include "SIO/Pad/Pad.h"
#include "SIO/Pad/PadBase.h"
#include "SIO/Pad/PadTypes.h"
#include "VMManager.h"
#include "VR/CameraDriver.h"
#include "VR/PadXRBindings.h"
#include "VR/PadXRSettingsModel.h"
#include "VR/SplitState.h"
#include "VR/HeadLookGate.h"
#include "VR/VRProfileDB.h"
#include "VR/WorldProjection.h"
#include "VR/UiPanel.h"
#include "VR/VRInput.h"
#include "VR/SeatSession.h"
#include "VR/XRCompositor.h"
#include "VR/XRSession.h"

#include "common/Console.h"
#include "common/SettingsInterface.h"
#endif

namespace VR::PadXR
{
#ifndef PADXR_STANDALONE
	static_assert(kUiRestStick == Pad::ANALOG_NEUTRAL_POSITION, "the UI's rest stick is the pad's own rest");
#endif

	namespace
	{
		bool BitOk(int bit) { return bit >= 0 && bit < kButtonBits; }
		u16 Bit(int bit) { return static_cast<u16>(1u << bit); }
	}

	void Outputs::press(int bit, u32 transactions)
	{
		if (BitOk(bit) && transactions > 0)
			presses.emplace_back(bit, transactions);
	}

	void Outputs::hold(int bit)
	{
		if (BitOk(bit))
			hold_mask |= Bit(bit);
	}

	void Outputs::own(int bit, bool down)
	{
		if (!BitOk(bit))
			return;
		own_mask |= Bit(bit);
		own_down = down ? (own_down | Bit(bit)) : (own_down & ~Bit(bit));
	}

	void Outputs::stick(Axis axis, Claim mode, float value)
	{
		if (axis >= Axis::Count)
			return;
		sticks[static_cast<size_t>(axis)].Write(mode, value);
		stick_writes++;
	}

	void Outputs::stickOwnByte(Axis axis, u8 value)
	{
		if (axis >= Axis::Count)
			return;
		sticks[static_cast<size_t>(axis)].OwnByte(value);
		stick_writes++;
	}

	void Outputs::stickUnits(Axis axis, int units)
	{
		if (axis >= Axis::Count || units == 0)
			return;
		sticks[static_cast<size_t>(axis)].AddUnits(units);
		stick_writes++;
	}

	void Outputs::stickYield(Axis axis, float value)
	{
		if (axis >= Axis::Count)
			return;
		sticks[static_cast<size_t>(axis)].WriteYield(value);
		stick_writes++;
	}

	void Outputs::pressure(int bit, u8 value, bool own_cell) { pressures.Write(bit, value, own_cell); }
	void Outputs::cue(const Cue& c) { cues.push_back(c); }
	void Outputs::host(HostAction a) { hosts.push_back(a); }

	void Outputs::Clear()
	{
		hold_mask = own_mask = own_down = 0;
		for (StickCell& s : sticks)
			s.Clear();
		pressures.Clear();
		presses.clear();
		cues.clear();
		hosts.clear();
		stick_writes = 0;
	}

	bool Outputs::Empty() const
	{
		if (hold_mask || own_mask || !presses.empty() || !cues.empty() || !hosts.empty() || !pressures.Empty())
			return false;
		for (const StickCell& s : sticks)
			if (!s.Empty())
				return false;
		return true;
	}

	namespace
	{
		struct Armed
		{
			std::unique_ptr<Member> member;
			ArmRequest req;
			bool open = true;
			bool release_due = false;
			Outputs tick_out;
			Outputs tx_out;
			EdgeScheduler sched;
			MemberStatus st;
		};

		struct PortCells
		{
			WordCell word;
			std::array<StickCell, kAxisCount> sticks{};
			PressureCell pressure;
			u64 transactions = 0;
			bool any = false;
			u8 harness_sticks = 0;
			u16 harness_pressure = 0;
			u16 claimed_own = 0;
			u16 releasing = 0;
			u16 claimed_press = 0;
			PressureCell claimed_pressure;
			u16 claimed_harness_pressure = 0;

			void ClearCells()
			{
				word.Clear();
				for (StickCell& s : sticks)
					s.Clear();
				pressure.Clear();
				any = false;
				harness_sticks = 0;
				harness_pressure = 0;
				claimed_own = 0;
				releasing = 0;
				claimed_press = 0;
				claimed_pressure.Clear();
				claimed_harness_pressure = 0;
			}
		};

		struct Kind
		{
			std::string name;
			Factory factory;
		};

		std::mutex s_mutex;
		std::vector<std::unique_ptr<Armed>> s_armed;
		std::array<PortCells, kPorts> s_ports{};

		struct PlayerSticks
		{
			std::array<std::atomic<s16>, kAxisCount> dev{};
			std::array<std::atomic<s16>, kAxisCount> host{};
			std::atomic<bool> seen{false};
		};
		std::array<PlayerSticks, kPorts> s_player{};

		bool PlayerMovedFrom(s16 a, s16 b)
		{
			const float x = static_cast<float>(a) / 127.5f, y = static_cast<float>(b) / 127.5f;
			return x * x + y * y > kPlayerStickRest * kPlayerStickRest;
		}
		u64 s_tick = 0;
		std::atomic<bool> s_builtins{false};
		std::optional<std::array<s8, 2>> s_snap_tried;
		std::optional<std::pair<std::vector<ProfileDB::PadXRMemberSpec>, s8>> s_members_tried;
		std::atomic<bool> s_snap_wanted{false};
		std::atomic<bool> s_hand_rs_to_game{false};
		std::atomic<s8> s_seat_port[kSeats] = {0, 1, kNoPort, kNoPort};
		std::atomic<s8> s_seat_port2[kSeats] = {kNoPort, kNoPort, kNoPort, kNoPort};
		std::atomic<u8> s_seat_source{static_cast<u8>(SeatMapSource::Default)};
		std::atomic<bool> s_seat_multitap{false};
		std::atomic<u8> s_padlook_port{0};
		constexpr u8 kNoPadLookRoute = 0xFF;
		static_assert(kNoPadLookRoute >= kPorts);
		struct SeatRumble
		{
			std::array<bool, kPorts> hands{};
			std::array<bool, kPorts> pad{};
		};
		std::array<SeatRumble, kSeats> s_seat_rumble{};
		std::array<std::array<float, 2>, kPorts> s_port_level{};
		std::array<u32, kSeats> s_seat_last_port{kPorts, kPorts, kPorts, kPorts};
		constexpr bool kTwoPadSeatTakesTheStronger = true;
		std::atomic<u64> s_refusals{0};
		std::atomic<u64> s_cues_sent{0};
		std::atomic<u64> s_cues_dropped{0};

		std::vector<Kind>& Kinds()
		{
			static std::vector<Kind> s_kinds;
			return s_kinds;
		}

		Env& CurrentEnv()
		{
			static Env s_env = DefaultEnv();
			return s_env;
		}

		void Log(const std::string& line)
		{
			if (const Env& e = CurrentEnv(); e.log)
				e.log(line.c_str());
		}

		std::string Name(const Armed& a) { return std::string(a.member->Desc().id); }

		const char* ResName(Res r)
		{
			switch (r)
			{
				case Res::Mic: return "mic";
				case Res::Layers: return "layers";
				case Res::Haptics: return "haptics";
				case Res::RightStick: return "rightStick";
				case Res::LeftStick: return "leftStick";
				case Res::Speed: return "speed";
				default: return "?";
			}
		}

		const char* ReasonName(DisarmReason r)
		{
			switch (r)
			{
				case DisarmReason::GateClosed: return "gate closed";
				case DisarmReason::NeedLost: return "need lost";
				case DisarmReason::OnlineLock: return "online";
				case DisarmReason::ProfileChanged: return "profile changed";
				case DisarmReason::SessionGone: return "session gone";
				case DisarmReason::Reset: return "reset";
				default: return "?";
			}
		}

		void Refuse(std::string_view id, const std::string& reason, std::string* why)
		{
			s_refusals.fetch_add(1, std::memory_order_relaxed);
			Log("member " + std::string(id) + " not armed: " + reason);
			if (why)
				*why = reason;
		}

		bool IsOnline()
		{
			const Env& e = CurrentEnv();
			return e.online && e.online();
		}

		bool SplitActive()
		{
			const Env& e = CurrentEnv();
			return e.split_active && e.split_active();
		}

		bool Deliver(u32 seat, const Cue& c)
		{
			const Env& e = CurrentEnv();
			const float amplitude = std::clamp(c.amplitude, 0.0f, 1.0f);
			const float seconds = static_cast<float>(c.ms) / 1000.0f;
			if (seat != 0)
			{
				if (!CueValid(c) || seat >= kSeats || !e.seat_pulse || !e.seat_pulse(seat, c.hand, amplitude, seconds, c.locus))
				{
					s_cues_dropped.fetch_add(1, std::memory_order_relaxed);
					return false;
				}
				s_cues_sent.fetch_add(1, std::memory_order_relaxed);
				return true;
			}
			if (!CueValid(c) || !e.pulse)
			{
				s_cues_dropped.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			e.pulse(c.hand, amplitude, seconds, c.locus);
			s_cues_sent.fetch_add(1, std::memory_order_relaxed);
			return true;
		}

		std::array<float, 2> SeatLevelLocked(u32 seat, const std::array<bool, kPorts>& carried)
		{
			std::array<float, 2> l{0.0f, 0.0f};
			if constexpr (!kTwoPadSeatTakesTheStronger)
			{
				const u32 last = s_seat_last_port[seat];
				if (last < kPorts && carried[last])
					l = s_port_level[last];
			}
			else
			{
				for (u32 p = 0; p < kPorts; p++)
					if (carried[p])
						for (size_t m = 0; m < 2; m++)
							l[m] = std::max(l[m], s_port_level[p][m]);
			}
			return l;
		}

		void EmitSeatRumbleLocked(u32 seat)
		{
			const Env& e = CurrentEnv();
			const std::array<float, 2> h = SeatLevelLocked(seat, s_seat_rumble[seat].hands);
			if (e.seat_rumble)
			{
				const std::array<float, 2> g = SeatLevelLocked(seat, s_seat_rumble[seat].pad);
				e.seat_rumble(seat, h[0], h[1], g[0], g[1]);
				return;
			}
			if (e.rumble)
				e.rumble(seat, h[0], h[1]);
			if (e.pad_rumble)
			{
				const std::array<float, 2> g = SeatLevelLocked(seat, s_seat_rumble[seat].pad);
				e.pad_rumble(seat, g[0], g[1]);
			}
		}

		void QuietSeatRumbleLocked(u32 seat, s8 port)
		{
			if (seat >= kSeats)
				return;
			bool changed = false;
			for (u32 p = 0; p < kPorts; p++)
				if ((port == kNoPort || static_cast<s8>(p) == port) && s_seat_rumble[seat].hands[p])
				{
					s_seat_rumble[seat].hands[p] = false;
					changed = true;
				}
			if (changed)
				EmitSeatRumbleLocked(seat);
		}

		VRInputSnapshot SeatSnapshotOf(const Env& e, u32 seat)
		{
			if (e.seat_snapshot)
				return e.seat_snapshot(seat);
			return e.snapshot ? e.snapshot() : VRInputSnapshot{};
		}

		bool PadCarriesLocked(u32 seat, u32 port, bool hands_carry, const VRInputSnapshot& snap)
		{
			(void)hands_carry;
			const s8 p = static_cast<s8>(port);
			if (s_seat_port[seat].load(std::memory_order_relaxed) != p && s_seat_port2[seat].load(std::memory_order_relaxed) != p)
				return false;
			if (UiOwnsSeat(seat) || UiOwnsPort(port))
				return false;
			return snap.generation != 0 && snap.actions_active && !snap.stale;
		}

		void RefreshPadRumbleLocked(const std::array<VRInputSnapshot, kSeats>& snaps)
		{
			for (u32 seat = 0; seat < kSeats; seat++)
			{
				SeatRumble& r = s_seat_rumble[seat];
				bool changed = false;
				for (u32 p = 0; p < kPorts; p++)
					if (r.pad[p] && !PadCarriesLocked(seat, p, r.hands[p], snaps[seat]))
					{
						r.pad[p] = false;
						changed = true;
					}
				if (changed)
					EmitSeatRumbleLocked(seat);
			}
		}

		void QuietIfPadMotionLocked(const Armed& a)
		{
			if (a.member->Desc().kind == kPadMotionKind && a.req.port < kPorts)
				QuietSeatRumbleLocked(a.req.seat, static_cast<s8>(a.req.port));
		}

		bool Gated(const Armed& a, const VRInputSnapshot& snap, u32 caps, MemoryInterface* ram, DisarmReason* reason)
		{
			const MemberDesc& d = a.member->Desc();
			const Env& e = CurrentEnv();
			*reason = DisarmReason::GateClosed;
			const u8 g = d.session_gates;
			if (UiOwnsSeat(a.req.seat))
				return false;
			if ((g & SessionGate::LiveSnapshot) && snap.generation == 0)
				return false;
			if ((g & SessionGate::ActionsActive) && !snap.actions_active)
				return false;
			if ((g & SessionGate::NotStale) && snap.stale)
				return false;
			if ((g & SessionGate::NotSplit) && SplitActive())
				return false;
			if ((g & SessionGate::NotReplaying) && e.replaying && e.replaying())
				return false;
			if (d.skeleton_gates_needs && !NeedsMet(d, caps))
			{
				*reason = DisarmReason::NeedLost;
				return false;
			}
			if (d.online == Online::Offline && IsOnline())
			{
				*reason = DisarmReason::OnlineLock;
				return false;
			}
			if (!a.req.gates.empty() && (!ram || !GatePass(*ram, a.req.gates)))
				return false;
			return true;
		}

		void Drain(Armed& a, Outputs& out)
		{
			for (const auto& [bit, count] : out.presses)
			{
				a.sched.Press(bit, count);
				a.st.presses++;
			}
			out.presses.clear();
			for (const Cue& c : out.cues)
			{
				if (Deliver(a.req.seat, c))
					a.st.cues_sent++;
				else
					a.st.cues_dropped++;
			}
			out.cues.clear();
			out.hosts.clear();
			a.st.stick_writes += out.stick_writes;
			out.stick_writes = 0;
		}

		u16 ClaimedOwnBits(const MemberDesc& d)
		{
			if (d.harness)
				return 0xFFFFu;
			u16 m = 0;
			for (size_t i = 0; i < d.buttons.size(); i++)
				if (d.buttons[i] == Claim::Own)
					m |= static_cast<u16>(1u << i);
			return m;
		}

		bool SeatClaimsCompatible(const MemberDesc& a, const MemberDesc& b, bool pad_cells, Res* clash)
		{
			if (pad_cells)
				return ClaimsCompatible(a, b, clash);
			if (a.harness || b.harness)
				return true;
			for (size_t i = 0; i < kResCount; i++)
			{
				const Res r = static_cast<Res>(i);
				if (r == Res::Layers || r == Res::RightStick || r == Res::LeftStick)
					continue;
				if (!ClaimPairCompatible(a.res[i], b.res[i]))
				{
					if (clash)
						*clash = r;
					return false;
				}
			}
			return true;
		}

		u16 ReleasingBits(const MemberDesc& d) { return d.harness ? u16{0} : ClaimedOwnBits(d); }

	}

	u16 StepHolding(EdgeScheduler& s, u16 held)
	{
		if (const u16 in_flight = static_cast<u16>(held & s.down_last & ~s.fresh); in_flight != 0)
			for (int bit = 0; bit < kButtonBits; bit++)
				if (in_flight & (1u << bit))
					s.remaining[bit] = 0;
		std::array<u32, kButtonBits> keep{};
		for (int bit = 0; bit < kButtonBits; bit++)
			if (held & (1u << bit))
				keep[bit] = s.remaining[bit];
		const u16 down = s.Step();
		if (held == 0)
			return down;
		for (int bit = 0; bit < kButtonBits; bit++)
			if (held & (1u << bit))
				s.remaining[bit] = keep[bit];
		s.down_last = static_cast<u16>(s.down_last & ~held);
		return static_cast<u16>(down & ~held);
	}

	namespace
	{
		void Fold(PortCells& p, const Outputs& o, u16 sched_down, bool harness, u16 claimed)
		{
			const u16 pressed = static_cast<u16>(o.hold_mask | sched_down);
			p.claimed_press |= static_cast<u16>(pressed & claimed);
			if (const u16 cp = static_cast<u16>((o.pressures.mask | o.pressures.own_mask) & claimed); cp != 0)
			{
				PressureCell mine = o.pressures;
				mine.mask &= cp;
				mine.own_mask &= cp;
				if (harness)
					p.claimed_harness_pressure |= static_cast<u16>(mine.own_mask & ~p.claimed_pressure.own_mask);
				MergePressureCell(p.claimed_pressure, mine);
			}
			if (harness)
			{
				for (size_t i = 0; i < kAxisCount; i++)
					if (o.sticks[i].has_own && !p.sticks[i].has_own)
						p.harness_sticks |= static_cast<u8>(1u << i);
				p.harness_pressure |= static_cast<u16>(o.pressures.own_mask & ~p.pressure.own_mask);
			}
			p.word.press |= pressed;
			const u16 taken = static_cast<u16>(o.own_mask & claimed & ~p.claimed_own);
			p.claimed_own |= taken;
			p.word.own_mask |= taken;
			p.word.own_down = static_cast<u16>((p.word.own_down & ~taken) | (o.own_down & taken));
			const u16 fresh_unclaimed = static_cast<u16>(o.own_mask & ~claimed & ~p.word.own_mask);
			p.word.own_mask |= fresh_unclaimed;
			p.word.own_down |= static_cast<u16>(o.own_down & fresh_unclaimed);
			for (size_t i = 0; i < kAxisCount; i++)
				p.sticks[i].Merge(o.sticks[i]);
			MergePressureCell(p.pressure, o.pressures);
		}
	}

	namespace
	{
		class PadLookMember final : public Member
		{
		public:
			const MemberDesc& Desc() const override { return PadLookDesc(); }
			void Tick(const TickContext&, Outputs& out) override
			{
				const Env& e = CurrentEnv();
				out.stickUnits(Axis::RX, e.padlook_units ? e.padlook_units() : 0);
			}
		};

		class PadMotionMember final : public Member
		{
		public:
			const MemberDesc& Desc() const override { return Motion::Desc(); }
			void Tick(const TickContext& ctx, Outputs& out) override
			{
				const Env& e = CurrentEnv();
				const Motion::Settings s = e.motion ? e.motion() : Motion::Settings{};
				if (!m_logged || s.enabled != m_enabled || s.from_profile != m_from_profile)
				{
					m_logged = true;
					m_enabled = s.enabled;
					m_from_profile = s.from_profile;
					const std::string who = "padMotion seat " + std::to_string(ctx.seat);
					Log(s.enabled ? who + " -> pad " + std::to_string(ctx.port) + " (map: " +
										(s.from_profile ? "profile" : "default") + ")" :
									who + " off (" + (s.from_profile ? "profile or switch" : "switch") + ")");
				}
				Motion::PadState ps;
				ps.analog = e.pad_analog ? e.pad_analog(ctx.port) : true;
				ps.head_driven = e.head_driven && e.head_driven();
				if (e.control_owned)
					for (int h = 0; h < 2; h++)
						ps.owned[h] = e.control_owned(ctx.seat, h);
				for (int stick = 0; stick < 2; stick++)
					ps.player_stick[stick] = PlayerStickMoved(ctx.port, stick);
				ps.right_to_game = ctx.seat == 0 && s_hand_rs_to_game.load(std::memory_order_relaxed);
				const Motion::Frame f = Motion::Map(ctx.input, s, ps, m_latch);
				if (e.motion_trace && e.motion_trace())
				{
					const u16 mask = Motion::InputMask(ctx.input);
					if (mask != m_trace_mask)
					{
						m_trace_mask = mask;
						static constexpr const char* names[] = {"A", "B", "X", "Y", "LT", "RT", "LG", "RG", "L3", "R3",
							"LS", "RS"};
						std::string in;
						for (int i = 0; i < 12; i++)
							if (mask & (1u << i))
								in += std::string(in.empty() ? "" : "+") + names[i];
						char hold[8];
						std::snprintf(hold, sizeof(hold), "%04x", f.hold);
						Log("padMotion seat " + std::to_string(ctx.seat) + " input " + (in.empty() ? "-" : in) +
							" hold 0x" + hold);
					}
				}
				for (int bit = 0; bit < kButtonBits; bit++)
					if ((f.hold >> bit) & 1)
						out.hold(bit);
				for (int bit = 0; bit < kButtonBits; bit++)
					if ((f.pressure_mask >> bit) & 1)
						out.pressure(bit, f.pressure[bit]);
				for (size_t i = 0; i < kAxisCount; i++)
					if ((f.stick_mask >> i) & 1)
						out.stickYield(static_cast<Axis>(i), f.stick[i]);
			}
			void Disarm(DisarmReason) override
			{
				m_latch = {};
				m_trace_mask = 0xFFFF;
			}
			void OnStateLoaded() override { m_latch = {}; }

		private:
			Motion::ChordLatch m_latch;
			bool m_logged = false;
			bool m_enabled = false;
			bool m_from_profile = false;
			u16 m_trace_mask = 0xFFFF;
		};
	}

	bool SeatToPort(u32 seat, u32* port)
	{
		if (seat >= kSeats)
			return false;
		const s8 p = s_seat_port[seat].load(std::memory_order_relaxed);
		if (p < 0)
			return false;
		*port = static_cast<u32>(p);
		return true;
	}

	SeatPortMap CurrentSeatMap()
	{
		SeatPortMap m;
		for (u32 seat = 0; seat < kSeats; seat++)
		{
			m.port[seat] = s_seat_port[seat].load(std::memory_order_relaxed);
			m.port2[seat] = s_seat_port2[seat].load(std::memory_order_relaxed);
		}
		m.source = static_cast<SeatMapSource>(s_seat_source.load(std::memory_order_relaxed));
		m.multitap_port1 = s_seat_multitap.load(std::memory_order_relaxed);
		return m;
	}

	namespace
	{

		const MemberDesc& SnapTurnDesc()
		{
			static const MemberDesc d = [] {
				MemberDesc m;
				m.id = kSnapTurnKind;
				m.kind = kSnapTurnKind;
				m.primitives = Prim::R1Source | Prim::R6Detector | Prim::R7Output | Prim::R8Gate | Prim::R9Resource;
				m.needs = {Need::HeadPose, 0, 0, 0};
				m.res[static_cast<size_t>(Res::RightStick)] = Claim::Own;
				m.family = Family::PAD;
				m.route = Route::Merge;
				m.online = Online::Any;
				m.clock = Clock::Game;
				m.session_gates = SessionGate::LiveSnapshot | SessionGate::NotReplaying;
				return m;
			}();
			return d;
		}
		class SnapTurnMember final : public Member
		{
		public:
			const MemberDesc& Desc() const override { return SnapTurnDesc(); }
			void Tick(const TickContext& ctx, Outputs& out) override
			{
				const Env& e = CurrentEnv();
				const Motion::Settings s = e.motion ? e.motion() : Motion::Settings{};
				const bool applies =
					SnapTurn::Applies(s.snap_turn, s.right_stick, ctx.seat, e.camera_armed && e.camera_armed());
				static const std::vector<ProfileDB::CameraGuard> s_no_gate;
				const std::vector<ProfileDB::CameraGuard>* when = e.snap_turn_when ? e.snap_turn_when() : nullptr;
				const SnapTurn::Gate gate = SnapTurn::ReadGate(ctx.ram, when ? *when : s_no_gate);
				const SnapTurn::TurnOption opt = e.turn_option ? e.turn_option() : SnapTurn::TurnOption{};
				u8 pad_rx = PlayerStickByte(ctx.port, Axis::RX);
				const s8 first = s_seat_port[0].load(std::memory_order_relaxed);
				const s8 second = s_seat_port2[0].load(std::memory_order_relaxed);
				if (second != kNoPort && static_cast<s8>(ctx.port) == second && first != second)
				{
					if (SnapTurn::SecondPadOwned(applies, gate, opt.pad))
					{
						out.stickOwnByte(Axis::RX, kUiRestStick);
						out.stickOwnByte(Axis::RY, kUiRestStick);
					}
					return;
				}
				if (second != kNoPort && second != static_cast<s8>(ctx.port))
					pad_rx = SnapTurn::WiderStick(pad_rx, PlayerStickByte(static_cast<u32>(second), Axis::RX));
				const SnapTurn::OptionChange oc = SnapTurn::TrackOption(m_option, opt, m_state);
				if (oc.drop_pending)
					SnapTurn::Drop();
				if (oc.log)
					Log(SnapTurn::OptionLine(opt));
				SnapTurn::PublishAngle(opt.deg);
				const bool hand_on = s.enabled;
				const float hand_x = SnapTurn::HandX(ctx.input, hand_on);
				const SnapTurn::GatedDecision g = SnapTurn::DecideStyled(hand_x, pad_rx, applies, gate, opt.pad, m_state);
				s_hand_rs_to_game.store(SnapTurn::HandStickToGame(opt.pad, applies, gate), std::memory_order_relaxed);
				{
					float mag = std::max(SnapTurn::StickMag(PlayerStickByte(ctx.port, Axis::RX), PlayerStickByte(ctx.port, Axis::RY)),
						SnapTurn::HandMag(ctx.input, hand_on));
					if (second != kNoPort && second != static_cast<s8>(ctx.port))
						mag = std::max(mag, SnapTurn::StickMag(PlayerStickByte(static_cast<u32>(second), Axis::RX),
												PlayerStickByte(static_cast<u32>(second), Axis::RY)));
					const bool ui = e.ui_owns_input && e.ui_owns_input();
					const bool moved =
						SnapTurn::TrackMoved(mag, opt.pad == SnapTurn::PadTurn::Controller && applies && !ui, m_moved);
					SnapTurn::PublishOverride(moved);
				}
				const SnapTurn::Decision& d = g.d;
				if (g.drop_pending)
					SnapTurn::Drop();
				if (const char* line = SnapTurn::GateChangeLine(m_gate, gate))
					Log(line);
				m_gate = gate;
				SnapTurn::Publish(d.step);
				if (d.own_stick)
				{
					out.stickOwnByte(Axis::RX, kUiRestStick);
					out.stickOwnByte(Axis::RY, kUiRestStick);
				}
			}
			void Disarm(DisarmReason) override
			{
				m_state = {};
				m_moved = {};
				SnapTurn::PublishOverride(false);
				s_hand_rs_to_game.store(false, std::memory_order_relaxed);
				m_gate = SnapTurn::Gate::Hold;
				m_option.reset();
			}
			void OnStateLoaded() override { m_state = {}; }

		private:
			SnapTurn::State m_state;
			SnapTurn::MovedState m_moved;
			SnapTurn::Gate m_gate = SnapTurn::Gate::Hold;
			std::optional<SnapTurn::TurnOption> m_option;
		};

		void ArmSeatMap(const SeatPortMap& m)
		{
			for (u32 seat = 0; seat < kSeats; seat++)
			{
				s_seat_port[seat].store(m.port[seat], std::memory_order_relaxed);
				s_seat_port2[seat].store(m.port2[seat], std::memory_order_relaxed);
			}
			s_seat_source.store(static_cast<u8>(m.source), std::memory_order_relaxed);
			s_seat_multitap.store(m.multitap_port1, std::memory_order_relaxed);
			if (m.source == SeatMapSource::MultitapOff)
			{
				u32 seats = 0;
				for (u32 seat = 0; seat < kSeats; seat++)
					seats += m.port[seat] != kNoPort;
				std::string ports;
				for (u32 seat = 0; seat < kSeats; seat++)
					if (m.port[seat] != kNoPort)
						ports += std::string(ports.empty() ? "" : ", ") + PortLabel(m.port[seat]);
				Log("seat map: the game's profile declares a multitap on port 1 and the emulator's multitap is off: " +
					std::to_string(seats) + " seats (" + ports + ")");
				if (const Env& e = CurrentEnv(); e.notice)
					e.notice(("Multitap off: " + std::to_string(seats) + (seats == 1 ? " seat" : " seats")).c_str());
			}
			const bool motion = CurrentEnv().motion != nullptr;
			std::string why;
			for (u32 seat = 0; seat < kSeats; seat++)
			{
				const std::string who = "seat map: seat " + std::to_string(seat) + " (player " + std::to_string(seat + 1) + ")";
				const char* src = SeatMapSourceName(m.source);
				if (m.port[seat] == kNoPort)
				{
					Log(who + " has no port in this game (map: " + src + "): idle");
					continue;
				}
				Log(who + " -> port " + PortLabel(m.port[seat]) + " (pad " + std::to_string(m.port[seat]) + ", map: " + src + ")");
				if (!motion)
					continue;
				ArmRequest req;
				req.seat = seat;
				req.port = static_cast<u32>(m.port[seat]);
				if (!Arm(Create(kPadMotionKind), req, &why))
					Log("padMotion built-in not armed on seat " + std::to_string(seat) + ": " + why);
			}
			for (u32 seat = 0; seat < kSeats; seat++)
			{
				if (m.port2[seat] == kNoPort)
					continue;
				Log("seat map: seat " + std::to_string(seat) + " (player " + std::to_string(seat + 1) + ") also -> port " +
					PortLabel(m.port2[seat]) + " (pad " + std::to_string(m.port2[seat]) + ", map: " +
					SeatMapSourceName(m.source) + "): one seat on two pads");
				if (!motion)
					continue;
				ArmRequest req;
				req.seat = seat;
				req.port = static_cast<u32>(m.port2[seat]);
				if (!Arm(Create(kPadMotionKind), req, &why))
					Log("padMotion built-in not armed on seat " + std::to_string(seat) + " second pad: " + why);
			}
		}

		void ArmPadLook(const SeatPortMap& m)
		{
			s_padlook_port.store(kNoPadLookRoute, std::memory_order_relaxed);
			ArmRequest req;
			if (m.port[0] == kNoPort)
			{
				Log("padLook built-in not armed: seat 0 has no port in this game");
				return;
			}
			req.port = static_cast<u32>(m.port[0]);
			std::string why;
			if (!Arm(Create(kPadLookKind), req, &why))
				Log("padLook built-in not armed: " + why);
			else
				s_padlook_port.store(static_cast<u8>(req.port), std::memory_order_relaxed);
		}

		SeatPortMap ResolveFromEnv()
		{
			const Env& e = CurrentEnv();
			return ResolveSeatPorts(e.seat_ports ? e.seat_ports() : SeatPortConfig{});
		}

		void RefreshSeatMap()
		{
			const SeatPortMap m = ResolveFromEnv();
			if (m == CurrentSeatMap())
				return;
			const bool move_padlook = m.port[0] != CurrentSeatMap().port[0];
			{
				std::lock_guard lock(s_mutex);
				s_snap_tried.reset();
				s_members_tried.reset();
				for (auto it = s_armed.begin(); it != s_armed.end();)
				{
					const std::string_view kind = (*it)->member->Desc().kind;
					if (kind == kPadMotionKind || kind == kSnapTurnKind || (move_padlook && kind == kPadLookKind))
					{
						(*it)->member->Disarm(DisarmReason::ProfileChanged);
						QuietIfPadMotionLocked(**it);
						Log("disarmed " + Name(**it) + " on seat " + std::to_string((*it)->req.seat) + ": the seat map changed");
						it = s_armed.erase(it);
					}
					else
						++it;
				}
			}
			if (move_padlook)
				ArmPadLook(m);
			ArmSeatMap(m);
		}

		void RefreshSnapTurn()
		{
			const Env& e = CurrentEnv();
			if (!e.camera_armed || !e.motion)
				return;
			const Motion::Settings s = e.motion();
			const SeatPortMap m = CurrentSeatMap();
			std::array<s8, 2> want{kNoPort, kNoPort};
			s_snap_wanted.store(SnapTurn::Wanted(s.snap_turn, s.right_stick), std::memory_order_relaxed);
			if (SnapTurn::Wanted(s.snap_turn, s.right_stick) && m.port[0] != kNoPort)
			{
				want[0] = m.port[0];
				if (m.port2[0] != m.port[0])
					want[1] = m.port2[0];
			}
			{
				std::lock_guard lock(s_mutex);
				if (s_snap_tried.has_value() && *s_snap_tried == want)
					return;
				for (auto it = s_armed.begin(); it != s_armed.end();)
				{
					if ((*it)->member->Desc().kind == kSnapTurnKind)
					{
						(*it)->member->Disarm(DisarmReason::ProfileChanged);
						Log("disarmed " + Name(**it) + " on seat 0: the title's profile does not turn snap turn on");
						it = s_armed.erase(it);
					}
					else
						++it;
				}
				s_snap_tried = want;
			}
			std::string why;
			for (size_t i = 0; i < want.size(); i++)
			{
				if (want[i] == kNoPort)
					continue;
				ArmRequest req;
				req.seat = 0;
				req.port = static_cast<u32>(want[i]);
				if (!Arm(Create(kSnapTurnKind), req, &why))
					Log(i == 0 ? "snapTurn built-in not armed on seat 0: " + why :
								 "snapTurn built-in not armed on seat 0 second pad: " + why);
			}
		}

		void RefreshProfileMembers()
		{
			const Env& e = CurrentEnv();
			if (!e.padxr_members)
				return;
			static const std::vector<ProfileDB::PadXRMemberSpec> s_none;
			const std::vector<ProfileDB::PadXRMemberSpec>* got = e.padxr_members();
			const std::vector<ProfileDB::PadXRMemberSpec>& list = got ? *got : s_none;
			const s8 port = CurrentSeatMap().port[0];
			{
				std::lock_guard lock(s_mutex);
				if (s_members_tried.has_value() && s_members_tried->second == port && s_members_tried->first == list)
					return;
				for (auto it = s_armed.begin(); it != s_armed.end();)
				{
					if (Gestures::IsMemberKind((*it)->member->Desc().id))
					{
						(*it)->member->Disarm(DisarmReason::ProfileChanged);
						Log("disarmed " + Name(**it) + " on seat 0: the title's profile padxr.members changed");
						it = s_armed.erase(it);
					}
					else
						++it;
				}
				s_members_tried.emplace(list, port);
			}
			const std::vector<ProfileDB::PadXRMemberSpec>& arm = list;
			if (port == kNoPort)
				return;
			for (const ProfileDB::PadXRMemberSpec& spec : arm)
			{
				std::unique_ptr<Member> m = Create(spec.kind);
				std::string why = m ? static_cast<Gestures::GestureMember&>(*m).Configure(spec) :
									  std::string("not a registered member kind");
				if (why.empty())
				{
					ArmRequest req;
					req.seat = 0;
					req.port = static_cast<u32>(port);
					req.gates = spec.when;
					if (Arm(std::move(m), req, &why))
						continue;
				}
				Log("gesture member " + spec.kind + " not armed on seat 0: " + why);
			}
		}
	}


	const MemberDesc& PadLookDesc()
	{
		static const MemberDesc d = [] {
			MemberDesc m;
			m.id = "padLook";
			m.kind = kPadLookKind;
			m.primitives = Prim::R1Source | Prim::R7Output | Prim::R8Gate | Prim::R9Resource | Prim::R12GameState;
			m.needs = {Need::HeadPose, 0, 0, 0};
			m.res[static_cast<size_t>(Res::RightStick)] = Claim::Add;
			m.family = Family::PAD;
			m.route = Route::Merge;
			m.online = Online::Any;
			m.clock = Clock::Game;
			m.session_gates = SessionGate::NotSplit;
			m.skeleton_gates_needs = false;
			return m;
		}();
		return d;
	}

	bool RegisterKind(std::string_view kind, Factory f)
	{
		std::lock_guard lock(s_mutex);
		for (const Kind& k : Kinds())
			if (k.name == kind)
				return false;
		Kinds().push_back({std::string(kind), f});
		return true;
	}

	std::unique_ptr<Member> Create(std::string_view kind)
	{
		Factory f = nullptr;
		{
			std::lock_guard lock(s_mutex);
			for (const Kind& k : Kinds())
				if (k.name == kind)
					f = k.factory;
		}
		return f ? f() : nullptr;
	}

	bool Arm(std::unique_ptr<Member> member, const ArmRequest& req, std::string* why)
	{
		if (!member)
		{
			Refuse("?", "no member", why);
			return false;
		}
		const MemberDesc& d = member->Desc();
		if (req.seat >= kSeats || req.port >= kPorts)
		{
			Refuse(d.id, "seat or port out of range", why);
			return false;
		}
		if (d.online == Online::Offline && IsOnline())
		{
			Refuse(d.id, "online (the network adapter is on, or the online lock)", why);
			return false;
		}
		std::lock_guard lock(s_mutex);
		for (const auto& a : s_armed)
		{
			const bool same_seat = a->req.seat == req.seat;
			const bool same_port = a->req.port == req.port;
			if (const MemberDesc& o = a->member->Desc();
				!same_seat && a->req.port == req.port && !d.harness && !o.harness)
			{
				for (const Res r : {Res::RightStick, Res::LeftStick})
				{
					if (!ClaimPairCompatible(d.Of(r), o.Of(r)))
					{
						Refuse(d.id, std::string("claim clash on ") + ResName(r) + " with " + std::string(o.id), why);
						return false;
					}
				}
			}
			const bool same_pad = a->req.port == req.port;
			if (!same_seat && !same_pad)
				continue;
			const bool pad_cells = same_port;
			const MemberDesc& o = a->member->Desc();
			if (same_seat)
			{
				if (o.id == d.id && same_port)
				{
					Refuse(d.id, "already armed", why);
					return false;
				}
				Res clash = Res::Count;
				if (!SeatClaimsCompatible(d, o, pad_cells, &clash))
				{
					Refuse(d.id, std::string("claim clash on ") + ResName(clash) + " with " + std::string(o.id), why);
					return false;
				}
			}
			if (int bit = -1; (same_pad || pad_cells) && !ButtonClaimsCompatible(d, o, &bit))
			{
				Refuse(d.id, std::string("button claim clash on ") + kButtonNames[static_cast<size_t>(bit)] + " with " +
								 std::string(o.id), why);
				return false;
			}
		}
		std::string member_why;
		if (!member->Arm(&member_why))
		{
			Refuse(d.id, member_why.empty() ? std::string("refused by the member") : member_why, why);
			return false;
		}
		auto a = std::make_unique<Armed>();
		a->st.id = std::string(d.id);
		a->st.kind = std::string(d.kind);
		a->st.seat = req.seat;
		a->st.port = req.port;
		a->member = std::move(member);
		a->req = req;
		Log("armed " + a->st.id + " (" + a->st.kind + ") on seat " + std::to_string(req.seat) + " port " +
			std::to_string(req.port));
		s_armed.push_back(std::move(a));
		return true;
	}

	void DisarmAll(DisarmReason reason)
	{
		std::lock_guard lock(s_mutex);
		for (auto& a : s_armed)
		{
			a->member->Disarm(reason);
			QuietIfPadMotionLocked(*a);
			Log("disarmed " + Name(*a) + ": " + ReasonName(reason));
		}
		for (u32 seat = 0; seat < kSeats; seat++)
			if (std::find(s_seat_rumble[seat].pad.begin(), s_seat_rumble[seat].pad.end(), true) != s_seat_rumble[seat].pad.end())
			{
				s_seat_rumble[seat].pad.fill(false);
				EmitSeatRumbleLocked(seat);
			}
		s_armed.clear();
		s_snap_tried.reset();
		s_members_tried.reset();
		s_snap_wanted.store(false, std::memory_order_relaxed);
		s_builtins.store(false, std::memory_order_release);
	}

	void EnsureBuiltins()
	{
		if (s_builtins.load(std::memory_order_acquire)) [[likely]]
			return;
		{
			std::lock_guard lock(s_mutex);
			if (s_builtins.load(std::memory_order_relaxed))
				return;
			s_builtins.store(true, std::memory_order_release);
		}
		RegisterKind(kPadLookKind, [] { return std::unique_ptr<Member>(new PadLookMember()); });
		std::string why;
		const SeatPortMap map = ResolveFromEnv();
		ArmPadLook(map);
		if (CurrentEnv().motion)
			RegisterKind(kPadMotionKind, [] { return std::unique_ptr<Member>(new PadMotionMember()); });
		if (CurrentEnv().camera_armed)
			RegisterKind(kSnapTurnKind, [] { return std::unique_ptr<Member>(new SnapTurnMember()); });
		if (CurrentEnv().padxr_members)
			for (std::string_view k : {Gestures::kSwing, Gestures::kShake, Gestures::kCarry, Gestures::kReach})
				RegisterKind(k, Gestures::FactoryOf(k));
		ArmSeatMap(map);
	}

	static void TickOnce()
	{
		EnsureBuiltins();
		RefreshSeatMap();
		RefreshSnapTurn();
		RefreshProfileMembers();
		const Env& e = CurrentEnv();
		std::array<VRInputSnapshot, kSeats> snaps;
		snaps[0] = e.snapshot ? e.snapshot() : VRInputSnapshot{};
		for (u32 seat = 0; seat < kSeats; seat++)
		{
			if (e.seat_snapshot)
				snaps[seat] = e.seat_snapshot(seat);
			else if (seat != 0)
				snaps[seat] = snaps[0];
		}
		std::array<u32, kSeats> seat_caps;
		for (u32 seat = 0; seat < kSeats; seat++)
			seat_caps[seat] = CapsFromSnapshot(snaps[seat]);
		MemoryInterface* ram = e.ram ? e.ram() : nullptr;
		const double wall = e.wall_ms ? e.wall_ms() : 0.0;

		std::lock_guard lock(s_mutex);
		s_tick++;
		for (auto& ap : s_armed)
		{
			Armed& a = *ap;
			const u32 seat = a.req.seat < kSeats ? a.req.seat : 0;
			const VRInputSnapshot& snap = snaps[seat];
			const u32 caps = seat_caps[seat];
			DisarmReason reason;
			if (!Gated(a, snap, caps, ram, &reason))
			{
				if (a.open)
				{
					a.open = false;
					a.release_due = true;
					a.tick_out.Clear();
					a.sched.Reset();
					a.member->Disarm(reason);
					QuietIfPadMotionLocked(a);
					Log("disarmed " + Name(a) + ": " + ReasonName(reason));
				}
				continue;
			}
			if (!a.open)
			{
				std::string why;
				if (!a.member->Arm(&why))
					continue;
				a.open = true;
				Log("armed " + Name(a) + " again (its gates hold)");
			}
			a.tick_out.Clear();
			TickContext ctx{a.req.seat, a.req.port, s_tick, wall, snap, caps, ram};
			a.member->Tick(ctx, a.tick_out);
			a.st.ticks++;
			Drain(a, a.tick_out);
		}
		RefreshPadRumbleLocked(snaps);
	}

	void Tick()
	{
		TickOnce();
	}

	void OnStateLoaded()
	{
		std::lock_guard lock(s_mutex);
		for (auto& a : s_armed)
		{
			a->sched.Reset();
			a->tx_out.Clear();
			a->member->OnStateLoaded();
		}
	}

	namespace
	{
		std::atomic<u16> s_hold_back[kSeats] = {};

		struct PollPads
		{
			u32 n = 0;
			HeadsetPad::Pad pad[kSeats];
		};
		PollPads s_poll_pads[kPorts];

		u32 ReadHeadsetPads(u32 port, bool ui_owns_input, HeadsetPad::Pad* out)
		{
			u32 n = 0;
			for (u32 seat = 0; seat < kSeats; seat++)
			{
				const s8 p1 = s_seat_port[seat].load(std::memory_order_relaxed);
				const s8 p2 = s_seat_port2[seat].load(std::memory_order_relaxed);
				const bool here = (p1 != kNoPort && static_cast<u32>(p1) == port) || (p2 != kNoPort && static_cast<u32>(p2) == port);
				if (!here)
					continue;
				HeadsetPad::Pad p;
				const bool present = HeadsetPad::Get(seat, &p);
				u16 held = s_hold_back[seat].load(std::memory_order_relaxed);
				u16 down = 0;
				if (present || ui_owns_input)
					down = HeadsetPad::HoldBack(ui_owns_input, present ? p.down : u16{0}, &held);
				s_hold_back[seat].store(held, std::memory_order_relaxed);
				if (!present)
					continue;
				p.down = down;
				out[n++] = p;
			}
			return n;
		}

		u32 HeadsetPadsOn(u32 port, HeadsetPad::Pad* out)
		{
			const PollPads& pp = s_poll_pads[port < kPorts ? port : 0];
			for (u32 i = 0; i < pp.n; i++)
				out[i] = pp.pad[i];
			return port < kPorts ? pp.n : 0;
		}

		constexpr u16 kPressureButtons = [] {
			u16 m = 0;
			for (int bit : kPressureBit)
				m |= static_cast<u16>(1u << bit);
			return m;
		}();

		constexpr Axis PartnerOf(Axis a)
		{
			switch (a)
			{
				case Axis::LX: return Axis::LY;
				case Axis::LY: return Axis::LX;
				case Axis::RX: return Axis::RY;
				default: return Axis::RX;
			}
		}
	}

	void OnPollByte(u32 port, size_t byte_index)
	{
		if (byte_index == 3)
			OnTransaction(port);
	}

	void OnTransaction(u32 port)
	{
		if (port >= kPorts)
			return;
		s_poll_pads[port].n = ReadHeadsetPads(port, UiOwnsPort(port), s_poll_pads[port].pad);
		if (!s_player[port].seen.exchange(false, std::memory_order_relaxed))
		{
			for (std::atomic<s16>& d : s_player[port].dev)
				d.store(0, std::memory_order_relaxed);
			for (std::atomic<s16>& d : s_player[port].host)
				d.store(0, std::memory_order_relaxed);
		}
		EnsureBuiltins();
		PortCells& p = s_ports[port];
		p.transactions++;
		p.ClearCells();
		std::lock_guard lock(s_mutex);
		if (s_armed.empty())
			return;
		const bool split = SplitActive();
		u16 releasing_now = 0;
		for (const auto& ap : s_armed)
		{
			const Armed& a = *ap;
			if (a.req.port != port || !a.release_due)
				continue;
			if (a.open && split && (a.member->Desc().session_gates & SessionGate::NotSplit))
				continue;
			releasing_now |= ReleasingBits(a.member->Desc());
		}
		for (auto& ap : s_armed)
		{
			Armed& a = *ap;
			if (a.req.port != port)
				continue;
			if (!a.open)
			{
				if (a.release_due)
					p.releasing |= ReleasingBits(a.member->Desc());
				a.release_due = false;
				continue;
			}
			if (split && (a.member->Desc().session_gates & SessionGate::NotSplit))
				continue;
			if (a.release_due)
			{
				a.release_due = false;
				p.releasing |= ReleasingBits(a.member->Desc());
				for (size_t i = 0; i < kAxisCount; i++)
					p.sticks[i].Merge(a.tick_out.sticks[i]);
				a.st.transactions++;
				continue;
			}
			a.tx_out.Clear();
			TransactionContext ctx{port, p.transactions};
			a.member->Transaction(ctx, a.tx_out);
			Drain(a, a.tx_out);
			const MemberDesc& desc = a.member->Desc();
			const u16 claimed = ClaimedOwnBits(desc);
			const u16 down = StepHolding(a.sched, static_cast<u16>(releasing_now & ~claimed));
			a.st.transactions++;
			Fold(p, a.tick_out, down, desc.harness, claimed);
			Fold(p, a.tx_out, 0, desc.harness, claimed);
		}
		if (const u16 drop = static_cast<u16>(p.releasing & p.word.own_mask & ~p.claimed_own); drop != 0)
		{
			p.word.own_mask &= static_cast<u16>(~drop);
			p.word.own_down &= static_cast<u16>(~drop);
		}
		if (const u16 rel = p.releasing; rel != 0)
		{
			p.word.press = static_cast<u16>((p.word.press & ~rel) | (p.claimed_press & rel));
			p.pressure.mask = static_cast<u16>((p.pressure.mask & ~rel) | (p.claimed_pressure.mask & rel));
			p.pressure.own_mask = static_cast<u16>((p.pressure.own_mask & ~rel) | (p.claimed_pressure.own_mask & rel));
			for (int bit = 0; bit < kButtonBits; bit++)
				if (rel & (1u << bit))
					p.pressure.value[bit] = p.claimed_pressure.value[bit];
			p.harness_pressure = static_cast<u16>((p.harness_pressure & ~rel) | (p.claimed_harness_pressure & rel));
		}
		p.any = !p.word.Empty() || !p.pressure.Empty();
		for (const StickCell& s : p.sticks)
			p.any = p.any || !s.Empty();
	}

	bool UiOwnsInput()
	{
		const Env& e = CurrentEnv();
		return e.ui_owns_input && e.ui_owns_input();
	}

	bool UiOwnsSeat(u32 seat)
	{
		return seat == kUiSeat && UiOwnsInput();
	}

	bool UiOwnsPort(u32 port)
	{
		if (!UiOwnsInput())
			return false;
		const s8 p1 = s_seat_port[kUiSeat].load(std::memory_order_relaxed);
		const s8 p2 = s_seat_port2[kUiSeat].load(std::memory_order_relaxed);
		return (p1 != kNoPort && static_cast<u32>(p1) == port) || (p2 != kNoPort && static_cast<u32>(p2) == port);
	}

	bool IsPlayerOnesDevice(u32 device_ports, bool lone_pad)
	{
		if (device_ports == 0 || lone_pad)
			return true;
		u32 mine = 0;
		for (const s8 p : {s_seat_port[kUiSeat].load(std::memory_order_relaxed), s_seat_port2[kUiSeat].load(std::memory_order_relaxed)})
			if (p != kNoPort && p < 32)
				mine |= 1u << static_cast<u32>(p);
		return (device_ports & mine) != 0;
	}

	bool MenuTakesDevice(u32 device_ports, bool lone_pad)
	{
		return !UiOwnsInput() || IsPlayerOnesDevice(device_ports, lone_pad);
	}

	bool IsLonePad(u32 device, const std::vector<ConnectedDevice>& connected, bool other_seat_live, bool player_one_headset_pad)
	{
		if (player_one_headset_pad)
			return false;
		if (other_seat_live)
			return false;
		u32 gamepads = 0;
		bool device_is_gamepad = false;
		for (const ConnectedDevice& d : connected)
		{
			if (d.gamepad)
			{
				gamepads++;
				if (d.id == device)
					device_is_gamepad = true;
			}
			if (d.id != device && d.ports != 0 && IsPlayerOnesDevice(d.ports, false))
				return false;
		}
		return gamepads == 1 && device_is_gamepad;
	}

	bool MenuOpensFromDevice(u32 device_ports, bool lone_pad)
	{
		return IsPlayerOnesDevice(device_ports, lone_pad);
	}

	bool MenuHotkeyRefused(bool gamepad, bool vr_session_running, bool ui_owns_input, u32 device_ports, bool lone_pad)
	{
		if (!gamepad)
			return false;
		if (!vr_session_running && !ui_owns_input)
			return false;
		return !MenuOpensFromDevice(device_ports, lone_pad);
	}

	std::optional<float> MenuHeld::Value(u32 device, u32 key, float value, const Takes& takes)
	{
		std::unordered_set<u32>& held = m_held[device];
		if (!takes(device))
		{
			if (held.erase(key) == 0)
				return std::nullopt;
			if (TakenDeviceHolds(device, key, takes))
				return std::nullopt;
			return 0.0f;
		}
		if (value != 0.0f)
			held.insert(key);
		else
			held.erase(key);
		return value;
	}

	void MenuHeld::ReleaseRefused(const Takes& takes, const Release& release)
	{
		for (auto& [device, held] : m_held)
		{
			if (held.empty() || takes(device))
				continue;
			for (const u32 key : held)
				release(device, key, !TakenDeviceHolds(device, key, takes));
			held.clear();
		}
	}

	bool MenuHeld::TakenDeviceHolds(u32 except, u32 key, const Takes& takes) const
	{
		if (key & kAxisTag)
			return false;
		for (const auto& [device, held] : m_held)
			if (device != except && held.count(key) != 0 && takes(device))
				return true;
		return false;
	}

	u32 Word(u32 port, u32 raw)
	{
		if (UiOwnsPort(port)) [[unlikely]]
			return raw | 0xFFFFu;
		if (port >= kPorts) [[unlikely]]
			return raw;
		HeadsetPad::Pad hp[kSeats];
		for (u32 i = 0, n = HeadsetPadsOn(port, hp); i < n; i++)
			raw = HeadsetPad::TwoPadsOnOnePort::Word(raw, hp[i].down);
		if (!s_ports[port].any) [[likely]]
			return raw;
		return MergeWord(raw, s_ports[port].word);
	}

	namespace
	{
		SeatRecenter::ChordEdges s_chord_edges;
	}

	void Chord(u32 port, u32 buttons)
	{
		const auto held = [buttons](u32 bit) { return (buttons & (1u << bit)) == 0; };
		const int p = static_cast<int>(port);
		if (!SeatRecenter::ChordEdge(s_chord_edges, p, held(2), held(3), held(9), held(10)))
			return;
		const Env& e = CurrentEnv();
		SeatRecenter::Seats seats;
		seats.live[1] = e.seat1_live && e.seat1_live();
		unsigned extra = e.extra_seats ? e.extra_seats() : 0u;
		for (int seat = 2; seat <= SeatRecenter::kMaxSeats; seat++)
			seats.live[seat] = (extra & SeatRecenter::SeatBit(seat)) != 0;
		const unsigned reach = SeatRecenter::ChordRecenters(p, seats);
		if ((reach & SeatRecenter::SeatBit(1)) && e.host)
			e.host(HostAction::Recenter, 1);
		if ((reach & extra) && e.host_seats)
			e.host_seats(HostAction::Recenter, reach & extra);
	}

	bool SnapTurnWantedNow()
	{
		return s_snap_wanted.load(std::memory_order_relaxed);
	}

	u8 PlayerStickByte(u32 port, Axis axis)
	{
		if (port >= kPorts || axis >= Axis::Count)
			return kUiRestStick;
		return static_cast<u8>(std::clamp(s_player[port].dev[static_cast<size_t>(axis)].load(std::memory_order_relaxed) + 0x7F, 0, 255));
	}

	bool PlayerStickMoved(u32 port, int stick)
	{
		if (port >= kPorts || stick < 0 || stick > 1)
			return false;
		const PlayerSticks& ps = s_player[port];
		const Axis x = stick == 0 ? Axis::LX : Axis::RX, y = stick == 0 ? Axis::LY : Axis::RY;
		return PlayerMovedFrom(ps.dev[static_cast<size_t>(x)].load(std::memory_order_relaxed),
			ps.dev[static_cast<size_t>(y)].load(std::memory_order_relaxed));
	}

	u8 Stick(u32 port, Axis axis, u8 real)
	{
		if (port >= kPorts || axis >= Axis::Count)
			return real;
		const size_t ai = static_cast<size_t>(axis);
		[[maybe_unused]] const u8 host = real;
		s_player[port].host[ai].store(static_cast<s16>(static_cast<int>(real) - 0x7F), std::memory_order_relaxed);
		{
			HeadsetPad::Pad hp[kSeats];
			if (const u32 n = HeadsetPadsOn(port, hp); n != 0) [[unlikely]]
			{
				const size_t pi = static_cast<size_t>(PartnerOf(axis));
				std::pair<u8, u8> player{real,
					static_cast<u8>(std::clamp(s_player[port].host[pi].load(std::memory_order_relaxed) + 0x7F, 0, 255))};
				for (u32 i = 0; i < n; i++)
					player = HeadsetPad::TwoPadsOnOnePort::Stick(player, {hp[i].stick[ai], hp[i].stick[pi]});
				real = player.first;
			}
		}
		s_player[port].dev[ai].store(static_cast<s16>(static_cast<int>(real) - 0x7F), std::memory_order_relaxed);
		s_player[port].seen.store(true, std::memory_order_relaxed);
		if (UiOwnsPort(port)) [[unlikely]]
			return kUiRestStick;
		if (port == s_padlook_port.load(std::memory_order_relaxed) && axis == Axis::RX)
		{
			if (SplitActive())
				return real;
			if (const Env& e = CurrentEnv(); e.rx_lanes)
				if (u8 owned; e.rx_lanes(real, &owned))
					return owned;
		}
		const PortCells& p = s_ports[port];
		if (!p.any) [[likely]]
			return real;
		return p.sticks[static_cast<size_t>(axis)].Apply(real, PlayerStickMoved(port, StickOf(axis)));
	}

	u8 PollStick(u32 port, Axis axis, u8 real)
	{
		if (UiOwnsPort(port)) [[unlikely]]
			return kUiRestStick;
		const Env& e = CurrentEnv();
		const u8 merged = Stick(port, axis, real);
		const bool harness_owned = (s_ports[port < kPorts ? port : 0].harness_sticks >> static_cast<int>(axis)) & 1;
		return (port == 0 && e.probe_stick && !harness_owned) ? e.probe_stick(axis, merged) : merged;
	}

	bool PressureActive(u32 port)
	{
		if (port >= kPorts || UiOwnsPort(port))
			return false;
		if (!s_ports[port].pressure.Empty())
			return true;
		HeadsetPad::Pad hp[kSeats];
		const u32 n = HeadsetPadsOn(port, hp);
		for (u32 i = 0; i < n; i++)
			if (hp[i].down & kPressureButtons)
				return true;
		return false;
	}

	int Pressure(u32 port, size_t poll_byte, u8 real)
	{
		const int bit = PressureBitOfByte(poll_byte);
		if (port >= kPorts || bit < 0)
			return -1;
		if (UiOwnsPort(port)) [[unlikely]]
			return 0;
		const bool forced_up = s_ports[port].any && ((MergeWord(0u, s_ports[port].word) >> bit) & 1u) != 0;
		bool headset = false, headset_forced_up = false;
		{
			HeadsetPad::Pad hp[kSeats];
			for (u32 i = 0, n = HeadsetPadsOn(port, hp); i < n; i++)
				if (hp[i].down & (1u << bit))
				{
					if (forced_up)
					{
						headset_forced_up = true;
						continue;
					}
					real = HeadsetPad::TwoPadsOnOnePort::Pressure(real, HeadsetPad::PressureOf(hp[i], bit));
					headset = true;
				}
		}
		int merged = MergePressure(s_ports[port].pressure, bit, real);
		if (merged < 0)
		{
			if (headset_forced_up && !headset)
				return 0;
			if (!headset)
				return -1;
			merged = real;
		}
		const Env& e = CurrentEnv();
		const bool harness_owned = (s_ports[port].harness_pressure >> bit) & 1;
		return (port == 0 && e.probe_pressure && !harness_owned) ? e.probe_pressure(bit, static_cast<u8>(merged)) : merged;
	}

	namespace
	{
		class ReaderMemory final : public MemoryInterface
		{
		public:
			explicit ReaderMemory(GuestReadFn read) : m_read(read) {}
			bool Failed() const { return m_failed; }

			u8 Read8(u32 a, bool* valid) override { return static_cast<u8>(Read(a, 1, valid)); }
			u16 Read16(u32 a, bool* valid) override { return static_cast<u16>(Read(a, 2, valid)); }
			u32 Read32(u32 a, bool* valid) override { return Read(a, 4, valid); }
			u64 Read64(u32 a, bool* valid) override { return Read(a, 4, valid) | (static_cast<u64>(Read(a + 4, 4, valid)) << 32); }
			u128 Read128(u32, bool* valid) override
			{
				Fail(valid);
				return u128{};
			}
			bool ReadBytes(u32 a, void* dest, u32 size) override
			{
				u8* d = static_cast<u8*>(dest);
				for (u32 i = 0; i < size; i++)
					d[i] = Read8(a + i, nullptr);
				return !m_failed;
			}
			bool Write8(u32, u8) override { return false; }
			bool Write16(u32, u16) override { return false; }
			bool Write32(u32, u32) override { return false; }
			bool Write64(u32, u64) override { return false; }
			bool Write128(u32, u128) override { return false; }
			bool WriteBytes(u32, const void*, u32) override { return false; }
			bool CompareBytes(u32, const void*, u32) override { return false; }

		private:
			void Fail(bool* valid)
			{
				m_failed = true;
				if (valid)
					*valid = false;
			}

			u32 Read(u32 a, u8 width, bool* valid)
			{
				u32 v = 0;
				if (!m_read || !m_read(a, width, &v))
				{
					Fail(valid);
					return 0;
				}
				if (valid)
					*valid = true;
				return v;
			}

			GuestReadFn m_read;
			bool m_failed = false;
		};
	}

	bool GatePass(MemoryInterface& mem, const std::vector<ProfileDB::CameraGuard>& guards)
	{
		return GuestRam::GuardListPass(mem, guards);
	}

	bool GatePass(GuestReadFn read, const std::vector<ProfileDB::CameraGuard>& guards)
	{
		ReaderMemory mem(read);
		const bool pass = GuestRam::GuardListPass(mem, guards);
		return pass && !mem.Failed();
	}

	bool SendCue(u32 seat, const Cue& c) { return Deliver(seat, c); }

	void GameRumble(u32 port, float large_motor, float small_motor)
	{
		if (port >= kPorts)
			return;
		const float large = std::isfinite(large_motor) ? std::clamp(large_motor, 0.0f, 1.0f) : 0.0f;
		const float small = std::isfinite(small_motor) ? std::clamp(small_motor, 0.0f, 1.0f) : 0.0f;
		std::array<VRInputSnapshot, kSeats> snaps;
		{
			const Env& pre = CurrentEnv();
			if (pre.pad_rumble || pre.seat_rumble)
				for (u32 seat = 0; seat < kSeats; seat++)
					snaps[seat] = SeatSnapshotOf(pre, seat);
		}
		std::lock_guard lock(s_mutex);
		const Env& e = CurrentEnv();
		s_port_level[port] = {large, small};
		std::array<bool, kSeats> carry{};
		for (const auto& a : s_armed)
			if (a->open && a->req.port == port && a->req.seat < kSeats && a->member->Desc().kind == kPadMotionKind)
				carry[a->req.seat] = true;
		for (u32 seat = 0; seat < kSeats; seat++)
		{
			SeatRumble& r = s_seat_rumble[seat];
			const bool pad = (e.pad_rumble || e.seat_rumble) && PadCarriesLocked(seat, port, carry[seat], snaps[seat]);
			if (carry[seat] || pad)
			{
				r.hands[port] = carry[seat];
				r.pad[port] = pad;
				s_seat_last_port[seat] = port;
				EmitSeatRumbleLocked(seat);
			}
			else if (r.hands[port] || r.pad[port])
			{
				r.hands[port] = r.pad[port] = false;
				EmitSeatRumbleLocked(seat);
			}
		}
	}

	void PauseRumble()
	{
		for (u32 port = 0; port < kPorts; port++)
			GameRumble(port, 0.0f, 0.0f);
	}

	void HeadsetPadObserveUi()
	{
		if (!UiOwnsInput())
			return;
		for (u32 seat = 0; seat < kSeats; seat++)
		{
			if (!UiOwnsSeat(seat))
				continue;
			u16 held = s_hold_back[seat].load(std::memory_order_relaxed);
			HeadsetPad::HoldBack(true, 0, &held);
			s_hold_back[seat].store(held, std::memory_order_relaxed);
		}
	}

	void OnVMStopped()
	{
		std::lock_guard lock(s_mutex);
		const Env& e = CurrentEnv();
		s_port_level = {};
		s_seat_last_port.fill(kPorts);
		for (u32 seat = 0; seat < kSeats; seat++)
		{
			s_seat_rumble[seat] = SeatRumble{};
			if (e.seat_rumble)
				e.seat_rumble(seat, 0.0f, 0.0f, 0.0f, 0.0f);
			else
			{
				if (e.rumble)
					e.rumble(seat, 0.0f, 0.0f);
				if (e.pad_rumble)
					e.pad_rumble(seat, 0.0f, 0.0f);
			}
		}
	}

	CueCounts GetCueCounts()
	{
		return {s_cues_sent.load(std::memory_order_relaxed), s_cues_dropped.load(std::memory_order_relaxed)};
	}

	namespace
	{
		class AdapterReportMember final : public Member
		{
		public:
			const MemberDesc& Desc() const override { return SpatialControlsDesc(); }
		};
	}

	const MemberDesc& SpatialControlsDesc()
	{
		static const MemberDesc d = [] {
			MemberDesc m;
			m.id = "spatial-controls";
			m.kind = "spatial-device";
			m.primitives = Prim::R1Source | Prim::R2Frame | Prim::R5Solver | Prim::R7Output | Prim::R8Gate |
						   Prim::R9Device | Prim::R10Feedback | Prim::R12GameState;
			m.needs = {Need::Controllers, 0, 0, 0};
			m.res[static_cast<size_t>(Res::Haptics)] = Claim::Shared;
			m.layers = 2;
			m.family = Family::PAD;
			m.route = Route::Adapter;
			m.online = Online::Any;
			m.clock = Clock::Wall;
			m.session_gates = 0;
			m.skeleton_gates_needs = false;
			return m;
		}();
		return d;
	}

	namespace
	{
		MemberDesc DescOnly(std::string_view id, std::string_view kind, Family family, Route route, u16 primitives,
			u32 need, Online online)
		{
			MemberDesc m;
			m.id = id;
			m.kind = kind;
			m.family = family;
			m.route = route;
			m.primitives = primitives;
			m.needs = {need, 0, 0, 0};
			m.online = online;
			m.session_gates = 0;
			m.skeleton_gates_needs = false;
			return m;
		}
	}

	const std::vector<MemberDesc>& DescriptorOnlyMembers()
	{
		static const std::vector<MemberDesc> v = [] {
			constexpr u16 cam = Prim::R1Source | Prim::R7Output | Prim::R8Gate | Prim::R12GameState;
			constexpr size_t rs = static_cast<size_t>(Res::RightStick), hap = static_cast<size_t>(Res::Haptics);
			std::vector<MemberDesc> m;
			m.push_back(DescOnly("firstPerson.native", "firstPerson", Family::CAM, Route::Camera, cam, Need::HeadPose, Online::Offline));
			for (const std::string_view id : {"headLook.absolute", "headLook.anchored", "headLook.codeHook", "headLook.delta",
					 "headLook.matrix"})
				m.push_back(DescOnly(id, "headLook", Family::CAM, Route::Camera, cam, Need::HeadPose, Online::Offline));
			m.push_back(DescOnly("headLook.directLook", "headLook", Family::CAM, Route::Camera, cam, Need::HeadPose, Online::Offline));
			m.back().res[rs] = Claim::Own;
			m.push_back(DescOnly("headLook.worldProjection", "headLook", Family::CAM, Route::Camera, cam | Prim::R2Frame,
				Need::HeadPose, Online::Offline));
			m.back().layers = 1;
			m.push_back(DescOnly("hapticGloves", "haptics-backend", Family::RF, Route::None,
				Prim::R9Resource | Prim::R10Feedback | Prim::R11Seat, Need::Haptics, Online::Any));
			m.back().res[hap] = Claim::Shared;
			m.push_back(DescOnly("padChord", "chord", Family::HOST, Route::Host, Prim::R7Output | Prim::R9Port, Need::Pad, Online::Any));
			m.push_back(DescOnly("thirdPerson.followGlance", "thirdPerson", Family::PAD, Route::Merge,
				Prim::R1Source | Prim::R7Output | Prim::R8Gate, Need::HeadPose, Online::Any));
			m.back().res[rs] = Claim::Add;
			m.push_back(DescOnly("verb.look", "verb", Family::PAD, Route::Merge, Prim::R1Source | Prim::R7Output | Prim::R8Gate,
				Need::HeadPose, Online::Any));
			m.back().res[rs] = Claim::Add;
			m.push_back(DescOnly("verb.vehicle", "verb", Family::PAD, Route::Adapter,
				Prim::R1Source | Prim::R5Solver | Prim::R7Output | Prim::R8Gate | Prim::R9Device | Prim::R10Feedback |
					Prim::R12GameState,
				Need::Controllers, Online::Any));
			m.back().res[hap] = Claim::Shared;
			return m;
		}();
		return v;
	}

	void ReportAdapter(u32 seat, bool live)
	{
		{
			std::lock_guard lock(s_mutex);
			const auto it = std::find_if(s_armed.begin(), s_armed.end(), [&](const auto& a) {
				return a->req.seat == seat && a->member->Desc().id == SpatialControlsDesc().id;
			});
			if ((it != s_armed.end()) == live)
				return;
			if (!live)
			{
				(*it)->member->Disarm(DisarmReason::ProfileChanged);
				Log("disarmed spatial-controls: the adapter reports its controls gone");
				s_armed.erase(it);
				return;
			}
		}
		ArmRequest req;
		req.seat = seat;
		std::string why;
		if (!Arm(std::make_unique<AdapterReportMember>(), req, &why))
			Log("spatial-controls adapter report refused (" + why + "); the adapter route itself is unaffected");
	}

	std::vector<MemberStatus> Status()
	{
		std::lock_guard lock(s_mutex);
		std::vector<MemberStatus> out;
		out.reserve(s_armed.size());
		for (const auto& a : s_armed)
		{
			MemberStatus s = a->st;
			s.gated_open = a->open;
			out.push_back(std::move(s));
		}
		return out;
	}

	u64 Refusals() { return s_refusals.load(std::memory_order_relaxed); }

	namespace
	{
		std::string Join(const std::vector<std::string>& v, const char* sep)
		{
			if (v.empty())
				return "-";
			std::string s;
			for (size_t i = 0; i < v.size(); i++)
				s += (i ? sep : "") + v[i];
			return s;
		}

		const char* ClaimName(Claim c)
		{
			static constexpr const char* n[] = {"none", "shared", "tee", "exclusive", "add", "set", "own"};
			return n[static_cast<size_t>(c) < 7 ? static_cast<size_t>(c) : 0];
		}
	}

	std::string ManifestLine(const MemberDesc& d)
	{
		static constexpr const char* fam[] = {"PAD", "PER", "RF", "STREAM", "HOST", "CAM"};
		static constexpr const char* route[] = {"merge", "adapter", "device", "stream", "host", "none", "camera"};
		static constexpr const char* online[] = {"any", "private", "offline"};
		static constexpr const char* prim[] = {"R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9P", "R9D", "R9R", "R10",
			"R11", "R12"};
		static constexpr const char* need[] = {"head-pose", "head-6dof", "controllers", "analog-trigger",
			"capacitive-touch", "hands", "finger-curl", "two-hands", "haptics", "mic", "eye-gaze", "angular-velocity",
			"screen-hit", "seat-calibration", "standing", "roomscale", "pad"};

		std::vector<std::string> prims;
		for (int i = 0; i < 14; i++)
			if (d.primitives & (1u << i))
				prims.emplace_back(prim[i]);
		std::vector<std::string> needs;
		for (const u32 g : d.needs)
		{
			if (!g)
				continue;
			std::vector<std::string> any;
			for (int i = 0; i < 17; i++)
				if (g & (1u << i))
					any.emplace_back(need[i]);
			needs.push_back(Join(any, "|"));
		}
		std::vector<std::string> res;
		for (size_t i = 0; i < kResCount; i++)
			if (static_cast<Res>(i) != Res::Layers && d.res[i] != Claim::None)
				res.push_back(std::string(ResName(static_cast<Res>(i))) + ":" + ClaimName(d.res[i]));
		if (d.layers)
			res.push_back("layers:" + std::to_string(d.layers));
		for (size_t i = 0; i < d.buttons.size(); i++)
			if (d.buttons[i] != Claim::None)
				res.push_back(std::string("buttons.") + kButtonNames[i] + ":" + ClaimName(d.buttons[i]));
		std::sort(res.begin(), res.end());

		return "id=" + std::string(d.id) + " kind=" + std::string(d.kind) + " family=" + fam[static_cast<size_t>(d.family)] +
			   " route=" + route[static_cast<size_t>(d.route)] + " primitives=" + Join(prims, ",") +
			   " needs=" + Join(needs, ",") + " resources=" + Join(res, ",") + " online=" + online[static_cast<size_t>(d.online)];
	}

	std::vector<std::string> Manifest()
	{
		std::vector<std::string> out = {ManifestLine(PadLookDesc()), ManifestLine(SpatialControlsDesc()),
			ManifestLine(Motion::Desc()), ManifestLine(SnapTurnDesc())};
		for (std::string_view k : {Gestures::kSwing, Gestures::kShake, Gestures::kCarry, Gestures::kReach})
			out.push_back(ManifestLine(Gestures::FactoryOf(k)()->Desc()));
		std::vector<Kind> kinds;
		{
			std::lock_guard lock(s_mutex);
			kinds = Kinds();
		}
		for (const Kind& k : kinds)
			if (std::unique_ptr<Member> m = k.factory ? k.factory() : nullptr; m && !m->Desc().harness)
				out.push_back(ManifestLine(m->Desc()));
		for (const MemberDesc& d : DescriptorOnlyMembers())
			out.push_back(ManifestLine(d));
		std::sort(out.begin(), out.end());
		out.erase(std::unique(out.begin(), out.end()), out.end());
		return out;
	}

	namespace
	{
		std::array<std::array<std::atomic<u8>, 2>, kSeats> s_control_owned{};
	}

	void PublishControlOwned(u32 seat, u8 left, u8 right)
	{
		if (seat >= kSeats)
			return;
		s_control_owned[seat][0].store(left, std::memory_order_relaxed);
		s_control_owned[seat][1].store(right, std::memory_order_relaxed);
	}

	u8 ControlOwned(u32 seat, int hand)
	{
		if (seat >= kSeats || hand < 0 || hand > 1)
			return 0;
		return s_control_owned[seat][static_cast<size_t>(hand)].load(std::memory_order_relaxed);
	}

	Motion::PadMap CurrentPadMap()
	{
#ifdef PADXR_STANDALONE
		return Motion::DefaultPadMap();
#else
		namespace PM = VR::PadXRBindings::PadMotionMap;
		static PM::Cache s_cache;
		const auto only_map = [](const SettingsInterface* si) {
			PM::KeyValues kv;
			if (!si)
				return kv;
			for (auto& e : si->GetKeyValueList(VR::PadXRBindings::kSettingsSection))
				if (e.first.compare(0, std::char_traits<char>::length(PM::kKeyPrefix), PM::kKeyPrefix) == 0)
					kv.push_back(std::move(e));
			return kv;
		};
		PM::KeyValues global, game;
		bool has_game = false;
		{
			const auto lock = Host::GetSettingsLock();
			global = only_map(Host::Internal::GetBaseSettingsLayer());
			if (const SettingsInterface* g = Host::Internal::GetGameSettingsLayer())
			{
				has_game = true;
				game = only_map(g);
			}
		}
		bool changed = false;
		PM::Resolved fresh;
		const Motion::PadMap map = s_cache.Get(global, has_game ? &game : nullptr, &changed, &fresh);
		if (changed)
		{
			for (const std::string& r : fresh.global_report.refused)
				Console.Warning("(VR) PadXR: padMotion remap refused [%s] %s (global; the default is kept)",
					VR::PadXRBindings::kSettingsSection, r.c_str());
			for (const std::string& r : fresh.game_report.refused)
				Console.Warning("(VR) PadXR: padMotion remap refused [%s] %s (this game; the global value is kept)",
					VR::PadXRBindings::kSettingsSection, r.c_str());
			std::string line;
			const Motion::PadMap def = Motion::DefaultPadMap();
			for (int i = 0; i < Motion::kMapInputCount; i++)
			{
				if (map[static_cast<size_t>(i)] == def[static_cast<size_t>(i)])
					continue;
				const auto in = static_cast<Motion::MapInput>(i);
				line += std::string(line.empty() ? "" : " ") + PM::InputValue(in) + "=" + PM::TargetValue(map[static_cast<size_t>(i)]) +
						(map[static_cast<size_t>(i)] != fresh.global[static_cast<size_t>(i)] ? "(game)" : "");
			}
			Console.WriteLn("(VR) PadXR: padMotion remap: %s", line.empty() ? "default map" : line.c_str());
		}
		return map;
#endif
	}

	Env DefaultEnv()
	{
		Env e;
#ifndef PADXR_STANDALONE
		e.snapshot = [] { return VR::GetInputSnapshot(); };
		e.ram = []() -> MemoryInterface* {
			static EEMemoryInterface s_ee;
			return eeMem ? &s_ee : nullptr;
		};
		e.online = [] { return VMManager::IsNetworkAdapterOnForGame() || VMManager::IsOnlineLocked(); };
		e.split_active = [] { return VR::SplitState::Active() || !VR::HeadLook::AllowedNow(1); };
		e.padlook_units = [] { return VR::PadLook::PublishedRxUnits(); };
		e.rx_lanes = [](u8 real, u8* out) { return VR::PadLook::RxLanes(real, out); };
		e.replaying = [] { return g_InputRecording.isActive() && g_InputRecording.getControls().isReplaying(); };
		e.wall_ms = [] {
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
		};
		e.pulse = [](int hand, float amplitude, float seconds, u8 locus) {
			VR::XRInput::QueuePulse(hand, amplitude, seconds, locus);
		};
		e.seat_pulse = [](u32 seat, int hand, float amplitude, float seconds, u8 locus) {
			return VR::SeatInput::QueuePulse(static_cast<int>(seat), hand, amplitude, seconds, locus);
		};
		e.rumble = [](u32 seat, float large, float small) { VR::SeatInput::SetGameRumble(static_cast<int>(seat), large, small); };
		e.pad_rumble = [](u32 seat, float large, float small) { VR::SeatInput::SetGamepadRumble(static_cast<int>(seat), large, small); };
		e.seat_rumble = [](u32 seat, float hl, float hs, float pl, float ps) {
			VR::SeatInput::SetSeatRumble(static_cast<int>(seat), hl, hs, pl, ps);
		};
		e.log = [](const char* line) { Console.WriteLn("(VR) PadXR: %s", line); };
		e.ui_owns_input = [] { return VR::UiPanel::OwnsInput(); };
		e.seat_snapshot = [](u32 seat) { return seat == 0 ? VR::GetInputSnapshot() : VR::GetInputSnapshot(static_cast<int>(seat)); };
		e.motion = [] {
			static u32 s_crc = ~0u;
			static std::optional<ProfileDB::PadXRProfile> s_block;
			if (const u32 crc = VMManager::GetDiscCRC(); crc != s_crc)
			{
				s_crc = crc;
				s_block.reset();
				const std::string serial = VMManager::GetDiscSerial();
				if (!serial.empty())
				{
					ProfileDB::EnsureLoaded();
					if (const ProfileDB::Profile* p = ProfileDB::Lookup(serial, crc); p && p->padxr.has_value())
						s_block = p->padxr;
				}
			}
			Motion::Settings out = Motion::Resolve(EmuConfig.VR.PadMotion, s_block ? &*s_block : nullptr);
			out.map = CurrentPadMap();
			return out;
		};
		e.pad_analog = [](u32 port) {
			PadBase* pad = Pad::GetPad(static_cast<u8>(port));
			return !pad || pad->IsAnalogLightEnabled();
		};
		e.control_owned = [](u32 seat, int hand) { return ControlOwned(seat, hand); };
		e.seat_ports = [] {
			static u32 s_crc = ~0u;
			static SeatPortConfig s_cfg;
			if (const u32 crc = VMManager::GetDiscCRC(); crc != s_crc)
			{
				s_crc = crc;
				s_cfg = {};
				const std::string serial = VMManager::GetDiscSerial();
				if (!serial.empty())
				{
					ProfileDB::EnsureLoaded();
					if (const ProfileDB::Profile* p = ProfileDB::Lookup(serial, crc); p && p->padxr.has_value())
					{
						s_cfg.multitap_port1 = p->padxr->multitap_port1;
						s_cfg.has_pinned = p->padxr->has_seat_ports;
						s_cfg.pinned = p->padxr->seat_ports;
						s_cfg.pinned2 = p->padxr->seat_ports2;
					}
				}
			}
			SeatPortConfig out = s_cfg;
			out.emu_multitap_port1 = EmuConfig.Pad.MultitapPort0_Enabled;
			return out;
		};
		e.notice = [](const char* text) { Host::AddKeyedOSDMessage("VRSeatMapMultitap", text, 6.0f); };
		e.seat1_live = [] { return XRSession::IsSessionRunning(); };
		e.extra_seats = [] { return SeatSession::LiveSeatMask(); };
		e.host = [](HostAction a, int seat) {
			if (a != HostAction::Recenter)
				return;
			if (seat == 1)
			{
				CameraDriver::RequestRecenter();
				XRCompositor::RequestScreenReanchorBy(static_cast<int>(SeatRecenter::Asker::Chord));
				Host::AddKeyedOSDMessage("VRRecenter", "VR recentered (head + screen).", 2.0f);
				Console.WriteLn("(VR) Recenter chord (L1+R1+L3+R3) fired: head camera + screen re-anchor.");
			}
		};
		e.host_seats = [](HostAction a, unsigned seat_mask) {
			if (a == HostAction::Recenter)
				SeatSession::RequestRecenterSeats(seat_mask, static_cast<int>(SeatRecenter::Asker::Chord));
		};
		e.snap_turn_when = []() -> const std::vector<ProfileDB::CameraGuard>* {
			static u32 s_crc = ~0u;
			static std::vector<ProfileDB::CameraGuard> s_when;
			if (const u32 crc = VMManager::GetDiscCRC(); crc != s_crc)
			{
				s_crc = crc;
				s_when.clear();
				const std::string serial = VMManager::GetDiscSerial();
				if (!serial.empty())
				{
					ProfileDB::EnsureLoaded();
					if (const ProfileDB::Profile* p = ProfileDB::Lookup(serial, crc); p && p->padxr.has_value())
						s_when = p->padxr->snap_turn_when;
				}
			}
			return &s_when;
		};
		e.padxr_members = []() -> const std::vector<ProfileDB::PadXRMemberSpec>* {
			static u32 s_crc = ~0u;
			static std::vector<ProfileDB::PadXRMemberSpec> s_list;
			if (const u32 crc = VMManager::GetDiscCRC(); crc != s_crc)
			{
				s_crc = crc;
				s_list.clear();
				const std::string serial = VMManager::GetDiscSerial();
				if (!serial.empty())
				{
					ProfileDB::EnsureLoaded();
					if (const ProfileDB::Profile* p = ProfileDB::Lookup(serial, crc); p && p->padxr.has_value())
						s_list = p->padxr->members;
				}
			}
			return &s_list;
		};
		e.turn_option = [] {
			return VR::PadXRSettings::ResolveTurnOption(EmuConfig.VR.PadXRGamepadTurn, EmuConfig.VR.PadXRSnapTurnDegrees);
		};
		e.camera_armed = [] {
			const VR::CameraDriver::Driving d = VR::CameraDriver::DrivingNow();
			return SnapTurn::HeadDrives(d.head_look, d.lever, VR::WorldProjection::EeEnabled());
		};
		e.head_driven = [] {
			const VR::CameraDriver::Driving d = VR::CameraDriver::DrivingNow();
			return d.head_look || d.lever || VR::WorldProjection::EeEnabled();
		};
#endif
		return e;
	}

}
