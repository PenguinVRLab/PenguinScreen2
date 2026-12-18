// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/PadXRCore.h"
#include "VR/PadXRMotion.h"
#include "VR/PadXRSnapTurn.h"
#include "VR/VRInputState.h"
#include "VR/VRProfileDB.h"

#include "common/Pcsx2Defs.h"
#include "VR/PadXRSeatMap.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class MemoryInterface;

namespace VR::PadXR
{
	static constexpr u32 kPorts = 8;
	static constexpr u32 kSeats = 4;
	static_assert(kSeats == kSeatMapSeats, "the seat-to-port map (VR/PadXRSeatMap.h) covers every seat");

	enum class DisarmReason : u8
	{
		GateClosed,
		NeedLost,
		OnlineLock,
		ProfileChanged,
		SessionGone,
		Reset,
	};

	enum class HostAction : u8
	{
		Recenter,
		Pause,
	};

	class Outputs
	{
	public:
		void press(int bit, u32 transactions = 1);
		void hold(int bit);
		void own(int bit, bool down);
		void stick(Axis axis, Claim mode, float value);
		void stickOwnByte(Axis axis, u8 value);
		void stickUnits(Axis axis, int units);
		void stickYield(Axis axis, float value);
		void pressure(int bit, u8 value, bool own = false);
		void cue(const Cue& c);
		void host(HostAction a);

		void Clear();
		bool Empty() const;

		u16 hold_mask = 0;
		u16 own_mask = 0;
		u16 own_down = 0;
		std::array<StickCell, kAxisCount> sticks{};
		PressureCell pressures{};
		std::vector<std::pair<int, u32>> presses;
		std::vector<Cue> cues;
		std::vector<HostAction> hosts;
		u32 stick_writes = 0;
	};

	struct TickContext
	{
		u32 seat = 0;
		u32 port = 0;
		u64 tick = 0;
		double wall_ms = 0.0;
		const VRInputSnapshot& input;
		u32 caps = 0;
		MemoryInterface* ram = nullptr;
	};

	struct TransactionContext
	{
		u32 port = 0;
		u64 transaction = 0;
	};

	class Member
	{
	public:
		virtual ~Member() = default;
		virtual const MemberDesc& Desc() const = 0;
		virtual bool Arm(std::string* why) { return true; }
		virtual void Tick(const TickContext& ctx, Outputs& out) {}
		virtual void Transaction(const TransactionContext& ctx, Outputs& out) {}
		virtual void Disarm(DisarmReason reason) {}
		virtual void OnStateLoaded() {}
	};

	using Factory = std::unique_ptr<Member> (*)();

	bool RegisterKind(std::string_view kind, Factory f);
	std::unique_ptr<Member> Create(std::string_view kind);

	struct ArmRequest
	{
		u32 seat = 0;
		u32 port = 0;
		std::vector<ProfileDB::CameraGuard> gates;
	};

	bool Arm(std::unique_ptr<Member> member, const ArmRequest& req, std::string* why = nullptr);
	void DisarmAll(DisarmReason reason);
	void EnsureBuiltins();

	void Tick();
	void OnStateLoaded();

	void OnPollByte(u32 port, size_t byte_index);
	void OnTransaction(u32 port);
	u32 Word(u32 port, u32 raw);
	void Chord(u32 port, u32 buttons);
	u8 Stick(u32 port, Axis axis, u8 real);
	u8 PollStick(u32 port, Axis axis, u8 real);

	static constexpr float kPlayerStickRest = 0.10f;
	constexpr int StickOf(Axis a) { return (a == Axis::LX || a == Axis::LY) ? 0 : 1; }
	bool PlayerStickMoved(u32 port, int stick);
	int Pressure(u32 port, size_t poll_byte, u8 real);
	bool PressureActive(u32 port);

	using GuestReadFn = bool (*)(u32 address, u8 width, u32* value);
	bool GatePass(MemoryInterface& mem, const std::vector<ProfileDB::CameraGuard>& guards);
	bool GatePass(GuestReadFn read, const std::vector<ProfileDB::CameraGuard>& guards);

	bool SendCue(u32 seat, const Cue& c);
	void GameRumble(u32 port, float large_motor, float small_motor);
	void PauseRumble();
	void HeadsetPadObserveUi();
	void OnVMStopped();
	struct CueCounts
	{
		u64 sent = 0;
		u64 dropped = 0;
	};
	CueCounts GetCueCounts();

	const MemberDesc& SpatialControlsDesc();

	const std::vector<MemberDesc>& DescriptorOnlyMembers();
	void ReportAdapter(u32 seat, bool live);

	struct MemberStatus
	{
		std::string id;
		std::string kind;
		u32 seat = 0;
		u32 port = 0;
		bool gated_open = false;
		u64 ticks = 0;
		u64 transactions = 0;
		u64 presses = 0;
		u64 stick_writes = 0;
		u64 cues_sent = 0;
		u64 cues_dropped = 0;
	};
	std::vector<MemberStatus> Status();
	u64 Refusals();

	std::vector<std::string> Manifest();
	std::string ManifestLine(const MemberDesc& d);

	struct Env
	{
		VRInputSnapshot (*snapshot)() = nullptr;
		MemoryInterface* (*ram)() = nullptr;
		bool (*online)() = nullptr;
		bool (*split_active)() = nullptr;
		bool (*replaying)() = nullptr;
		double (*wall_ms)() = nullptr;
		int (*padlook_units)() = nullptr;
		bool (*rx_lanes)(u8 real, u8* out) = nullptr;
		u8 (*probe_stick)(Axis axis, u8 real) = nullptr;
		u8 (*probe_pressure)(int bit, u8 real) = nullptr;
		void (*pulse)(int hand, float amplitude, float seconds, u8 locus) = nullptr;
		bool (*seat_pulse)(u32 seat, int hand, float amplitude, float seconds, u8 locus) = nullptr;
		void (*rumble)(u32 seat, float large, float small) = nullptr;
		void (*pad_rumble)(u32 seat, float large, float small) = nullptr;
		void (*seat_rumble)(u32 seat, float hand_large, float hand_small, float pad_large, float pad_small) = nullptr;
		void (*log)(const char* line) = nullptr;
		bool (*ui_owns_input)() = nullptr;
		VRInputSnapshot (*seat_snapshot)(u32 seat) = nullptr;
		Motion::Settings (*motion)() = nullptr;
		bool (*pad_analog)(u32 port) = nullptr;
		bool (*head_driven)() = nullptr;
		bool (*camera_armed)() = nullptr;
		const std::vector<ProfileDB::CameraGuard>* (*snap_turn_when)() = nullptr;
		SnapTurn::TurnOption (*turn_option)() = nullptr;
		bool (*motion_trace)() = nullptr;
		u8 (*control_owned)(u32 seat, int hand) = nullptr;
		SeatPortConfig (*seat_ports)() = nullptr;
		void (*notice)(const char* text) = nullptr;
		const std::vector<ProfileDB::PadXRMemberSpec>* (*padxr_members)() = nullptr;
		bool (*seat1_live)() = nullptr;
		unsigned (*extra_seats)() = nullptr;
		void (*host)(HostAction a, int seat) = nullptr;
		void (*host_seats)(HostAction a, unsigned seat_mask) = nullptr;
	};

	void PublishControlOwned(u32 seat, u8 left, u8 right);
	u8 ControlOwned(u32 seat, int hand);

	bool SeatToPort(u32 seat, u32* port);
	SeatPortMap CurrentSeatMap();
	bool SnapTurnWantedNow();

	static constexpr std::string_view kPadMotionKind = "padMotion";
	static constexpr std::string_view kSnapTurnKind = "snapTurn";
	u8 PlayerStickByte(u32 port, Axis axis);

	static constexpr u8 kUiRestStick = 0x7F;
	bool UiOwnsInput();
	static constexpr u32 kUiSeat = 0;
	bool UiOwnsSeat(u32 seat);
	bool UiOwnsPort(u32 port);
	bool IsPlayerOnesDevice(u32 device_ports, bool lone_pad);
	bool MenuTakesDevice(u32 device_ports, bool lone_pad = false);
	bool MenuOpensFromDevice(u32 device_ports, bool lone_pad = false);
	bool MenuHotkeyRefused(bool gamepad, bool vr_session_running, bool ui_owns_input, u32 device_ports, bool lone_pad);
	struct ConnectedDevice
	{
		u32 id = 0;
		u32 ports = 0;
		bool gamepad = false;
	};
	bool IsLonePad(u32 device, const std::vector<ConnectedDevice>& connected, bool other_seat_live,
		bool player_one_headset_pad = false);
	class MenuHeld
	{
	public:
		using Takes = std::function<bool(u32 device)>;
		using Release = std::function<void(u32 device, u32 key, bool in_menus)>;
		static constexpr u32 kAxisTag = 0x10000u;
		static constexpr u32 AxisKey(u32 negative, u32 positive) { return kAxisTag | (negative << 8) | positive; }

		std::optional<float> Value(u32 device, u32 key, float value, const Takes& takes);
		void ReleaseRefused(const Takes& takes, const Release& release);
		void Clear() { m_held.clear(); }

	private:
		bool TakenDeviceHolds(u32 except, u32 key, const Takes& takes) const;
		std::unordered_map<u32, std::unordered_set<u32>> m_held;
	};

	Env DefaultEnv();

	static constexpr std::string_view kPadLookKind = "padLook";
	const MemberDesc& PadLookDesc();

	u16 StepHolding(EdgeScheduler& s, u16 held);


	Motion::PadMap CurrentPadMap();
}

namespace VR::PadLook
{
	int PublishedRxUnits();
	bool RxLanes(u8 real, u8* out);
}
