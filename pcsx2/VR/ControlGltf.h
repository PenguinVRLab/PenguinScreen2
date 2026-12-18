// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "VR/HandsGltf.h"
#include "VR/NearField.h"
#include "VR/SpatialControls.h"

#include "common/Pcsx2Types.h"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace VR::ControlGltf
{
	inline constexpr u32 kMaxTriangles = 6000;
	inline constexpr float kMaxExtentM = 0.60f;
	inline constexpr float kMinExtentM = 0.05f;
	inline constexpr const char* kMaterials[] = {"ctl_chrome", "ctl_alloy", "ctl_rubber", "ctl_black", "ctl_steel", "ctl_red",
		"ctl_amber", "ctl_cue"};

	struct Names
	{
		std::string moving = "ctl_pivot";
		std::string grip = "ctl_grip_frame";
		std::vector<std::string> mesh_nodes{"ctl_base", "ctl_arm", "ctl_grip", "ctl_brake"};
		bool check_materials = true;
	};

	struct ControlBlock
	{
		bool present = false;
		float sweep_deg = 0.0f;
		float arm_length = 0.0f;
		std::string grip_axis;
		bool has_grip_roll = false;
		float grip_roll_deg = 0.0f;
	};

	struct Part
	{
		std::vector<float> positions;
		std::vector<float> normals;
		std::vector<float> colors;
		std::vector<u32> indices;
		size_t VertexCount() const { return positions.size() / 3; }
	};

	struct ControlAsset
	{
		Part fixed;
		Part moving;
		bool has_grip = false;
		HandsGltf::Vec3 grip_rest;
		HandsGltf::Vec3 grip_axis_rest;
		std::array<float, 3> extent{};
		ControlBlock control;
		std::string side;
		u32 TriangleCount() const { return static_cast<u32>((fixed.indices.size() + moving.indices.size()) / 3); }
	};

	bool ParseGlb(const void* data, size_t size, const Names& names, ControlAsset* out, std::string* error);
	bool LoadGlbFile(const std::string& path, const Names& names, ControlAsset* out, std::string* error);

	std::string MismatchWithProfile(const ControlAsset& asset, const SpatialControls::LeverParams& p, int side = 0);
	const char* SideName(int side);
	std::string NotDrawnLine(const std::string& path, const std::string& why);

	HandsGltf::Mat4 WorldFromModel(const SpatialControls::Frame& control, const SpatialControls::LeverParams& p, bool mirror);
	HandsGltf::Mat4 MovingFromRest(const SpatialControls::LeverParams& p, float value);
	HandsGltf::Vec3 GripWorld(const ControlAsset& asset, const SpatialControls::Frame& control,
		const SpatialControls::LeverParams& p, float value, bool mirror);

	struct Posed
	{
		std::vector<float> fixed_pos, fixed_nrm, moving_pos, moving_nrm;
	};
	size_t Pose(const ControlAsset& asset, const SpatialControls::Frame& control, const SpatialControls::LeverParams& p,
		float value, bool mirror, Posed* posed, std::array<NearField::Mesh, 2>* out);
}
