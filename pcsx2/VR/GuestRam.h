// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/VRProfileDB.h"

#include "common/MemoryInterface.h"
#include "common/Pcsx2Types.h"

#include <optional>
#include <vector>

namespace VR::GuestRam
{
	void EncodeAndWrite(MemoryInterface& mem, u32 address, float value, ProfileDB::CameraEncoding enc);

	std::optional<float> DecodeGuestValue(MemoryInterface& mem, u32 address, ProfileDB::CameraEncoding enc);

	u16 F32HiFromFloat(float value);
	float FloatFromF32Hi(u16 hi);

	std::optional<u32> WalkChain(MemoryInterface& mem, u32 root, const std::vector<s32>& hops);

	std::optional<u32> ResolveCameraBase(MemoryInterface& mem, const ProfileDB::CameraBase& spec);

	bool GuardListPass(MemoryInterface& mem, const std::vector<ProfileDB::CameraGuard>& guards);

	struct ProjectionShapePick
	{
		ScreenCurve::Shape shape = ScreenCurve::Shape::Flat;
		int override_index = -1;
	};
	ProjectionShapePick PickProjectionShape(MemoryInterface& mem, const ProfileDB::ProjectionProfile& projection);

	struct ProjectionScenePick
	{
		int index = -1;
		u32 base = 0;
		u32 yaw = 0;
		u32 pitch = 0;
		u32 fov = 0;
	};
	ProjectionScenePick PickProjectionScene(MemoryInterface& mem, const ProfileDB::ProjectionProfile& projection);
}
