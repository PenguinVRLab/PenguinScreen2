// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Defs.h"

#include "VR/PadXRActions.h"
#include "VR/HandTracking.h"
#include "VR/VRInputState.h"

#include <openxr/openxr.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace VR
{
	PadXRActions::ActionState GetPadXRActionState();

	VRInputSnapshot GetInputSnapshot(int seat);
	PadXRActions::ActionState GetPadXRActionState(int seat);

	namespace SeatInput
	{
		inline constexpr int kSeatSlots = 4;

		int SlotForCastSeat(int seat_number);

		bool Publish(int slot, VRInputSnapshot snapshot, PadXRActions::ActionState padxr = PadXRActions::ActionState{});
		void PublishNeutralIfActive(int slot);
		void Retire(int slot);

		inline constexpr int kPulseMaxAgeMs = 100;

		struct PulseCounts
		{
			u64 queued = 0;
			u64 merged = 0;
			u64 taken = 0;
			u64 dropped_late = 0;
			u64 dropped_old_session = 0;
		};

		bool QueuePulse(int slot, int hand, float amplitude, float seconds, u8 locus = 0);
		bool TakePulse(int slot, int hand, float* amplitude, float* seconds, u8* locus);
		PulseCounts GetPulseCounts(int slot);

		inline constexpr float kLevelPulseSeconds = 0.05f;

		bool SetGameRumble(int slot, float large, float small);
		bool SetGamepadRumble(int slot, float large, float small);
		bool SetSeatRumble(int slot, float hand_large, float hand_small, float pad_large, float pad_small);
		float HandRumbleLevel(int slot, int hand);
		float GamepadRumbleLevel(int slot, int motor);
		void SetGamepadActive(int slot, bool active);

		struct HandFrame
		{
			float level = 0.f;
			bool stop = false;
			bool changed = false;
			bool pulse = false;
			float pulse_amplitude = 0.f;
			float pulse_seconds = 0.f;
			u8 pulse_locus = 0;
		};
		HandFrame TakeHandFrame(int slot, int hand);
		struct GamepadFrame
		{
			float level[2] = {0.f, 0.f};
			bool stop[2] = {false, false};
			bool changed[2] = {false, false};
		};
		GamepadFrame TakeGamepadFrame(int slot);

		inline constexpr const char* kGamepadProfile = "/interaction_profiles/microsoft/xbox_controller";
		inline constexpr const char* kGamepadUserPath = "/user/gamepad";
		inline constexpr const char* kGamepadHapticAction[2] = {"gamepad_rumble_large", "gamepad_rumble_small"};
		inline constexpr const char* kGamepadHapticLocalized[2] = {"Gamepad Rumble (large motor)", "Gamepad Rumble (small motor)"};
		std::vector<PadXRActions::Binding> GamepadHapticBindings();
		std::vector<PadXRActions::Binding> GamepadBindings();

		struct CoreActionDef
		{
			const char* name;
			const char* localized;
			PadXRActions::Component::Kind kind;
		};
		const std::array<CoreActionDef, 15>& CoreActions();
		int CoreActionIndex(std::string_view name);
		std::vector<std::string> Profiles();
		std::vector<PadXRActions::Binding> Suggestion(std::string_view profile);
	}

	class VRInput final
	{
	public:
		VRInput();
		~VRInput();

		VRInput(const VRInput&) = delete;
		VRInput& operator=(const VRInput&) = delete;
		VRInput(VRInput&&) = delete;
		VRInput& operator=(VRInput&&) = delete;

		bool Initialize();

		void Shutdown();

		bool IsInitialized() const { return m_action_set != XR_NULL_HANDLE; }

		bool Update(XrTime display_time);

		void TriggerHaptic(int hand, float duration_seconds = 0.f, float frequency_hz = 0.f, float amplitude = 1.f);
		void StopHaptic(int hand);
		void ApplyGamepadHaptic(int motor, float duration_seconds, float amplitude);
		void StopGamepadHaptic(int motor);

		const std::string& ProfileName(int hand) const { return m_profile_names[hand & 1]; }
		const HandTracking::RuntimeHand& RuntimeHandAt(int hand) const { return m_runtime_hands[hand & 1]; }

	private:
		static constexpr int HAND_COUNT = 2;

		bool CreateActionSetAndActions(XrInstance instance);
		bool SuggestBindings(XrInstance instance);
		bool AttachAndCreateSpaces(XrInstance instance, XrSession session);

		bool CreateAction(XrActionSet set, XrActionType type, const char* name, const char* localized_name, XrAction* out);
		void CreatePadXRSet(XrInstance instance);
		void DestroyPadXRSet(bool instance_alive);
		XrAction CoreAction(const char* name) const;
		XrAction PadXRAction(const char* name) const;

		bool ReadHand(XrSession session, int hand, XrTime time, VRHandState* out);
		void ReadRuntimeHand(XrSession session, int hand, XrTime time, HandTracking::RuntimeHand* out);
		void ReadPadXR(XrSession session, PadXRActions::ActionState* out);
		void LogInteractionProfileIfChanged(XrInstance instance, XrSession session);
		void CreateGamepadHaptics(XrInstance instance);
		void SuggestGamepadHaptics(XrInstance instance);
		void CheckGamepad(XrInstance instance, XrSession session);
		void FillHeadsetPad(XrSession session, bool actions_active);

		bool m_attached = false;
		XrActionSet m_action_set = XR_NULL_HANDLE;
		std::array<XrPath, HAND_COUNT> m_hand_paths{};

		XrAction m_aim_pose = XR_NULL_HANDLE;
		XrAction m_grip_pose = XR_NULL_HANDLE;
		XrAction m_button_a = XR_NULL_HANDLE;
		XrAction m_button_b = XR_NULL_HANDLE;
		XrAction m_button_x = XR_NULL_HANDLE;
		XrAction m_button_y = XR_NULL_HANDLE;
		XrAction m_button_menu = XR_NULL_HANDLE;
		XrAction m_thumbstick_click = XR_NULL_HANDLE;
		XrAction m_trigger = XR_NULL_HANDLE;
		XrAction m_grip = XR_NULL_HANDLE;
		XrAction m_thumbstick = XR_NULL_HANDLE;
		XrAction m_haptic = XR_NULL_HANDLE;
		XrAction m_hand_aim_pose = XR_NULL_HANDLE;
		XrAction m_pinch_value = XR_NULL_HANDLE;
		XrAction m_pinch_ready = XR_NULL_HANDLE;
		std::array<XrAction, 2> m_gamepad_haptic{};
		XrPath m_gamepad_path = XR_NULL_PATH;
		bool m_gamepad_suggested = false;
		int m_gamepad_logged = -1;
		std::array<XrAction, 20> m_gamepad_inputs{};
		bool m_gamepad_present = false;
		std::string m_gamepad_profile;
		int m_headset_pad_logged = -1;

		XrActionSet m_padxr_set = XR_NULL_HANDLE;
		std::array<XrAction, PadXRActions::ActionCount> m_padxr_actions{};
		PadXRActions::ProfileLogLatch m_profile_latch;
		std::array<std::string, 2> m_profile_names;
		HandTracking::ProfileCheckSchedule m_profile_schedule;
		bool m_profile_fail_warned = false;
		int m_last_actions_active_for_profile = -1;

		std::array<XrSpace, HAND_COUNT> m_aim_spaces{};
		std::array<XrSpace, HAND_COUNT> m_grip_spaces{};
		std::array<XrSpace, HAND_COUNT> m_hand_aim_spaces{};
		std::array<HandTracking::RuntimeHand, HAND_COUNT> m_runtime_hands{};
		XrSpace m_view_space = XR_NULL_HANDLE;

		int m_last_actions_active = -1;
		bool m_locate_warned = false;
	};

	namespace XRInput
	{
		s64 InputClockMs();
		void HeadsetPadSessionGate(bool session_running);

		bool Initialize();

		void Update(XrTime display_time);

		void Shutdown();

		bool IsInitialized();

		std::string CurrentInteractionProfile(int hand);

		HandTracking::RuntimeHand RuntimeHandState(int hand);

		void QueueHaptic(int hand, float amplitude);

		void QueuePulse(int hand, float amplitude, float seconds, u8 locus = 0);

		void SetFrameControllerExtensionEnabled(bool enabled);

		void SetHandInteractionExtensionEnabled(bool enabled);

		void NoteInteractionProfileChanged();

		std::uint32_t TakePadXREvents();

		void NoteUiOpen(bool open);
	}
}
