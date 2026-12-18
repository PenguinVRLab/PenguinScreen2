// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/VRInputState.h"
#include "VR/VRProfileDB.h"

#include "common/Pcsx2Defs.h"

#include <optional>
#include <string>
#include <vector>

class MemoryInterface;

namespace VR::PadXR::SnapTurn
{
	static constexpr float kStepDeg = 45.0f;
	static constexpr float kFlickAt = 0.70f;
	static constexpr float kRearmBelow = 0.30f;
	static constexpr int kMaxPending = 4;

	struct State
	{
		bool armed = false;
	};

	int Poll(float x, bool active, State& st);

	float PadX(u8 byte);

	int PollBoth(float hand_x, float pad_x, bool active, State& st);

	float HandX(const VRInputSnapshot& s, bool pad_motion_on);

	struct Decision
	{
		int step = 0;
		bool own_stick = false;
	};
	Decision Decide(float hand_x, u8 pad_rx, bool applies, State& st);

	bool Wanted(bool profile_on, ProfileDB::PadMotionRightStick right_stick);

	bool HeadDrives(bool head_look, bool lever, bool world_projection);

	u8 WiderStick(u8 a, u8 b);

	bool Applies(bool profile_on, ProfileDB::PadMotionRightStick right_stick, u32 seat, bool head_driven);

	int Consume(int pending, bool camera_armed, bool ui_owns_input);

	int TargetOp(const ProfileDB::CameraProfile& cam);

	float StepWordUnits(const ProfileDB::CameraWriteOp& op, int steps);

	const char* Refusal(const std::optional<ProfileDB::CameraProfile>& cam, ProfileDB::PadMotionRightStick right_stick);

	struct CameraVsync
	{
		int pending = 0;
		int steps = 0;
		int op = -1;
		void Begin(int taken);
		void Arm(bool camera_armed, bool ui_owns_input, int target_op);
		int TakeFor(int op_index);
	};

	enum class Gate : u8
	{
		Hold,
		Closed,
		Unreadable,
	};

	Gate ReadGate(MemoryInterface* mem, const std::vector<ProfileDB::CameraGuard>& when);

	struct GatedDecision
	{
		Decision d;
		bool drop_pending = false;
	};
	GatedDecision DecideGated(float hand_x, u8 pad_rx, bool applies, Gate gate, State& st);

	const char* GateChangeLine(Gate prev, Gate now);

	enum class PadTurn : u8
	{
		Snap,
		Smooth,
		Controller,
	};
	inline constexpr PadTurn kPadTurnChoices[] = {PadTurn::Snap, PadTurn::Smooth, PadTurn::Controller};
	inline constexpr int kAngleChoices[] = {30, 45, 60, 90};
	inline constexpr int kDefaultDeg = 45;

	struct TurnOption
	{
		PadTurn pad = PadTurn::Snap;
		int deg = kDefaultDeg;
		bool pad_unknown = false;
		bool deg_unknown = false;
	};

	bool IsAngleChoice(int deg);

	GatedDecision DecideStyled(float hand_x, u8 pad_rx, bool applies, Gate gate, PadTurn pad, State& st);

	bool SecondPadOwned(bool applies, Gate gate, PadTurn pad);

	struct OptionChange
	{
		bool log = false;
		bool drop_pending = false;
	};
	OptionChange TrackOption(std::optional<TurnOption>& last, const TurnOption& now, State& st);

	std::string OptionLine(const TurnOption& o);

	float StepWordUnits(const ProfileDB::CameraWriteOp& op, int steps, float deg);

	struct AngleChoice
	{
		float deg = kStepDeg;
		bool refused = false;
	};
	AngleChoice AngleFor(const ProfileDB::CameraProfile& cam, int chosen);

	static constexpr float kMovedAt = 0.20f;
	static constexpr float kRestBelow = 0.12f;
	static constexpr int kRestHoldOff = 12;

	struct MovedState
	{
		bool moved = false;
		int quiet = 0;
	};
	bool TrackMoved(float mag, bool live, MovedState& st);

	float StickMag(u8 x, u8 y);
	float HandMag(const VRInputSnapshot& s, bool pad_motion_on);

	bool HandStickToGame(PadTurn pad, bool applies, Gate gate);

	void PublishOverride(bool moved);
	bool TakeOverride();

	void PublishAngle(int deg);
	int AngleNow();

	void Publish(int steps);
	int Take();
	int Drop();
	void PublishAt(int steps, s64 now_ns);
	int TakeAt(s64 now_ns);
	int DropAt(s64 now_ns);
}
