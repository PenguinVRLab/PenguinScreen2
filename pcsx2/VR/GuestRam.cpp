// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/GuestRam.h"

#include "MemoryTypes.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace VR::GuestRam
{
	namespace
	{
		s32 SaturateRound(float v, double lo, double hi)
		{
			const double d = std::clamp(static_cast<double>(v), lo, hi);
			return static_cast<s32>(std::lround(d));
		}
	}

	void EncodeAndWrite(MemoryInterface& mem, u32 address, float value, ProfileDB::CameraEncoding enc)
	{
		if (!std::isfinite(value))
			return;

		switch (enc)
		{
			case ProfileDB::CameraEncoding::F32:
			{
				mem.Write32(address, std::bit_cast<u32>(value));
				break;
			}
			case ProfileDB::CameraEncoding::S16_12:
			{
				const s32 raw = SaturateRound(value * 4096.0f,
					std::numeric_limits<s16>::min(), std::numeric_limits<s16>::max());
				mem.Write16(address, static_cast<u16>(static_cast<s16>(raw)));
				break;
			}
			case ProfileDB::CameraEncoding::S32Angle:
			{
				const s32 raw = SaturateRound(value,
					std::numeric_limits<s32>::min(), std::numeric_limits<s32>::max());
				mem.Write32(address, static_cast<u32>(raw));
				break;
			}
			case ProfileDB::CameraEncoding::F32Hi:
			{
				const u16 hi = F32HiFromFloat(value);
				if (mem.Read16(address) != hi)
					mem.Write16(address, hi);
				break;
			}
			default:
				break;
		}
	}

	u16 F32HiFromFloat(float value)
	{
		const u32 bits = std::bit_cast<u32>(value);
		return static_cast<u16>((bits + 0x8000u) >> 16);
	}

	float FloatFromF32Hi(u16 hi)
	{
		return std::bit_cast<float>(static_cast<u32>(hi) << 16);
	}

	std::optional<float> DecodeGuestValue(MemoryInterface& mem, u32 address, ProfileDB::CameraEncoding enc)
	{
		switch (enc)
		{
			case ProfileDB::CameraEncoding::F32:
			{
				const float v = std::bit_cast<float>(mem.Read32(address));
				if (!std::isfinite(v))
					return std::nullopt;
				return v;
			}
			case ProfileDB::CameraEncoding::S16_12:
				return static_cast<float>(static_cast<s16>(mem.Read16(address))) * (1.0f / 4096.0f);
			case ProfileDB::CameraEncoding::S32Angle:
				return static_cast<float>(static_cast<s32>(mem.Read32(address)));
			case ProfileDB::CameraEncoding::F32Hi:
			{
				const float v = FloatFromF32Hi(mem.Read16(address));
				if (!std::isfinite(v))
					return std::nullopt;
				return v;
			}
			default:
				return std::nullopt;
		}
	}

	std::optional<u32> WalkChain(MemoryInterface& mem, u32 root, const std::vector<s32>& hops)
	{
		u32 deref = mem.Read32(root);
		if (deref == 0 || deref >= Ps2MemSize::MainRam || (deref & 3u) != 0)
			return std::nullopt;
		for (const s32 hop : hops)
		{
			const s64 slot = static_cast<s64>(deref) + hop;
			if (slot < 0 || slot + 4 > static_cast<s64>(Ps2MemSize::MainRam))
				return std::nullopt;
			deref = mem.Read32(static_cast<u32>(slot));
			if (deref == 0 || deref >= Ps2MemSize::MainRam || (deref & 3u) != 0)
				return std::nullopt;
		}
		return deref;
	}

	namespace
	{
		thread_local MemoryInterface* t_indexed_mem = nullptr;
	}

	std::optional<u32> ResolveCameraBase(MemoryInterface& mem, const ProfileDB::CameraBase& spec)
	{
		if (spec.is_indexed)
		{
			u32 idx = 0;
			switch (spec.index_width)
			{
				case 1: idx = mem.Read8(spec.index_addr); break;
				case 2: idx = mem.Read16(spec.index_addr); break;
				default: idx = mem.Read32(spec.index_addr); break;
			}
			t_indexed_mem = &mem;
			const std::optional<u32> element = ProfileDB::ResolveIndexedBase(spec, idx, [](u32 a, u32* v) {
				*v = t_indexed_mem->Read32(a);
				return true;
			});
			t_indexed_mem = nullptr;
			return element;
		}
		if (!spec.is_pointer)
			return std::nullopt;
		const std::optional<u32> obj = WalkChain(mem, spec.pointer_addr, spec.deref_offsets);
		if (!obj.has_value())
			return std::nullopt;
		if (spec.has_validate)
		{
			const s64 vaddr = static_cast<s64>(obj.value()) + spec.validate_offset;
			if (vaddr < 0 || vaddr + 4 > static_cast<s64>(Ps2MemSize::MainRam) ||
				mem.Read32(static_cast<u32>(vaddr)) != spec.validate_equals)
				return std::nullopt;
		}
		const s64 resolved = static_cast<s64>(obj.value()) + spec.base_offset;
		if (resolved < 0 || resolved >= static_cast<s64>(Ps2MemSize::MainRam))
			return std::nullopt;
		return static_cast<u32>(resolved);
	}

	bool GuardListPass(MemoryInterface& mem, const std::vector<ProfileDB::CameraGuard>& guards)
	{
		for (const ProfileDB::CameraGuard& g : guards)
		{
			u32 address = g.ee_address;
			if (g.is_chain)
			{
				const std::optional<u32> obj = WalkChain(mem, g.pointer_addr, g.deref_offsets);
				if (!obj.has_value())
					return false;
				const s64 a = static_cast<s64>(obj.value()) + g.offset;
				if (a < 0 || a + g.width > static_cast<s64>(Ps2MemSize::MainRam))
					return false;
				address = static_cast<u32>(a);
			}
			u32 v = 0;
			switch (g.width)
			{
				case 1: v = mem.Read8(address); break;
				case 2: v = mem.Read16(address); break;
				default: v = mem.Read32(address); break;
			}
			if ((v == g.equals) == g.not_equals)
				return false;
		}
		return true;
	}
	ProjectionShapePick PickProjectionShape(MemoryInterface& mem, const ProfileDB::ProjectionProfile& projection)
	{
		ProjectionShapePick pick;
		pick.shape = projection.fallback;
		for (size_t i = 0; i < projection.overrides.size(); i++)
		{
			if (GuardListPass(mem, projection.overrides[i].when))
			{
				pick.shape = projection.overrides[i].shape;
				pick.override_index = static_cast<int>(i);
				break;
			}
		}
		return pick;
	}

	ProjectionScenePick PickProjectionScene(MemoryInterface& mem, const ProfileDB::ProjectionProfile& projection)
	{
		ProjectionScenePick pick;
		for (size_t i = 0; i < projection.scenes.size(); i++)
		{
			const ProfileDB::ProjectionProfile::Scene& sc = projection.scenes[i];
			if (!GuardListPass(mem, sc.when))
				continue;
			const std::optional<u32> base = ResolveCameraBase(mem, sc.base);
			if (!base.has_value())
				continue;
			const u32 hi = std::max({sc.yaw_offset, sc.pitch_offset.value_or(0), sc.fov_readback_offset});
			if (static_cast<u64>(base.value()) + hi + 4 > static_cast<u64>(Ps2MemSize::MainRam))
				continue;
			pick.index = static_cast<int>(i);
			pick.base = base.value();
			pick.yaw = base.value() + sc.yaw_offset;
			pick.pitch = base.value() + sc.pitch_offset.value_or(0);
			pick.fov = base.value() + sc.fov_readback_offset;
			break;
		}
		return pick;
	}
}
