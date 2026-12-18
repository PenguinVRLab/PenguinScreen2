// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/ControlGltf.h"

#include "cgltf.h"

#include "common/FileSystem.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <limits>
#include <string_view>

namespace VR::ControlGltf
{
	namespace
	{
		using HandsGltf::Mat4;
		using HandsGltf::Vec3;

		bool Fail(std::string* error, const std::string& why)
		{
			if (error)
				*error = why;
			return false;
		}

		Mat4 NodeWorld(const cgltf_node* node)
		{
			Mat4 m;
			cgltf_node_transform_world(node, m.m.data());
			return m;
		}

		bool Under(const cgltf_node* node, const cgltf_node* root)
		{
			for (const cgltf_node* n = node; n; n = n->parent)
				if (n == root)
					return true;
			return false;
		}

		void CollectMeshNodes(const cgltf_node* node, std::vector<const cgltf_node*>* out)
		{
			if (node->mesh)
				out->push_back(node);
			for (cgltf_size i = 0; i < node->children_count; i++)
				CollectMeshNodes(node->children[i], out);
		}

		bool AppendPrimitive(const cgltf_primitive& prim, const Mat4& world, bool check_materials, Part* part, std::string* error)
		{
			if (prim.type != cgltf_primitive_type_triangles)
				return Fail(error, "a primitive is not a TRIANGLES list");
			if (check_materials)
			{
				const char* mat = prim.material ? prim.material->name : nullptr;
				bool known = false;
				for (const char* m : kMaterials)
					known = known || (mat && std::strcmp(mat, m) == 0);
				if (!known)
					return Fail(error, std::string("a primitive's material '") + (mat ? mat : "(none)") + "' is not in the contract's table (ctl_chrome ... ctl_cue)");
			}
			const cgltf_accessor *pos = nullptr, *nrm = nullptr, *col = nullptr;
			for (cgltf_size i = 0; i < prim.attributes_count; i++)
			{
				const cgltf_attribute& a = prim.attributes[i];
				if (a.index != 0)
					continue;
				if (a.type == cgltf_attribute_type_position)
					pos = a.data;
				else if (a.type == cgltf_attribute_type_normal)
					nrm = a.data;
				else if (a.type == cgltf_attribute_type_color)
					col = a.data;
				else if (a.type == cgltf_attribute_type_texcoord)
					return Fail(error, "a primitive has TEXCOORD: textures are refused (vertex colour only)");
			}
			if (!pos || !nrm || !col)
				return Fail(error, "a primitive has no POSITION, NORMAL or COLOR_0 (export with normals and the colour attribute)");
			const cgltf_size n = pos->count;
			if (n == 0 || nrm->count != n || (col && col->count != n))
				return Fail(error, "a primitive's attributes disagree on the vertex count");
			const cgltf_size col_comps = col ? cgltf_num_components(col->type) : 0;
			if (col && col_comps != 3 && col_comps != 4)
				return Fail(error, "COLOR_0 is not VEC3 or VEC4");
			float base[4] = {1.0f, 1.0f, 1.0f, 1.0f};
			if (prim.material && prim.material->has_pbr_metallic_roughness)
				std::memcpy(base, prim.material->pbr_metallic_roughness.base_color_factor, sizeof(base));

			Mat4 inv;
			if (!world.Inverse(&inv))
				return Fail(error, "a mesh node's transform is singular (a zero scale)");
			const size_t first = part->positions.size() / 3;
			for (cgltf_size v = 0; v < n; v++)
			{
				float p[3] = {}, q[3] = {}, c[4] = {1.0f, 1.0f, 1.0f, 1.0f};
				if (!cgltf_accessor_read_float(pos, v, p, 3) || !cgltf_accessor_read_float(nrm, v, q, 3) ||
					(col && !cgltf_accessor_read_float(col, v, c, col_comps)))
					return Fail(error, "a vertex attribute could not be read");
				if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]))
					return Fail(error, "a vertex position is not finite");
				const Vec3 wp = world.Point({p[0], p[1], p[2]});
				Vec3 wn{inv.m[0] * q[0] + inv.m[1] * q[1] + inv.m[2] * q[2], inv.m[4] * q[0] + inv.m[5] * q[1] + inv.m[6] * q[2],
					inv.m[8] * q[0] + inv.m[9] * q[1] + inv.m[10] * q[2]};
				const float len = std::sqrt(wn.x * wn.x + wn.y * wn.y + wn.z * wn.z);
				wn = len > 1e-12f ? Vec3{wn.x / len, wn.y / len, wn.z / len} : Vec3{0.0f, 1.0f, 0.0f};
				part->positions.insert(part->positions.end(), {wp.x, wp.y, wp.z});
				part->normals.insert(part->normals.end(), {wn.x, wn.y, wn.z});
				part->colors.insert(part->colors.end(), {c[0] * base[0], c[1] * base[1], c[2] * base[2]});
			}
			if (prim.indices)
			{
				if (prim.indices->count % 3 != 0)
					return Fail(error, "a primitive's index count is not whole triangles");
				for (cgltf_size i = 0; i < prim.indices->count; i++)
				{
					const cgltf_size ix = cgltf_accessor_read_index(prim.indices, i);
					if (ix >= n)
						return Fail(error, "an index is out of range");
					part->indices.push_back(static_cast<u32>(first + ix));
				}
			}
			else
			{
				if (n % 3 != 0)
					return Fail(error, "an unindexed primitive's vertex count is not whole triangles");
				for (cgltf_size i = 0; i < n; i++)
					part->indices.push_back(static_cast<u32>(first + i));
			}
			return true;
		}

		void Shift(Part* part, const Vec3& by)
		{
			for (size_t v = 0; v + 2 < part->positions.size(); v += 3)
			{
				part->positions[v] -= by.x;
				part->positions[v + 1] -= by.y;
				part->positions[v + 2] -= by.z;
			}
		}

		void Transform(const Part& part, const Mat4& m, std::vector<float>* pos, std::vector<float>* nrm)
		{
			const size_t n = part.VertexCount();
			pos->resize(n * 3);
			nrm->resize(n * 3);
			for (size_t v = 0; v < n; v++)
			{
				const Vec3 p = m.Point({part.positions[v * 3], part.positions[v * 3 + 1], part.positions[v * 3 + 2]});
				const Vec3 q = m.Dir({part.normals[v * 3], part.normals[v * 3 + 1], part.normals[v * 3 + 2]});
				(*pos)[v * 3] = p.x;
				(*pos)[v * 3 + 1] = p.y;
				(*pos)[v * 3 + 2] = p.z;
				(*nrm)[v * 3] = q.x;
				(*nrm)[v * 3 + 1] = q.y;
				(*nrm)[v * 3 + 2] = q.z;
			}
		}
	}

	bool ParseGlb(const void* data, size_t size, const Names& names, ControlAsset* out, std::string* error)
	{
		*out = ControlAsset{};
		cgltf_options options = {};
		options.type = cgltf_file_type_glb;
		cgltf_data* doc = nullptr;
		if (cgltf_parse(&options, data, size, &doc) != cgltf_result_success || !doc)
			return Fail(error, "not a readable glTF 2.0 binary");
		struct Free
		{
			cgltf_data* d;
			~Free() { cgltf_free(d); }
		} free_doc{doc};
		if (cgltf_load_buffers(&options, doc, nullptr) != cgltf_result_success)
			return Fail(error, "the embedded buffer could not be read (an external buffer is not part of the contract)");
		if (cgltf_validate(doc) != cgltf_result_success)
			return Fail(error, "the file fails cgltf_validate (an accessor or view out of range)");
		if (doc->extensions_required_count != 0)
			return Fail(error, "the file requires an extension (a control model needs none)");
		if (doc->skins_count != 0)
			return Fail(error, "the file has a skin: a control model is rigid (one node per moving part, no bones)");
		if (doc->animations_count != 0)
			return Fail(error, "the file has an animation: the runtime turns the lever, the file never does");
		if (doc->textures_count != 0 || doc->images_count != 0)
			return Fail(error, "the file has a texture or an image: textures are refused (vertex colour only)");
		for (cgltf_size i = 0; i < doc->nodes_count; i++)
		{
			Mat4 w = NodeWorld(&doc->nodes[i]);
			const float det = w.m[0] * (w.m[5] * w.m[10] - w.m[9] * w.m[6]) - w.m[4] * (w.m[1] * w.m[10] - w.m[9] * w.m[2]) +
							  w.m[8] * (w.m[1] * w.m[6] - w.m[5] * w.m[2]);
			if (!(det > 0.0f))
				return Fail(error, std::string("node '") + (doc->nodes[i].name ? doc->nodes[i].name : "(unnamed)") +
									   "' has a negative or zero determinant (a mirror node: bake mirrors into the vertices)");
		}

		const cgltf_node* moving = nullptr;
		const cgltf_node* grip = nullptr;
		for (cgltf_size i = 0; i < doc->nodes_count; i++)
		{
			const char* name = doc->nodes[i].name;
			if (!name)
				continue;
			if (names.moving == name)
			{
				if (moving)
					return Fail(error, "two nodes are named '" + names.moving + "'");
				moving = &doc->nodes[i];
			}
			else if (!names.grip.empty() && names.grip == name)
			{
				if (grip)
					return Fail(error, "two nodes are named '" + names.grip + "'");
				grip = &doc->nodes[i];
			}
		}
		if (!moving)
			return Fail(error, "no node named '" + names.moving + "' (the moving part; its origin is the arm pivot)");
		if (grip && !Under(grip, moving))
			return Fail(error, "the node '" + names.grip + "' is not under '" + names.moving + "' (the grip moves with the arm)");

		std::vector<const cgltf_node*> mesh_nodes;
		if (doc->scene)
		{
			for (cgltf_size i = 0; i < doc->scene->nodes_count; i++)
				CollectMeshNodes(doc->scene->nodes[i], &mesh_nodes);
		}
		else
		{
			for (cgltf_size i = 0; i < doc->nodes_count; i++)
				if (!doc->nodes[i].parent)
					CollectMeshNodes(&doc->nodes[i], &mesh_nodes);
		}
		for (const cgltf_node* node : mesh_nodes)
		{
			const bool allowed = node->name && std::find(names.mesh_nodes.begin(), names.mesh_nodes.end(), node->name) != names.mesh_nodes.end();
			if (!allowed)
				return Fail(error, std::string("a mesh on node '") + (node->name ? node->name : "(unnamed)") +
									   "': only the contract's mesh nodes carry one");
			Part* part = Under(node, moving) ? &out->moving : &out->fixed;
			const Mat4 world = NodeWorld(node);
			for (cgltf_size p = 0; p < node->mesh->primitives_count; p++)
				if (!AppendPrimitive(node->mesh->primitives[p], world, names.check_materials, part, error))
					return false;
			if (out->TriangleCount() > kMaxTriangles)
				return Fail(error, "over the " + std::to_string(kMaxTriangles) + "-triangle budget");
		}
		if (out->moving.indices.empty())
			return Fail(error, "the node '" + names.moving + "' carries no triangles (nothing would move)");

		const Mat4 pivot_m = NodeWorld(moving);
		const Vec3 pivot{pivot_m.m[12], pivot_m.m[13], pivot_m.m[14]};
		Shift(&out->fixed, pivot);
		Shift(&out->moving, pivot);
		if (grip)
		{
			const Mat4 g = NodeWorld(grip);
			out->has_grip = true;
			out->grip_rest = {g.m[12] - pivot.x, g.m[13] - pivot.y, g.m[14] - pivot.z};
			const float zl = std::sqrt(g.m[8] * g.m[8] + g.m[9] * g.m[9] + g.m[10] * g.m[10]);
			if (zl > 1e-12f)
				out->grip_axis_rest = {-g.m[8] / zl, -g.m[9] / zl, -g.m[10] / zl};
		}

		if (doc->scene && doc->scene->extras.data)
		{
			const std::string_view ex(doc->scene->extras.data);
			const size_t sk = ex.find("\"side\"");
			if (sk != std::string_view::npos)
			{
				size_t at = sk + 6;
				while (at < ex.size() && (ex[at] == ' ' || ex[at] == '\t' || ex[at] == '\n' || ex[at] == '\r'))
					at++;
				if (at < ex.size() && ex[at] == ':')
				{
					const size_t q0 = ex.find_first_not_of(" \t\r\n", at + 1);
					const size_t q1 = (q0 != std::string_view::npos && ex[q0] == '"') ? ex.find('"', q0 + 1) : std::string_view::npos;
					if (q1 != std::string_view::npos && q1 - q0 - 1 <= 16)
						out->side.assign(ex.substr(q0 + 1, q1 - q0 - 1));
				}
			}
			const size_t at = ex.find("\"control\"");
			if (at != std::string_view::npos)
			{
				const std::string_view blk = ex.substr(at, ex.find('}', at) == std::string_view::npos ? std::string_view::npos : ex.find('}', at) - at);
				const auto number = [&](const char* key, float* outv) {
					const size_t k = blk.find(key);
					if (k == std::string_view::npos)
						return false;
					const size_t colon = blk.find(':', k);
					if (colon == std::string_view::npos)
						return false;
					const std::string tail(blk.substr(colon + 1, 32));
					char* end = nullptr;
					const float v = std::strtof(tail.c_str(), &end);
					if (end == tail.c_str() || !std::isfinite(v))
						return false;
					*outv = v;
					return true;
				};
				ControlBlock& cb = out->control;
				cb.present = number("\"sweep_deg\"", &cb.sweep_deg) && number("\"arm_length\"", &cb.arm_length);
				cb.has_grip_roll = number("\"grip_roll_deg\"", &cb.grip_roll_deg);
				const size_t g = blk.find("\"grip_axis\"");
				if (g != std::string_view::npos)
				{
					const size_t q0 = blk.find('"', blk.find(':', g));
					const size_t q1 = q0 == std::string_view::npos ? q0 : blk.find('"', q0 + 1);
					if (q1 != std::string_view::npos)
						cb.grip_axis.assign(blk.substr(q0 + 1, q1 - q0 - 1));
				}
			}
		}

		float lo[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
		float hi[3] = {-lo[0], -lo[1], -lo[2]};
		for (const Part* part : {&out->fixed, &out->moving})
			for (size_t v = 0; v + 2 < part->positions.size(); v += 3)
				for (int k = 0; k < 3; k++)
				{
					lo[k] = std::min(lo[k], part->positions[v + k]);
					hi[k] = std::max(hi[k], part->positions[v + k]);
				}
		float largest = 0.0f;
		for (int k = 0; k < 3; k++)
		{
			out->extent[k] = hi[k] - lo[k];
			largest = std::max(largest, out->extent[k]);
		}
		if (!(largest >= kMinExtentM && largest <= kMaxExtentM))
		{
			return Fail(error, "an absurd size: the model is " + std::to_string(largest) + " m across, want " +
								   std::to_string(kMinExtentM) + " .. " + std::to_string(kMaxExtentM) +
								   " m (metres, Y up: a centimetre export is 100 times too big)");
		}
		return true;
	}

	bool LoadGlbFile(const std::string& path, const Names& names, ControlAsset* out, std::string* error)
	{
		if (FileSystem::DirectoryExists(path.c_str()))
			return Fail(error, path + " is a folder, not a .glb file");
		const std::optional<std::vector<u8>> bytes = FileSystem::ReadBinaryFile(path.c_str());
		if (!bytes.has_value())
			return Fail(error, "cannot open " + path);
		if (!ParseGlb(bytes->data(), bytes->size(), names, out, error))
		{
			if (error)
				*error = path + ": " + *error;
			return false;
		}
		return true;
	}

	const char* SideName(int side)
	{
		return side == 1 ? "right" : "left";
	}

	std::string MismatchWithProfile(const ControlAsset& asset, const SpatialControls::LeverParams& p, int side)
	{
		const ControlBlock& cb = asset.control;
		if (!cb.present)
			return "no control block in the scene extras";
		if (!(std::fabs(cb.sweep_deg - p.sweep_deg) <= 0.1f))
			return "sweep " + std::to_string(cb.sweep_deg) + " in the asset, " + std::to_string(p.sweep_deg) + " in the profile";
		if (!(std::fabs(cb.arm_length - p.arm_length) <= 0.001f))
			return "armLength " + std::to_string(cb.arm_length) + " in the asset, " + std::to_string(p.arm_length) + " in the profile";
		const char* want = SpatialControls::GripAxisName(SpatialControls::EffectiveGripAxis(p));
		if (cb.grip_axis != want)
			return "gripAxis " + (cb.grip_axis.empty() ? std::string("(none)") : cb.grip_axis) + " in the asset, " + want + " in the profile";

		if (!asset.has_grip)
			return "no ctl_grip_frame (the fist and the grab capsule have no drawn grip to sit on)";
		const HandsGltf::Vec3 g = asset.grip_rest;
		const float dy = g.y - p.arm_length;
		const float off = std::sqrt(g.x * g.x + dy * dy + g.z * g.z);
		if (!(off <= 0.001f))
		{
			char b[200];
			std::snprintf(b, sizeof(b), "ctl_grip_frame at (%.4f, %.4f, %.4f), %.1f mm from (0, armLength %.4f, 0): the fist and the grab capsule would sit off the drawn grip",
				g.x, g.y, g.z, off * 1000.0f, p.arm_length);
			return b;
		}

		if (SpatialControls::EffectiveGripAxis(p) == SpatialControls::GripAxis::Lateral)
		{
			if (cb.has_grip_roll && !(std::fabs(cb.grip_roll_deg - p.grip_roll_deg) <= 0.1f))
				return "gripRoll " + std::to_string(cb.grip_roll_deg) + " in the asset, " + std::to_string(p.grip_roll_deg) + " in the profile";
			const float o = side == 1 ? -1.0f : 1.0f;
			const float r = SpatialControls::LeverForSide(p, side == 1 ? 1 : 0).grip_roll_deg * 3.14159265f / 180.0f;
			const HandsGltf::Vec3 a = asset.grip_axis_rest;
			const float cosang = side == 1 ? o * (a.x * std::cos(r) + a.y * std::sin(r)) : a.x * std::cos(r) + a.y * std::sin(r);
			if (!(cosang >= std::cos(1.0f * 3.14159265f / 180.0f)))
			{
				char b[240];
				std::snprintf(b, sizeof(b), "ctl_grip_frame's -Z (%.3f, %.3f, %.3f) is %.1f degrees from the %s bar's axis (%.3f, %.3f, 0) for gripRoll %g (inboard end up)",
					a.x, a.y, a.z, std::acos(std::clamp(cosang, -1.0f, 1.0f)) * 180.0f / 3.14159265f, SideName(side), o * std::cos(r),
					o * std::sin(r), static_cast<double>(p.grip_roll_deg));
				return b;
			}
		}
		if (!asset.side.empty() && asset.side != SideName(side))
			return "the file's scene extras say side '" + asset.side + "', checked as the " + SideName(side) + " lever";
		return {};
	}

	std::string NotDrawnLine(const std::string& path, const std::string& why)
	{
		return "(VR) ControlGltf: " + path + " not drawn (" + why + "); the lever cards stay.";
	}

	Mat4 WorldFromModel(const SpatialControls::Frame& control, const SpatialControls::LeverParams& p, bool mirror)
	{
		const SpatialControls::Vec3 o = SpatialControls::LeverArmFrame(control, p).pivot;
		const SpatialControls::Vec3 r = control.Right();
		const SpatialControls::Vec3 u = control.Up();
		const SpatialControls::Vec3 b = control.orientation.Rotate({0.0f, 0.0f, 1.0f});
		const float s = mirror ? -1.0f : 1.0f;
		return Mat4::FromBasis({r.x * s, r.y * s, r.z * s}, {u.x, u.y, u.z}, {b.x, b.y, b.z}, {o.x, o.y, o.z});
	}

	Mat4 MovingFromRest(const SpatialControls::LeverParams& p, float value)
	{
		return Mat4::Rotation({1.0f, 0.0f, 0.0f}, -SpatialControls::LeverAngle(p, value));
	}

	Vec3 GripWorld(const ControlAsset& asset, const SpatialControls::Frame& control, const SpatialControls::LeverParams& p,
		float value, bool mirror)
	{
		return (WorldFromModel(control, p, mirror) * MovingFromRest(p, value)).Point(asset.grip_rest);
	}

	size_t Pose(const ControlAsset& asset, const SpatialControls::Frame& control, const SpatialControls::LeverParams& p,
		float value, bool mirror, Posed* posed, std::array<NearField::Mesh, 2>* out)
	{
		const Mat4 world = WorldFromModel(control, p, mirror);
		size_t n = 0;
		if (!asset.fixed.indices.empty())
		{
			Transform(asset.fixed, world, &posed->fixed_pos, &posed->fixed_nrm);
			NearField::Mesh& m = (*out)[n++];
			m = NearField::Mesh{};
			m.positions = &posed->fixed_pos;
			m.normals = &posed->fixed_nrm;
			m.colors = &asset.fixed.colors;
			m.indices = &asset.fixed.indices;
		}
		Transform(asset.moving, world * MovingFromRest(p, value), &posed->moving_pos, &posed->moving_nrm);
		NearField::Mesh& m = (*out)[n++];
		m = NearField::Mesh{};
		m.positions = &posed->moving_pos;
		m.normals = &posed->moving_nrm;
		m.colors = &asset.moving.colors;
		m.indices = &asset.moving.indices;
		return n;
	}
}
