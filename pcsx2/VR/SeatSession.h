// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/XRSwapchainFormat.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>

namespace VR::SeatSession
{
#ifdef ENABLE_VR_SEATS
	void StartSeats(unsigned seat_mask);
	void Start(int seat);

	void Stop();

	constexpr std::chrono::milliseconds kStopJoinTimeout{3000};

	bool JoinOrDetach(std::thread& t, const std::atomic<bool>& exited, std::chrono::milliseconds timeout);

	bool Running();
	unsigned CheckHung();
	unsigned LiveSeatMask();
	int LiveSeat();
	void RequestRecenter(int asker);
	void RequestRecenterSeats(unsigned seat_mask, int asker);

	uint32_t MaxImageWidth();

	std::string RuntimeLibFromManifest(const std::string& json_path);

	const char* ChooseVulkanBinding(const char* const* offered, size_t count);

	XRSwapchainFormat::Choice ChooseSwapchainFormat(const int64_t* offered, size_t count, bool prefer_unorm);

	enum class State : int
	{
		Idle = 0,
		Connecting,
		Waiting,
		Running,
		Failed,
	};
	State GetState(int seat);
	State GetState();
	const char* StateName(State s);

	struct Observation
	{
		int32_t poll = 0;
		int32_t session_state = 0;
		bool instance_loss = false;
		int32_t get_system = 0;
		bool socket_seen = false;
		bool socket_now = true;
	};
	const char* RuntimeFailure(const Observation& o);
#else
	inline void StartSeats(unsigned) {}
	inline void Start(int) {}
	inline void Stop() {}
	inline bool Running() { return false; }
	inline unsigned CheckHung() { return 0; }
	inline unsigned LiveSeatMask() { return 0; }
	inline int LiveSeat() { return 0; }
	inline void RequestRecenter(int) {}
	inline void RequestRecenterSeats(unsigned, int) {}
	inline uint32_t MaxImageWidth() { return 0; }
#endif
}
