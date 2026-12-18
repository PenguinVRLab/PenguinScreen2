// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/XRCompositor.h"
#include "VR/WorldProjection.h"
#include "VR/OneCopyVisit.h"
#include "VR/SplitState.h"
#include "VR/SplitTransition.h"
#include "VR/SnapTurnFade.h"
#include "VR/ControlQuads.h"
#include "VR/NearField.h"
#include "VR/ControlGltf.h"
#include "VR/VrUiPanel.h"
#include "VR/SpatialControls.h"
#include "VR/VRManager.h"
#include "VR/SeatCast.h"
#include "VR/SeatCastSource.h"
#include "VR/SeatRecenter.h"
#include "VR/SeatScreen.h"
#include "GS/Renderers/Common/GSDevice.h"
#include "VR/SeatSession.h"
#include "VR/HeadPose.h"
#include "VR/CameraDriver.h"
#include "VR/DisplayFit.h"
#include "VR/LagMatch.h"
#include "VR/ScreenAspect.h"
#include "VR/VRInternal.h"
#include "VR/VRInput.h"
#include "VR/XRSession.h"
#include "VR/XRSwapchainFormat.h"
#include "VR/ScreenProjector.h"
#include "VR/SplitTier.h"
#include "VR/SwapchainWait.h"
#include "VR/XRFrameHealth.h"
#include "VR/XRFrameStats.h"
#include "VR/PredictGuard.h"
#include "VR/UiPanel.h"
#include "VMManager.h"
#include "Host.h"
#include "ImGui/FullscreenUI.h"
#include "ImGui/ImGuiManager.h"
#include "Config.h"
#include "VR/PadXRActions.h"
#include "VR/PadXR.h"

#ifdef ENABLE_VULKAN
#include "GS/GS.h"
#include "GS/Renderers/Vulkan/GSTextureVK.h"
#include "GS/Renderers/Vulkan/VKBuilders.h"
#include "GS/Renderers/Vulkan/VKShaderCache.h"

static_assert(VR::XRSwapchainFormat::kR8G8B8A8_UNORM == static_cast<int64_t>(VK_FORMAT_R8G8B8A8_UNORM));
static_assert(VR::XRSwapchainFormat::kR8G8B8A8_SRGB == static_cast<int64_t>(VK_FORMAT_R8G8B8A8_SRGB));
static_assert(VR::XRSwapchainFormat::kB8G8R8A8_UNORM == static_cast<int64_t>(VK_FORMAT_B8G8R8A8_UNORM));
static_assert(VR::XRSwapchainFormat::kB8G8R8A8_SRGB == static_cast<int64_t>(VK_FORMAT_B8G8R8A8_SRGB));
static_assert(VR::XRSwapchainFormat::kA8B8G8R8_UNORM_PACK32 == static_cast<int64_t>(VK_FORMAT_A8B8G8R8_UNORM_PACK32));
static_assert(VR::XRSwapchainFormat::kA8B8G8R8_SRGB_PACK32 == static_cast<int64_t>(VK_FORMAT_A8B8G8R8_SRGB_PACK32));
#endif

#include "common/Console.h"
#include "common/FileSystem.h"
#include "common/Image.h"
#include "common/Path.h"
#include "common/StringUtil.h"
#include "common/Threading.h"

#include "fmt/format.h"

#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <limits>
#include <memory>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef ENABLE_VULKAN
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr_platform.h>
#endif

namespace VR::XRCompositor
{
	namespace
	{
		std::atomic<float> s_presented_hfov_deg{std::numeric_limits<float>::quiet_NaN()};

		std::atomic<s32> s_profile_shape{static_cast<s32>(0xFF)};
		std::atomic<s32> s_projection_shape{0};
		std::atomic<s32> s_shape_hold{ScreenCurve::kShapeHoldMsDefault};

		struct ScreenParams
		{
			float distance = 2.0f;
			float height = 1.4f;
			float arc_deg = 0.0f;
			float flat_distance = 2.0f;
			float voffset = 0.0f;
			std::string profile_scene_label;
			bool follow_head = false;
			ScreenCurve::Fallback curve_fallback = ScreenCurve::Fallback::Flat;
			ScreenCurve::Force force_fallback = ScreenCurve::Force::None;
			std::optional<ScreenCurve::Shape> game_shape;
			ScreenCurve::Shape global_shape = ScreenCurve::Shape::Flat;
			float projector_supersample = 1.5f;
			bool projector_depth = false;
			float fit_fill = DisplayFit::kDefaultFill;
			bool glasses_world_fit = true;
			bool follow_patch_aspect = false;
			s64 lag_ns = 0;
			u8 lag_axes = 0;
		};
		std::mutex s_screen_mutex;
		ScreenParams s_screen_params;

		std::atomic<bool> s_reanchor_requested{false};
		std::atomic<int> s_reanchor_asker{0};
		std::atomic<bool> s_ui_recentre_requested{false};
		static_assert(kUiPanelWidth == UiPanel::kTextureWidth && kUiPanelHeight == UiPanel::kTextureHeight,
			"the panel target the present draws is the panel texture");

		ScreenAnchor s_anchor_snapshot;

	}

#ifdef ENABLE_VULKAN
	namespace
	{
		constexpr int64_t ONE_SECOND_NS = 1000000000;
		constexpr u32 NUM_CMD_BUFFERS = 2;

		struct
		{
			std::thread pacer;
			std::atomic_bool pacer_exit{false};
			std::atomic_bool pacer_done{false};

			std::atomic_bool pacer_lost{false};
			std::atomic_bool frame_lost{false};
			XRFrameHealth::Streak frame_streak;
			std::atomic<u64> paced_frames_consumed{0};

			std::atomic<u64> pacer_generation{0};

			std::mutex frame_mutex;
			XrFrameState pending_frame_state{XR_TYPE_FRAME_STATE};
			bool has_pending_frame = false;
			bool initialized = false;

			bool begin_owed = false;
			XrTime begin_owed_display_time = 0;

			struct EyeChain
			{
				XrSwapchain swapchain = XR_NULL_HANDLE;
				std::vector<XrSwapchainImageVulkan2KHR> images;
				VR::WorldProjection::ChainImage image;
				bool wait_pending = false;
				uint32_t pending_index = 0;
				bool waited = false;
				SwapchainWait::FailureTracker wait_failures;
			};
			EyeChain chains[2];
			u32 swapchain_width = 0;
			u32 swapchain_height = 0;
			u32 source_width = 0;
			u32 source_height = 0;
			GSTexture* clamp_rt = nullptr;
			bool warned_clamp = false;
			u32 clamp_warned_width = 0;
			u32 clamp_warned_height = 0;
			u32 clamp_failed_width = 0;
			u32 clamp_failed_height = 0;

			struct LeverChain
			{
				XrSwapchain swapchain = XR_NULL_HANDLE;
				std::vector<XrSwapchainImageVulkan2KHR> images;
				bool ever_released = false;
				bool wait_pending = false;
				SwapchainWait::FailureTracker wait_failures;
				uint32_t pending_index = 0;
				u32 last_key = 0xFFFFFFFFu;
			};
			LeverChain levers[ControlQuads::kSlots];
			VkBuffer lever_staging = VK_NULL_HANDLE;
			VkDeviceMemory lever_staging_memory = VK_NULL_HANDLE;
			void* lever_staging_map = nullptr;
			VkCommandBuffer lever_cmd = VK_NULL_HANDLE;
			VkFence lever_fence = VK_NULL_HANDLE;
			bool lever_fence_submitted = false;
			bool warned_lever = false;
			int lever_layers_logged = -1;
			u32 lever_screen_logged = 0;

			struct NearFieldChain
			{
				XrSwapchain swapchain = XR_NULL_HANDLE;
				std::vector<XrSwapchainImageVulkan2KHR> images;
				bool wait_pending = false;
				SwapchainWait::FailureTracker wait_failures;
				uint32_t pending_index = 0;
				std::vector<VkImageView> views;
				std::vector<VkFramebuffer> fbs;
				VkImage depth = VK_NULL_HANDLE;
				VkDeviceMemory depth_memory = VK_NULL_HANDLE;
				VkImageView depth_view = VK_NULL_HANDLE;
			};
			NearFieldChain nf[2];
			bool nf_gpu_failed = false;
			bool nf_gpu_logged = false;
			VkRenderPass nf_rp = VK_NULL_HANDLE;
			VkPipelineLayout nf_pl = VK_NULL_HANDLE;
			VkPipeline nf_pipe = VK_NULL_HANDLE;
			VkFormat nf_depth_format = VK_FORMAT_UNDEFINED;
			VkBuffer nf_vb = VK_NULL_HANDLE, nf_ib = VK_NULL_HANDLE;
			VkDeviceMemory nf_vb_memory = VK_NULL_HANDLE, nf_ib_memory = VK_NULL_HANDLE;
			float* nf_vb_map = nullptr;
			u32 nf_hand_vertices[2] = {}, nf_hand_indices[2] = {};
			VkDescriptorSetLayout nf_dsl = VK_NULL_HANDLE;
			VkDescriptorPool nf_dpool = VK_NULL_HANDLE;
			VkDescriptorSet nf_dset[2] = {};
			VkImage nf_tex[2] = {};
			VkDeviceMemory nf_tex_memory[2] = {};
			VkImageView nf_tex_view[2] = {};
			VkSampler nf_tex_sampler[2] = {};
			bool nf_tex_pending = false;
			double nf_wait_sum = 0.0, nf_skin_sum = 0.0, nf_draw_sum = 0.0, nf_upload_sum = 0.0, nf_submit_sum = 0.0;
			double nf_work_max = 0.0;
			u32 nf_calls = 0, nf_skip_fits = 0, nf_skip_views = 0, nf_skip_images = 0, nf_skip_fence = 0;
			std::chrono::steady_clock::time_point nf_window_start{};
			NearField::HandsModel nf_model;
			NearField::Hands nf_load_failed = NearField::Hands::Off;
			VkBuffer nf_staging = VK_NULL_HANDLE;
			VkDeviceMemory nf_staging_memory = VK_NULL_HANDLE;
			void* nf_staging_map = nullptr;
			VkCommandBuffer nf_cmd = VK_NULL_HANDLE;
			VkFence nf_fence = VK_NULL_HANDLE;
			bool nf_fence_submitted = false;
			bool nf_failed = false;
			int nf_logged = -1;
			std::chrono::steady_clock::time_point nf_nohand_since{}, nf_nohand_logged{};
			u32 nf_layers_logged = 0;
			u32 nf_frames = 0;
			double nf_ms_sum = 0.0, nf_ms_max = 0.0;
			std::vector<u32> nf_pixels;
			std::vector<float> nf_depth;
			struct NearFieldControl
			{
				std::string path;
				bool mirror = false;
				bool bound = false;
				SpatialControls::LeverParams lever{};
				NearField::ControlModel model = NearField::ControlModel::None;
				ControlGltf::ControlAsset asset;
				ControlGltf::Posed posed;
				std::array<NearField::Mesh, 2> meshes{};
				size_t mesh_count = 0;
				NearField::ControlPoseKey key{};
				bool uploaded = false;
			};
			NearFieldControl nf_ctl[2];
			u32 nf_ctl_generation = 0;
			NearField::GpuLayout nf_layout{};
			u32 nf_ctl_poses = 0;

			struct UiChain
			{
				XrSwapchain swapchain = XR_NULL_HANDLE;
				std::vector<XrSwapchainImageVulkan2KHR> images;
				bool ever_released = false;
				bool wait_pending = false;
				bool failed = false;
				SwapchainWait::FailureTracker wait_failures;
				uint32_t pending_index = 0;
				bool premultiplied = false;
				VkCommandBuffer cmd = VK_NULL_HANDLE;
				VkFence fence = VK_NULL_HANDLE;
				bool fence_submitted = false;
				bool warned_copy = false;
			} ui;
			UiPanel::State ui_state;
			GSTexture* ui_source = nullptr;
			bool ui_wants_pixels = false;
			bool ui_imgui = false;
			UiPanel::NavState ui_nav;
			bool ui_open_logged = false;
			XrTime ui_last_time = 0;
			int ui_layers_logged = -1;
			int ui_panel_logged = -1;
			int ui_strip_logged = -1;

			XrSpace view_space = XR_NULL_HANDLE;

			float screen_anchor_x = 0.0f;
			float screen_anchor_y = 0.0f;
			float screen_anchor_z = 0.0f;
			float screen_anchor_yaw = 0.0f;
			float screen_anchor_pitch = 0.0f;

			float display_vfov_deg = 0.0f;
			float display_hfov_deg = 0.0f;
			float display_hfov_union_deg = 0.0f;
			LagMatch::Follower lag_follower;
			bool lag_logged_on = false;
			VR::WorldProjection::HeadTally wp_head;
			VR::WorldProjection::LayerHold wp_hold;
			VR::OneCopyVisit::CopyCounts wpc;
			VR::WorldProjection::PictureMemory wp_picture;
			VR::OneCopyVisit::PrimeLineState wp_prime;
			float wp_eye_offset[2][3] = {};
			float wp_eye_cant_deg = 0.0f;
			u32 wp_eye_frames = 0;
			u32 wp_pairs = 0;
			int wp_st_eyes = 1;
			float wp_st_shift = 0.0f, wp_st_ipd_mm = 0.0f, wp_st_dphys = 0.0f;
			float wp_st_fov[4] = {};
			float wp_eye_fov[2][4] = {};
			bool wp_views_logged = false, wp_declared_logged = false;
			u32 display_fov_attempts = 0;
			DisplayFit::Fit fit_logged;

			VkCommandPool cmd_pool = VK_NULL_HANDLE;
			VkCommandBuffer cmd_buffers[NUM_CMD_BUFFERS] = {};
			VkFence fences[NUM_CMD_BUFFERS] = {};
			bool fence_submitted[NUM_CMD_BUFFERS] = {};
			u32 next_cmd_buffer = 0;

			bool warned_pacer = false;
			bool warned_beginframe = false;
			bool warned_endframe = false;
			bool warned_acquire = false;
			bool warned_wait_timeout = false;
			bool warned_wait_fail = false;
			bool warned_lever_release = false;
			bool warned_release = false;
			bool warned_fence_timeout = false;
			bool warned_swapchain = false;
			VkFormat swapchain_format = VK_FORMAT_R8G8B8A8_SRGB;
			XRSwapchainFormat::Rung swapchain_rung = XRSwapchainFormat::Rung::RawCopy;
			bool swapchain_srgb = true;
			ScreenProjector::Frame proj_frame;
			bool snap_fade_on = false;

			bool mode_logged = false;
			ScreenCurve::Mode mode_last = ScreenCurve::Mode::Flat;
			bool shape_logged = false;
			bool shape_last_curved = false;
			ScreenCurve::ShapeSmoother shape_smoother;
			float blend_tall_min_deg = 1.0e9f;
			float blend_tall_max_deg = -1.0e9f;
			ScreenCurve::ShapeSource shape_last_source = ScreenCurve::ShapeSource::Setting;
			bool sources_logged = false;
			u64 sources_last_key = 0;
			ScreenCurve::SettingLayer sources_last_layer = ScreenCurve::SettingLayer::Global;
			ScreenCurve::SettingLayer shape_last_layer = ScreenCurve::SettingLayer::Global;
			s32 shape_last_profile = static_cast<s32>(0xFF);
			bool arc_clamp_logged = false;
			bool facets_logged = false;
			bool projector_failed = false;
			u32 proj_frame_w = 0;
			u32 proj_frame_h = 0;

			GSTexture* cast_rt = nullptr;
			std::unique_ptr<GSDownloadTexture> cast_dl;
			std::thread::id present_thread{};

			XRFrameStats::Stats frame_stats;
			s64 frame_stats_xr_offset_ns = 0;
			bool frame_stats_xr_valid = false;
			int cast_logged_kind = -1;
			int cast_logged_why = -1;
			u32 cast_logged_w = 0;
			u32 cast_logged_h = 0;
			u32 cast_cost_frames = 0;
			double cast_cost_sum_ms = 0.0;
			double cast_cost_worst_ms = 0.0;
			double cast_pub_sum_ms = 0.0;
			double cast_pub_worst_ms = 0.0;
			size_t cast_cost_bytes = 0;
			bool cast_refused_logged = false;
			u32 cast_seats_logged_pictures = 0;
			u32 cast_seats_logged_w = 0;
			u32 cast_seats_logged_h = 0;
			bool cast_seat_nobox_logged = false;
			std::chrono::steady_clock::time_point cast_cost_t0{};
			bool cast_cost_open = false;
			u32 cast_cost_visits = 0;
			u64 cast_cost_paced0 = 0;
			std::string cast_screen_line;
		} s;

		s64 FrameStatsNowNs()
		{
			return std::chrono::duration_cast<std::chrono::nanoseconds>(
				std::chrono::steady_clock::now().time_since_epoch())
				.count();
		}
		s64 FrameStatsXrNowNs(s64 steady_now_ns)
		{
			return s.frame_stats_xr_valid ? steady_now_ns + s.frame_stats_xr_offset_ns : 0;
		}
		void FrameStatsResetSession()
		{
			s.frame_stats.Reset(FrameStatsNowNs());
			s.frame_stats_xr_offset_ns = 0;
			s.frame_stats_xr_valid = false;
			const s64 before = FrameStatsNowNs();
			const XrTime rt = XRSession::HasRuntimeClock() ? XRSession::RuntimeClockNow() : 0;
			const s64 after = FrameStatsNowNs();
			if (rt != 0)
			{
				s.frame_stats_xr_offset_ns = static_cast<s64>(rt) - (before + (after - before) / 2);
				s.frame_stats_xr_valid = true;
			}
#ifdef __linux__
			else
			{
				s.frame_stats_xr_valid = true;
			}
#endif
		}

		const char* SwapchainFormatName(char* buf, size_t n)
		{
			return XRSwapchainFormat::FormatName(static_cast<int64_t>(s.swapchain_format), buf, n);
		}

		using CopyResult = VR::OneCopyVisit::CopyResult;



		struct CastTiming
		{
			bool published = false;
			double readback_ms = 0.0;
			double publish_ms = 0.0;
		};
		CastTiming SeatCastReadback(GSTexture* src, const SeatCastSource::Plan& plan, bool publish,
			const SeatScreen::Screen& screen)
		{
			CastTiming t;
			if (plan.kind == SeatCastSource::Kind::None || plan.eyes == 0 || plan.target_w == 0 || plan.target_h == 0)
				return t;
			const auto t0 = std::chrono::steady_clock::now();
			const float full_w = static_cast<float>(src->GetWidth());
			const float full_h = static_cast<float>(src->GetHeight());
			const u32 out_w = plan.target_w;
			const u32 out_h = plan.target_h;
			if (!s.cast_rt || s.cast_rt->GetWidth() != static_cast<int>(out_w) ||
				s.cast_rt->GetHeight() != static_cast<int>(out_h))
			{
				if (s.cast_rt)
					g_gs_device->Recycle(s.cast_rt);
				s.cast_rt = g_gs_device->CreateRenderTarget(out_w, out_h, GSTexture::Format::Color, false);
			}
			if (!s.cast_rt)
				return t;
			SeatCastSource::Stretch stretches[4];
			const u32 n_stretch = SeatCastSource::Stretches(plan, stretches);
			for (u32 i = 0; i < n_stretch; i++)
			{
				const SeatCastSource::Rect& sr = stretches[i].src;
				const SeatCastSource::Rect& dr = stretches[i].dst;
				(void)sr;
				const float* f = stretches[i].f;
				const GSVector4 src_uv(f[0] / full_w, f[1] / full_h, f[2] / full_w, f[3] / full_h);
				g_gs_device->StretchRect(src->GetLayerProxyTexture(stretches[i].layer), src_uv, s.cast_rt,
					GSVector4(static_cast<float>(dr.x0), static_cast<float>(dr.y0), static_cast<float>(dr.x1),
						static_cast<float>(dr.y1)),
					ShaderConvertSelector(ShaderConvert::COPY), Filter::Biln);
			}
			if (!s.cast_dl || s.cast_dl->GetWidth() < out_w || s.cast_dl->GetHeight() < out_h)
				s.cast_dl = g_gs_device->CreateDownloadTexture(out_w, out_h, GSTexture::Format::Color);
			if (!s.cast_dl)
				return t;
			const GSVector4i rc(0, 0, out_w, out_h);
			s.cast_dl->CopyFromTexture(rc, s.cast_rt, rc, 0);
			s.cast_dl->Flush();
			if (!publish || !s.cast_dl->Map(rc))
				return t;
			const auto t1 = std::chrono::steady_clock::now();
			const SeatCast::Layout layout = (plan.eyes == 2) ? SeatCast::Layout::SideBySide : SeatCast::Layout::Mono;
			const u32 pitch = s.cast_dl->GetMapPitch();
			const bool published =
				SeatCast::Publish(s.cast_dl->GetMapPointer(), out_w, out_h, pitch, layout, plan.display_aspect, screen);
			const auto t2 = std::chrono::steady_clock::now();
			t.readback_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
			t.publish_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
			t.published = published;
			if (published)
			{
				s.cast_cost_bytes = static_cast<size_t>(pitch) * out_h;
			}
			else if (!s.cast_refused_logged)
			{
				s.cast_refused_logged = true;
				Console.Warning("(VR) SeatCast: a %ux%u frame (%zu bytes) was not published: over the seat's %zu-byte buffer.",
					out_w, out_h, static_cast<size_t>(pitch) * out_h, SeatCast::kMaxFrameBytes);
			}
			s.cast_dl->Unmap();
			return t;
		}

		u32 CastSeatMask()
		{
			u32 mask = 1u << 2;
			return mask;
		}

		bool PublishSeatRows(int seat, const u8* rows, u32 w, u32 h, u32 pitch, SeatCast::Layout layout, float aspect,
			const SeatScreen::Screen& screen)
		{
			if (seat == 2)
				return SeatCast::Publish(rows, w, h, pitch, layout, aspect, screen);
			if (!s.cast_seat_nobox_logged)
			{
				s.cast_seat_nobox_logged = true;
				Console.WriteLn("(VR) SeatCast: seat %d's picture was read back but not published: no box for seat %d in "
								"this build (said once).", seat, seat);
			}
			return false;
		}

		CastTiming SeatCastReadbackSeats(GSTexture* src, const SeatCastSource::SeatsPlan& plan,
			const SeatScreen::Screen& screen)
		{
			CastTiming t;
			if (plan.pictures == 0 || plan.target_w == 0 || plan.target_h == 0 || plan.n_stretch == 0)
				return t;
			const auto t0 = std::chrono::steady_clock::now();
			const float full_w = static_cast<float>(src->GetWidth());
			const float full_h = static_cast<float>(src->GetHeight());
			const u32 out_w = plan.target_w;
			const u32 out_h = plan.target_h;
			if (!s.cast_rt || s.cast_rt->GetWidth() != static_cast<int>(out_w) ||
				s.cast_rt->GetHeight() != static_cast<int>(out_h))
			{
				if (s.cast_rt)
					g_gs_device->Recycle(s.cast_rt);
				s.cast_rt = g_gs_device->CreateRenderTarget(out_w, out_h, GSTexture::Format::Color, false);
			}
			if (!s.cast_rt)
				return t;
			for (u32 i = 0; i < plan.n_stretch; i++)
			{
				const float* f = plan.stretch[i].f;
				const SeatCastSource::Rect& dr = plan.stretch[i].dst;
				const GSVector4 src_uv(f[0] / full_w, f[1] / full_h, f[2] / full_w, f[3] / full_h);
				g_gs_device->StretchRect(src->GetLayerProxyTexture(plan.stretch[i].layer), src_uv, s.cast_rt,
					GSVector4(static_cast<float>(dr.x0), static_cast<float>(dr.y0), static_cast<float>(dr.x1),
						static_cast<float>(dr.y1)),
					ShaderConvertSelector(ShaderConvert::COPY), Filter::Biln);
			}
			if (!s.cast_dl || s.cast_dl->GetWidth() < out_w || s.cast_dl->GetHeight() < out_h)
				s.cast_dl = g_gs_device->CreateDownloadTexture(out_w, out_h, GSTexture::Format::Color);
			if (!s.cast_dl)
				return t;
			const GSVector4i rc(0, 0, out_w, out_h);
			s.cast_dl->CopyFromTexture(rc, s.cast_rt, rc, 0);
			s.cast_dl->Flush();
			if (!s.cast_dl->Map(rc))
				return t;
			const auto t1 = std::chrono::steady_clock::now();
			const u32 pitch = s.cast_dl->GetMapPitch();
			const u8* base = static_cast<const u8*>(s.cast_dl->GetMapPointer());
			bool any = false;
			for (int seat = 0; seat <= 4; seat++)
			{
				const SeatCastSource::SeatPart& part = plan.part[seat];
				if (part.kind == SeatCastSource::Kind::None || seat == 1)
					continue;
				const SeatCastSource::Rect& r = part.in_target;
				const SeatCast::Layout layout = (part.eyes == 2) ? SeatCast::Layout::SideBySide : SeatCast::Layout::Mono;
				const u8* rows = base + static_cast<size_t>(r.y0) * pitch;
				if (seat == 0)
					any |= PublishSeatRows(2, rows, r.Width(), r.Height(), pitch, layout, part.display_aspect, screen);
				else
					any |= PublishSeatRows(seat, rows, r.Width(), r.Height(), pitch, layout, part.display_aspect, screen);
			}
			const auto t2 = std::chrono::steady_clock::now();
			t.readback_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
			t.publish_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
			t.published = any;
			if (any)
				s.cast_cost_bytes = static_cast<size_t>(pitch) * out_h;
			s.cast_dl->Unmap();
			return t;
		}

		constexpr u32 kCastCostWindow = 300;
		constexpr double kCastCostWindowSec = 10.0;
		void SeatCastFromFrame(GSTexture* current, bool layered, const SplitState::Snapshot& split, bool has_picture,
			float screen_aspect, SeatScreen::Screen screen, u32 view_w, u32 view_h)
		{
			SeatCastSource::Inputs in;
			in.cast_armed = true;
			in.game_running = VMManager::HasValidVM();
			in.has_frame = (current != nullptr) && has_picture;
			in.frame_w = current ? static_cast<u32>(current->GetWidth()) : 0u;
			in.frame_h = current ? static_cast<u32>(current->GetHeight()) : 0u;
			in.layered = layered;
			in.split_active = split.split_active;
			in.split_stereo_on = split.stereo_on;
			in.local_view = split.local_view;
			in.views = split.views;
			for (int v = 0; v < 4; v++)
			{
				in.rect_x[v] = split.rect_x[v];
				in.rect_y[v] = split.rect_y[v];
				in.rect_w[v] = split.rect_w[v];
				in.rect_h[v] = split.rect_h[v];
			}
			in.screen_aspect = screen_aspect;
			in.max_target_w = SeatSession::MaxImageWidth();
			in.view_w = view_w;
			in.view_h = view_h;
			{
				const PadXR::SeatPortMap seat_map = PadXR::CurrentSeatMap();
				in.has_seat_players = true;
				in.cast_seat = static_cast<u8>(std::clamp(SeatCastTarget(), 2, 4));
				for (int seat = 1; seat <= 4; seat++)
					in.player_of_seat[seat] = static_cast<s8>(PadXR::PlayerOfSeat(seat_map, static_cast<u32>(seat - 1)));
			}
			const SeatCastSource::Plan plan = SeatCastSource::Decide(in);

			const int kind = static_cast<int>(plan.kind);
			const int why = static_cast<int>(plan.why);
			if (kind != s.cast_logged_kind || why != s.cast_logged_why || plan.target_w != s.cast_logged_w ||
				plan.target_h != s.cast_logged_h)
			{
				s.cast_logged_kind = kind;
				s.cast_logged_why = why;
				s.cast_logged_w = plan.target_w;
				s.cast_logged_h = plan.target_h;
				const char* seat_note = plan.seat_capped ? " (narrowed to the seat runtime's widest image)" : "";
				switch (plan.kind)
				{
					case SeatCastSource::Kind::WholeStereo:
						Console.WriteLn("(VR) SeatCast: source whole stereo %ux%u per eye, target %ux%u side by side (left "
										"eye = layer 0 in the left half, right eye = layer 1 in the right half), display "
										"aspect %.3f per eye%s.",
							plan.eye_w, plan.eye_h, plan.target_w, plan.target_h, plan.display_aspect, seat_note);
						break;
					case SeatCastSource::Kind::WholeMono:
						Console.WriteLn("(VR) SeatCast: source whole mono %ux%u, target %ux%u, layer 0, display aspect %.3f%s.",
							plan.eye_w, plan.eye_h, plan.target_w, plan.target_h, plan.display_aspect, seat_note);
						break;
					case SeatCastSource::Kind::Crop:
						if (plan.eyes == 2)
							Console.WriteLn("(VR) SeatCast: source crop stereo %ux%u per eye, target %ux%u side by side, "
											"viewport %u (left eye = layer 0 left, right eye = layer 1 right), display "
											"aspect %.3f per eye%s.",
								plan.eye_w, plan.eye_h, plan.target_w, plan.target_h, static_cast<unsigned>(plan.viewport),
								plan.display_aspect, seat_note);
						else
							Console.WriteLn("(VR) SeatCast: source crop mono %ux%u, target %ux%u, viewport %u, layer 0 (left "
											"eye), display aspect %.3f%s.",
								plan.eye_w, plan.eye_h, plan.target_w, plan.target_h, static_cast<unsigned>(plan.viewport),
								plan.display_aspect, seat_note);
						break;
					case SeatCastSource::Kind::None:
					default:
						Console.WriteLn("(VR) SeatCast: source none 0x0 (%s).", SeatCastSource::WhyName(plan.why));
						break;
				}
			}
			const auto now = std::chrono::steady_clock::now();
			if (!s.cast_cost_open)
			{
				s.cast_cost_open = true;
				s.cast_cost_t0 = now;
				s.cast_cost_visits = 0;
				s.cast_cost_paced0 = s.paced_frames_consumed.load(std::memory_order_relaxed);
			}
			s.cast_cost_visits++;
			in.seat_mask = CastSeatMask();
			if (in.seat_mask != (1u << 2))
			{
				in.budget_bytes = SeatCastSource::DefaultBudgetBytes();
				const SeatCastSource::SeatsPlan seats = SeatCastSource::DecideSeats(in);
				if (seats.pictures != s.cast_seats_logged_pictures || seats.target_w != s.cast_seats_logged_w ||
					seats.target_h != s.cast_seats_logged_h)
				{
					s.cast_seats_logged_pictures = seats.pictures;
					s.cast_seats_logged_w = seats.target_w;
					s.cast_seats_logged_h = seats.target_h;
					Console.WriteLn("%s", SeatCastSource::SeatsPlanLine(seats, in.seat_mask, in.views).c_str());
				}
				if (seats.pictures != 0)
				{
					const CastTiming t = SeatCastReadbackSeats(current, seats, screen);
					if (t.published)
					{
						s.cast_cost_frames++;
						s.cast_cost_sum_ms += t.readback_ms;
						s.cast_cost_worst_ms = std::max(s.cast_cost_worst_ms, t.readback_ms);
						s.cast_pub_sum_ms += t.publish_ms;
						s.cast_pub_worst_ms = std::max(s.cast_pub_worst_ms, t.publish_ms);
					}
				}
			}
			else if (plan.kind != SeatCastSource::Kind::None)
			{
				const CastTiming t = SeatCastReadback(current, plan, true, screen);
				if (t.published)
				{
					s.cast_cost_frames++;
					s.cast_cost_sum_ms += t.readback_ms;
					s.cast_cost_worst_ms = std::max(s.cast_cost_worst_ms, t.readback_ms);
					s.cast_pub_sum_ms += t.publish_ms;
					s.cast_pub_worst_ms = std::max(s.cast_pub_worst_ms, t.publish_ms);
				}
			}
			const double secs = std::chrono::duration<double>(now - s.cast_cost_t0).count();
			if (s.cast_cost_frames >= kCastCostWindow ||
				(secs >= kCastCostWindowSec && (s.cast_cost_frames > 0 || plan.kind != SeatCastSource::Kind::None)))
			{
				const u64 paced = s.paced_frames_consumed.load(std::memory_order_relaxed) - s.cast_cost_paced0;
				const double n = (s.cast_cost_frames > 0) ? static_cast<double>(s.cast_cost_frames) : 1.0;
				const double span = (secs > 0.0) ? secs : 1.0;
				Console.WriteLn("(VR) SeatCast: cost over %u published frames in %.1f s (%.1f published per second; "
								"compositor visits %.1f per second, %.1f per second reaching the cast): readback mean %.2f ms, "
								"worst %.2f ms; publish mean %.2f ms, worst %.2f ms; %zu bytes a frame (%s, %u eye%s, %ux%u).",
					s.cast_cost_frames, secs, s.cast_cost_frames / span, static_cast<double>(paced) / span,
					s.cast_cost_visits / span, s.cast_cost_sum_ms / n, s.cast_cost_worst_ms, s.cast_pub_sum_ms / n,
					s.cast_pub_worst_ms, s.cast_cost_bytes, SeatCastSource::KindName(plan.kind), plan.eyes,
					plan.eyes == 1 ? "" : "s", plan.target_w, plan.target_h);
				s.cast_cost_frames = 0;
				s.cast_cost_sum_ms = 0.0;
				s.cast_cost_worst_ms = 0.0;
				s.cast_pub_sum_ms = 0.0;
				s.cast_pub_worst_ms = 0.0;
				s.cast_cost_open = false;
			}
		}

		bool CheckXR(XrResult res, const char* what)
		{
			if (XR_SUCCEEDED(res))
				return true;

			char buf[XR_MAX_RESULT_STRING_SIZE] = "?";
			if (XRSession::HasInstance())
				xrResultToString(XRSession::GetInstance(), res, buf);
			Console.Error("(VR) %s failed: %s (%d)", what, buf, static_cast<int>(res));
			return false;
		}

		void ImageBarrier(VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
			VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
			VkPipelineStageFlags dst_stage)
		{
			VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
			barrier.srcAccessMask = src_access;
			barrier.dstAccessMask = dst_access;
			barrier.oldLayout = old_layout;
			barrier.newLayout = new_layout;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = image;
			barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
			vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
		}



		void WaitAllFences()
		{
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			for (u32 i = 0; i < NUM_CMD_BUFFERS; i++)
			{
				if (!s.fence_submitted[i])
					continue;

				const VkResult res = vkWaitForFences(h.device, 1, &s.fences[i], VK_TRUE, ONE_SECOND_NS);
				if (res == VK_TIMEOUT)
					Console.Warning("(VR) Copy fence %u still busy after 1s during teardown.", i);
				vkResetFences(h.device, 1, &s.fences[i]);
				s.fence_submitted[i] = false;
			}
		}

		VR::OneCopyVisit::State OneCopyState()
		{
			VR::OneCopyVisit::State st;
			st.image[0] = &s.chains[0].image;
			st.image[1] = &s.chains[1].image;
			st.hold = &s.wp_hold;
			st.picture = &s.wp_picture;
			return st;
		}

		struct ChainOps : VR::OneCopyVisit::ChainBackend
		{
			void BeforeDestroy() override
			{
				WaitAllFences();
			}
			void DestroySwapchain(u32 i) override
			{
				auto& chain = s.chains[i];
				if (chain.swapchain != XR_NULL_HANDLE)
				{
					xrDestroySwapchain(chain.swapchain);
					chain.swapchain = XR_NULL_HANDLE;
				}
				chain.images.clear();
				chain.wait_pending = false;
				chain.waited = false;
				chain.wait_failures = {};
			}
			void ForgetSwapchain(u32 i, bool destroy) override
			{
				auto& chain = s.chains[i];
				if (chain.swapchain != XR_NULL_HANDLE)
				{
					if (destroy)
						xrDestroySwapchain(chain.swapchain);
					chain.swapchain = XR_NULL_HANDLE;
				}
				chain.images.clear();
			}
			void ForgetAcquires(u32 i) override
			{
				auto& chain = s.chains[i];
				chain.wait_pending = false;
				chain.waited = false;
				chain.wait_failures = {};
			}
			void AfterDestroy() override
			{
				VR::OneCopyVisit::Run::ResetPrimeLine(s.wp_prime);
				s.swapchain_width = 0;
				s.swapchain_height = 0;
				s.source_width = 0;
				s.source_height = 0;
			}
		};

		void DestroyChains()
		{
			ChainOps ops;
			VR::OneCopyVisit::State st = OneCopyState();
			VR::OneCopyVisit::Run::DestroyChains(ops, st);
		}

		void GameEndChains()
		{
			ChainOps ops;
			VR::OneCopyVisit::State st = OneCopyState();
			VR::OneCopyVisit::Run::GameEndChains(ops, st);
		}

		void DropClampTarget()
		{
			delete s.clamp_rt;
			s.clamp_rt = nullptr;
		}

		void DestroySwapchains()
		{
			DestroyChains();
			DropClampTarget();
		}

		void ClampToRuntimeMaxima(u32 w, u32 h, u32& out_w, u32& out_h)
		{
			XRSession::RuntimeLimits lim = XRSession::GetRuntimeLimits();
			float scale = 1.0f;
			if (lim.max_swapchain_width != 0 && w > lim.max_swapchain_width)
				scale = std::min(scale, static_cast<float>(lim.max_swapchain_width) / static_cast<float>(w));
			if (lim.max_swapchain_height != 0 && h > lim.max_swapchain_height)
				scale = std::min(scale, static_cast<float>(lim.max_swapchain_height) / static_cast<float>(h));
			if (scale >= 1.0f)
			{
				out_w = w;
				out_h = h;
				return;
			}
			out_w = std::max(1u, static_cast<u32>(static_cast<float>(w) * scale));
			out_h = std::max(1u, static_cast<u32>(static_cast<float>(h) * scale));
			if (lim.max_swapchain_width != 0)
				out_w = std::min(out_w, lim.max_swapchain_width);
			if (lim.max_swapchain_height != 0)
				out_h = std::min(out_h, lim.max_swapchain_height);
		}

		bool EnsureClampTarget(u32 w, u32 h)
		{
			if (s.clamp_rt && s.clamp_rt->GetWidth() == static_cast<int>(w) &&
				s.clamp_rt->GetHeight() == static_cast<int>(h))
			{
				return true;
			}
			if (s.clamp_rt)
			{
				WaitAllFences();
				delete s.clamp_rt;
				s.clamp_rt = nullptr;
			}
			if (!g_gs_device)
				return false;
			if (s.clamp_failed_width == w && s.clamp_failed_height == h)
				return false;
			{
				s.clamp_rt = g_gs_device->CreateRenderTarget(static_cast<int>(w), static_cast<int>(h),
					GSTexture::Format::Color, false , false );
			}
			if (!s.clamp_rt)
			{
				s.clamp_failed_width = w;
				s.clamp_failed_height = h;
				Console.Error("(VR) Could not allocate the %ux%u downscale target for the clamped swapchain; "
							  "the headset gets no frame at this size. Lower the internal resolution.",
					w, h);
				return false;
			}
			s.clamp_failed_width = 0;
			s.clamp_failed_height = 0;
			return true;
		}

		bool CreateChain(u32 eye, u32 w, u32 h)
		{
			auto& chain = s.chains[eye];

			XrSwapchainCreateInfo ci = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
			ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
			ci.format = static_cast<int64_t>(s.swapchain_format);
			ci.sampleCount = 1;
			ci.width = w;
			ci.height = h;
			ci.faceCount = 1;
			ci.arraySize = 1;
			ci.mipCount = 1;

			XrResult res = xrCreateSwapchain(XRSession::GetSession(), &ci, &chain.swapchain);
			if (XR_FAILED(res))
			{
				chain.swapchain = XR_NULL_HANDLE;
				if (!s.warned_swapchain)
				{
					s.warned_swapchain = true;
					Console.Error("(VR) xrCreateSwapchain failed (%d) for %ux%u; frames skipped until it succeeds.",
						static_cast<int>(res), w, h);
				}
				return false;
			}

			uint32_t count = 0;
			if (!CheckXR(xrEnumerateSwapchainImages(chain.swapchain, 0, &count, nullptr), "xrEnumerateSwapchainImages") ||
				count == 0)
			{
				return false;
			}

			chain.images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
			if (!CheckXR(xrEnumerateSwapchainImages(chain.swapchain, count, &count,
							 reinterpret_cast<XrSwapchainImageBaseHeader*>(chain.images.data())),
					"xrEnumerateSwapchainImages"))
			{
				return false;
			}

			char fmt_name[32];
			Console.WriteLn("(VR) XR swapchain created (eye %u): %ux%u, %u images (%s via %s).",
				eye, w, h, count, SwapchainFormatName(fmt_name, sizeof(fmt_name)),
				XRSwapchainFormat::RungName(s.swapchain_rung));
			return true;
		}

		bool EnsureSwapchains(u32 w, u32 h, bool stereo)
		{
			if (s.source_width != 0 && (s.source_width != w || s.source_height != h))
				DestroySwapchains();

			u32 cw = 0, ch = 0;
			ClampToRuntimeMaxima(w, h, cw, ch);
			const bool clamped = (cw != w || ch != h);
			if (clamped && (s.clamp_warned_width != w || s.clamp_warned_height != h))
			{
				s.clamp_warned_width = w;
				s.clamp_warned_height = h;
				const XRSession::RuntimeLimits& lim = XRSession::GetRuntimeLimits();
				Console.Warning("(VR) Source frame %ux%u exceeds the runtime's swapchain maximum %ux%u; presenting "
								"downscaled to %ux%u (lower the internal resolution to avoid the resample).",
					w, h, lim.max_swapchain_width, lim.max_swapchain_height, cw, ch);
			}

			if (clamped && !EnsureClampTarget(cw, ch))
				return false;

			if (s.chains[0].swapchain == XR_NULL_HANDLE)
			{
				if (!CreateChain(0, cw, ch))
				{
					DestroyChains();
					return false;
				}
			}
			if (stereo && s.chains[1].swapchain == XR_NULL_HANDLE)
			{
				if (!CreateChain(1, cw, ch))
				{
					DestroyChains();
					return false;
				}
			}

			s.source_width = w;
			s.source_height = h;
			s.swapchain_width = cw;
			s.swapchain_height = ch;
			s.warned_swapchain = false;
			return true;
		}

		bool RecordAndSubmitCopy(GSTextureVK* src, u32 src_layer, VkImage dst)
		{
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();

			const bool clamped = (s.swapchain_width != s.source_width || s.swapchain_height != s.source_height);
			if (clamped && (!s.clamp_rt || s.clamp_rt->GetWidth() != static_cast<int>(s.swapchain_width) ||
								s.clamp_rt->GetHeight() != static_cast<int>(s.swapchain_height)))
			{
				if (!s.warned_clamp)
				{
					s.warned_clamp = true;
					Console.Error("(VR) Clamped swapchain has no downscale target; frame skipped.");
				}
				return false;
			}


			const u32 i = s.next_cmd_buffer;
			s.next_cmd_buffer = (s.next_cmd_buffer + 1) % NUM_CMD_BUFFERS;

			if (s.fence_submitted[i])
			{
				const VkResult wr = vkWaitForFences(h.device, 1, &s.fences[i], VK_TRUE, ONE_SECOND_NS);
				if (wr != VK_SUCCESS)
				{
					if (!s.warned_fence_timeout)
					{
						s.warned_fence_timeout = true;
						Console.Warning("(VR) Copy fence wait returned %d; skipping this frame's copy.",
							static_cast<int>(wr));
					}
					return false;
				}
				vkResetFences(h.device, 1, &s.fences[i]);
				s.fence_submitted[i] = false;
			}

			VkCommandBuffer cmd = s.cmd_buffers[i];
			VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
			bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			VkResult vr = vkBeginCommandBuffer(cmd, &bi);
			if (vr != VK_SUCCESS)
			{
				Console.Error("(VR) vkBeginCommandBuffer failed (%d).", static_cast<int>(vr));
				return false;
			}

			src->TransitionToLayout(cmd, GSTextureVK::Layout::TransferSrc);

			GSTextureVK* copy_src = src;
			u32 copy_layer = src_layer;
			if (clamped)
			{
				GSTextureVK* rt = static_cast<GSTextureVK*>(s.clamp_rt);
				rt->TransitionToLayout(cmd, GSTextureVK::Layout::TransferDst);
				VkImageBlit down = {};
				down.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, src_layer, 1};
				down.srcOffsets[0] = {0, 0, 0};
				down.srcOffsets[1] = {static_cast<s32>(s.source_width), static_cast<s32>(s.source_height), 1};
				down.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				down.dstOffsets[0] = {0, 0, 0};
				down.dstOffsets[1] = {static_cast<s32>(s.swapchain_width), static_cast<s32>(s.swapchain_height), 1};
				vkCmdBlitImage(cmd, src->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rt->GetImage(),
					VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &down, VK_FILTER_LINEAR);
				rt->TransitionToLayout(cmd, GSTextureVK::Layout::TransferSrc);
				copy_src = rt;
				copy_layer = 0;
			}

			ImageBarrier(cmd, dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

			if (s.swapchain_rung == XRSwapchainFormat::Rung::BlitSwizzle)
			{
				VkImageBlit blit = {};
				blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, copy_layer, 1};
				blit.srcOffsets[0] = {0, 0, 0};
				blit.srcOffsets[1] = {static_cast<s32>(s.swapchain_width), static_cast<s32>(s.swapchain_height), 1};
				blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				blit.dstOffsets[0] = {0, 0, 0};
				blit.dstOffsets[1] = blit.srcOffsets[1];
				vkCmdBlitImage(cmd, copy_src->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
					VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
			}
			else
			{
				VkImageCopy region = {};
				region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, copy_layer, 1};
				region.srcOffset = {0, 0, 0};
				region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				region.dstOffset = {0, 0, 0};
				region.extent = {s.swapchain_width, s.swapchain_height, 1};
				vkCmdCopyImage(cmd, copy_src->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
					VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
			}

			ImageBarrier(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

			vr = vkEndCommandBuffer(cmd);
			if (vr != VK_SUCCESS)
			{
				Console.Error("(VR) vkEndCommandBuffer failed (%d).", static_cast<int>(vr));
				return false;
			}

			VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
			si.commandBufferCount = 1;
			si.pCommandBuffers = &cmd;
			vr = vkQueueSubmit(h.queue, 1, &si, s.fences[i]);
			if (vr != VK_SUCCESS)
			{
				Console.Error("(VR) vkQueueSubmit failed (%d).", static_cast<int>(vr));
				return false;
			}
			s.fence_submitted[i] = true;
			return true;
		}

		void RecordFrameCall(XrResult res, const char* call);

		XrResult BudgetedWait(XrSwapchain swapchain, SwapchainWait::Budget& budget)
		{
			XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
			wi.timeout = budget.Next();
			const auto t0 = std::chrono::steady_clock::now();
			const XrResult res = xrWaitSwapchainImage(swapchain, &wi);
			budget.Spend(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
			return res;
		}

		using EyeWait = VR::OneCopyVisit::EyeWait;

		EyeWait AcquireAndWait(decltype(s.chains[0])& chain, SwapchainWait::Budget& budget)
		{
			if (chain.waited)
				return EyeWait::Ready;

			if (!chain.wait_pending)
			{
				uint32_t index = 0;
				XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
				XrResult res = xrAcquireSwapchainImage(chain.swapchain, &ai, &index);
				if (XR_FAILED(res))
				{
					if (!s.warned_acquire)
					{
						s.warned_acquire = true;
						Console.Error("(VR) xrAcquireSwapchainImage failed (%d).", static_cast<int>(res));
					}
					if (XRFrameHealth::IsTerminal(res))
						RecordFrameCall(res, "xrAcquireSwapchainImage");
					return EyeWait::Skipped;
				}
				chain.pending_index = index;
				chain.wait_pending = true;
			}

			const XrResult res = BudgetedWait(chain.swapchain, budget);
			switch (SwapchainWait::OnWait(chain.wait_failures, res))
			{
				case SwapchainWait::Action::Use:
					chain.wait_pending = false;
					chain.waited = true;
					return EyeWait::Ready;
				case SwapchainWait::Action::Hold:
					if (res == XR_TIMEOUT_EXPIRED)
					{
						if (!s.warned_wait_timeout)
						{
							s.warned_wait_timeout = true;
							Console.Warning("(VR) xrWaitSwapchainImage not ready within the %.1f ms present budget; "
											"re-presenting the last image.", SwapchainWait::kPresentWaitBudgetNs / 1e6);
						}
					}
					else if (!s.warned_wait_fail)
					{
						s.warned_wait_fail = true;
						Console.Error("(VR) xrWaitSwapchainImage failed (%d); retrying it next frame.", static_cast<int>(res));
					}
					return EyeWait::NotReady;
				case SwapchainWait::Action::Reacquire:
					Console.Error("(VR) xrWaitSwapchainImage failed (%d); dropping that acquire and acquiring afresh.",
						static_cast<int>(res));
					chain.wait_pending = false;
					return EyeWait::NotReady;
				case SwapchainWait::Action::Lost:
				default:
					RecordFrameCall(res, "xrWaitSwapchainImage");
					return EyeWait::NotReady;
			}
		}

		bool SubmitChainCopy(GSTextureVK* src, u32 src_layer, decltype(s.chains[0])& chain)
		{
			chain.waited = false;
			return RecordAndSubmitCopy(src, src_layer, chain.images[chain.pending_index].image);
		}

		bool ReleaseChain(decltype(s.chains[0])& chain)
		{
			chain.waited = false;
			XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
			const XrResult res = xrReleaseSwapchainImage(chain.swapchain, &ri);
			if (XR_FAILED(res) && !s.warned_release)
			{
				s.warned_release = true;
				Console.Error("(VR) xrReleaseSwapchainImage failed (%d).", static_cast<int>(res));
			}
			return XR_SUCCEEDED(res);
		}

		struct ScreenChainOps : VR::OneCopyVisit::VisitBackend
		{
			ChainOps chain;
			GSTextureVK* src = nullptr;
			SwapchainWait::Budget* budget = nullptr;
			void BeforeDestroy() override { chain.BeforeDestroy(); }
			void DestroySwapchain(u32 i) override { chain.DestroySwapchain(i); }
			void AfterDestroy() override { chain.AfterDestroy(); }
			void ForgetSwapchain(u32 i, bool destroy) override { chain.ForgetSwapchain(i, destroy); }
			void ForgetAcquires(u32 i) override { chain.ForgetAcquires(i); }
			void DestroyAllSwapchains() override { DestroySwapchains(); }
			bool ChainsSizedFor(u32 w, u32 h) override
			{
				return s.source_width == 0 || (s.source_width == w && s.source_height == h);
			}
			bool EnsureChains(u32 w, u32 h, bool stereo) override { return EnsureSwapchains(w, h, stereo); }
			EyeWait AcquireAndWait(u32 i) override { return XRCompositor::AcquireAndWait(s.chains[i], *budget); }
			bool SubmitCopy(u32 i, u32 src_layer) override { return SubmitChainCopy(src, src_layer, s.chains[i]); }
			bool Release(u32 i) override { return ReleaseChain(s.chains[i]); }
		};

		void SessionStartChains()
		{
			ChainOps ops;
			VR::OneCopyVisit::State st = OneCopyState();
			VR::OneCopyVisit::Run::SessionStartChains(ops, st);
			VR::OneCopyVisit::Run::ResetPrimeLine(s.wp_prime);
			s.swapchain_width = 0;
			s.swapchain_height = 0;
			s.source_width = 0;
			s.source_height = 0;
		}

		void ShutdownChains(bool abandoned)
		{
			ChainOps ops;
			VR::OneCopyVisit::State st = OneCopyState();
			VR::OneCopyVisit::Run::ShutdownChains(ops, st, abandoned);
			s.swapchain_width = 0;
			s.swapchain_height = 0;
			s.source_width = 0;
			s.source_height = 0;
		}

		void DestroyLeverChains()
		{
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			if (h.IsValid() && s.lever_fence != VK_NULL_HANDLE && s.lever_fence_submitted)
			{
				if (vkWaitForFences(h.device, 1, &s.lever_fence, VK_TRUE, ONE_SECOND_NS) == VK_TIMEOUT)
					Console.Warning("(VR) Control quads: lever upload fence still busy after 1s during teardown.");
				vkResetFences(h.device, 1, &s.lever_fence);
				s.lever_fence_submitted = false;
			}
			for (auto& lc : s.levers)
			{
				if (lc.swapchain != XR_NULL_HANDLE)
				{
					xrDestroySwapchain(lc.swapchain);
					lc.swapchain = XR_NULL_HANDLE;
				}
				lc.images.clear();
				lc.ever_released = false;
				lc.wait_pending = false;
				lc.wait_failures = {};
				lc.last_key = 0xFFFFFFFFu;
			}
		}

		void DestroyLeverResources()
		{
			DestroyLeverChains();
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			if (h.IsValid())
			{
				if (s.lever_staging_map && s.lever_staging_memory != VK_NULL_HANDLE)
					vkUnmapMemory(h.device, s.lever_staging_memory);
				if (s.lever_staging != VK_NULL_HANDLE)
					vkDestroyBuffer(h.device, s.lever_staging, nullptr);
				if (s.lever_staging_memory != VK_NULL_HANDLE)
					vkFreeMemory(h.device, s.lever_staging_memory, nullptr);
				if (s.lever_fence != VK_NULL_HANDLE)
					vkDestroyFence(h.device, s.lever_fence, nullptr);
				if (s.lever_cmd != VK_NULL_HANDLE && s.cmd_pool != VK_NULL_HANDLE)
					vkFreeCommandBuffers(h.device, s.cmd_pool, 1, &s.lever_cmd);
			}
			s.lever_staging_map = nullptr;
			s.lever_staging = VK_NULL_HANDLE;
			s.lever_staging_memory = VK_NULL_HANDLE;
			s.lever_fence = VK_NULL_HANDLE;
			s.lever_fence_submitted = false;
			s.lever_cmd = VK_NULL_HANDLE;
		}

		bool EnsureLeverResources()
		{
			if (s.lever_staging != VK_NULL_HANDLE && s.lever_cmd != VK_NULL_HANDLE && s.lever_fence != VK_NULL_HANDLE)
				return true;
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			if (!h.IsValid() || s.cmd_pool == VK_NULL_HANDLE)
				return false;
			const auto fail = [&](const char* what, int code) {
				if (!s.warned_lever)
				{
					s.warned_lever = true;
					Console.Error("(VR) Control quads: %s failed (%d); the lever cards will not be drawn this session.", what, code);
				}
				DestroyLeverResources();
				return false;
			};

			constexpr VkDeviceSize kBytes =
				static_cast<VkDeviceSize>(ControlQuads::kWidth) * ControlQuads::kHeight * 4u * ControlQuads::kSlots;
			VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
			bci.size = kBytes;
			bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
			bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			VkResult vr = vkCreateBuffer(h.device, &bci, nullptr, &s.lever_staging);
			if (vr != VK_SUCCESS)
				return fail("vkCreateBuffer", static_cast<int>(vr));

			VkMemoryRequirements mr = {};
			vkGetBufferMemoryRequirements(h.device, s.lever_staging, &mr);
			VkPhysicalDeviceMemoryProperties mp = {};
			vkGetPhysicalDeviceMemoryProperties(h.physical_device, &mp);
			constexpr VkMemoryPropertyFlags kWant = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
			u32 type = UINT32_MAX;
			for (u32 i = 0; i < mp.memoryTypeCount; i++)
			{
				if ((mr.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & kWant) == kWant)
				{
					type = i;
					break;
				}
			}
			if (type == UINT32_MAX)
				return fail("host-visible memory type lookup", 0);
			VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
			mai.allocationSize = mr.size;
			mai.memoryTypeIndex = type;
			vr = vkAllocateMemory(h.device, &mai, nullptr, &s.lever_staging_memory);
			if (vr != VK_SUCCESS)
				return fail("vkAllocateMemory", static_cast<int>(vr));
			vr = vkBindBufferMemory(h.device, s.lever_staging, s.lever_staging_memory, 0);
			if (vr != VK_SUCCESS)
				return fail("vkBindBufferMemory", static_cast<int>(vr));
			vr = vkMapMemory(h.device, s.lever_staging_memory, 0, VK_WHOLE_SIZE, 0, &s.lever_staging_map);
			if (vr != VK_SUCCESS)
				return fail("vkMapMemory", static_cast<int>(vr));

			VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
			cai.commandPool = s.cmd_pool;
			cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			cai.commandBufferCount = 1;
			vr = vkAllocateCommandBuffers(h.device, &cai, &s.lever_cmd);
			if (vr != VK_SUCCESS)
				return fail("vkAllocateCommandBuffers", static_cast<int>(vr));
			VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
			vr = vkCreateFence(h.device, &fci, nullptr, &s.lever_fence);
			if (vr != VK_SUCCESS)
				return fail("vkCreateFence", static_cast<int>(vr));
			Console.WriteLn("(VR) Control quads: lever upload resources created (%u x %u x %d cards, %llu-byte staging).",
				ControlQuads::kWidth, ControlQuads::kHeight, ControlQuads::kSlots, static_cast<unsigned long long>(kBytes));
			return true;
		}

		bool EnsureLeverChain(int slot)
		{
			auto& lc = s.levers[slot];
			if (lc.swapchain != XR_NULL_HANDLE)
				return true;
			XrSwapchainCreateInfo ci = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
			ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
			ci.format = static_cast<int64_t>(s.swapchain_format);
			ci.sampleCount = 1;
			ci.width = ControlQuads::kWidth;
			ci.height = ControlQuads::kHeight;
			ci.faceCount = 1;
			ci.arraySize = 1;
			ci.mipCount = 1;
			const XrResult res = xrCreateSwapchain(XRSession::GetSession(), &ci, &lc.swapchain);
			if (XR_FAILED(res))
			{
				lc.swapchain = XR_NULL_HANDLE;
				if (!s.warned_lever)
				{
					s.warned_lever = true;
					Console.Error("(VR) Control quads: xrCreateSwapchain failed (%d) for lever %d; no card.", static_cast<int>(res), slot);
				}
				return false;
			}
			uint32_t count = 0;
			if (!CheckXR(xrEnumerateSwapchainImages(lc.swapchain, 0, &count, nullptr), "xrEnumerateSwapchainImages (lever)") || count == 0)
				return false;
			lc.images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
			if (!CheckXR(xrEnumerateSwapchainImages(lc.swapchain, count, &count,
							 reinterpret_cast<XrSwapchainImageBaseHeader*>(lc.images.data())),
					"xrEnumerateSwapchainImages (lever)"))
			{
				return false;
			}
			Console.WriteLn("(VR) Control quads: lever %d swapchain created (%ux%u, %u images).", slot, ControlQuads::kWidth,
				ControlQuads::kHeight, count);
			return true;
		}

		void RecordLeverUpload(VkCommandBuffer cmd, int slot, VkImage dst, float t, bool grabbed, bool broke_away)
		{
			static std::vector<u32> pixels;
			ControlQuads::RasterLever(pixels, t, grabbed, broke_away, slot);
			const VkDeviceSize bytes = static_cast<VkDeviceSize>(ControlQuads::kWidth) * ControlQuads::kHeight * 4u;
			const VkDeviceSize offset = bytes * static_cast<VkDeviceSize>(slot);
			if (s.swapchain_rung == XRSwapchainFormat::Rung::BlitSwizzle)
			{
				for (u32& p : pixels)
					p = XRSwapchainFormat::SwapRedBlue(p);
			}
			std::memcpy(static_cast<u8*>(s.lever_staging_map) + offset, pixels.data(), static_cast<size_t>(bytes));

			ImageBarrier(cmd, dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
			VkBufferImageCopy region = {};
			region.bufferOffset = offset;
			region.bufferRowLength = 0;
			region.bufferImageHeight = 0;
			region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
			region.imageOffset = {0, 0, 0};
			region.imageExtent = {ControlQuads::kWidth, ControlQuads::kHeight, 1};
			vkCmdCopyBufferToImage(cmd, s.lever_staging, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
			ImageBarrier(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
		}

		u32 BuildLeverLayers(XrCompositionLayerQuad* lever_quads, const XrCompositionLayerBaseHeader** layers,
			u32& layer_count, u32 layer_capacity, bool split, SwapchainWait::Budget& budget)
		{
			ControlQuads::Slot slots[ControlQuads::kSlots];
			bool any = false;
			for (int i = 0; i < ControlQuads::kSlots; i++)
			{
				slots[i] = ControlQuads::Get(i);
				any = any || slots[i].active;
			}
			if (!any)
			{
				if (s.levers[0].swapchain != XR_NULL_HANDLE || s.levers[1].swapchain != XR_NULL_HANDLE)
				{
					DestroyLeverChains();
					Console.WriteLn("(VR) Control quads: no active control — lever swapchains destroyed.");
				}
				if (s.lever_layers_logged != 0)
				{
					s.lever_layers_logged = 0;
					s.lever_screen_logged = layer_count;
				}
				return 0;
			}
			if (!EnsureLeverResources())
				return 0;

			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			bool recording = false;
			int pending_release[ControlQuads::kSlots];
			u32 pending_key[ControlQuads::kSlots];
			int pending_count = 0;
			for (int i = 0; i < ControlQuads::kSlots; i++)
			{
				if (!slots[i].active || !EnsureLeverChain(i))
					continue;
				auto& lc = s.levers[i];
				const u32 key = ControlQuads::RasterKey(slots[i].t, slots[i].grabbed, slots[i].broke_away);
				if (lc.ever_released && key == lc.last_key)
					continue;

				uint32_t index = 0;
				if (lc.wait_pending)
				{
					index = lc.pending_index;
				}
				else
				{
					XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
					if (XR_FAILED(xrAcquireSwapchainImage(lc.swapchain, &ai, &index)))
						continue;
					lc.pending_index = index;
					lc.wait_pending = true;
				}
				XrResult wres;
				{
					wres = BudgetedWait(lc.swapchain, budget);
				}
				const SwapchainWait::Action act = SwapchainWait::OnWait(lc.wait_failures, wres);
				if (act == SwapchainWait::Action::Reacquire)
					lc.wait_pending = false;
				else if (act == SwapchainWait::Action::Lost)
					RecordFrameCall(wres, "xrWaitSwapchainImage (lever)");
				if (act != SwapchainWait::Action::Use)
					continue;
				lc.wait_pending = false;

				if (!recording)
				{
					if (s.lever_fence_submitted)
					{
						if (vkWaitForFences(h.device, 1, &s.lever_fence, VK_TRUE, ONE_SECOND_NS) != VK_SUCCESS)
						{
							XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
							xrReleaseSwapchainImage(lc.swapchain, &ri);
							break;
						}
						vkResetFences(h.device, 1, &s.lever_fence);
						s.lever_fence_submitted = false;
					}
					VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
					bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
					if (vkBeginCommandBuffer(s.lever_cmd, &bi) != VK_SUCCESS)
					{
						XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
						xrReleaseSwapchainImage(lc.swapchain, &ri);
						break;
					}
					recording = true;
				}
				RecordLeverUpload(s.lever_cmd, i, lc.images[index].image, slots[i].t, slots[i].grabbed, slots[i].broke_away);
				pending_release[pending_count] = i;
				pending_key[pending_count] = key;
				pending_count++;
			}
			if (recording)
			{
				bool submitted = false;
				if (vkEndCommandBuffer(s.lever_cmd) == VK_SUCCESS)
				{
					VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
					si.commandBufferCount = 1;
					si.pCommandBuffers = &s.lever_cmd;
					submitted = (vkQueueSubmit(h.queue, 1, &si, s.lever_fence) == VK_SUCCESS);
					s.lever_fence_submitted = submitted;
				}
				for (int k = 0; k < pending_count; k++)
				{
					auto& lc = s.levers[pending_release[k]];
					XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
					const XrResult rres = xrReleaseSwapchainImage(lc.swapchain, &ri);
					if (XR_FAILED(rres) && !s.warned_lever_release)
					{
						s.warned_lever_release = true;
						Console.Error("(VR) Control quads: lever release failed (%d).", static_cast<int>(rres));
					}
					if (XR_SUCCEEDED(rres) && submitted)
					{
						lc.ever_released = true;
						lc.last_key = pending_key[k];
					}
				}
			}

			u32 appended = 0;
			for (int i = 0; i < ControlQuads::kSlots; i++)
			{
				if (!slots[i].active || !s.levers[i].ever_released)
					continue;
				if (layer_count >= layer_capacity)
					break;
				SpatialControls::Anchor a;
				a.position = {s.screen_anchor_x, s.screen_anchor_y, s.screen_anchor_z};
				a.yaw = s.screen_anchor_yaw;
				SpatialControls::Placement pl;
				pl.side = slots[i].side;
				pl.height = slots[i].height;
				pl.forward = slots[i].forward;
				pl.yaw_deg = slots[i].yaw_deg;
				const SpatialControls::Frame f = SpatialControls::PlaceControl(a, pl);
				const float pitch = std::atan2(-slots[i].height, std::max(slots[i].forward, 0.05f));
				const SpatialControls::Quat pitch_q = {std::sin(-pitch * 0.5f), 0.0f, 0.0f, std::cos(-pitch * 0.5f)};
				const SpatialControls::Quat q = f.orientation * pitch_q;

				XrCompositionLayerQuad& quad = lever_quads[i];
				quad.type = XR_TYPE_COMPOSITION_LAYER_QUAD;
				quad.next = nullptr;
				quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
				quad.space = XRSession::GetSpace();
				quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
				quad.subImage = {s.levers[i].swapchain,
					{{0, 0}, {static_cast<s32>(ControlQuads::kWidth), static_cast<s32>(ControlQuads::kHeight)}}, 0};
				quad.pose.orientation = {q.x, q.y, q.z, q.w};
				quad.pose.position = {f.pivot.x, f.pivot.y, f.pivot.z};
				quad.size = {ControlQuads::kQuadWidthM, ControlQuads::kQuadHeightM};
				layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
				appended++;
			}

			const u32 screen_layers = layer_count - appended;
			if (static_cast<int>(appended) != s.lever_layers_logged || screen_layers != s.lever_screen_logged)
			{
				s.lever_layers_logged = static_cast<int>(appended);
				s.lever_screen_logged = screen_layers;
				Console.WriteLn("(VR) Control quads: %u lever layer(s) after %u screen layer(s) [%s branch, capacity %u]%s.",
					appended, screen_layers, split ? "split-screen" : "mirror", layer_capacity,
					(appended == 0 && any) ? " — no card released yet or no slot left" : "");
			}
			return appended;
		}

		static constexpr u32 kNearFieldEdge = 1024;

		void DestroyNearFieldGpu(VkDevice dev)
		{
			for (auto& c : s.nf)
			{
				if (dev != VK_NULL_HANDLE)
				{
					for (VkFramebuffer fb : c.fbs)
						if (fb != VK_NULL_HANDLE)
							vkDestroyFramebuffer(dev, fb, nullptr);
					for (VkImageView v : c.views)
						if (v != VK_NULL_HANDLE)
							vkDestroyImageView(dev, v, nullptr);
					if (c.depth_view != VK_NULL_HANDLE)
						vkDestroyImageView(dev, c.depth_view, nullptr);
					if (c.depth != VK_NULL_HANDLE)
						vkDestroyImage(dev, c.depth, nullptr);
					if (c.depth_memory != VK_NULL_HANDLE)
						vkFreeMemory(dev, c.depth_memory, nullptr);
				}
				c.fbs.clear();
				c.views.clear();
				c.depth_view = VK_NULL_HANDLE;
				c.depth = VK_NULL_HANDLE;
				c.depth_memory = VK_NULL_HANDLE;
			}
			if (dev != VK_NULL_HANDLE)
			{
				if (s.nf_pipe != VK_NULL_HANDLE)
					vkDestroyPipeline(dev, s.nf_pipe, nullptr);
				if (s.nf_pl != VK_NULL_HANDLE)
					vkDestroyPipelineLayout(dev, s.nf_pl, nullptr);
				for (int i = 0; i < 2; i++)
				{
					if (s.nf_tex_sampler[i] != VK_NULL_HANDLE)
						vkDestroySampler(dev, s.nf_tex_sampler[i], nullptr);
					if (s.nf_tex_view[i] != VK_NULL_HANDLE)
						vkDestroyImageView(dev, s.nf_tex_view[i], nullptr);
					if (s.nf_tex[i] != VK_NULL_HANDLE)
						vkDestroyImage(dev, s.nf_tex[i], nullptr);
					if (s.nf_tex_memory[i] != VK_NULL_HANDLE)
						vkFreeMemory(dev, s.nf_tex_memory[i], nullptr);
				}
				if (s.nf_dpool != VK_NULL_HANDLE)
					vkDestroyDescriptorPool(dev, s.nf_dpool, nullptr);
				if (s.nf_dsl != VK_NULL_HANDLE)
					vkDestroyDescriptorSetLayout(dev, s.nf_dsl, nullptr);
				if (s.nf_rp != VK_NULL_HANDLE)
					vkDestroyRenderPass(dev, s.nf_rp, nullptr);
				if (s.nf_vb_map && s.nf_vb_memory != VK_NULL_HANDLE)
					vkUnmapMemory(dev, s.nf_vb_memory);
				if (s.nf_vb != VK_NULL_HANDLE)
					vkDestroyBuffer(dev, s.nf_vb, nullptr);
				if (s.nf_vb_memory != VK_NULL_HANDLE)
					vkFreeMemory(dev, s.nf_vb_memory, nullptr);
				if (s.nf_ib != VK_NULL_HANDLE)
					vkDestroyBuffer(dev, s.nf_ib, nullptr);
				if (s.nf_ib_memory != VK_NULL_HANDLE)
					vkFreeMemory(dev, s.nf_ib_memory, nullptr);
			}
			s.nf_pipe = VK_NULL_HANDLE;
			s.nf_pl = VK_NULL_HANDLE;
			s.nf_rp = VK_NULL_HANDLE;
			for (int i = 0; i < 2; i++)
			{
				s.nf_tex_sampler[i] = VK_NULL_HANDLE;
				s.nf_tex_view[i] = VK_NULL_HANDLE;
				s.nf_tex[i] = VK_NULL_HANDLE;
				s.nf_tex_memory[i] = VK_NULL_HANDLE;
				s.nf_dset[i] = VK_NULL_HANDLE;
			}
			s.nf_dpool = VK_NULL_HANDLE;
			s.nf_dsl = VK_NULL_HANDLE;
			s.nf_tex_pending = false;
			s.nf_vb = s.nf_ib = VK_NULL_HANDLE;
			s.nf_vb_memory = s.nf_ib_memory = VK_NULL_HANDLE;
			s.nf_vb_map = nullptr;
			s.nf_hand_vertices[0] = s.nf_hand_vertices[1] = 0;
			s.nf_hand_indices[0] = s.nf_hand_indices[1] = 0;
			s.nf_layout = {};
			for (auto& c : s.nf_ctl)
				c.uploaded = false;
		}

		void RebuildNearFieldGpu()
		{
			if (s.nf_pipe == VK_NULL_HANDLE)
				return;
			const Internal::VulkanHandles& vh = Internal::GetVulkanHandles();
			if (s.nf_fence_submitted && vkWaitForFences(vh.device, 1, &s.nf_fence, VK_TRUE, ONE_SECOND_NS) != VK_SUCCESS)
				vkQueueWaitIdle(vh.queue);
			DestroyNearFieldGpu(vh.device);
		}

		void BindNearFieldControl(int i, const ControlQuads::Slot& q)
		{
			auto& c = s.nf_ctl[i];
			NearField::LeverSlot ls;
			ls.sweep_deg = q.sweep_deg;
			ls.arm_length = q.arm_length;
			ls.upright = q.upright;
			ls.grip_axis = q.grip_axis;
			ls.grip_roll_deg = q.grip_roll_deg;
			const SpatialControls::LeverParams p = NearField::LeverSlotParams(ls);
			if (c.bound && c.lever.sweep_deg == p.sweep_deg && c.lever.arm_length == p.arm_length && c.lever.upright == p.upright &&
				c.lever.grip_axis == p.grip_axis && c.lever.grip_roll_deg == p.grip_roll_deg)
				return;
			const bool was_loaded = (c.model == NearField::ControlModel::Loaded);
			const std::string path = c.path;
			const bool mirror = c.mirror;
			c = {};
			c.path = path;
			c.mirror = mirror;
			c.bound = true;
			c.lever = p;
			if (!path.empty())
			{
				std::string why;
				if (ControlGltf::LoadGlbFile(Path::Combine(EmuFolders::Resources, path), ControlGltf::Names{}, &c.asset, &why))
					why = ControlGltf::MismatchWithProfile(c.asset, p, c.mirror ? 0 : i);
				if (!why.empty())
				{
					c.model = NearField::ControlModel::Refused;
					c.asset = {};
					Console.Warning("%s", ControlGltf::NotDrawnLine(path, why).c_str());
				}
				else
				{
					c.model = NearField::ControlModel::Loaded;
					Console.WriteLn("(VR) ControlGltf: %s drawn for lever %d (%u triangles, %.0f x %.0f x %.0f mm%s); the lever cards stay.",
						path.c_str(), i, c.asset.TriangleCount(), c.asset.extent[0] * 1000.0f, c.asset.extent[1] * 1000.0f,
						c.asset.extent[2] * 1000.0f, c.mirror ? ", mirrored" : "");
				}
			}
			if (was_loaded || c.model == NearField::ControlModel::Loaded)
				RebuildNearFieldGpu();
		}

		static u32 NearFieldMemoryType(u32 bits, VkMemoryPropertyFlags want)
		{
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			VkPhysicalDeviceMemoryProperties mp = {};
			vkGetPhysicalDeviceMemoryProperties(h.physical_device, &mp);
			for (u32 i = 0; i < mp.memoryTypeCount; i++)
				if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
					return i;
			return UINT32_MAX;
		}

		static bool NearFieldTexture(VkDevice dev, int i, const HandsGltf::HandTexture& want)
		{
			static const HandsGltf::HandTexture s_white = {1, 1, false, false, {0xFFFFFFFFu}};
			const HandsGltf::HandTexture& t = want.Valid() ? want : s_white;
			VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
			ici.imageType = VK_IMAGE_TYPE_2D;
			ici.format = VK_FORMAT_R8G8B8A8_SRGB;
			ici.extent = {t.width, t.height, 1};
			ici.mipLevels = 1;
			ici.arrayLayers = 1;
			ici.samples = VK_SAMPLE_COUNT_1_BIT;
			ici.tiling = VK_IMAGE_TILING_LINEAR;
			ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
			ici.initialLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;
			if (vkCreateImage(dev, &ici, nullptr, &s.nf_tex[i]) != VK_SUCCESS)
				return false;
			VkMemoryRequirements mr = {};
			vkGetImageMemoryRequirements(dev, s.nf_tex[i], &mr);
			const u32 type = NearFieldMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
			if (type == UINT32_MAX)
				return false;
			VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
			mai.allocationSize = mr.size;
			mai.memoryTypeIndex = type;
			if (vkAllocateMemory(dev, &mai, nullptr, &s.nf_tex_memory[i]) != VK_SUCCESS ||
				vkBindImageMemory(dev, s.nf_tex[i], s.nf_tex_memory[i], 0) != VK_SUCCESS)
				return false;
			VkImageSubresource sub = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
			VkSubresourceLayout lay = {};
			vkGetImageSubresourceLayout(dev, s.nf_tex[i], &sub, &lay);
			void* map = nullptr;
			if (vkMapMemory(dev, s.nf_tex_memory[i], 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS)
				return false;
			for (u32 y = 0; y < t.height; y++)
				std::memcpy(static_cast<u8*>(map) + lay.offset + lay.rowPitch * y, t.rgba.data() + static_cast<size_t>(y) * t.width,
					static_cast<size_t>(t.width) * 4u);
			vkUnmapMemory(dev, s.nf_tex_memory[i]);
			VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
			vci.image = s.nf_tex[i];
			vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
			vci.format = VK_FORMAT_R8G8B8A8_SRGB;
			vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
			if (vkCreateImageView(dev, &vci, nullptr, &s.nf_tex_view[i]) != VK_SUCCESS)
				return false;
			Vulkan::SamplerBuilder sb;
			sb.SetFilter(VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST);
			sb.SetAddressMode(t.clamp_u ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT,
				t.clamp_v ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_REPEAT);
			s.nf_tex_sampler[i] = sb.Create(dev);
			if (s.nf_tex_sampler[i] == VK_NULL_HANDLE)
				return false;
			Vulkan::DescriptorSetUpdateBuilder dsub;
			dsub.AddCombinedImageSamplerDescriptorWrite(s.nf_dset[i], 0, s.nf_tex_view[i], s.nf_tex_sampler[i]);
			dsub.Update(dev);
			return true;
		}

		static bool NearFieldBuffer(VkDeviceSize bytes, VkBufferUsageFlags usage, VkBuffer* buf, VkDeviceMemory* mem, void** map)
		{
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
			bci.size = bytes;
			bci.usage = usage;
			bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			if (vkCreateBuffer(h.device, &bci, nullptr, buf) != VK_SUCCESS)
				return false;
			VkMemoryRequirements mr = {};
			vkGetBufferMemoryRequirements(h.device, *buf, &mr);
			const u32 type = NearFieldMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
			if (type == UINT32_MAX)
				return false;
			VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
			mai.allocationSize = mr.size;
			mai.memoryTypeIndex = type;
			if (vkAllocateMemory(h.device, &mai, nullptr, mem) != VK_SUCCESS)
				return false;
			if (vkBindBufferMemory(h.device, *buf, *mem, 0) != VK_SUCCESS)
				return false;
			return vkMapMemory(h.device, *mem, 0, VK_WHOLE_SIZE, 0, map) == VK_SUCCESS;
		}


		bool EnsureNearFieldGpu()
		{
			if (s.nf_gpu_failed)
				return false;
			if (s.nf_pipe != VK_NULL_HANDLE)
				return true;
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			VkDevice dev = h.device;
			auto fail = [dev](const char* what) {
				s.nf_gpu_failed = true;
				Console.Warning("(VR) NearField: the GPU route did not initialise (%s); the CPU raster draws the hands.", what);
				DestroyNearFieldGpu(dev);
				return false;
			};
			if (!g_vulkan_shader_cache)
				return fail("no Vulkan shader cache");
			const VkFormat color = s.swapchain_format;
			for (VkFormat f : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D16_UNORM})
			{
				VkFormatProperties fp = {};
				vkGetPhysicalDeviceFormatProperties(h.physical_device, f, &fp);
				if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
				{
					s.nf_depth_format = f;
					break;
				}
			}
			if (s.nf_depth_format == VK_FORMAT_UNDEFINED)
				return fail("no depth format");

			Vulkan::RenderPassBuilder rpb;
			rpb.AddAttachment(color, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
				VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
			rpb.AddAttachment(s.nf_depth_format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
				VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
			const u32 sp = rpb.AddSubpass();
			rpb.AddSubpassColorAttachment(sp, 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
			rpb.AddSubpassDepthAttachment(sp, 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
			s.nf_rp = rpb.Create(dev);
			if (s.nf_rp == VK_NULL_HANDLE)
				return fail("vkCreateRenderPass");
			Vulkan::DescriptorSetLayoutBuilder dslb;
			dslb.AddBinding(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT);
			s.nf_dsl = dslb.Create(dev);
			if (s.nf_dsl == VK_NULL_HANDLE)
				return fail("vkCreateDescriptorSetLayout");
			Vulkan::PipelineLayoutBuilder plb;
			plb.AddPushConstants(VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(NearField::GpuEyeConstants));
			plb.AddDescriptorSet(s.nf_dsl);
			s.nf_pl = plb.Create(dev);
			if (s.nf_pl == VK_NULL_HANDLE)
				return fail("vkCreatePipelineLayout");
			const VkShaderModule vs = g_vulkan_shader_cache->GetVertexShader(NearField::GpuVertexGlsl());
			const VkShaderModule fs = g_vulkan_shader_cache->GetFragmentShader(NearField::GpuFragmentGlsl(!s.swapchain_srgb));
			if (vs == VK_NULL_HANDLE || fs == VK_NULL_HANDLE)
			{
				if (vs != VK_NULL_HANDLE)
					vkDestroyShaderModule(dev, vs, nullptr);
				if (fs != VK_NULL_HANDLE)
					vkDestroyShaderModule(dev, fs, nullptr);
				return fail("shader compile (see the bad-shader dump in the logs folder)");
			}
			Vulkan::GraphicsPipelineBuilder gpb;
			gpb.SetVertexShader(vs);
			gpb.SetFragmentShader(fs);
			gpb.AddVertexBuffer(0, NearField::kGpuVertexFloats * sizeof(float));
			gpb.AddVertexAttribute(0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0);
			gpb.AddVertexAttribute(1, 0, VK_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float));
			gpb.AddVertexAttribute(2, 0, VK_FORMAT_R32G32B32_SFLOAT, 6 * sizeof(float));
			gpb.AddVertexAttribute(3, 0, VK_FORMAT_R32G32_SFLOAT, 9 * sizeof(float));
			gpb.SetPrimitiveTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
			gpb.SetNoCullRasterizationState();
			gpb.SetDepthState(true, true, VK_COMPARE_OP_GREATER);
			gpb.SetNoBlendingState();
			gpb.SetDynamicViewportAndScissorState();
			gpb.SetMultisamples(VK_SAMPLE_COUNT_1_BIT);
			gpb.SetPipelineLayout(s.nf_pl);
			gpb.SetRenderPass(s.nf_rp, 0);
			s.nf_pipe = gpb.Create(dev, g_vulkan_shader_cache->GetPipelineCache());
			vkDestroyShaderModule(dev, vs, nullptr);
			vkDestroyShaderModule(dev, fs, nullptr);
			if (s.nf_pipe == VK_NULL_HANDLE)
				return fail("vkCreateGraphicsPipelines");

			for (int e = 0; e < 2; e++)
			{
				auto& c = s.nf[e];
				VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
				ici.imageType = VK_IMAGE_TYPE_2D;
				ici.format = s.nf_depth_format;
				ici.extent = {kNearFieldEdge, kNearFieldEdge, 1};
				ici.mipLevels = 1;
				ici.arrayLayers = 1;
				ici.samples = VK_SAMPLE_COUNT_1_BIT;
				ici.tiling = VK_IMAGE_TILING_OPTIMAL;
				ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
				ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
				ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				if (vkCreateImage(dev, &ici, nullptr, &c.depth) != VK_SUCCESS)
					return fail("vkCreateImage (depth)");
				VkMemoryRequirements mr = {};
				vkGetImageMemoryRequirements(dev, c.depth, &mr);
				const u32 type = NearFieldMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
				if (type == UINT32_MAX)
					return fail("device-local memory type lookup");
				VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
				mai.allocationSize = mr.size;
				mai.memoryTypeIndex = type;
				if (vkAllocateMemory(dev, &mai, nullptr, &c.depth_memory) != VK_SUCCESS ||
					vkBindImageMemory(dev, c.depth, c.depth_memory, 0) != VK_SUCCESS)
					return fail("depth memory");
				VkImageViewCreateInfo dvi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
				dvi.image = c.depth;
				dvi.viewType = VK_IMAGE_VIEW_TYPE_2D;
				dvi.format = s.nf_depth_format;
				dvi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
				if (vkCreateImageView(dev, &dvi, nullptr, &c.depth_view) != VK_SUCCESS)
					return fail("vkCreateImageView (depth)");
				c.views.assign(c.images.size(), VK_NULL_HANDLE);
				c.fbs.assign(c.images.size(), VK_NULL_HANDLE);
				for (size_t i = 0; i < c.images.size(); i++)
				{
					VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
					vci.image = c.images[i].image;
					vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
					vci.format = color;
					vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
					if (vkCreateImageView(dev, &vci, nullptr, &c.views[i]) != VK_SUCCESS)
						return fail("vkCreateImageView (swapchain)");
					const VkImageView atts[2] = {c.views[i], c.depth_view};
					VkFramebufferCreateInfo fci = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
					fci.renderPass = s.nf_rp;
					fci.attachmentCount = 2;
					fci.pAttachments = atts;
					fci.width = kNearFieldEdge;
					fci.height = kNearFieldEdge;
					fci.layers = 1;
					if (vkCreateFramebuffer(dev, &fci, nullptr, &c.fbs[i]) != VK_SUCCESS)
						return fail("vkCreateFramebuffer");
				}
			}

			std::array<u32, 2> hv{}, hi{};
			std::array<u32, NearField::kControlParts> pv{}, pi{};
			for (int i = 0; i < 2; i++)
			{
				const HandsGltf::HandAsset& a = s.nf_model.Asset(i);
				hv[i] = static_cast<u32>(a.positions.size() / 3);
				hi[i] = static_cast<u32>(a.indices.size());
				const auto& c = s.nf_ctl[i];
				if (c.model == NearField::ControlModel::Loaded)
				{
					pv[2 * i] = static_cast<u32>(c.asset.fixed.VertexCount());
					pi[2 * i] = static_cast<u32>(c.asset.fixed.indices.size());
					pv[2 * i + 1] = static_cast<u32>(c.asset.moving.VertexCount());
					pi[2 * i + 1] = static_cast<u32>(c.asset.moving.indices.size());
				}
			}
			s.nf_layout = NearField::MakeGpuLayout(hv, hi, pv, pi);
			for (int i = 0; i < 2; i++)
			{
				s.nf_hand_vertices[i] = hv[i];
				s.nf_hand_indices[i] = hi[i];
			}
			const u32 total_v = s.nf_layout.total_vertices, total_i = s.nf_layout.total_indices;
			void* vb_map = nullptr;
			void* ib_map = nullptr;
			if (total_v == 0 || total_i == 0 ||
				!NearFieldBuffer(static_cast<VkDeviceSize>(total_v) * NearField::kGpuVertexFloats * sizeof(float),
					VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &s.nf_vb, &s.nf_vb_memory, &vb_map) ||
				!NearFieldBuffer(static_cast<VkDeviceSize>(total_i) * sizeof(u32), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &s.nf_ib,
					&s.nf_ib_memory, &ib_map))
				return fail("the vertex and index buffers");
			s.nf_vb_map = static_cast<float*>(vb_map);
			for (int i = 0; i < 2; i++)
			{
				if (s.nf_hand_indices[i] != 0)
					std::memcpy(static_cast<u32*>(ib_map) + s.nf_layout.hands[i].first_index, s.nf_model.Asset(i).indices.data(),
						s.nf_hand_indices[i] * sizeof(u32));
			}
			for (int i = 0; i < 2; i++)
			{
				const auto& c = s.nf_ctl[i];
				if (c.model != NearField::ControlModel::Loaded)
					continue;
				if (!c.asset.fixed.indices.empty())
					std::memcpy(static_cast<u32*>(ib_map) + s.nf_layout.controls[2 * i].first_index, c.asset.fixed.indices.data(),
						c.asset.fixed.indices.size() * sizeof(u32));
				std::memcpy(static_cast<u32*>(ib_map) + s.nf_layout.controls[2 * i + 1].first_index, c.asset.moving.indices.data(),
					c.asset.moving.indices.size() * sizeof(u32));
			}
			vkUnmapMemory(dev, s.nf_ib_memory);
			{
				VkFormatProperties tfp = {};
				vkGetPhysicalDeviceFormatProperties(h.physical_device, VK_FORMAT_R8G8B8A8_SRGB, &tfp);
				if (!(tfp.linearTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
					return fail("no linear-tiled sRGB sampling for the hand textures");
				const VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
				VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
				dpci.maxSets = 2;
				dpci.poolSizeCount = 1;
				dpci.pPoolSizes = &ps;
				if (vkCreateDescriptorPool(dev, &dpci, nullptr, &s.nf_dpool) != VK_SUCCESS)
					return fail("vkCreateDescriptorPool");
				const VkDescriptorSetLayout layouts[2] = {s.nf_dsl, s.nf_dsl};
				VkDescriptorSetAllocateInfo dsai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
				dsai.descriptorPool = s.nf_dpool;
				dsai.descriptorSetCount = 2;
				dsai.pSetLayouts = layouts;
				if (vkAllocateDescriptorSets(dev, &dsai, s.nf_dset) != VK_SUCCESS)
					return fail("vkAllocateDescriptorSets");
				for (int i = 0; i < 2; i++)
				{
					const HandsGltf::HandAsset& a = s.nf_model.Asset(i);
					if (!NearFieldTexture(dev, i, a.Textured() ? a.texture : HandsGltf::HandTexture{}))
						return fail("the hand textures");
				}
				s.nf_tex_pending = true;
			}
			Console.WriteLn("(VR) NearField: the GPU route is up (format %d %s, depth %d, %u + %u vertices, %u + %u triangles).",
				static_cast<int>(color), s.swapchain_srgb ? "sRGB in hardware" : "sRGB in the shader",
				static_cast<int>(s.nf_depth_format), s.nf_hand_vertices[0], s.nf_hand_vertices[1], s.nf_hand_indices[0] / 3,
				s.nf_hand_indices[1] / 3);
			if (s.nf_layout.total_vertices != s.nf_hand_vertices[0] + s.nf_hand_vertices[1])
			{
				Console.WriteLn("(VR) NearField: the GPU route also draws the lever models (%u vertices, %u triangles, in the hands' pass).",
					s.nf_layout.total_vertices - s.nf_hand_vertices[0] - s.nf_hand_vertices[1],
					(s.nf_layout.total_indices - s.nf_hand_indices[0] - s.nf_hand_indices[1]) / 3);
			}
			return true;
		}

		void DestroyNearField(bool xr_calls)
		{
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			if (h.IsValid())
			{
				if (s.nf_fence != VK_NULL_HANDLE && s.nf_fence_submitted &&
					vkWaitForFences(h.device, 1, &s.nf_fence, VK_TRUE, ONE_SECOND_NS) != VK_SUCCESS)
					vkQueueWaitIdle(h.queue);
				if (s.nf_staging_map && s.nf_staging_memory != VK_NULL_HANDLE)
					vkUnmapMemory(h.device, s.nf_staging_memory);
				if (s.nf_staging != VK_NULL_HANDLE)
					vkDestroyBuffer(h.device, s.nf_staging, nullptr);
				if (s.nf_staging_memory != VK_NULL_HANDLE)
					vkFreeMemory(h.device, s.nf_staging_memory, nullptr);
				if (s.nf_fence != VK_NULL_HANDLE)
					vkDestroyFence(h.device, s.nf_fence, nullptr);
				if (s.nf_cmd != VK_NULL_HANDLE && s.cmd_pool != VK_NULL_HANDLE)
					vkFreeCommandBuffers(h.device, s.cmd_pool, 1, &s.nf_cmd);
				DestroyNearFieldGpu(h.device);
			}
			else
			{
				DestroyNearFieldGpu(VK_NULL_HANDLE);
			}
			for (auto& c : s.nf)
			{
				if (c.swapchain != XR_NULL_HANDLE && xr_calls)
					xrDestroySwapchain(c.swapchain);
				c = {};
			}
			s.nf_staging = VK_NULL_HANDLE;
			s.nf_staging_memory = VK_NULL_HANDLE;
			s.nf_staging_map = nullptr;
			s.nf_cmd = VK_NULL_HANDLE;
			s.nf_fence = VK_NULL_HANDLE;
			s.nf_fence_submitted = false;
		}

		bool EnsureNearFieldResources()
		{
			if (s.nf_failed)
				return false;
			if (s.nf[0].swapchain != XR_NULL_HANDLE && s.nf[1].swapchain != XR_NULL_HANDLE && s.nf_staging != VK_NULL_HANDLE)
				return true;
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			auto fail = [](const char* what, int code) {
				s.nf_failed = true;
				Console.Error("(VR) NearField: %s failed (%d); no near-field layer this session.", what, code);
				DestroyNearField(true);
				return false;
			};
			if (!h.IsValid() || s.cmd_pool == VK_NULL_HANDLE)
				return fail("the Vulkan handles", 0);
			for (int e = 0; e < 2; e++)
			{
				auto& c = s.nf[e];
				XrSwapchainCreateInfo ci = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
				ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
				ci.format = static_cast<int64_t>(s.swapchain_format);
				ci.sampleCount = 1;
				ci.width = kNearFieldEdge;
				ci.height = kNearFieldEdge;
				ci.faceCount = 1;
				ci.arraySize = 1;
				ci.mipCount = 1;
				const XrResult res = xrCreateSwapchain(XRSession::GetSession(), &ci, &c.swapchain);
				if (XR_FAILED(res))
				{
					c.swapchain = XR_NULL_HANDLE;
					return fail("xrCreateSwapchain", static_cast<int>(res));
				}
				uint32_t count = 0;
				if (!CheckXR(xrEnumerateSwapchainImages(c.swapchain, 0, &count, nullptr), "xrEnumerateSwapchainImages (near-field)") ||
					count == 0)
					return fail("xrEnumerateSwapchainImages", 0);
				c.images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
				if (!CheckXR(xrEnumerateSwapchainImages(c.swapchain, count, &count,
								 reinterpret_cast<XrSwapchainImageBaseHeader*>(c.images.data())),
						"xrEnumerateSwapchainImages (near-field)"))
					return fail("xrEnumerateSwapchainImages", 0);
			}
			constexpr VkDeviceSize kBytes = static_cast<VkDeviceSize>(kNearFieldEdge) * kNearFieldEdge * 4u * 2u;
			VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
			bci.size = kBytes;
			bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
			bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			VkResult vr = vkCreateBuffer(h.device, &bci, nullptr, &s.nf_staging);
			if (vr != VK_SUCCESS)
				return fail("vkCreateBuffer", static_cast<int>(vr));
			VkMemoryRequirements mr = {};
			vkGetBufferMemoryRequirements(h.device, s.nf_staging, &mr);
			VkPhysicalDeviceMemoryProperties mp = {};
			vkGetPhysicalDeviceMemoryProperties(h.physical_device, &mp);
			constexpr VkMemoryPropertyFlags kWant = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
			u32 type = UINT32_MAX;
			for (u32 i = 0; i < mp.memoryTypeCount; i++)
			{
				if ((mr.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & kWant) == kWant)
				{
					type = i;
					break;
				}
			}
			if (type == UINT32_MAX)
				return fail("host-visible memory type lookup", 0);
			VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
			mai.allocationSize = mr.size;
			mai.memoryTypeIndex = type;
			vr = vkAllocateMemory(h.device, &mai, nullptr, &s.nf_staging_memory);
			if (vr != VK_SUCCESS)
				return fail("vkAllocateMemory", static_cast<int>(vr));
			vr = vkBindBufferMemory(h.device, s.nf_staging, s.nf_staging_memory, 0);
			if (vr != VK_SUCCESS)
				return fail("vkBindBufferMemory", static_cast<int>(vr));
			vr = vkMapMemory(h.device, s.nf_staging_memory, 0, VK_WHOLE_SIZE, 0, &s.nf_staging_map);
			if (vr != VK_SUCCESS)
				return fail("vkMapMemory", static_cast<int>(vr));
			VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
			cai.commandPool = s.cmd_pool;
			cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			cai.commandBufferCount = 1;
			vr = vkAllocateCommandBuffers(h.device, &cai, &s.nf_cmd);
			if (vr != VK_SUCCESS)
				return fail("vkAllocateCommandBuffers", static_cast<int>(vr));
			VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
			vr = vkCreateFence(h.device, &fci, nullptr, &s.nf_fence);
			if (vr != VK_SUCCESS)
				return fail("vkCreateFence", static_cast<int>(vr));
			Console.WriteLn("(VR) NearField: two %ux%u eye swapchains (%u + %u images) and a %llu-byte staging buffer created.",
				kNearFieldEdge, kNearFieldEdge, static_cast<unsigned>(s.nf[0].images.size()),
				static_cast<unsigned>(s.nf[1].images.size()), static_cast<unsigned long long>(kBytes));
			return true;
		}


		void LogNearFieldCost();
		static size_t ControlPart(const decltype(s)::NearFieldControl& c, int i, size_t k)
		{
			return static_cast<size_t>(2 * i) + (c.meshes[k].indices == &c.asset.fixed.indices ? 0u : 1u);
		}
		bool BuildNearFieldLayer(XrCompositionLayerProjection* layer, XrCompositionLayerProjectionView* views,
			const XrCompositionLayerBaseHeader** layers, u32& layer_count, u32 capacity, XrTime display_time,
			SwapchainWait::Budget& budget)
		{
			const NearField::Hands want = NearField::ProfileHands();
			const u32 ctl_gen = ControlQuads::ModelGeneration();
			if (ctl_gen != s.nf_ctl_generation)
			{
				s.nf_ctl_generation = ctl_gen;
				std::array<std::string, 2> paths{ControlQuads::ModelPath(0), ControlQuads::ModelPath(1)};
				for (int i = 0; i < 2; i++)
				{
					const bool mirror = NearField::SlotModelMirrored(i, paths[0], paths[1]);
					if (paths[i] == s.nf_ctl[i].path && mirror == s.nf_ctl[i].mirror)
						continue;
					const bool was_loaded = (s.nf_ctl[i].model == NearField::ControlModel::Loaded);
					s.nf_ctl[i] = {};
					s.nf_ctl[i].path = paths[i];
					s.nf_ctl[i].mirror = mirror;
					if (was_loaded)
						RebuildNearFieldGpu();
				}
			}
			std::array<ControlQuads::Slot, 2> ctl_q{};
			std::array<NearField::ControlModel, 2> ctl_models{};
			std::array<NearField::ControlDraw, 2> ctl_draw{};
			if (!s.nf_ctl[0].path.empty() || !s.nf_ctl[1].path.empty())
			{
				for (int i = 0; i < 2; i++)
				{
					ctl_q[i] = ControlQuads::Get(i);
					if (!s.nf_ctl[i].path.empty())
						BindNearFieldControl(i, ctl_q[i]);
					ctl_models[i] = s.nf_ctl[i].model;
					ctl_draw[i] = NearField::DecideControlDraw(ctl_q[i].active, ctl_models[i]);
				}
			}
			if (!NearField::LayerWanted(want, ctl_models))
			{
				if (s.nf[0].swapchain != XR_NULL_HANDLE || s.nf_staging != VK_NULL_HANDLE)
				{
					DestroyNearField(true);
					Console.WriteLn("(VR) NearField: hands off: the near-field swapchains destroyed.");
				}
				return false;
			}
			const bool any_ctl_loaded = ctl_models[0] == NearField::ControlModel::Loaded || ctl_models[1] == NearField::ControlModel::Loaded;
			bool hands_on = (want != NearField::Hands::Off);
			if (hands_on && s.nf_load_failed == want)
			{
				if (!any_ctl_loaded)
					return false;
				hands_on = false;
			}
			else if (hands_on && (!s.nf_model.Loaded() || s.nf_model.Which() != want))
			{
				std::string err;
				if (!s.nf_model.Load(EmuFolders::Resources, want, &err))
				{
					s.nf_load_failed = want;
					Console.Error("(VR) NearField: hands '%s' did not load (%s); no hands are drawn.", NearField::HandsName(want),
						err.c_str());
					if (!any_ctl_loaded)
						return false;
					hands_on = false;
				}
				else
				{
					Console.WriteLn("(VR) NearField: hands '%s' loaded (%u + %u triangles).", NearField::HandsName(want),
						s.nf_model.Asset(0).TriangleCount(), s.nf_model.Asset(1).TriangleCount());
					RebuildNearFieldGpu();
				}
			}
			if (hands_on && s.nf_model.RefreshGameHands())
			{
				Console.WriteLn("(VR) NearField: hands now left %s, right %s (%u + %u triangles).",
					s.nf_model.UsingGameHand(0) ? "game" : "glove", s.nf_model.UsingGameHand(1) ? "game" : "glove",
					s.nf_model.Asset(0).TriangleCount(), s.nf_model.Asset(1).TriangleCount());
				if (s.nf_pipe != VK_NULL_HANDLE)
				{
					const Internal::VulkanHandles& vh = Internal::GetVulkanHandles();
					if (s.nf_fence_submitted && vkWaitForFences(vh.device, 1, &s.nf_fence, VK_TRUE, ONE_SECOND_NS) != VK_SUCCESS)
						vkQueueWaitIdle(vh.queue);
					DestroyNearFieldGpu(vh.device);
				}
			}
			if (s.nf_calls++ == 0)
				s.nf_window_start = std::chrono::steady_clock::now();
			if (!NearField::Fits(layer_count, capacity, XRSession::GetRuntimeLimits().max_layer_count))
			{
				s.nf_skip_fits++;
				return false;
			}

			XrViewLocateInfo vli = {XR_TYPE_VIEW_LOCATE_INFO};
			vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
			vli.displayTime = display_time;
			vli.space = XRSession::GetSpace();
			XrViewState vs = {XR_TYPE_VIEW_STATE};
			XrView xv[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
			u32 vcount = 0;
			if (XR_FAILED(xrLocateViews(XRSession::GetSession(), &vli, &vs, 2, &vcount, xv)) || vcount != 2 ||
				!(vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) || !(vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT))
			{
				s.nf_skip_views++;
				return false;
			}

			const VRInputSnapshot snap = GetInputSnapshot();
			std::array<NearField::LeverSlot, 2> levers{};
			for (int i = 0; i < 2; i++)
			{
				const ControlQuads::Slot q = ControlQuads::Get(i);
				levers[i] = {q.active, q.grabbed, q.t, q.side, q.height, q.forward, q.yaw_deg, q.sweep_deg, q.arm_length,
					q.upright, q.grip_axis, q.grip_roll_deg};
			}
			const NearField::Anchor anchor{s.screen_anchor_x, s.screen_anchor_y, s.screen_anchor_z, s.screen_anchor_yaw};
			const std::array<NearField::JointSet, 2>* nf_joints = NearField::JointsForModel(s.nf_model.Which(), HandTracking::JointsForDraw());
			const std::array<u32, 2> nf_weighted{HandsGltf::WeightedJoints(s.nf_model.Asset(0)), HandsGltf::WeightedJoints(s.nf_model.Asset(1))};
			const std::array<std::string, 2> nf_profiles = HandTracking::CurrentProfiles();
			const std::array<bool, 2> nf_controllers = HandTracking::ControllersInHands(snap, nf_profiles);
			const bool nf_active = snap.actions_active && !snap.stale;
			const std::array<NearField::HandDraw, 2> draw =
				NearField::PlaceHands(snap.hands, nf_active, levers, anchor, nf_joints, nf_weighted, nf_controllers);
			std::array<NearField::Mesh, 2> meshes{};
			using Clock = std::chrono::steady_clock;
			auto ms_between = [](Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
			const auto t0 = Clock::now();
			const size_t mesh_count = hands_on ? s.nf_model.Update(draw, &meshes) : 0;
			std::array<NearField::Mesh, 2 + NearField::kControlParts> all{};
			size_t all_count = 0;
			for (size_t k = 0; k < mesh_count; k++)
				all[all_count++] = meshes[k];
			for (int i = 0; i < 2; i++)
			{
				auto& c = s.nf_ctl[i];
				if (!ctl_draw[i].model)
					continue;
				const NearField::ControlPoseKey key = NearField::MakeControlPoseKey(levers[i], anchor);
				if (key != c.key)
				{
					c.mesh_count = ControlGltf::Pose(c.asset, NearField::LeverSlotFrame(levers[i], anchor), NearField::LeverSlotParams(levers[i]),
						levers[i].t, c.mirror, &c.posed, &c.meshes);
					c.key = key;
					c.uploaded = false;
					s.nf_ctl_poses++;
				}
				for (size_t k = 0; k < c.mesh_count; k++)
					all[all_count++] = c.meshes[k];
			}
			const auto t_skin = Clock::now();
			if (mesh_count != 0)
				s.nf_nohand_since = {};
			else if (hands_on && s.nf_model.Loaded())
			{
				if (s.nf_nohand_since == Clock::time_point{})
					s.nf_nohand_since = t_skin;
				if (t_skin - s.nf_nohand_since >= std::chrono::seconds(10) &&
					(s.nf_nohand_logged == Clock::time_point{} || t_skin - s.nf_nohand_logged >= std::chrono::seconds(10)))
				{
					s.nf_nohand_logged = t_skin;
					std::array<const char*, 2> why{};
					for (int i = 0; i < 2; i++)
						why[i] = NearField::NoDrawReason(snap.hands[i], nf_active, nf_controllers[i],
							nf_joints ? &(*nf_joints)[i] : nullptr, nf_weighted[i], levers[i].active && levers[i].grabbed);
					Console.WriteLn("%s", NearField::NoHandLine(s.nf_model.Which(), nf_profiles, why).c_str());
				}
			}
			if (all_count == 0)
			{
				if (s.nf_logged != 0)
				{
					LogNearFieldCost();
					s.nf_logged = 0;
					Console.WriteLn("(VR) NearField: no hand to draw (no tracked controller, no grabbed lever): no layer.");
				}
				s.nf_calls = s.nf_skip_fits = s.nf_skip_views = 0;
				return false;
			}
			const bool setup_frame = (s.nf_staging == VK_NULL_HANDLE) || (s.nf_pipe == VK_NULL_HANDLE && !s.nf_gpu_failed);
			if (!EnsureNearFieldResources())
				return false;
			const bool gpu = EnsureNearFieldGpu();
			const double setup_ms = setup_frame ? ms_between(t_skin, Clock::now()) : 0.0;
			if (!s.nf_gpu_logged || setup_frame)
			{
				s.nf_gpu_logged = true;
				Console.WriteLn("(VR) NearField: the hands are drawn by the %s (setup %.1f ms, once: not in the cost line).",
					gpu ? "GPU pipeline" : "CPU raster (the fallback)", setup_ms);
			}

			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			bool ready[2] = {false, false};
			for (int e = 0; e < 2; e++)
			{
				auto& c = s.nf[e];
				if (!c.wait_pending)
				{
					XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
					uint32_t index = 0;
					if (XR_FAILED(xrAcquireSwapchainImage(c.swapchain, &ai, &index)))
						continue;
					c.pending_index = index;
					c.wait_pending = true;
				}
				const XrResult wres = BudgetedWait(c.swapchain, budget);
				const SwapchainWait::Action act = SwapchainWait::OnWait(c.wait_failures, wres);
				if (act == SwapchainWait::Action::Reacquire)
					c.wait_pending = false;
				else if (act == SwapchainWait::Action::Lost)
					RecordFrameCall(wres, "xrWaitSwapchainImage (near-field)");
				if (act != SwapchainWait::Action::Use)
					continue;
				c.wait_pending = false;
				ready[e] = true;
			}
			auto release_ready = [&]() {
				for (int e = 0; e < 2; e++)
				{
					if (!ready[e])
						continue;
					XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
					xrReleaseSwapchainImage(s.nf[e].swapchain, &ri);
				}
			};
			if (!ready[0] || !ready[1])
			{
				s.nf_skip_images++;
				release_ready();
				return false;
			}
			if (s.nf_fence_submitted)
			{
				if (vkWaitForFences(h.device, 1, &s.nf_fence, VK_TRUE, ONE_SECOND_NS) != VK_SUCCESS)
				{
					s.nf_skip_fence++;
					release_ready();
					return false;
				}
				vkResetFences(h.device, 1, &s.nf_fence);
				s.nf_fence_submitted = false;
			}
			const auto t_waited = Clock::now();
			VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
			bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			if (vkBeginCommandBuffer(s.nf_cmd, &bi) != VK_SUCCESS)
			{
				release_ready();
				return false;
			}
			constexpr VkDeviceSize kEyeBytes = static_cast<VkDeviceSize>(kNearFieldEdge) * kNearFieldEdge * 4u;
			NearField::EyeView evs[2];
			for (int e = 0; e < 2; e++)
			{
				NearField::EyeView& ev = evs[e];
				ev.orientation = {xv[e].pose.orientation.x, xv[e].pose.orientation.y, xv[e].pose.orientation.z, xv[e].pose.orientation.w};
				ev.position = {xv[e].pose.position.x, xv[e].pose.position.y, xv[e].pose.position.z};
				ev.angle_left = xv[e].fov.angleLeft;
				ev.angle_right = xv[e].fov.angleRight;
				ev.angle_up = xv[e].fov.angleUp;
				ev.angle_down = xv[e].fov.angleDown;
			}
			bool dump_due = false;
			(void)dump_due;
			std::array<u32, 2> ctl_drawn_e0{}, ctl_drawn_e1{};
			std::array<bool, 2> ctl_packed{};
			(void)ctl_drawn_e0;
			(void)ctl_drawn_e1;
			(void)ctl_packed;
			double draw_ms = 0.0, upload_ms = 0.0;
			if (gpu)
			{
				const auto ta = Clock::now();
				for (size_t k = 0; k < mesh_count; k++)
				{
					const bool right = (meshes[k].indices == &s.nf_model.Asset(1).indices);
					NearField::PackGpuVertices(meshes[k], s.nf_vb_map + static_cast<size_t>(right ? s.nf_hand_vertices[0] : 0) * NearField::kGpuVertexFloats);
				}
				for (int i = 0; i < 2; i++)
				{
					auto& c = s.nf_ctl[i];
					if (!ctl_draw[i].model || c.uploaded)
						continue;
					for (size_t k = 0; k < c.mesh_count; k++)
					{
						const NearField::GpuRange& r = s.nf_layout.controls[ControlPart(c, i, k)];
						if (r.vertex_count == c.meshes[k].positions->size() / 3)
							NearField::PackGpuVertices(c.meshes[k], s.nf_vb_map + static_cast<size_t>(r.first_vertex) * NearField::kGpuVertexFloats);
					}
					c.uploaded = true;
					ctl_packed[i] = true;
				}
				const auto tb = Clock::now();
				upload_ms = ms_between(ta, tb);
				if (s.nf_tex_pending)
				{
					for (int i = 0; i < 2; i++)
						ImageBarrier(s.nf_cmd, s.nf_tex[i], VK_IMAGE_LAYOUT_PREINITIALIZED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
							VK_ACCESS_HOST_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_HOST_BIT,
							VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
					s.nf_tex_pending = false;
				}
				for (int e = 0; e < 2; e++)
				{
					NearField::GpuEyeConstants pc;
					if (!NearField::MakeGpuEyeConstants(evs[e], &pc))
						pc = {};
					VkClearValue cv[2] = {};
					cv[0].color = {{0.0f, 0.0f, 0.0f, 0.0f}};
					cv[1].depthStencil = {0.0f, 0};
					VkRenderPassBeginInfo rpbi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
					rpbi.renderPass = s.nf_rp;
					rpbi.framebuffer = s.nf[e].fbs[s.nf[e].pending_index];
					rpbi.renderArea = {{0, 0}, {kNearFieldEdge, kNearFieldEdge}};
					rpbi.clearValueCount = 2;
					rpbi.pClearValues = cv;
					vkCmdBeginRenderPass(s.nf_cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
					vkCmdBindPipeline(s.nf_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.nf_pipe);
					const VkViewport vp = {0.0f, 0.0f, static_cast<float>(kNearFieldEdge), static_cast<float>(kNearFieldEdge), 0.0f, 1.0f};
					const VkRect2D sc = {{0, 0}, {kNearFieldEdge, kNearFieldEdge}};
					vkCmdSetViewport(s.nf_cmd, 0, 1, &vp);
					vkCmdSetScissor(s.nf_cmd, 0, 1, &sc);
					const VkDeviceSize vb_offset = 0;
					vkCmdBindVertexBuffers(s.nf_cmd, 0, 1, &s.nf_vb, &vb_offset);
					vkCmdBindIndexBuffer(s.nf_cmd, s.nf_ib, 0, VK_INDEX_TYPE_UINT32);
					vkCmdPushConstants(s.nf_cmd, s.nf_pl, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);
					for (size_t k = 0; k < mesh_count; k++)
					{
						const bool right = (meshes[k].indices == &s.nf_model.Asset(1).indices);
						vkCmdBindDescriptorSets(s.nf_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.nf_pl, 0, 1, &s.nf_dset[right ? 1 : 0], 0, nullptr);
						vkCmdDrawIndexed(s.nf_cmd, s.nf_hand_indices[right ? 1 : 0], 1, right ? s.nf_hand_indices[0] : 0,
							static_cast<s32>(right ? s.nf_hand_vertices[0] : 0), 0);
					}
					for (int i = 0; i < 2; i++)
					{
						const auto& c = s.nf_ctl[i];
						if (!ctl_draw[i].model)
							continue;
						for (size_t k = 0; k < c.mesh_count; k++)
						{
							const NearField::GpuRange& r = s.nf_layout.controls[ControlPart(c, i, k)];
							if (r.index_count == 0 || r.vertex_count != c.meshes[k].positions->size() / 3)
								continue;
							vkCmdBindDescriptorSets(s.nf_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.nf_pl, 0, 1, &s.nf_dset[0], 0, nullptr);
							vkCmdDrawIndexed(s.nf_cmd, r.index_count, 1, r.first_index, static_cast<s32>(r.first_vertex), 0);
							(e == 0 ? ctl_drawn_e0 : ctl_drawn_e1)[i]++;
						}
					}
					vkCmdEndRenderPass(s.nf_cmd);
				}
				draw_ms = ms_between(tb, Clock::now());
			}
			else
			{
				for (int e = 0; e < 2; e++)
				{
					const NearField::RasterStats st =
						NearField::Raster(evs[e], kNearFieldEdge, kNearFieldEdge, all.data(), all_count, &s.nf_pixels, &s.nf_depth);
					draw_ms += st.clear_ms + st.draw_ms;
					const auto tu = Clock::now();
					if (s.swapchain_rung == XRSwapchainFormat::Rung::BlitSwizzle)
					{
						for (u32& p : s.nf_pixels)
							p = XRSwapchainFormat::SwapRedBlue(p);
					}
					const VkDeviceSize offset = kEyeBytes * static_cast<VkDeviceSize>(e);
					std::memcpy(static_cast<u8*>(s.nf_staging_map) + offset, s.nf_pixels.data(), static_cast<size_t>(kEyeBytes));
					const VkImage dst = s.nf[e].images[s.nf[e].pending_index].image;
					ImageBarrier(s.nf_cmd, dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
						VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
						VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
					VkBufferImageCopy region = {};
					region.bufferOffset = offset;
					region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
					region.imageExtent = {kNearFieldEdge, kNearFieldEdge, 1};
					vkCmdCopyBufferToImage(s.nf_cmd, s.nf_staging, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
					ImageBarrier(s.nf_cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
						VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
						VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
					upload_ms += ms_between(tu, Clock::now());
				}
			}
			for (int e = 0; e < 2; e++)
			{
				XrCompositionLayerProjectionView& pv = views[e];
				pv.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
				pv.next = nullptr;
				pv.pose = xv[e].pose;
				pv.fov = xv[e].fov;
				pv.subImage.swapchain = s.nf[e].swapchain;
				pv.subImage.imageRect = {{0, 0}, {static_cast<s32>(kNearFieldEdge), static_cast<s32>(kNearFieldEdge)}};
				pv.subImage.imageArrayIndex = 0;
			}
			const auto t_submit = Clock::now();
			bool submitted = false;
			if (vkEndCommandBuffer(s.nf_cmd) == VK_SUCCESS)
			{
				VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
				si.commandBufferCount = 1;
				si.pCommandBuffers = &s.nf_cmd;
				submitted = (vkQueueSubmit(h.queue, 1, &si, s.nf_fence) == VK_SUCCESS);
				s.nf_fence_submitted = submitted;
			}
			release_ready();
			const auto t_end = Clock::now();
			const double ms = ms_between(t0, t_end);
			if (!submitted)
				return false;

			layer->type = XR_TYPE_COMPOSITION_LAYER_PROJECTION;
			layer->next = nullptr;
			layer->layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
			layer->space = XRSession::GetSpace();
			layer->viewCount = 2;
			layer->views = views;
			layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(layer);

			if (s.nf_logged != 1 || s.nf_layers_logged != layer_count)
			{
				s.nf_logged = 1;
				s.nf_layers_logged = layer_count;
				Console.WriteLn("(VR) NearField: layers=%u, the near-field layer last (hands %s%s / %s%s; capacity %u, runtime max %u).",
					layer_count, draw[0].draw ? "L" : "-", draw[0].on_lever ? " on lever" : "", draw[1].draw ? "R" : "-",
					draw[1].on_lever ? " on lever" : "", capacity, XRSession::GetRuntimeLimits().max_layer_count);
			}
			const double wait_ms = ms_between(t_skin, t_waited) - setup_ms;
			const double frame_ms = ms - setup_ms;
			s.nf_frames++;
			s.nf_ms_sum += frame_ms;
			s.nf_ms_max = std::max(s.nf_ms_max, frame_ms);
			s.nf_work_max = std::max(s.nf_work_max, frame_ms - wait_ms);
			s.nf_wait_sum += wait_ms;
			s.nf_skin_sum += ms_between(t0, t_skin);
			s.nf_draw_sum += draw_ms;
			s.nf_upload_sum += upload_ms;
			s.nf_submit_sum += ms_between(t_submit, t_end);
			if (s.nf_frames == 300)
				LogNearFieldCost();
			return true;
		}

		void LogNearFieldCost()
		{
			if (s.nf_frames > 0)
			{
				const double n = s.nf_frames;
				const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.nf_window_start).count();
				Console.WriteLn("(VR) NearField cost (%s): %.2f ms mean, %.2f ms max per frame over %u frames (pose, skin, two %u px eyes, upload); "
								"waits %.2f, pose+skin %.2f, draw %.2f, upload %.2f, submit %.2f ms mean, %.2f ms max without the waits; "
								"drawn %u of %u XR frames in %.2f s (%.1f Hz drawn, %.1f Hz XR); skipped: no slot %u, views %u, images %u, fence %u.",
					s.nf_pipe != VK_NULL_HANDLE ? "GPU" : "CPU", s.nf_ms_sum / n, s.nf_ms_max, s.nf_frames, kNearFieldEdge,
					s.nf_wait_sum / n, s.nf_skin_sum / n, s.nf_draw_sum / n, s.nf_upload_sum / n, s.nf_submit_sum / n, s.nf_work_max,
					s.nf_frames, s.nf_calls, secs, secs > 0 ? n / secs : 0.0, secs > 0 ? s.nf_calls / secs : 0.0, s.nf_skip_fits,
					s.nf_skip_views, s.nf_skip_images, s.nf_skip_fence);
			}
			s.nf_frames = 0;
			s.nf_ms_sum = s.nf_ms_max = s.nf_work_max = 0.0;
			s.nf_wait_sum = s.nf_skin_sum = s.nf_draw_sum = s.nf_upload_sum = s.nf_submit_sum = 0.0;
			s.nf_calls = s.nf_skip_fits = s.nf_skip_views = s.nf_skip_images = s.nf_skip_fence = 0;
		}

		void DestroyUiPanel(bool xr_calls)
		{
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			if (h.IsValid())
			{
				if (s.ui.fence != VK_NULL_HANDLE && s.ui.fence_submitted &&
					vkWaitForFences(h.device, 1, &s.ui.fence, VK_TRUE, ONE_SECOND_NS) != VK_SUCCESS)
					vkQueueWaitIdle(h.queue);
				if (s.ui.fence != VK_NULL_HANDLE)
					vkDestroyFence(h.device, s.ui.fence, nullptr);
				if (s.ui.cmd != VK_NULL_HANDLE && s.cmd_pool != VK_NULL_HANDLE)
					vkFreeCommandBuffers(h.device, s.cmd_pool, 1, &s.ui.cmd);
			}
			if (s.ui.swapchain != XR_NULL_HANDLE && xr_calls)
				xrDestroySwapchain(s.ui.swapchain);
			s.ui = {};
			s.ui_state = {};
			s.ui_source = nullptr;
			s.ui_wants_pixels = false;
			s.ui_nav = {};
			s.ui_open_logged = false;
			UiPanel::SetOwnsInput(false);
			XRInput::NoteUiOpen(false);
			ImGuiManager::SetVRPanelLayout(false);
			s.ui_last_time = 0;
			s.ui_layers_logged = s.ui_panel_logged = s.ui_strip_logged = -1;
			UiPanel::ResetOsd();
		}

		bool UploadUiPattern(const Internal::VulkanHandles& h, VkImage dst)
		{
			std::vector<u32> px;
			UiPanel::TestPattern(px);
			if (s.swapchain_rung == XRSwapchainFormat::Rung::BlitSwizzle)
			{
				for (u32& p : px)
					p = XRSwapchainFormat::SwapRedBlue(p);
			}
			const VkDeviceSize bytes = static_cast<VkDeviceSize>(px.size()) * 4u;
			VkBuffer buf = VK_NULL_HANDLE;
			VkDeviceMemory mem = VK_NULL_HANDLE;
			VkCommandBuffer cmd = VK_NULL_HANDLE;
			VkFence fence = VK_NULL_HANDLE;
			bool submitted = false, done = false;
			do
			{
				VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
				bci.size = bytes;
				bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
				bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
				if (vkCreateBuffer(h.device, &bci, nullptr, &buf) != VK_SUCCESS)
					break;
				VkMemoryRequirements mr = {};
				vkGetBufferMemoryRequirements(h.device, buf, &mr);
				VkPhysicalDeviceMemoryProperties mp = {};
				vkGetPhysicalDeviceMemoryProperties(h.physical_device, &mp);
				constexpr VkMemoryPropertyFlags kWant = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
				u32 type = UINT32_MAX;
				for (u32 i = 0; i < mp.memoryTypeCount && type == UINT32_MAX; i++)
				{
					if ((mr.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & kWant) == kWant)
						type = i;
				}
				if (type == UINT32_MAX)
					break;
				VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
				mai.allocationSize = mr.size;
				mai.memoryTypeIndex = type;
				if (vkAllocateMemory(h.device, &mai, nullptr, &mem) != VK_SUCCESS ||
					vkBindBufferMemory(h.device, buf, mem, 0) != VK_SUCCESS)
					break;
				void* map = nullptr;
				if (vkMapMemory(h.device, mem, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS)
					break;
				std::memcpy(map, px.data(), static_cast<size_t>(bytes));
				vkUnmapMemory(h.device, mem);

				VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
				cai.commandPool = s.cmd_pool;
				cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
				cai.commandBufferCount = 1;
				if (vkAllocateCommandBuffers(h.device, &cai, &cmd) != VK_SUCCESS)
				{
					cmd = VK_NULL_HANDLE;
					break;
				}
				VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
				bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
				if (vkBeginCommandBuffer(cmd, &bi) != VK_SUCCESS)
					break;
				ImageBarrier(cmd, dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
					VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
				VkBufferImageCopy region = {};
				region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				region.imageExtent = {UiPanel::kTextureWidth, UiPanel::kTextureHeight, 1};
				vkCmdCopyBufferToImage(cmd, buf, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
				ImageBarrier(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
					VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
					VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
				if (vkEndCommandBuffer(cmd) != VK_SUCCESS)
					break;
				VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
				if (vkCreateFence(h.device, &fci, nullptr, &fence) != VK_SUCCESS)
				{
					fence = VK_NULL_HANDLE;
					break;
				}
				VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
				si.commandBufferCount = 1;
				si.pCommandBuffers = &cmd;
				submitted = (vkQueueSubmit(h.queue, 1, &si, fence) == VK_SUCCESS);
				if (submitted)
					done = (vkWaitForFences(h.device, 1, &fence, VK_TRUE, ONE_SECOND_NS) == VK_SUCCESS);
			} while (false);
			if (submitted && !done)
				vkQueueWaitIdle(h.queue);
			if (fence != VK_NULL_HANDLE)
				vkDestroyFence(h.device, fence, nullptr);
			if (cmd != VK_NULL_HANDLE)
				vkFreeCommandBuffers(h.device, s.cmd_pool, 1, &cmd);
			if (buf != VK_NULL_HANDLE)
				vkDestroyBuffer(h.device, buf, nullptr);
			if (mem != VK_NULL_HANDLE)
				vkFreeMemory(h.device, mem, nullptr);
			return done;
		}

		bool CopyUiSource(const Internal::VulkanHandles& h, GSTextureVK* src, VkImage dst)
		{
			const auto warn = [](const char* what, int code) {
				if (!s.ui.warned_copy)
				{
					s.ui.warned_copy = true;
					Console.Warning("(VR) UiPanel: %s (%d); the panel keeps its last image.", what, code);
				}
				return false;
			};
			if (!src || src->GetWidth() != static_cast<int>(UiPanel::kTextureWidth) ||
				src->GetHeight() != static_cast<int>(UiPanel::kTextureHeight))
				return warn("panel source missing or the wrong size", 0);
			if (s.ui.cmd == VK_NULL_HANDLE)
			{
				VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
				cai.commandPool = s.cmd_pool;
				cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
				cai.commandBufferCount = 1;
				if (const VkResult r = vkAllocateCommandBuffers(h.device, &cai, &s.ui.cmd); r != VK_SUCCESS)
				{
					s.ui.cmd = VK_NULL_HANDLE;
					return warn("vkAllocateCommandBuffers", static_cast<int>(r));
				}
			}
			if (s.ui.fence == VK_NULL_HANDLE)
			{
				VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
				if (const VkResult r = vkCreateFence(h.device, &fci, nullptr, &s.ui.fence); r != VK_SUCCESS)
				{
					s.ui.fence = VK_NULL_HANDLE;
					return warn("vkCreateFence", static_cast<int>(r));
				}
			}
			if (s.ui.fence_submitted)
			{
				if (const VkResult r = vkWaitForFences(h.device, 1, &s.ui.fence, VK_TRUE, ONE_SECOND_NS); r != VK_SUCCESS)
					return warn("the previous panel copy did not finish", static_cast<int>(r));
				vkResetFences(h.device, 1, &s.ui.fence);
				s.ui.fence_submitted = false;
			}
			VkCommandBuffer cmd = s.ui.cmd;
			VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
			bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			if (const VkResult r = vkBeginCommandBuffer(cmd, &bi); r != VK_SUCCESS)
				return warn("vkBeginCommandBuffer", static_cast<int>(r));
			src->TransitionToLayout(cmd, GSTextureVK::Layout::TransferSrc);
			ImageBarrier(cmd, dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
			const s32 w = static_cast<s32>(UiPanel::kTextureWidth), hgt = static_cast<s32>(UiPanel::kTextureHeight);
			if (s.swapchain_rung == XRSwapchainFormat::Rung::BlitSwizzle)
			{
				VkImageBlit blit = {};
				blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				blit.srcOffsets[1] = {w, hgt, 1};
				blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				blit.dstOffsets[1] = {w, hgt, 1};
				vkCmdBlitImage(cmd, src->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					1, &blit, VK_FILTER_NEAREST);
			}
			else
			{
				VkImageCopy region = {};
				region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				region.extent = {UiPanel::kTextureWidth, UiPanel::kTextureHeight, 1};
				vkCmdCopyImage(cmd, src->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					1, &region);
			}
			ImageBarrier(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
			if (const VkResult r = vkEndCommandBuffer(cmd); r != VK_SUCCESS)
				return warn("vkEndCommandBuffer", static_cast<int>(r));
			VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
			si.commandBufferCount = 1;
			si.pCommandBuffers = &cmd;
			if (const VkResult r = vkQueueSubmit(h.queue, 1, &si, s.ui.fence); r != VK_SUCCESS)
				return warn("vkQueueSubmit", static_cast<int>(r));
			s.ui.fence_submitted = true;
			return true;
		}

		bool EnsureUiPanel(SwapchainWait::Budget& budget)
		{
			if (s.ui.failed)
				return false;
			if (!s.ui_imgui && s.ui.ever_released)
				return true;
			if (s.ui_imgui && s.ui_source == nullptr)
				return s.ui.ever_released;
			const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
			if (!h.IsValid() || s.cmd_pool == VK_NULL_HANDLE)
				return false;
			const auto fail = [](const char* what, int code) {
				s.ui.failed = true;
				Console.Error("(VR) UiPanel: %s failed (%d); no UI panel this session.", what, code);
				return false;
			};
			if (s.ui.swapchain == XR_NULL_HANDLE)
			{
				XrSwapchainCreateInfo ci = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
				ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
				ci.format = static_cast<int64_t>(s.swapchain_format);
				ci.sampleCount = 1;
				ci.width = UiPanel::kTextureWidth;
				ci.height = UiPanel::kTextureHeight;
				ci.faceCount = 1;
				ci.arraySize = 1;
				ci.mipCount = 1;
				const XrResult res = xrCreateSwapchain(XRSession::GetSession(), &ci, &s.ui.swapchain);
				if (XR_FAILED(res))
				{
					s.ui.swapchain = XR_NULL_HANDLE;
					return fail("xrCreateSwapchain", static_cast<int>(res));
				}
				uint32_t count = 0;
				if (!CheckXR(xrEnumerateSwapchainImages(s.ui.swapchain, 0, &count, nullptr), "xrEnumerateSwapchainImages (ui)") ||
					count == 0)
					return fail("xrEnumerateSwapchainImages", 0);
				s.ui.images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
				if (!CheckXR(xrEnumerateSwapchainImages(s.ui.swapchain, count, &count,
								 reinterpret_cast<XrSwapchainImageBaseHeader*>(s.ui.images.data())),
						"xrEnumerateSwapchainImages (ui)"))
					return fail("xrEnumerateSwapchainImages", 0);
				Console.WriteLn("(VR) UiPanel: swapchain created (%ux%u, %u images, source %s).", UiPanel::kTextureWidth,
					UiPanel::kTextureHeight, count, s.ui_imgui ? "the emulator's ImGui" : "the test pattern");
			}
			uint32_t index = 0;
			if (s.ui.wait_pending)
			{
				index = s.ui.pending_index;
			}
			else
			{
				XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
				if (XR_FAILED(xrAcquireSwapchainImage(s.ui.swapchain, &ai, &index)))
					return s.ui.ever_released;
				s.ui.pending_index = index;
				s.ui.wait_pending = true;
			}
			const XrResult wres = BudgetedWait(s.ui.swapchain, budget);
			const SwapchainWait::Action act = SwapchainWait::OnWait(s.ui.wait_failures, wres);
			if (act == SwapchainWait::Action::Reacquire)
				s.ui.wait_pending = false;
			else if (act == SwapchainWait::Action::Lost)
				RecordFrameCall(wres, "xrWaitSwapchainImage (ui panel)");
			if (act != SwapchainWait::Action::Use)
				return s.ui.ever_released;
			s.ui.wait_pending = false;
			const bool written = s.ui_imgui ? CopyUiSource(h, static_cast<GSTextureVK*>(s.ui_source), s.ui.images[index].image) :
											  UploadUiPattern(h, s.ui.images[index].image);
			XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
			const XrResult rres = xrReleaseSwapchainImage(s.ui.swapchain, &ri);
			if (XR_FAILED(rres))
				return fail("xrReleaseSwapchainImage", static_cast<int>(rres));
			if (!written)
			{
				if (!s.ui_imgui)
					return fail("test pattern upload", 0);
				return s.ui.ever_released;
			}
			s.ui.premultiplied = s.ui_imgui;
			if (!s.ui.ever_released)
				Console.WriteLn("(VR) UiPanel: %s.", s.ui_imgui ? "first ImGui frame copied" : "test pattern uploaded");
			s.ui.ever_released = true;
			return true;
		}


		void UiPanelInput()
		{
			ImGuiManager::SetVRPanelLayout(true);
			const bool was_open = FullscreenUI::HasActiveWindow();
			UiPanel::SystemRoute route = UiPanel::RouteSystemEvents(XRInput::TakePadXREvents(), was_open);
			if (s_ui_recentre_requested.exchange(false, std::memory_order_acq_rel))
			{
				route.recentre = true;
				route.replace_panel = was_open;
			}
			if (route.recentre)
			{
				RequestScreenReanchor();
				CameraDriver::RequestRecenter();
				Host::AddKeyedOSDMessage("VRRecenter", "VR recentered (head + screen).", 2.0f);
				Console.WriteLn("(VR) UiPanel: recentre (head + screen)%s.",
					route.replace_panel ? "; the menu stays open and re-places" : "");
			}
			if (route.replace_panel)
				UiPanel::RequestReplace(s.ui_state);
			if (route.close_ui)
				FullscreenUI::CloseVRUi();
			else if (route.open_quick_menu)
				FullscreenUI::OpenVRQuickMenu();
			const bool open = FullscreenUI::HasActiveWindow();
			XRInput::NoteUiOpen(open);
			UiPanel::SetOwnsInput(open);
			if (open != s.ui_open_logged)
			{
				s.ui_open_logged = open;
				Console.WriteLn("(VR) UiPanel: the UI %s the pad.", open ? "owns" : "releases");
			}

			std::vector<UiPanel::NavEdge> edges;
			const PadXRActions::ActionState a = VR::GetPadXRActionState();
			if (open && a.generation != 0 && a.active && !a.stale)
			{
				UiPanel::NavInput in;
				in.select = a.hands[0].menu_select || a.hands[1].menu_select;
				in.back = a.hands[0].menu_back || a.hands[1].menu_back;
				const int hand = (std::fabs(a.hands[1].navigate_x) + std::fabs(a.hands[1].navigate_y) >
									 std::fabs(a.hands[0].navigate_x) + std::fabs(a.hands[0].navigate_y)) ? 1 : 0;
				in.x = a.hands[hand].navigate_x;
				in.y = a.hands[hand].navigate_y;
				UiPanel::NavTick(s.ui_nav, in, edges);
			}
			else
			{
				UiPanel::NavRelease(s.ui_nav, edges);
			}
			static constexpr GenericInputBinding kKey[] = {GenericInputBinding::DPadUp, GenericInputBinding::DPadDown,
				GenericInputBinding::DPadLeft, GenericInputBinding::DPadRight, GenericInputBinding::Cross,
				GenericInputBinding::Circle};
			static_assert(std::size(kKey) == static_cast<size_t>(UiPanel::NavKey::Count));
			for (const UiPanel::NavEdge& e : edges)
				ImGuiManager::ProcessXrNavEvent(kKey[static_cast<size_t>(e.key)], e.down);
		}

		UiPanel::LayerRequest UiPanelTick(const UiPanel::Head& head, XrTime now, SwapchainWait::Budget& budget)
		{
			static const UiPanel::Settings kSettings{};
			const bool want_open = s.ui_imgui ? FullscreenUI::HasActiveWindow() : (VMManager::GetState() == VMState::Paused);
			const float dt = (s.ui_last_time != 0 && now > s.ui_last_time) ?
								 std::min(static_cast<float>(now - s.ui_last_time) * 1.0e-9f, 0.25f) :
								 0.0f;
			s.ui_last_time = now;
			const UiPanel::Event ev = UiPanel::Update(s.ui_state, want_open, head, dt, kSettings);
			if (ev == UiPanel::Event::Opened || ev == UiPanel::Event::Replaced)
			{
				const UiPanel::Pose& p = s.ui_state.panel.pose;
				Console.WriteLn("(VR) UiPanel: %s at (%.2f, %.2f, %.2f) yaw %.1f deg.",
					ev == UiPanel::Event::Opened ? "open" : "re-placed (come-back or recentre)", p.x, p.y, p.z,
					s.ui_state.panel.yaw_rad * (180.0f / 3.14159265f));
				if (ev == UiPanel::Event::Opened && !s.ui_imgui)
					UiPanel::PostOsdMessage("UiPanelTest", 3.0f);
			}
			else if (ev == UiPanel::Event::Closed)
			{
				Console.WriteLn("(VR) UiPanel: close.");
			}
			const bool strip = !s.ui_imgui && UiPanel::StripVisible(true, UiPanel::OsdLiveNow()) && (s.view_space != XR_NULL_HANDLE);
			const bool panel = UiPanel::Visible(s.ui_state);
			if (ev == UiPanel::Event::Closed && s.ui_imgui)
				s.ui.ever_released = false;
			s.ui_wants_pixels = s.ui_imgui && s.ui_state.open;
			UiPanel::LayerRequest rq;
			if ((panel || strip) && EnsureUiPanel(budget))
			{
				rq.panel = panel;
				rq.strip = strip;
			}
			s.ui_source = nullptr;
			return rq;
		}

		u32 BuildUiLayers(XrCompositionLayerQuad* ui_quads, const XrCompositionLayerBaseHeader** layers, u32& layer_count,
			u32 layer_capacity, const UiPanel::LayerPlan& plan)
		{
			u32 n = 0;
			const auto add = [&](const UiPanel::Panel& p, XrSpace space, const UiPanel::Rect& r) {
				if (layer_count >= layer_capacity || n >= UiPanel::kUiLayers)
					return;
				XrCompositionLayerQuad& q = ui_quads[n];
				q.type = XR_TYPE_COMPOSITION_LAYER_QUAD;
				q.next = nullptr;
				q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
							   (s.ui.premultiplied ? 0 : XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT);
				q.space = space;
				q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
				q.subImage = {s.ui.swapchain, {{r.x, r.y}, {r.w, r.h}}, 0};
				q.pose.orientation = {p.pose.qx, p.pose.qy, p.pose.qz, p.pose.qw};
				q.pose.position = {p.pose.x, p.pose.y, p.pose.z};
				q.size = {p.width_m, p.height_m};
				layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&q);
				n++;
			};
			if (!s.ui.ever_released)
				return 0;
			if (plan.panel && UiPanel::Visible(s.ui_state))
				add(s.ui_state.panel, XRSession::GetSpace(), UiPanel::PanelImageRect());
			if (plan.strip && s.view_space != XR_NULL_HANDLE)
				add(UiPanel::PlaceStrip(UiPanel::Settings{}), s.view_space, UiPanel::StripImageRect());
			return n;
		}

		float ComputeAspect(u32 w, u32 h, bool follow_patch_aspect)
		{
			return ScreenAspect::Compute(GSConfig.AspectRatio, w, h, EmuConfig.CurrentCustomAspectRatio, follow_patch_aspect);
		}

		void PacerThreadMain()
		{
			Threading::SetNameOfCurrentThread("VR Pacer");

			const XrSession session = XRSession::GetSession();
			const u64 my_gen = s.pacer_generation.load(std::memory_order_acquire);
			const auto current = [&]() { return s.pacer_generation.load(std::memory_order_acquire) == my_gen; };
			PredictGuard::State predict_guard;
			bool predict_clock = XRSession::HasRuntimeClock();
			{
				char line[160];
				PredictGuard::ModeLine(line, sizeof(line), "player 1", predict_clock);
				Console.WriteLn("%s", line);
			}

			while (!s.pacer_exit.load(std::memory_order_acquire) && current())
			{
				if (!XRSession::IsSessionRunning())
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(20));
					continue;
				}

				if (s.pacer_lost.load(std::memory_order_acquire))
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(100));
					continue;
				}

				XrFrameState fs = {XR_TYPE_FRAME_STATE};
				const s64 wait_call_ns = FrameStatsNowNs();
				const XrResult res = xrWaitFrame(session, nullptr, &fs);
				const s64 wait_return_ns = FrameStatsNowNs();
				if (!current())
					break;
				if (XR_SUCCEEDED(res))
					s.frame_stats.OnWait(wait_call_ns, wait_return_ns, fs.predictedDisplayPeriod);

				if (XR_FAILED(res))
				{
					if (res == XR_ERROR_SESSION_NOT_RUNNING)
						continue;

					if (res == XR_ERROR_INSTANCE_LOST || res == XR_ERROR_SESSION_LOST ||
						res == XR_ERROR_RUNTIME_FAILURE || res == XR_ERROR_HANDLE_INVALID)
					{
						Console.Error("(VR) xrWaitFrame failed terminally (%d) — flagging runtime loss "
									  "(no event will arrive for this).",
							static_cast<int>(res));
						s.pacer_lost.store(true, std::memory_order_release);
						continue;
					}

					if (!s.warned_pacer)
					{
						s.warned_pacer = true;
						Console.Error("(VR) xrWaitFrame failed (%d); pacer parked. Session-loss handling "
									  "arrives via events.",
							static_cast<int>(res));
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(100));
					continue;
				}

				const int64_t predict_now = PredictGuard::Now();
				const int64_t predict_now_xr = predict_clock ? XRSession::RuntimeClockNow() : 0;
				if (PredictGuard::ClockNotice(predict_guard, predict_clock, predict_now_xr, predict_now))
				{
					char line[200];
					PredictGuard::ClockLine(line, sizeof(line), "player 1", predict_guard);
					Console.Warning("%s", line);
				}
				{
					const PredictGuard::Result g = PredictGuard::Take(
						predict_guard, fs.predictedDisplayTime, fs.predictedDisplayPeriod, predict_now, predict_now_xr);
					if (g.log)
					{
						char line[320];
						PredictGuard::Line(line, sizeof(line), "player 1", g, predict_guard);
						Console.Warning("%s", line);
					}
					fs.predictedDisplayTime = g.time;
				}

				std::lock_guard<std::mutex> lock(s.frame_mutex);
				if (!current())
					break;
				s.pending_frame_state = fs;
				s.has_pending_frame = true;
			}

			if (current())
				s.pacer_done.store(true, std::memory_order_release);
		}

		void RecordFrameCall(XrResult res, const char* call)
		{
			if (!s.frame_streak.Record(res) || s.frame_lost.load(std::memory_order_relaxed))
				return;
			Console.Error("(VR) %s failed (%d)%s: treating the session as lost.", call, static_cast<int>(res),
				XRFrameHealth::IsTerminal(res) ? "" : " for too many frames in a row");
			s.frame_lost.store(true, std::memory_order_release);
		}

		bool SettleOwedBegin(XrSession session)
		{
			if (!s.begin_owed)
				return true;

			XrFrameBeginInfo bi = {XR_TYPE_FRAME_BEGIN_INFO};
			const XrResult res = xrBeginFrame(session, &bi);
			RecordFrameCall(res, "xrBeginFrame (owed)");
			if (res == XR_ERROR_SESSION_NOT_RUNNING)
			{
				s.begin_owed = false;
				return true;
			}
			if (XR_FAILED(res))
				return false;

			XRInput::Update(s.begin_owed_display_time);

			XrFrameEndInfo ei = {XR_TYPE_FRAME_END_INFO};
			ei.displayTime = s.begin_owed_display_time;
			ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
			ei.layerCount = 0;
			ei.layers = nullptr;
			xrEndFrame(session, &ei);
			s.frame_stats.OnOwedSettled();
			s.begin_owed = false;
			return true;
		}

		void DrainOnePacedFrameForShutdown()
		{
			XrFrameState fs;
			{
				std::lock_guard<std::mutex> lock(s.frame_mutex);
				if (!s.has_pending_frame)
					return;
				fs = s.pending_frame_state;
				s.has_pending_frame = false;
			}

			if (!XRSession::HasSession())
				return;

			const XrSession session = XRSession::GetSession();
			XrFrameBeginInfo bi = {XR_TYPE_FRAME_BEGIN_INFO};
			if (XR_FAILED(xrBeginFrame(session, &bi)))
				return;

			XrFrameEndInfo ei = {XR_TYPE_FRAME_END_INFO};
			ei.displayTime = fs.predictedDisplayTime;
			ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
			ei.layerCount = 0;
			ei.layers = nullptr;
			xrEndFrame(session, &ei);
		}
	}

	bool Initialize()
	{
		if (s.initialized)
			return true;

		s.screen_anchor_x = 0.0f;
		s.screen_anchor_y = 0.0f;
		s.screen_anchor_z = 0.0f;
		s.screen_anchor_yaw = 0.0f;
		s.screen_anchor_pitch = 0.0f;
		s_reanchor_asker.store(0, std::memory_order_release);
		s_reanchor_requested.store(false, std::memory_order_release);
		s.display_vfov_deg = 0.0f;
		s.display_hfov_deg = 0.0f;
		s.display_hfov_union_deg = 0.0f;
		s.display_fov_attempts = 0;
		for (auto& eye : s.wp_eye_offset)
			eye[0] = eye[1] = eye[2] = 0.0f;
		s.wp_eye_cant_deg = 0.0f;
		s.wp_eye_frames = 0;
		s.wp_st_eyes = 1;
		s.wp_st_shift = s.wp_st_ipd_mm = s.wp_st_dphys = 0.0f;
		for (float& f : s.wp_st_fov)
			f = 0.0f;
		s.wp_views_logged = s.wp_declared_logged = false;
		s.fit_logged = DisplayFit::Fit{};
		DisplayFit::Reset();
		{
			std::lock_guard<std::mutex> lock(s_screen_mutex);
			s_anchor_snapshot.x = s_anchor_snapshot.y = s_anchor_snapshot.z = s_anchor_snapshot.yaw = 0.0f;
			s_anchor_snapshot.generation++;
		}
		s.warned_lever = false;
		s.lever_layers_logged = -1;
		s.lever_screen_logged = 0;
		s.mode_logged = false;
		s.mode_last = ScreenCurve::Mode::Flat;
		s.shape_logged = false;
		s.shape_last_curved = false;
		s.shape_smoother = ScreenCurve::ShapeSmoother{};
		s.blend_tall_min_deg = 1.0e9f;
		s.blend_tall_max_deg = -1.0e9f;
		s.shape_last_source = ScreenCurve::ShapeSource::Setting;
		s.sources_logged = false;
		s.shape_last_layer = ScreenCurve::SettingLayer::Global;
		s.shape_last_profile = static_cast<s32>(0xFF);
		s.arc_clamp_logged = false;
		s.facets_logged = false;
		s.projector_failed = false;
		s.proj_frame_w = 0;
		s.proj_frame_h = 0;

		if (!XRSession::HasSession())
		{
			Console.Error("(VR) Compositor Initialize: no XR session.");
			return false;
		}

		const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
		if (!h.IsValid())
		{
			Console.Error("(VR) Compositor Initialize: Vulkan handles are not valid.");
			return false;
		}

		const XrSession session = XRSession::GetSession();

		uint32_t fmt_count = 0;
		if (!CheckXR(xrEnumerateSwapchainFormats(session, 0, &fmt_count, nullptr), "xrEnumerateSwapchainFormats") ||
			fmt_count == 0)
		{
			return false;
		}
		std::vector<int64_t> formats(fmt_count);
		if (!CheckXR(xrEnumerateSwapchainFormats(session, fmt_count, &fmt_count, formats.data()),
				"xrEnumerateSwapchainFormats"))
		{
			return false;
		}

		std::string offered;
		{
			char name[32];
			for (int64_t f : formats)
			{
				offered += XRSwapchainFormat::FormatName(f, name, sizeof(name));
				offered += ' ';
			}
		}
		const XRSwapchainFormat::Choice pick = XRSwapchainFormat::Choose(formats.data(), formats.size(), false
		);
		if (pick.rung == XRSwapchainFormat::Rung::Unsupported)
		{
			Console.Error("(VR) No offered swapchain format is reachable by a built conversion rung. Offered: %s. "
						  "Reachable: VK_FORMAT_R8G8B8A8_{SRGB,UNORM} (RawCopy), VK_FORMAT_B8G8R8A8_UNORM (BlitSwizzle). %s"
						  "Running flat.",
				offered.c_str(),
				pick.shader_encode_would_help ? "VK_FORMAT_B8G8R8A8_SRGB is offered but needs the ShaderEncode rung, "
												 "which SP0 reserves and does not build. " :
												 "");
			return false;
		}
		s.swapchain_format = static_cast<VkFormat>(pick.format);
		s.swapchain_rung = pick.rung;
		s.swapchain_srgb = pick.srgb;
		{
			char name[32];
			Console.WriteLn("(VR) XR swapchain format: %s via %s (%s; offered: %s).",
				SwapchainFormatName(name, sizeof(name)), XRSwapchainFormat::RungName(pick.rung),
				pick.srgb ? "sRGB, gamma correct" : "UNORM, brightness may be off", offered.c_str());
		}
		if (!pick.srgb)
		{
			char name[32];
			Console.Warning("(VR) Runtime offers no sRGB swapchain we can reach; using %s. "
							"Brightness/gamma may be off on this runtime.%s",
				SwapchainFormatName(name, sizeof(name)),
				pick.shader_encode_would_help ? " (VK_FORMAT_B8G8R8A8_SRGB is offered; the reserved ShaderEncode "
												 "rung would make it gamma-correct.)" :
												 "");
		}
		if (pick.rung == XRSwapchainFormat::Rung::BlitSwizzle)
			Console.WriteLn("(VR) Channel order differs from the GS target: the frame reaches the swapchain by "
							"vkCmdBlitImage (red/blue swapped in flight); the lever cards are swizzled on the CPU.");

		VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		pci.queueFamilyIndex = h.queue_family;
		if (vkCreateCommandPool(h.device, &pci, nullptr, &s.cmd_pool) != VK_SUCCESS)
		{
			Console.Error("(VR) vkCreateCommandPool failed.");
			s.cmd_pool = VK_NULL_HANDLE;
			return false;
		}

		VkCommandBufferAllocateInfo cbai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		cbai.commandPool = s.cmd_pool;
		cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		cbai.commandBufferCount = NUM_CMD_BUFFERS;
		if (vkAllocateCommandBuffers(h.device, &cbai, s.cmd_buffers) != VK_SUCCESS)
		{
			Console.Error("(VR) vkAllocateCommandBuffers failed.");
			vkDestroyCommandPool(h.device, s.cmd_pool, nullptr);
			s.cmd_pool = VK_NULL_HANDLE;
			return false;
		}

		for (u32 i = 0; i < NUM_CMD_BUFFERS; i++)
		{
			VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
			if (vkCreateFence(h.device, &fci, nullptr, &s.fences[i]) != VK_SUCCESS)
			{
				Console.Error("(VR) vkCreateFence failed.");
				for (u32 j = 0; j < i; j++)
				{
					vkDestroyFence(h.device, s.fences[j], nullptr);
					s.fences[j] = VK_NULL_HANDLE;
				}
				vkFreeCommandBuffers(h.device, s.cmd_pool, NUM_CMD_BUFFERS, s.cmd_buffers);
				vkDestroyCommandPool(h.device, s.cmd_pool, nullptr);
				s.cmd_pool = VK_NULL_HANDLE;
				return false;
			}
			s.fence_submitted[i] = false;
		}

		SessionStartChains();
		s.clamp_rt = nullptr;
		s.warned_clamp = false;
		s.clamp_warned_width = 0;
		s.clamp_warned_height = 0;
		s.clamp_failed_width = 0;
		s.clamp_failed_height = 0;
		s.next_cmd_buffer = 0;
		s.begin_owed = false;
		s.begin_owed_display_time = 0;

		s.warned_pacer = false;
		s.warned_beginframe = false;
		s.warned_endframe = false;
		s.warned_acquire = false;
		s.warned_wait_timeout = false;
		s.warned_wait_fail = false;
		s.warned_release = false;
		s.warned_lever_release = false;
		s.warned_fence_timeout = false;
		s.warned_swapchain = false;

		s.pacer_generation.fetch_add(1, std::memory_order_acq_rel);
		s.pacer_exit.store(false, std::memory_order_release);
		s.pacer_done.store(false, std::memory_order_release);
		s.pacer_lost.store(false, std::memory_order_release);
		s.frame_lost.store(false, std::memory_order_release);
		s.frame_streak = {};
		s.paced_frames_consumed.store(0, std::memory_order_release);
		{
			std::lock_guard<std::mutex> lock(s.frame_mutex);
			s.has_pending_frame = false;
		}
		{
			XrReferenceSpaceCreateInfo rsci = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
			rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
			rsci.poseInReferenceSpace.orientation.w = 1.0f;
			if (XR_FAILED(xrCreateReferenceSpace(session, &rsci, &s.view_space)))
			{
				s.view_space = XR_NULL_HANDLE;
				Console.Warning("(VR) VIEW reference space creation failed; head-tracked camera will stay inert.");
			}
		}

		s.lag_follower = LagMatch::Follower{};
		s.lag_logged_on = false;
		FrameStatsResetSession();
		{
			const std::vector<std::string>& ext = XRSession::EnabledExtensions();
			const bool cs = std::find(ext.begin(), ext.end(), XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME) != ext.end();
			const bool on = Host::GetBaseBoolSettingValue("VR", VR::SnapTurnFade::kSettingKey, VR::SnapTurnFade::kSettingDefault);
			s.snap_fade_on = cs && on;
			VR::SnapTurnFade::Seat(0).Reset();
			VR::SnapTurnFade::Seat(0).SetCanFade(s.snap_fade_on);
			Console.WriteLn("(VR) SnapTurnFade: seat 1 %s (colour scale %s, setting %s).", s.snap_fade_on ? "fades" : "steps without a fade",
				cs ? "enabled" : "not offered", on ? "on" : "off");
		}
		s.initialized = true;
		s.pacer = std::thread(PacerThreadMain);

		Console.WriteLn("(VR) Compositor initialized (%u copy command buffers; swapchain created on first frame).",
			NUM_CMD_BUFFERS);
		return true;
	}

	void EndOfFrame(GSTexture* current, u32 eye)
	{
		if (!s.initialized)
			return;
		s.present_thread = std::this_thread::get_id();
		struct UiSourceDrop
		{
			~UiSourceDrop() { s.ui_source = nullptr; }
		} ui_source_drop;

		{
			const s64 visit_ns = FrameStatsNowNs();
			s.frame_stats.OnGsFrame(visit_ns);
			XRFrameStats::Line line;
			if (s.frame_stats.TakeLine(visit_ns, line) && XRSession::IsSessionRunning())
			{
				char buf[512];
				XRFrameStats::Format(line, buf, sizeof(buf));
				Console.WriteLn("%s", buf);
			}
		}

		XRInput::HeadsetPadSessionGate(XRSession::IsSessionRunning());
		if (s.begin_owed)
		{
			if (XRSession::IsSessionRunning())
				SettleOwedBegin(XRSession::GetSession());
			else
				s.begin_owed = false;
			return;
		}

		XrFrameState fs = {XR_TYPE_FRAME_STATE};
		{
			std::lock_guard<std::mutex> lock(s.frame_mutex);
			if (!s.has_pending_frame)
			{
				s.frame_stats.OnNoFrameState();
				return;
			}
			fs = s.pending_frame_state;
			s.has_pending_frame = false;
		}
		s.paced_frames_consumed.fetch_add(1, std::memory_order_relaxed);

		if (!XRSession::IsSessionRunning())
			return;

		const XrSession session = XRSession::GetSession();

		XrFrameBeginInfo bi = {XR_TYPE_FRAME_BEGIN_INFO};
		XrResult res;
		s.frame_stats.OnBeginCall(FrameStatsNowNs());
		{
			res = xrBeginFrame(session, &bi);
		}
		{
			const s64 begin_return_ns = FrameStatsNowNs();
			s.frame_stats.OnBeginReturn(begin_return_ns, fs.predictedDisplayTime, FrameStatsXrNowNs(begin_return_ns));
		}
		RecordFrameCall(res, "xrBeginFrame");
		if (XR_FAILED(res))
		{
			if (res == XR_ERROR_SESSION_NOT_RUNNING)
				return;
			if (!s.warned_beginframe)
			{
				s.warned_beginframe = true;
				Console.Error("(VR) xrBeginFrame failed (%d); will retry the begin/end pairing.", static_cast<int>(res));
			}
			s.begin_owed = true;
			s.begin_owed_display_time = fs.predictedDisplayTime;
			return;
		}

		XRInput::Update(fs.predictedDisplayTime);
		UiPanelInput();

		UiPanel::Head ui_head;
		if (s.view_space != XR_NULL_HANDLE)
		{
			XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
			if (XR_SUCCEEDED(xrLocateSpace(s.view_space, XRSession::GetSpace(), fs.predictedDisplayTime, &loc)) &&
				(loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
			{
				ui_head.pose = {loc.pose.orientation.x, loc.pose.orientation.y, loc.pose.orientation.z,
					loc.pose.orientation.w, 0.0f, 0.0f, 0.0f};
				if (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)
				{
					ui_head.pose.x = loc.pose.position.x;
					ui_head.pose.y = loc.pose.position.y;
					ui_head.pose.z = loc.pose.position.z;
				}
				ui_head.valid = true;
				HeadPose::Snapshot p;
				p.orientation_x = loc.pose.orientation.x;
				p.orientation_y = loc.pose.orientation.y;
				p.orientation_z = loc.pose.orientation.z;
				p.orientation_w = loc.pose.orientation.w;
				if (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)
				{
					p.position_x = loc.pose.position.x;
					p.position_y = loc.pose.position.y;
					p.position_z = loc.pose.position.z;
				}
				p.valid = true;
				HeadPose::Publish(p);
				s.lag_follower.OnHead(fs.predictedDisplayTime,
					LagMatch::Quat{loc.pose.orientation.x, loc.pose.orientation.y, loc.pose.orientation.z, loc.pose.orientation.w});
			}
			else
			{
				HeadPose::Invalidate();
				s.lag_follower.OnHeadLost();
			}
		}

		if (XRSession::ConsumeLocalSpaceChange(fs.predictedDisplayTime))
		{
			Console.WriteLn("(VR) Runtime recenter took effect: head-look re-baselined.");
			CameraDriver::RequestRecenter();
		}

		if (s.display_vfov_deg <= 0.0f && s.view_space != XR_NULL_HANDLE && s.display_fov_attempts < 120)
		{
			s.display_fov_attempts++;
			XrViewLocateInfo vli = {XR_TYPE_VIEW_LOCATE_INFO};
			vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
			vli.displayTime = fs.predictedDisplayTime;
			vli.space = s.view_space;
			XrViewState vs = {XR_TYPE_VIEW_STATE};
			XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
			u32 count = 0;
			if (XR_SUCCEEDED(xrLocateViews(XRSession::GetSession(), &vli, &vs, 2, &count, views)) && count == 2)
			{
				float v = 0.0f, h = 0.0f, left = 0.0f, right = 0.0f;
				for (const XrView& view : views)
				{
					v = std::max(v, (view.fov.angleUp - view.fov.angleDown) * (180.0f / 3.14159265358979323846f));
					h = std::max(h, (view.fov.angleRight - view.fov.angleLeft) * (180.0f / 3.14159265358979323846f));
					left = std::min(left, view.fov.angleLeft);
					right = std::max(right, view.fov.angleRight);
				}
				if (v > 0.0f && std::isfinite(v))
				{
					s.display_vfov_deg = v;
					s.display_hfov_deg = h;
					s.display_hfov_union_deg = (right - left) * (180.0f / 3.14159265358979323846f);
					Console.WriteLn("(VR) Display: %.1f x %.1f deg per eye (%s).", h, v,
						v < DisplayFit::kTightVerticalFovDeg ? "TIGHT: the screen and head angles are fitted to it" :
															  "headset: no display fit");
					if (DisplayFit::LaunchedAsGlasses() != (v < DisplayFit::kTightVerticalFovDeg))
					{
						if (DisplayFit::LaunchedAsGlasses())
							Console.Warning("(VR) glasses route: launched as glasses (--vr-glasses), but the display is %.1f deg tall, not a "
											"narrow one: world projection is not fitted.", v);
						else
							Console.Warning("(VR) glasses route: the display is %.1f deg tall, a narrow one, but this was not launched as "
											"glasses (launch-vr-session.sh --runtime penguinlens): world projection is not fitted.", v);
					}
				}
			}
			if (s.display_vfov_deg <= 0.0f && s.display_fov_attempts == 120)
				Console.Warning("(VR) Display: the runtime gave no field of view in 120 frames; no display fit.");
		}

		if (VR::WorldProjection::GsActive() && s.view_space != XR_NULL_HANDLE && (s.wp_eye_frames++ % 120) == 0)
		{
			XrViewLocateInfo vli = {XR_TYPE_VIEW_LOCATE_INFO};
			vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
			vli.displayTime = fs.predictedDisplayTime;
			vli.space = s.view_space;
			XrViewState vs = {XR_TYPE_VIEW_STATE};
			XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
			u32 count = 0;
			if (XR_SUCCEEDED(xrLocateViews(XRSession::GetSession(), &vli, &vs, 2, &count, views)) && count == 2 &&
				(vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT))
			{
				constexpr float kDeg = 180.0f / 3.14159265358979323846f;
				float rot[2] = {};
				for (u32 e = 0; e < 2; e++)
				{
					s.wp_eye_offset[e][0] = views[e].pose.position.x;
					s.wp_eye_offset[e][1] = views[e].pose.position.y;
					s.wp_eye_offset[e][2] = views[e].pose.position.z;
					const XrFovf& f = views[e].fov;
					s.wp_eye_fov[e][0] = f.angleLeft * kDeg;
					s.wp_eye_fov[e][1] = f.angleRight * kDeg;
					s.wp_eye_fov[e][2] = f.angleUp * kDeg;
					s.wp_eye_fov[e][3] = f.angleDown * kDeg;
					const XrQuaternionf& q = views[e].pose.orientation;
					rot[e] = VR::WorldProjection::QuatAngleDeg(VR::WorldProjection::Quat{}, VR::WorldProjection::Quat{q.x, q.y, q.z, q.w});
				}
				const XrQuaternionf& a = views[0].pose.orientation;
				const XrQuaternionf& b = views[1].pose.orientation;
				s.wp_eye_cant_deg = VR::WorldProjection::QuatAngleDeg(
					VR::WorldProjection::Quat{a.x, a.y, a.z, a.w}, VR::WorldProjection::Quat{b.x, b.y, b.z, b.w});
				{
					const float late = VR::WorldProjection::LateFovUnionDeg(s.display_hfov_union_deg,
						DisplayFit::LaunchedAsGlasses(), views[0].fov.angleLeft, views[0].fov.angleRight,
						views[1].fov.angleLeft, views[1].fov.angleRight);
					if (late > 0.0f && !(s.display_hfov_union_deg > 0.0f))
					{
						s.display_hfov_union_deg = late;
						Console.WriteLn("(VR) Display: field of view read late by world projection: %.1f deg across both eyes "
										"(the startup read gave none); a profile's `target: screen` uses it.", late);
					}
				}
				if (!s.wp_views_logged)
				{
					s.wp_views_logged = true;
					Console.WriteLn("(VR) wp views (E2): L pos=(%.4f,%.4f,%.4f) rot=%.3f fov=[%.2f,%.2f,%.2f,%.2f] "
									"R pos=(%.4f,%.4f,%.4f) rot=%.3f fov=[%.2f,%.2f,%.2f,%.2f] cant=%.3f deg",
						s.wp_eye_offset[0][0], s.wp_eye_offset[0][1], s.wp_eye_offset[0][2], rot[0], s.wp_eye_fov[0][0],
						s.wp_eye_fov[0][1], s.wp_eye_fov[0][2], s.wp_eye_fov[0][3], s.wp_eye_offset[1][0],
						s.wp_eye_offset[1][1], s.wp_eye_offset[1][2], rot[1], s.wp_eye_fov[1][0], s.wp_eye_fov[1][1],
						s.wp_eye_fov[1][2], s.wp_eye_fov[1][3], s.wp_eye_cant_deg);
				}
			}
		}

		if (s_reanchor_requested.load(std::memory_order_acquire) && s.view_space != XR_NULL_HANDLE)
		{
			XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
			const bool located = XR_SUCCEEDED(xrLocateSpace(s.view_space, XRSession::GetSpace(), fs.predictedDisplayTime, &loc));
			HeadPose::Snapshot head;
			head.orientation_x = loc.pose.orientation.x;
			head.orientation_y = loc.pose.orientation.y;
			head.orientation_z = loc.pose.orientation.z;
			head.orientation_w = loc.pose.orientation.w;
			head.position_x = loc.pose.position.x;
			head.position_y = loc.pose.position.y;
			head.position_z = loc.pose.position.z;
			head.valid = located && (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
			bool position_valid = located && (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT);
			ReanchorHead(&head, &position_valid);
			SeatRecenter::Head rh;
			rh.qx = head.orientation_x;
			rh.qy = head.orientation_y;
			rh.qz = head.orientation_z;
			rh.qw = head.orientation_w;
			rh.px = head.position_x;
			rh.py = head.position_y;
			rh.pz = head.position_z;
			rh.orientation_valid = head.valid;
			rh.position_valid = position_valid;
			SeatRecenter::Anchor ra;
			ra.x = s.screen_anchor_x;
			ra.y = s.screen_anchor_y;
			ra.z = s.screen_anchor_z;
			ra.yaw = s.screen_anchor_yaw;
			ra.pitch = s.screen_anchor_pitch;
			if (SeatRecenter::Reanchor(ra, rh, DisplayFit::Get()))
			{
				s.screen_anchor_x = ra.x;
				s.screen_anchor_y = ra.y;
				s.screen_anchor_z = ra.z;
				s.screen_anchor_yaw = ra.yaw;
				s.screen_anchor_pitch = ra.pitch;
				s_reanchor_requested.store(false, std::memory_order_release);
				Console.WriteLn("(VR) Screen re-anchored: pos (%.2f, %.2f, %.2f) yaw %.1f deg pitch %.1f deg.",
					s.screen_anchor_x, s.screen_anchor_y, s.screen_anchor_z,
					s.screen_anchor_yaw * (180.0f / 3.14159265f), s.screen_anchor_pitch * (180.0f / 3.14159265f));
				const int asker = s_reanchor_asker.exchange(0, std::memory_order_acq_rel);
				if (asker != 0)
					Console.WriteLn("(VR) %s", SeatRecenter::FormatLine(1, static_cast<SeatRecenter::Asker>(asker), ra).c_str());
				{
					std::lock_guard<std::mutex> lock(s_screen_mutex);
					s_anchor_snapshot.x = s.screen_anchor_x;
					s_anchor_snapshot.y = s.screen_anchor_y;
					s_anchor_snapshot.z = s.screen_anchor_z;
					s_anchor_snapshot.yaw = s.screen_anchor_yaw;
					s_anchor_snapshot.generation++;
				}
			}
		}

		ScreenParams sp;
		{
			std::lock_guard<std::mutex> lock(s_screen_mutex);
			sp = s_screen_params;
		}
		const CameraDriver::Driving driving = CameraDriver::DrivingNow();
		const s32 profile_packed = s_profile_shape.load(std::memory_order_acquire);
		const s8 profile_code = static_cast<s8>(profile_packed & 0xFF);
		const int profile_scene = ((profile_packed >> 8) & 0xFFFF) - 1;
		const bool profile_from_scene = ((profile_packed >> 30) & 1) != 0;
		const s32 projection_packed = s_projection_shape.load(std::memory_order_acquire);
		const std::optional<ScreenCurve::Shape> profile_shape = (profile_code < 0) ? std::nullopt :
			std::optional<ScreenCurve::Shape>(profile_code ? ScreenCurve::Shape::Curved : ScreenCurve::Shape::Flat);
		const ScreenCurve::ShapeSetting setting = ScreenCurve::ResolveShapeSetting(sp.game_shape, profile_shape, sp.global_shape);
		ScreenCurve::ShapeInputs shape_in;
		shape_in.setting = setting.shape;
		shape_in.setting_layer = setting.layer;
		shape_in.setting_from_scene = profile_from_scene;
		shape_in.scene = sp.profile_scene_label;
		if ((projection_packed & 3) != 0)
		{
			shape_in.projection_fallback = ((projection_packed & 3) == 2) ? ScreenCurve::Shape::Curved : ScreenCurve::Shape::Flat;
			shape_in.projection_override = ((projection_packed >> 8) & 0xFFFF) - 1;
			shape_in.projection_override_shape = (projection_packed & 4) ? ScreenCurve::Shape::Curved : ScreenCurve::Shape::Flat;
		}
		shape_in.head_look_armed = driving.head_look;
		shape_in.world_projection = VR::WorldProjection::GsActive();
		shape_in.lever_armed = driving.lever;
		shape_in.arc_deg = sp.arc_deg;
		shape_in.has_cylinder_ext = XRSession::HasCylinderLayer();
		shape_in.fallback = sp.curve_fallback;
		shape_in.force = sp.force_fallback;
		const ScreenCurve::ShapeDecision shape_decision = ScreenCurve::DecideShape(shape_in);
		const s32 hold_packed = s_shape_hold.load(std::memory_order_acquire);
		const int hold_ms = hold_packed & 0xFFFF;
		ScreenCurve::SmoothInputs smooth_in;
		smooth_in.decided_curved = shape_decision.curved;
		smooth_in.source = shape_decision.source;
		smooth_in.setting_layer = setting.layer;
		smooth_in.player.game_page = sp.game_shape;
		smooth_in.player.global = sp.global_shape;
		smooth_in.host_ns = static_cast<std::int64_t>(
			std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
		smooth_in.predicted_display_ns = static_cast<std::int64_t>(fs.predictedDisplayTime);
		smooth_in.emulator_paused = (VMManager::GetState() == VMState::Paused);
		smooth_in.hold_ns = static_cast<std::int64_t>(hold_ms) * 1000000;
		smooth_in.blend_ns = static_cast<std::int64_t>(ScreenCurve::kShapeBlendMsDefault) * 1000000;
		const ScreenCurve::SmoothStep smooth = ScreenCurve::SmoothFrame(s.shape_smoother, smooth_in);
		const ScreenCurve::DrawnShape drawn = ScreenCurve::DrawnRung(shape_in, smooth);
		{
			const std::string line = ScreenCurve::ShapeSmoothingLine(smooth, shape_decision.curved, shape_decision.source,
				hold_ms, ScreenCurve::kShapeBlendMsDefault);
			if (!line.empty())
				Console.WriteLn("%s", line.c_str());
		}
		const ScreenCurve::Decision decision = drawn.rung;
		const float curved_arc_deg = drawn.arc_deg;
		if (!s.shape_logged || shape_decision.curved != s.shape_last_curved || shape_decision.source != s.shape_last_source ||
			setting.layer != s.shape_last_layer || profile_packed != s.shape_last_profile)
		{
			s.shape_logged = true;
			s.shape_last_curved = shape_decision.curved;
			s.shape_last_source = shape_decision.source;
			s.shape_last_layer = setting.layer;
			s.shape_last_profile = profile_packed;
			Console.WriteLn("(VR) Screen shape: %s (%s; VR/ScreenShape=%s from the %s; profile %s, scene rule %d).",
				shape_decision.curved ? "curved" : "flat", ScreenCurve::ShapeSourceName(shape_decision.source),
				ScreenCurve::ShapeName(setting.shape), ScreenCurve::SettingLayerName(setting.layer),
				profile_shape.has_value() ? ScreenCurve::ShapeName(profile_shape.value()) : "none", profile_scene);
		}
		{
			const u32 sources_key = (shape_decision.curved ? 1u : 0u) | (static_cast<u32>(shape_decision.source) << 1) |
				(shape_in.head_look_armed ? 1u << 4 : 0u) | (shape_in.lever_armed ? 1u << 5 : 0u) |
				(shape_in.world_projection ? 1u << 6 : 0u) | (static_cast<u32>(projection_packed & 0xFFFFFF) << 7);
			const u64 key = (static_cast<u64>(sources_key) << 32) | (static_cast<u64>(static_cast<u32>(profile_packed)) & 0x7FFFFFFFu) |
				(setting.shape == ScreenCurve::Shape::Curved ? (1ull << 31) : 0ull);
			if (!s.sources_logged || key != s.sources_last_key || setting.layer != s.sources_last_layer)
			{
				s.sources_logged = true;
				s.sources_last_key = key;
				s.sources_last_layer = setting.layer;
				Console.WriteLn("%s", ScreenCurve::SourcesLine(shape_in, shape_decision).c_str());
			}
		}
		if (shape_decision.arc_clamped && !s.arc_clamp_logged)
		{
			s.arc_clamp_logged = true;
			Console.WriteLn("(VR) Screen shape: curved with an arc of %.1f deg, under %.0f; the cylinder is drawn %.0f deg wide.",
				sp.arc_deg, ScreenCurve::kCurveThresholdDeg, ScreenCurve::kCurveThresholdDeg);
		}
		ScreenCurve::Mode mode = decision.mode;
		if (mode == ScreenCurve::Mode::Projector && ScreenProjector::Failed())
		{
			ScreenProjector::Shutdown();
			s.projector_failed = true;
			Console.Warning("(VR) Curved screen: the projector gave up (no swapchain); falling to the flat quad for this session.");
		}
		if (mode == ScreenCurve::Mode::Projector && s.projector_failed)
			mode = ScreenCurve::Mode::Flat;
		bool entered_projector = false;
		if (mode == ScreenCurve::Mode::Projector && !ScreenProjector::IsInitialized())
		{
			entered_projector = true;
			if (!ScreenProjector::Initialize(s.swapchain_format, s.swapchain_srgb, sp.projector_supersample, sp.projector_depth))
			{
				entered_projector = false;
				s.projector_failed = true;
				mode = ScreenCurve::Mode::Flat;
				Console.Warning("(VR) Curved screen: the projector could not start; falling to the flat quad for this session.");
			}
		}
		else if (mode != ScreenCurve::Mode::Projector && ScreenProjector::IsInitialized())
		{
			ScreenProjector::Shutdown();
		}
		if (!s.mode_logged || mode != s.mode_last)
		{
			s.mode_logged = true;
			s.mode_last = mode;
			const XRSession::RuntimeLimits& lim = XRSession::GetRuntimeLimits();
			Console.WriteLn("(VR) Curved screen: %s (arc %.0f deg, cylinder layer %s, curveFallback=%s, forceFallback=%s, "
							"fovMutable=%s, maxLayerCount=%u).",
				ScreenCurve::ModeName(mode), sp.arc_deg, XRSession::HasCylinderLayer() ? "advertised" : "not advertised",
				ScreenCurve::FallbackName(sp.curve_fallback), ScreenCurve::ForceName(sp.force_fallback),
				lim.fov_mutable_known ? (lim.fov_mutable ? "true" : "false") : "unknown", lim.max_layer_count);
			if (decision.facets_unavailable && !s.facets_logged)
			{
				s.facets_logged = true;
				Console.Warning("(VR) Curved screen: facets are not available in this core; taking the next rung (%s).",
					ScreenCurve::ModeName(mode));
			}
		}
		const bool projector = (mode == ScreenCurve::Mode::Projector);
		const bool curved = (mode == ScreenCurve::Mode::NativeCylinder);
		const SplitState::Snapshot split_snap = SplitState::Get();

		VR::OneCopyVisit::FrameFacts wp_ff;
		wp_ff.has_frame = current != nullptr;
		wp_ff.array_layers = current ? static_cast<u32>(static_cast<GSTextureVK*>(current)->GetArrayLayers()) : 0u;
		wp_ff.eye = eye;
		wp_ff.mono_eye = MonoEye;
		const bool layered = VR::OneCopyVisit::Run::FrameLayered(wp_ff);
		const bool stereo = VR::OneCopyVisit::Run::FrameStereo(wp_ff);
		SwapchainWait::Budget wait_budget(SwapchainWait::kPresentWaitBudgetNs);
		const VR::WorldProjection::Presented wp_present = VR::WorldProjection::LastPresent();
		const auto wpb_planned = [&](const VR::WorldProjection::VisitPlan& wp_plan, bool wp_render) {
			const VR::OneCopyVisit::PrimeLine wp_pl = VR::OneCopyVisit::Run::StepPrimeLine(s.wp_prime, wp_plan, wp_render);
			if (wp_pl.print)
			{
				u32 wp_waiting = 0;
				for (const auto& c : s.chains)
					wp_waiting += VR::OneCopyVisit::Run::ChainWaitingForPrime(c.wait_pending, c.image) ? 1u : 0u;
				Console.WriteLn("(VR) wp prime: the first declaring frame under the projector since the chains were made: "
								"before=%u primed=%u waiting=%u.", wp_pl.before,
					s.chains[0].image.Primes() + s.chains[1].image.Primes(), wp_waiting);
			}
		};
		bool wpc_to_ring = false;
		const auto wpb_publish_ring = [&]() -> bool
		{
			const VR::OneCopyVisit::RingPublishPlan wp_rp = VR::OneCopyVisit::Run::PlanRingPublish(wp_ff);
			if (wp_rp.publish)
			{
				GSTextureVK* src = static_cast<GSTextureVK*>(current);
				s.proj_frame_w = wp_rp.frame_w;
				s.proj_frame_h = wp_rp.frame_h;
				for (u32 k = 0; k < wp_rp.count; k++)
				{
					const VR::OneCopyVisit::RingSourcePlan& rs = wp_rp.src[k];
					ScreenProjector::Source ps;
					ps.texture = src;
					ps.layer = rs.layer;
					ps.x = rs.x;
					ps.y = rs.y;
					ps.w = rs.w;
					ps.h = rs.h;
					ScreenProjector::Publish(ps, rs.index);
				}
				ScreenProjector::FlushPublish();
			}
			wpc_to_ring = VR::OneCopyVisit::Run::RingPublished(wp_rp);
			return wpc_to_ring;
		};
		struct VisitOps final : ScreenChainOps
		{
			const decltype(wpb_planned)* planned = nullptr;
			const decltype(wpb_publish_ring)* publish_ring = nullptr;
			void Planned(const VR::WorldProjection::VisitPlan& plan, bool render) override { (*planned)(plan, render); }
			bool PublishRing() override { return (*publish_ring)(); }
			bool RingHasSource(u32 index) override { return ScreenProjector::HasSource(index); }
		} wp_ops;
		wp_ops.src = static_cast<GSTextureVK*>(current);
		wp_ops.budget = &wait_budget;
		wp_ops.planned = &wpb_planned;
		wp_ops.publish_ring = &wpb_publish_ring;
		wp_ff.projector = projector;
		wp_ff.entered_projector = entered_projector;
		wp_ff.gs_active = VR::WorldProjection::GsActive();
		wp_ff.should_render = fs.shouldRender;
		wp_ff.frame_w = current ? static_cast<u32>(current->GetWidth()) : 0u;
		wp_ff.frame_h = current ? static_cast<u32>(current->GetHeight()) : 0u;
		wp_ff.split_active = split_snap.split_active;
		wp_ff.split_mode = split_snap.mode;
		wp_ff.split_local_view = split_snap.local_view;
		wp_ff.split_stereo_on = split_snap.stereo_on;
		for (u32 vp = 0; vp < 2; vp++)
		{
			wp_ff.split_rect[vp][0] = split_snap.rect_x[vp];
			wp_ff.split_rect[vp][1] = split_snap.rect_y[vp];
			wp_ff.split_rect[vp][2] = split_snap.rect_w[vp];
			wp_ff.split_rect[vp][3] = split_snap.rect_h[vp];
		}
		wp_ff.present = wp_present;
		for (u32 e = 0; e < 2; e++)
			for (u32 i = 0; i < 3; i++)
				wp_ff.eye_offset[e][i] = s.wp_eye_offset[e][i];
		wp_ff.display_vfov_deg = s.display_vfov_deg;
		const VR::OneCopyVisit::VisitInput wp_in = VR::OneCopyVisit::Run::MakeVisitInput(wp_ff);
		VR::OneCopyVisit::State wp_st = OneCopyState();
		const VR::OneCopyVisit::VisitOutcome wp_out = VR::OneCopyVisit::Run::RunVisit(wp_ops, wp_st, wp_in);
		const VR::WorldProjection::VisitPlan& wp_plan = wp_out.plan;
		const VR::OneCopyVisit::Overlays wp_ov = VR::OneCopyVisit::Run::OverlaysOf(wp_out);

		XrCompositionLayerQuad quads[5] = {{XR_TYPE_COMPOSITION_LAYER_QUAD}, {XR_TYPE_COMPOSITION_LAYER_QUAD},
			{XR_TYPE_COMPOSITION_LAYER_QUAD}, {XR_TYPE_COMPOSITION_LAYER_QUAD}, {XR_TYPE_COMPOSITION_LAYER_QUAD}};
		XrCompositionLayerCylinderKHR cyls[5] = {
			{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR}, {XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR},
			{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR}, {XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR},
			{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR}};
		constexpr u32 kBaseCapacity = 5 + ControlQuads::kSlots + UiPanel::kUiLayers;
		static_assert(kBaseCapacity == 9, "the UI panel's budget assumes 5 screen + 2 lever + 2 UI slots");
		constexpr u32 kPlanCapacity = VrUiPanel::LayerCapacity(5, ControlQuads::kSlots, UiPanel::kUiLayers);
		constexpr u32 kLayerCapacity =
			NearField::LayerCapacity(5, ControlQuads::kSlots, UiPanel::kUiLayers + VrUiPanel::kMaxLayers);
		static_assert(kLayerCapacity <= XR_MIN_COMPOSITION_LAYERS_SUPPORTED,
			"a spec runtime guarantees XR_MIN_COMPOSITION_LAYERS_SUPPORTED (16) and no more");
		XrCompositionLayerQuad vrui_quads[VrUiPanel::kMaxLayers] = {};
		XrCompositionLayerProjection nf_layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
		XrCompositionLayerProjectionView nf_views[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
			{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
		XrCompositionLayerQuad ui_quads[UiPanel::kUiLayers] = {
			{XR_TYPE_COMPOSITION_LAYER_QUAD}, {XR_TYPE_COMPOSITION_LAYER_QUAD}};
		XrCompositionLayerQuad lever_quads[ControlQuads::kSlots] = {
			{XR_TYPE_COMPOSITION_LAYER_QUAD}, {XR_TYPE_COMPOSITION_LAYER_QUAD}};
		const XrCompositionLayerBaseHeader* layers[kLayerCapacity] = {};
		u32 layer_count = 0;
		XrCompositionLayerProjection wp_layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
		XrCompositionLayerProjectionView wp_views[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
			{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
		bool cl_split = false;
		ScreenProjector::Cylinder proj_cyls[5];
		u32 proj_count = 0;
		bool wp_layer_declared = false;
		u32 wp_screen_layers = 0;
		if (wp_ov.screens)
		{
			const bool frame_curved_geometry = curved || projector;
			const bool split_p1_chose_curved = (setting.shape == ScreenCurve::Shape::Curved);
			VR::SplitTier::Inputs split_tier_in;
			split_tier_in.seat = 1;
			split_tier_in.split_active = split_snap.split_active;
			split_tier_in.player1_chose_curved = split_p1_chose_curved;
			split_tier_in.seat_can_curve = frame_curved_geometry;
			const sk_tier split_tier = VR::SplitTier::Choose(split_tier_in);
			{
				static VR::SplitTier::ChangeLog s_split_tier_log;
				if (!split_snap.split_active)
					s_split_tier_log.Reset();
				else if (s_split_tier_log.Changed(1, split_tier, split_p1_chose_curved))
					Console.WriteLn("%s", VR::SplitTier::Line(1, split_tier, split_p1_chose_curved).c_str());
			}
			const bool curved_geometry =
				split_snap.split_active ? VR::SplitTier::DrawsCurved(split_tier) : frame_curved_geometry;
			ScreenCurve::ScreenSizes sizes;
			sizes.curved_distance_m = sp.distance;
			sizes.curved_arc_deg = sp.arc_deg;
			sizes.flat_distance_m = sp.flat_distance;
			sizes.flat_height_m = sp.height;
			const ScreenCurve::ShownSize shown_size = ScreenCurve::SizeOfShape(curved_geometry, curved_arc_deg, sizes);
			const float distance = shown_size.distance_m;
			const float voffset = sp.voffset;
			const float aspect = ComputeAspect(projector ? s.proj_frame_w : s.swapchain_width,
				projector ? s.proj_frame_h : s.swapchain_height, sp.follow_patch_aspect);
			DisplayFit::ScreenPair ref_pair;
			ref_pair.flat.curved = false;
			ref_pair.flat.arc_deg = curved_arc_deg;
			ref_pair.flat.height_m = sp.height;
			ref_pair.flat.distance_m = sp.flat_distance;
			ref_pair.flat.aspect = aspect;
			const float play_arc = (sp.arc_deg >= ScreenCurve::kCurveThresholdDeg) ? sp.arc_deg : ScreenCurve::kCurveThresholdDeg;
			ref_pair.curved = ref_pair.flat;
			ref_pair.curved.curved = true;
			ref_pair.curved.distance_m = sp.distance;
			ref_pair.curved.arc_deg = play_arc;
			ref_pair.drawn_curved_arc_deg = curved_arc_deg;
			const int whole_code = (profile_packed >> 24) & 3;
			const std::optional<ScreenCurve::Shape> profile_whole = (whole_code == 0) ? std::nullopt :
				std::optional<ScreenCurve::Shape>(whole_code == 2 ? ScreenCurve::Shape::Curved : ScreenCurve::Shape::Flat);
			const bool whole_game_curved =
				ScreenCurve::ResolveShapeSetting(sp.game_shape, profile_whole, sp.global_shape).shape == ScreenCurve::Shape::Curved;
			const bool cylinder_drawable = ScreenCurve::Decide(play_arc, shape_in.has_cylinder_ext, shape_in.fallback, shape_in.force,
			                                   shape_in.facets_available).mode != ScreenCurve::Mode::Flat;
			const bool play_curved = split_snap.split_active ?
			                             curved_geometry :
			                             DisplayFit::PlayCurved(driving.configured, whole_game_curved, cylinder_drawable);
			const DisplayFit::FrameFit frame_fit =
				DisplayFit::FrameFitOf(s.display_vfov_deg, ref_pair, sp.fit_fill, curved_geometry, play_curved);
			const DisplayFit::Screen& ref_screen = frame_fit.drawn_reference;
			const DisplayFit::Fit& fit = frame_fit.drawn_fit;
			const DisplayFit::Screen& fitted = frame_fit.drawn_fitted;
			const float height = fitted.height_m;
			const float arc_deg = fitted.arc_deg;
			DisplayFit::Publish(frame_fit.head);
			DisplayFit::WorldTarget world_target{};
			static bool s_glasses_route = false;
			const bool glasses_launch = DisplayFit::GlassesRouteOf(DisplayFit::LaunchedAsGlasses(), frame_fit.head);
			if (glasses_launch || s_glasses_route)
			{
				if (glasses_launch && sp.glasses_world_fit && !split_snap.split_active)
					world_target = DisplayFit::WorldTargetOf(frame_fit, play_curved);
				DisplayFit::PublishWorldTarget(world_target);
				s_glasses_route = world_target.On();
			}
			const bool glasses_route = world_target.On();
			if (frame_fit.head.yaw_scale != s.fit_logged.yaw_scale || frame_fit.head.pitch_scale != s.fit_logged.pitch_scale)
			{
				const DisplayFit::Screen play_fitted = DisplayFit::Apply(frame_fit.play_reference, frame_fit.head);
				if (frame_fit.head.IsIdentity())
					Console.WriteLn("(VR) Display fit: none (the screen fits this display as set).");
				else
					Console.WriteLn("(VR) Display fit: screen %.1f x %.1f deg -> %.1f x %.1f deg (%.0f%% of a %.1f deg tall "
									"display); head angles x%.2f yaw, x%.2f pitch into the profile.",
						DisplayFit::HorizontalDeg(frame_fit.play_reference), DisplayFit::VerticalDeg(frame_fit.play_reference),
						DisplayFit::HorizontalDeg(play_fitted), DisplayFit::VerticalDeg(play_fitted), sp.fit_fill * 100.0f,
						s.display_vfov_deg, 1.0f / frame_fit.head.yaw_scale, 1.0f / frame_fit.head.pitch_scale);
				s.fit_logged = frame_fit.head;
			}
			if (smooth.event == ScreenCurve::SmoothEvent::Taken || smooth.event == ScreenCurve::SmoothEvent::TakenAtOnce)
			{
				s.blend_tall_min_deg = 1.0e9f;
				s.blend_tall_max_deg = -1.0e9f;
			}
			if (ScreenCurve::ChangeEnded(smooth) && !split_snap.split_active)
			{
				const float flat_tall = DisplayFit::VerticalDeg(frame_fit.flat_shown);
				const float curved_tall = DisplayFit::VerticalDeg(frame_fit.curved_shown);
				const float lo = std::min({s.blend_tall_min_deg, flat_tall, curved_tall});
				const float hi = std::max({s.blend_tall_max_deg, flat_tall, curved_tall});
				Console.WriteLn("(VR) Screen change: %s to %s, drawn %.1f to %.1f deg tall through the blend (settled flat %.1f, "
								"curved %.1f; display %.1f deg tall)%s.",
					smooth.committed_curved ? "flat" : "curved", smooth.committed_curved ? "curved" : "flat", lo, hi, flat_tall,
					curved_tall, s.display_vfov_deg,
					(hi > std::max(flat_tall, curved_tall) + 0.05f) ? "; LARGER than both settled screens" : "");
				s.blend_tall_min_deg = 1.0e9f;
				s.blend_tall_max_deg = -1.0e9f;
			}
			const auto to_projector = [&](const XrCompositionLayerCylinderKHR& cyl, XrEyeVisibility vis, int source) {
				if (proj_count >= 5)
					return;
				ScreenProjector::Cylinder& pc = proj_cyls[proj_count++];
				pc.pose = cyl.pose;
				pc.radius = cyl.radius;
				pc.central_angle = cyl.centralAngle;
				pc.aspect_ratio = cyl.aspectRatio;
				pc.eye_mask = VR::OneCopyVisit::Run::ProjectorEyeMask(vis);
				pc.source = source;
			};

			const float ayaw_sin = std::sin(s.screen_anchor_yaw);
			const float ayaw_cos = std::cos(s.screen_anchor_yaw);
			const XrQuaternionf anchor_quat = {
				0.0f, std::sin(s.screen_anchor_yaw * 0.5f), 0.0f, std::cos(s.screen_anchor_yaw * 0.5f)};

			const bool follow = sp.follow_head && (s.view_space != XR_NULL_HANDLE);
			const XrSpace layer_space = follow ? s.view_space : XRSession::GetSpace();
			s.lag_follower.Configure(follow ? sp.lag_ns : 0, sp.lag_axes);
			const std::optional<LagMatch::Quat> lag_q =
				follow ? s.lag_follower.LayerOrientation(fs.predictedDisplayTime) : std::nullopt;
			if (s.lag_follower.On() != s.lag_logged_on)
			{
				s.lag_logged_on = s.lag_follower.On();
				if (s.lag_logged_on)
					Console.WriteLn("(VR) Follow-head screen: held at the head pose %.0f ms back, per game frame, on axes%s%s%s.",
						static_cast<double>(s.lag_follower.LagNs()) / 1.0e6, (sp.lag_axes & LagMatch::AxisYaw) ? " yaw" : "",
						(sp.lag_axes & LagMatch::AxisPitch) ? " pitch" : "", (sp.lag_axes & LagMatch::AxisRoll) ? " roll" : "");
				else
					Console.WriteLn("(VR) Follow-head screen: lag matching off (head-locked).");
			}
			const XrQuaternionf follow_quat = lag_q.has_value() ? XrQuaternionf{lag_q->x, lag_q->y, lag_q->z, lag_q->w} :
			                                                     XrQuaternionf{0.0f, 0.0f, 0.0f, 1.0f};

			const auto make_layer = [&](u32 chain_idx, XrEyeVisibility vis) {
				const XrSwapchainSubImage sub_image = {
					s.chains[chain_idx].swapchain,
					{{0, 0}, {static_cast<s32>(s.swapchain_width), static_cast<s32>(s.swapchain_height)}},
					0};
				if (curved_geometry)
				{
					XrCompositionLayerCylinderKHR& cyl = cyls[projector ? proj_count : layer_count];
					cyl.layerFlags = 0;
					cyl.space = layer_space;
					cyl.eyeVisibility = vis;
					cyl.subImage = sub_image;
					if (follow)
					{
						cyl.pose.orientation = follow_quat;
						cyl.pose.position = {0.0f, voffset, 0.0f};
					}
					else
					{
						cyl.pose.orientation = anchor_quat;
						cyl.pose.position = {s.screen_anchor_x, s.screen_anchor_y + voffset, s.screen_anchor_z};
						if (s.screen_anchor_pitch != 0.0f)
						{
							const DisplayFit::Placement pl = DisplayFit::PlaceAhead(s.screen_anchor_yaw, s.screen_anchor_pitch, distance);
							cyl.pose.orientation = {pl.qx, pl.qy, pl.qz, pl.qw};
						}
					}
					cyl.radius = distance;
					cyl.centralAngle = arc_deg * (3.14159265f / 180.0f);
					cyl.aspectRatio = aspect;
					if (drawn.curvature < 1.0f)
					{
						const ScreenCurve::BlendCylinder bc = ScreenCurve::BlendedCylinder(drawn.curvature, distance, arc_deg,
							sp.flat_distance, frame_fit.blend_flat_height_m, aspect);
						s.blend_tall_min_deg = std::min(s.blend_tall_min_deg, ScreenCurve::BlendTallDeg(bc, aspect));
						s.blend_tall_max_deg = std::max(s.blend_tall_max_deg, ScreenCurve::BlendTallDeg(bc, aspect));
						cyl.radius = bc.radius_m;
						cyl.centralAngle = bc.central_angle_rad;
						if (follow)
						{
							float bx = 0.0f, by = 0.0f, bz = bc.centre_back_m;
							if (lag_q.has_value())
								LagMatch::Rotate(lag_q.value(), bx, by, bz);
							cyl.pose.position = {bx, voffset + by, bz};
						}
						else if (s.screen_anchor_pitch != 0.0f)
						{
							const DisplayFit::Placement back = DisplayFit::PlaceAhead(s.screen_anchor_yaw, s.screen_anchor_pitch, bc.centre_back_m);
							cyl.pose.position = {s.screen_anchor_x - back.dx, s.screen_anchor_y + voffset - back.dy, s.screen_anchor_z - back.dz};
						}
						else
						{
							cyl.pose.position.x += bc.centre_back_m * ayaw_sin;
							cyl.pose.position.z += bc.centre_back_m * ayaw_cos;
						}
					}
					if (projector)
					{
						to_projector(cyl, vis, static_cast<int>(chain_idx));
						return;
					}
					layers[layer_count] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&cyl);
				}
				else
				{
					XrCompositionLayerQuad& quad = quads[layer_count];
					quad.layerFlags = 0;
					quad.space = layer_space;
					quad.eyeVisibility = vis;
					quad.subImage = sub_image;
					if (follow)
					{
						quad.pose.orientation = follow_quat;
						float fx = 0.0f, fy = 0.0f, fz = -distance;
						if (lag_q.has_value())
							LagMatch::Rotate(lag_q.value(), fx, fy, fz);
						quad.pose.position = {fx, voffset + fy, fz};
					}
					else
					{
						quad.pose.orientation = anchor_quat;
						quad.pose.position = {s.screen_anchor_x - distance * ayaw_sin,
							s.screen_anchor_y + voffset,
							s.screen_anchor_z - distance * ayaw_cos};
						if (s.screen_anchor_pitch != 0.0f)
						{
							const DisplayFit::Placement pl = DisplayFit::PlaceAhead(s.screen_anchor_yaw, s.screen_anchor_pitch, distance);
							quad.pose.orientation = {pl.qx, pl.qy, pl.qz, pl.qw};
							quad.pose.position = {s.screen_anchor_x + pl.dx, s.screen_anchor_y + voffset + pl.dy, s.screen_anchor_z + pl.dz};
						}
					}
					quad.size = {height * aspect, height};
					layers[layer_count] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
				}
				layer_count++;
			};

			cl_split = split_snap.split_active;

			const bool wp_mode = wp_plan.wp_on;
			const bool wp_declare = wp_plan.declares;
			wp_layer_declared = wp_declare;

			s_presented_hfov_deg.store(
				DisplayFit::PresentedHfovOf(frame_fit, cl_split, wp_mode, s.display_hfov_union_deg, glasses_route),
				std::memory_order_relaxed);
			const VR::SplitTransition::LayerBuild split_build = VR::SplitTransition::LayerBuildOf(s, projector, ref_screen, fit);
			const auto make_split_layer = [&](u32 chain_idx, XrEyeVisibility vis, int viewport) {
				const VR::SplitTransition::CropPx crop = VR::SplitTransition::SplitLayerCropOf(split_snap, viewport, split_build);
				const s32 rx = crop.x, ry = crop.y, rw = crop.w, rh = crop.h;
				if (!crop.ok)
					return;
				const XrSwapchainSubImage sub_image = {
					s.chains[chain_idx].swapchain, {{rx, ry}, {rw, rh}}, 0};
				const float rect_aspect = static_cast<float>(rw) / static_cast<float>(rh);
				const bool is_local = (viewport == split_snap.local_view);
				const bool focus = (split_snap.mode == 0);
				const float shape_scale = (is_local || !focus) ? 1.0f : split_snap.side_scale;
				const float mirror_width = height * aspect;
				const float local_half_deg = curved_geometry ? (0.5f * arc_deg) :
					(std::atan((0.5f * mirror_width) / distance) * (180.0f / 3.14159265f));
				const float side_half_deg = curved_geometry ? (0.5f * arc_deg * shape_scale) :
					(std::atan((0.5f * mirror_width * shape_scale) / distance) * (180.0f / 3.14159265f));
				float eff_side_deg = split_snap.side_angle_deg;
				if (!is_local)
				{
					const float min_sep = local_half_deg + side_half_deg + 2.0f;
					if (std::fabs(eff_side_deg) < min_sep)
						eff_side_deg = (eff_side_deg < 0.0f) ? -min_sep : min_sep;
				}
				const float extra_yaw = is_local ? 0.0f :
					eff_side_deg * (3.14159265f / 180.0f);
				const float yaw = (follow ? 0.0f : s.screen_anchor_yaw) + extra_yaw;
				const XrQuaternionf vp_quat = {
					0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
				const float ysin = std::sin(yaw);
				const float ycos = std::cos(yaw);
				const float vp_width = mirror_width * shape_scale;
				const float vp_phys_height = vp_width / rect_aspect;
				if (curved_geometry)
				{
					XrCompositionLayerCylinderKHR& cyl = cyls[projector ? proj_count : layer_count];
					cyl.layerFlags = 0;
					cyl.space = layer_space;
					cyl.eyeVisibility = vis;
					cyl.subImage = sub_image;
					cyl.pose.orientation = vp_quat;
					cyl.pose.position = follow ?
						XrVector3f{0.0f, voffset, 0.0f} :
						XrVector3f{s.screen_anchor_x, s.screen_anchor_y + voffset, s.screen_anchor_z};
					if (!follow && s.screen_anchor_pitch != 0.0f)
					{
						const DisplayFit::Placement pl = DisplayFit::PlaceAhead(yaw, s.screen_anchor_pitch, distance);
						cyl.pose.orientation = {pl.qx, pl.qy, pl.qz, pl.qw};
					}
					cyl.radius = distance;
					cyl.centralAngle = arc_deg * (3.14159265f / 180.0f) * shape_scale;
					cyl.aspectRatio = rect_aspect;
					if (projector)
					{
						to_projector(cyl, vis, 2 * viewport + static_cast<int>(chain_idx));
						return;
					}
					layers[layer_count] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&cyl);
				}
				else
				{
					XrCompositionLayerQuad& quad = quads[layer_count];
					quad.layerFlags = 0;
					quad.space = layer_space;
					quad.eyeVisibility = vis;
					quad.subImage = sub_image;
					quad.pose.orientation = vp_quat;
					quad.pose.position = follow ?
						XrVector3f{-distance * ysin, voffset, -distance * ycos} :
						XrVector3f{s.screen_anchor_x - distance * ysin,
							s.screen_anchor_y + voffset,
							s.screen_anchor_z - distance * ycos};
					if (!follow && s.screen_anchor_pitch != 0.0f)
					{
						const DisplayFit::Placement pl = DisplayFit::PlaceAhead(yaw, s.screen_anchor_pitch, distance);
						quad.pose.orientation = {pl.qx, pl.qy, pl.qz, pl.qw};
						quad.pose.position = {s.screen_anchor_x + pl.dx, s.screen_anchor_y + voffset + pl.dy, s.screen_anchor_z + pl.dz};
					}
					quad.size = {vp_width, vp_phys_height};
					layers[layer_count] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
				}
				layer_count++;
			};

			static VR::SplitTransition::Clock s_split_tx_clock;
			static VR::SplitTransition::Choice s_split_tx_choice = VR::SplitTransition::Choose(nullptr, 0.0, 0u);
			if (split_snap.split_active && !s_split_tx_clock.split)
			{
				const std::string tx_kind = Host::GetBaseStringSettingValue("VR", VR::SplitTransition::kKindKey, "");
				const float tx_seconds = Host::GetBaseFloatSettingValue("VR", VR::SplitTransition::kSecondsKey, 0.0f);
				s_split_tx_choice = VR::SplitTransition::Choose(tx_kind.c_str(), tx_seconds, 0u);
				if (!tx_kind.empty())
					Console.WriteLn("(VR) Split transition: %s (%s), %.2f s%s.", s_split_tx_choice.sk.kind->name,
						s_split_tx_choice.sk.reason, s_split_tx_choice.duration_s > 0.0 ? s_split_tx_choice.duration_s :
						s_split_tx_choice.sk.kind->default_duration_s, projector ? ", the projector keeps the cut" : "");
			}
			const VR::SplitTransition::Frame tx_frame = VR::SplitTransition::MakeFrame(split_snap,
				VR::SplitTransition::FrameInOf(split_build, static_cast<s64>(fs.predictedDisplayTime)));
			VR::SplitTransition::Plan tx_plan;
			tx_plan = VR::SplitTransition::Step(s_split_tx_clock, s_split_tx_choice, tx_frame);
			static bool s_split_tx_card_logged = false;
			if (!split_snap.split_active)
				s_split_tx_card_logged = false;
			const auto make_tx_layer = [&](u32 chain_idx, XrEyeVisibility vis, const sk_trans_layer& tl) {
				if (tl.kind != SK_TRANS_LAYER_SCREEN)
				{
					if (!s_split_tx_card_logged)
					{
						s_split_tx_card_logged = true;
						Console.WriteLn("(VR) Split transition: the PLAYER card is not drawn in this build.");
					}
					return;
				}
				if (tl.rect_px[2] < 2 || tl.rect_px[3] < 2 || !(tl.aspect > 0.0))
					return;
				const XrSwapchainSubImage sub_image = {s.chains[chain_idx].swapchain,
					{{tl.rect_px[0], tl.rect_px[1]}, {tl.rect_px[2], tl.rect_px[3]}}, 0};
				const float tl_aspect = static_cast<float>(tl.aspect);
				const float dy = static_cast<float>(tl.pose_dy_m);
				const float yaw = follow ? 0.0f : s.screen_anchor_yaw;
				const XrQuaternionf tq = {0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
				const float mirror_width = height * aspect;
				if (curved_geometry)
				{
					XrCompositionLayerCylinderKHR& cyl = cyls[layer_count];
					cyl.layerFlags = 0;
					cyl.space = layer_space;
					cyl.eyeVisibility = vis;
					cyl.subImage = sub_image;
					cyl.pose.orientation = tq;
					cyl.pose.position = follow ? XrVector3f{0.0f, voffset + dy, 0.0f} :
												 XrVector3f{s.screen_anchor_x, s.screen_anchor_y + voffset + dy, s.screen_anchor_z};
					cyl.radius = distance;
					cyl.centralAngle = arc_deg * (3.14159265f / 180.0f);
					cyl.aspectRatio = tl_aspect;
					layers[layer_count] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&cyl);
				}
				else
				{
					XrCompositionLayerQuad& quad = quads[layer_count];
					const float ysin = std::sin(yaw);
					const float ycos = std::cos(yaw);
					quad.layerFlags = 0;
					quad.space = layer_space;
					quad.eyeVisibility = vis;
					quad.subImage = sub_image;
					quad.pose.orientation = tq;
					quad.pose.position = follow ? XrVector3f{-distance * ysin, voffset + dy, -distance * ycos} :
												  XrVector3f{s.screen_anchor_x - distance * ysin, s.screen_anchor_y + voffset + dy,
													  s.screen_anchor_z - distance * ycos};
					quad.size = {mirror_width, mirror_width / tl_aspect};
					layers[layer_count] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
				}
				layer_count++;
			};
			const auto split_layer_tx = [&](u32 chain_idx, XrEyeVisibility vis, int requested_viewport) {
				VR::SplitTransition::DrawViewport(tx_plan, split_snap, requested_viewport,
					[&](int viewport) {
						make_split_layer(chain_idx, vis, viewport);
					},
					[&] {
						for (int i = 0; i < tx_plan.out.n_layers; i++)
							make_tx_layer(chain_idx, vis, tx_plan.out.layer[i]);
					});
			};

			const VR::WorldProjection::DeclaredLayer* wp_submit = wp_out.wp_submit ? &wp_out.wp_layer : nullptr;
			const bool per_eye = wp_out.per_eye;
			const VR::WorldProjection::Pose& wpp = wp_present.decision.stamp.pose;
			const bool l0 = wp_out.l0;
			const bool l1 = wp_out.l1;
			SeatScreen::Screen cast_screen;
			if (VR::SeatCastArmed())
			{
				SeatScreen::DescribeInputs di;
				di.arc_deg = curved_arc_deg;
				di.height_m = sp.height;
				const ScreenCurve::Mode described_mode =
					(split_snap.split_active && !curved_geometry) ? ScreenCurve::Mode::Flat : mode;
				di.distance_m = ScreenCurve::SizeOfShape(described_mode != ScreenCurve::Mode::Flat, curved_arc_deg,
					ScreenCurve::ScreenSizes{sp.distance, sp.arc_deg, sp.flat_distance, sp.height}).distance_m;
				di.voffset_m = sp.voffset;
				di.aspect = aspect;
				di.follow_head = sp.follow_head;
				di.curve_fallback = sp.curve_fallback;
				di.force_fallback = sp.force_fallback;
				di.primary_mode = described_mode;
				di.primary_cylinder = XRSession::HasCylinderLayer();
				di.curvature = split_snap.split_active ? 1.0f : drawn.curvature;
				di.flat_distance_m = sp.flat_distance;
				di.shown.wp_declared = wp_declare;
				di.shown.wp_eyes = (wp_submit && wp_submit->chain[0] != wp_submit->chain[1]) ? 2 : 1;
				di.shown.split_active = split_snap.split_active;
				di.shown.stereo = stereo;
				di.shown.split_stereo_on = split_snap.stereo_on;
				di.shown.l0 = l0;
				di.shown.l1 = l1;
				const SeatScreen::Screen screen = SeatScreen::Describe(di);
				cast_screen = screen;
				const SeatScreen::Screen& sent = screen;
				SeatCastFromFrame(current, layered, split_snap, l0 || l1, aspect, sent,
					projector ? s.proj_frame_w : s.swapchain_width, projector ? s.proj_frame_h : s.swapchain_height);
			}
			if (wp_submit)
			{
				for (u32 v = 0; v < 2; v++)
				{
					XrCompositionLayerProjectionView& pv = wp_views[v];
					const VR::WorldProjection::DeclaredView& dv = wp_submit->eye[v].view;
					const float* pos = wp_submit->eye[v].position;
					const u32 chain = wp_submit->chain[v] & 1u;
					pv.pose.orientation = {dv.orientation.x, dv.orientation.y, dv.orientation.z, dv.orientation.w};
					pv.pose.position = {pos[0], pos[1], pos[2]};
					pv.fov = {std::atan(dv.tan_left), std::atan(dv.tan_right), std::atan(dv.tan_up), std::atan(dv.tan_down)};
					pv.subImage = {s.chains[chain].swapchain,
						{{0, 0}, {static_cast<s32>(s.swapchain_width), static_cast<s32>(s.swapchain_height)}}, 0};
				}
			}
			if (wp_submit && wp_declare)
			{
				for (u32 v = 0; v < 2; v++)
				{
					s.wp_st_fov[v * 2 + 0] = wp_views[v].fov.angleLeft * (180.0f / 3.14159265358979323846f);
					s.wp_st_fov[v * 2 + 1] = wp_views[v].fov.angleRight * (180.0f / 3.14159265358979323846f);
				}
				const float half = 0.5f * (wpp.view.tan_right - wpp.view.tan_left);
				const float dx = s.wp_eye_offset[1][0] - s.wp_eye_offset[0][0];
				const float dy = s.wp_eye_offset[1][1] - s.wp_eye_offset[0][1];
				const float dz = s.wp_eye_offset[1][2] - s.wp_eye_offset[0][2];
				const float ipd_m = std::sqrt(dx * dx + dy * dy + dz * dz);
				s.wp_st_eyes = per_eye ? 2 : 1;
				s.wp_st_shift = per_eye ? wp_present.far_shift_ndc * half : 0.0f;
				s.wp_st_ipd_mm = ipd_m * 1000.0f;
				s.wp_st_dphys = per_eye ? VR::WorldProjection::ConvergenceDistanceM(ipd_m, wp_present.far_shift_ndc, half) : 0.0f;
				if (per_eye && !s.wp_declared_logged)
				{
					s.wp_declared_logged = true;
					constexpr float kDeg = 180.0f / 3.14159265358979323846f;
					Console.WriteLn("(VR) wp views (E2): declared fovL=[%.2f,%.2f,%.2f,%.2f] vs located [%.2f,%.2f,%.2f,%.2f]; "
									"declared fovR=[%.2f,%.2f,%.2f,%.2f] vs located [%.2f,%.2f,%.2f,%.2f]; the runtime returns no "
									"composited image: whether it kept the declared fov is judged by eye (E1).",
						wp_views[0].fov.angleLeft * kDeg, wp_views[0].fov.angleRight * kDeg, wp_views[0].fov.angleUp * kDeg,
						wp_views[0].fov.angleDown * kDeg, s.wp_eye_fov[0][0], s.wp_eye_fov[0][1], s.wp_eye_fov[0][2],
						s.wp_eye_fov[0][3], wp_views[1].fov.angleLeft * kDeg, wp_views[1].fov.angleRight * kDeg,
						wp_views[1].fov.angleUp * kDeg, wp_views[1].fov.angleDown * kDeg, s.wp_eye_fov[1][0],
						s.wp_eye_fov[1][1], s.wp_eye_fov[1][2], s.wp_eye_fov[1][3]);
				}
			}
			const u32 wp_screen_from = layer_count;
			const auto wpb_projection = [&](const VR::WorldProjection::DeclaredLayer& wp_layer_planned) {
				if (wp_layer_planned.chain[0] != wp_layer_planned.chain[1])
					s.wp_pairs++;
				wp_layer.layerFlags = 0;
				wp_layer.space = XRSession::GetSpace();
				wp_layer.viewCount = 2;
				wp_layer.views = wp_views;
				layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&wp_layer);
			};
			const auto wpb_split_begin = [&]() {
			};
			const auto wpb_projector_draw = [&]() {
				if (ScreenProjector::Present(layer_space, fs.predictedDisplayTime, proj_cyls, proj_count, s.proj_frame) &&
					layer_count < kPlanCapacity)
				{
					layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&s.proj_frame.layer);
				}
			};
			auto wp_sink = VR::OneCopyVisit::MakeSink(wpb_projection, make_layer, wpb_split_begin, split_layer_tx, wpb_projector_draw);
			VR::OneCopyVisit::Run::EmitLayers(wp_out, wp_sink);
			wp_screen_layers = VR::OneCopyVisit::Run::ScreenLayers(wp_out, wp_screen_from, layer_count);

			if (VR::SeatCastArmed())
			{
				SeatScreen::LineFacts facts = SeatScreen::PrimaryFacts(cast_screen);
				const float base_y = follow ? 0.0f : s.screen_anchor_y;
				const bool p1_screen = !cl_split && !wp_declare && !wp_submit;
				if (p1_screen && projector && proj_count > 0)
					SeatScreen::FactsFromCylinder(facts, proj_cyls[0].radius, proj_cyls[0].central_angle,
						proj_cyls[0].aspect_ratio, proj_cyls[0].pose.position.y - base_y);
				else if (p1_screen && curved && !projector && wp_screen_layers > 0)
					SeatScreen::FactsFromCylinder(facts, cyls[0].radius, cyls[0].centralAngle, cyls[0].aspectRatio,
						cyls[0].pose.position.y - base_y);
				else if (p1_screen && !curved && !projector && wp_screen_layers > 0)
					SeatScreen::FactsFromQuad(facts, quads[0].size.width, quads[0].size.height,
						quads[0].pose.position.x - (follow ? 0.0f : s.screen_anchor_x), quads[0].pose.position.y - base_y,
						quads[0].pose.position.z - (follow ? 0.0f : s.screen_anchor_z), quads[0].pose.orientation.x,
						quads[0].pose.orientation.y, quads[0].pose.orientation.z, quads[0].pose.orientation.w, sp.voffset);
				std::string line = SeatScreen::FormatLine("player 1", facts);
				if (SeatScreen::ShowsSomething(facts) && line != s.cast_screen_line)
				{
					Console.WriteLn("(VR) Shared screen: %s", line.c_str());
					s.cast_screen_line = std::move(line);
				}
			}
		}

		if (VR::WorldProjection::GsActive())
		{
			const VR::WorldProjection::Presented wpl = VR::WorldProjection::LastPresent();
			VR::OneCopyVisit::Run::CountVisit(s.wpc, wp_out, wp_screen_layers);
			if (wp_layer_declared)
				s.wp_head.Add(wpl.decision.stamp.pose);
			if (VR::OneCopyVisit::Run::WindowFull(s.wpc))
			{
				Console.WriteLn("(VR) world projection: %u of the last %u presents declared (projection layer), %u on "
								"the screen; last: src=%d age=%llu declares=%d. head check: %u of %u declared within "
								"%.2f deg, worst %.4f deg.",
					s.wpc.declared, s.wpc.Presents(), s.wpc.flat, static_cast<int>(wpl.decision.source),
					static_cast<unsigned long long>(wpl.decision.age), wpl.declares ? 1 : 0, s.wp_head.within,
					s.wp_head.checked, VR::WorldProjection::kHeadCheckToleranceDeg, s.wp_head.worst);
				if (s.wp_head.fitted && s.wp_head.at_limit > 0)
					Console.WriteLn("(VR) world projection glasses fit: %u presents at the game's own camera limit (the head "
									"further than the game turns); not in the head check.", s.wp_head.at_limit);
				Console.WriteLn("(VR) wp stereo: eyes=%d shift=%.5f fovL=[%.2f,%.2f] fovR=[%.2f,%.2f] ipd=%.1f dphys=%.3f "
								"pairs=%u of %u cant=%.3f",
					s.wp_st_eyes, s.wp_st_shift, s.wp_st_fov[0], s.wp_st_fov[1], s.wp_st_fov[2], s.wp_st_fov[3],
					s.wp_st_ipd_mm, s.wp_st_dphys, s.wp_pairs, s.wpc.declared, s.wp_eye_cant_deg);
				Console.WriteLn("(VR) wp copies: presents=%u chains=%u ring=%u both=%u declaring=%u fresh=%u held=%u "
								"nopicture=%u screen_on_declaring=%u primed=%u blank_world=%u screen_on_world=%u",
					s.wpc.Presents(), s.wpc.chains, s.wpc.ring, s.wpc.both, s.wpc.declaring, s.wpc.fresh, s.wpc.held,
					s.wpc.nopicture, s.wpc.screen_on_declaring, s.wpc.primed, s.wpc.blank_world, s.wpc.screen_on_world);
				VR::OneCopyVisit::Run::ResetWindow(s.wpc);
				s.wp_pairs = 0;
				s.wp_head.Reset();
			}
		}


		bool ui_test_switch = false;
		s.ui_imgui = !ui_test_switch;
		const bool ui_on = wp_ov.ui;
		u32 lever_capacity = kPlanCapacity;
		UiPanel::LayerPlan ui_plan;
		u32 ui_capacity = kPlanCapacity;
		if (ui_on)
		{
			UiPanel::LayerRequest rq = UiPanelTick(ui_head, fs.predictedDisplayTime, wait_budget);
			rq.screens = layer_count;
			for (int i = 0; i < ControlQuads::kSlots; i++)
				rq.levers += ControlQuads::Get(i).active ? 1u : 0u;
			rq.member_panels = VrUiPanel::Runtime::Wanted();
			ui_capacity = UiPanel::EffectiveCapacity(kPlanCapacity, XRSession::GetRuntimeLimits().max_layer_count);
			ui_plan = UiPanel::PlanLayers(rq, ui_capacity);
			lever_capacity = std::min(ui_capacity, layer_count + ui_plan.levers);
		}
		if (wp_ov.levers)
			BuildLeverLayers(lever_quads, layers, layer_count, lever_capacity, cl_split, wait_budget);
		u32 vrui_n = 0;
		if (ui_on && ui_plan.member_panels > 0)
		{
			VrUiPanel::Runtime::Frame vf;
			vf.swapchain_format = static_cast<int64_t>(s.swapchain_format);
			vf.swap_red_blue = (s.swapchain_rung == XRSwapchainFormat::Rung::BlitSwizzle);
			vf.anchor = {s.screen_anchor_x, s.screen_anchor_y, s.screen_anchor_z, s.screen_anchor_yaw};
			vf.session = session;
			vf.space = XRSession::GetSpace();
			vrui_n = VrUiPanel::Runtime::Build(vf, wait_budget, vrui_quads, layers, layer_count,
				std::min(ui_capacity, layer_count + ui_plan.member_panels));
		}
		if (ui_on)
		{
			const u32 ui_n = BuildUiLayers(ui_quads, layers, layer_count, ui_capacity, ui_plan);
			const int panel_on = (ui_plan.panel && UiPanel::Visible(s.ui_state) && ui_n > 0) ? 1 : 0;
			const int strip_on = (static_cast<int>(ui_n) > panel_on) ? 1 : 0;
			if (static_cast<int>(layer_count) != s.ui_layers_logged || panel_on != s.ui_panel_logged ||
				strip_on != s.ui_strip_logged)
			{
				s.ui_layers_logged = static_cast<int>(layer_count);
				s.ui_panel_logged = panel_on;
				s.ui_strip_logged = strip_on;
				Console.WriteLn("(VR) UiPanel: layers=%u panel=%d strip=%d capacity=%u (runtime max %u).", layer_count,
					panel_on, strip_on, ui_capacity, XRSession::GetRuntimeLimits().max_layer_count);
			}
		}
		(void)vrui_n;

		if (wp_ov.hands)
			BuildNearFieldLayer(&nf_layer, nf_views, layers, layer_count, kLayerCapacity, fs.predictedDisplayTime, wait_budget);

		XrFrameEndInfo ei = {XR_TYPE_FRAME_END_INFO};
		ei.displayTime = fs.predictedDisplayTime;
		ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
		ei.layerCount = layer_count;
		ei.layers = layer_count ? layers : nullptr;
		static VR::SnapTurnFade::LayerScale<XrCompositionLayerBaseHeader, XrCompositionLayerColorScaleBiasKHR, kLayerCapacity> s_snap_fade;
		const float snap_fade_level = s.snap_fade_on ? VR::SnapTurnFade::SeatLevel(0, FrameStatsNowNs()) : 1.f;
		if (s_snap_fade.Attach(layers, layer_count, snap_fade_level, XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR) > 0)
			Console.WriteLn("(VR) SnapTurnFade: seat 1 scale=%.3f layers=%u t=%lld.", snap_fade_level, layer_count,
				static_cast<long long>(ei.displayTime));

		if (wp_out.cl_copy[0] > static_cast<int>(CopyResult::Copied) || wp_out.cl_copy[1] > static_cast<int>(CopyResult::Copied))
			s.frame_stats.OnStale();
		s.frame_stats.OnEndCall(FrameStatsNowNs());
		res = xrEndFrame(session, &ei);
		s_snap_fade.Detach();
		s.frame_stats.OnEndReturn(FrameStatsNowNs(), layer_count);
		RecordFrameCall(res, "xrEndFrame");
		if (XR_FAILED(res) && !s.warned_endframe)
		{
			s.warned_endframe = true;
			Console.Error("(VR) xrEndFrame failed (%d).", static_cast<int>(res));
		}

	}

	void Shutdown()
	{
		if (!s.initialized)
			return;
		VR::SnapTurnFade::Seat(0).SetCanFade(false);

		s.pacer_exit.store(true, std::memory_order_release);

		if (XRSession::HasSession())
		{
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
			while (!s.pacer_done.load(std::memory_order_acquire))
			{
				SettleOwedBegin(XRSession::GetSession());
				DrainOnePacedFrameForShutdown();
				if (s.pacer_done.load(std::memory_order_acquire))
					break;
				if (std::chrono::steady_clock::now() >= deadline)
				{
					Console.Warning("(VR) Pacer did not exit within 2s during shutdown; joining anyway.");
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(50));
			}
		}

		bool pacer_abandoned = false;
		if (s.pacer.joinable())
		{
			if (s.pacer_done.load(std::memory_order_acquire))
			{
				s.pacer.join();
			}
			else
			{
				Console.Error("(VR) Pacer is stuck inside the dead runtime — detaching it and parking the "
							  "XR handles (bounded leak; VR goes flat, the next VR start creates a fresh instance).");
				s.pacer.detach();
				pacer_abandoned = true;
			}
		}

		HeadPose::Invalidate();
		if (s.view_space != XR_NULL_HANDLE)
		{
			if (!pacer_abandoned)
				xrDestroySpace(s.view_space);
			s.view_space = XR_NULL_HANDLE;
		}

		const Internal::VulkanHandles& h = Internal::GetVulkanHandles();
		const bool vk_alive = h.IsValid();

		ScreenProjector::Shutdown();

		if (vk_alive)
			WaitAllFences();

		DestroyLeverResources();
		DestroyUiPanel(!pacer_abandoned);
		VrUiPanel::Runtime::Shutdown(!pacer_abandoned);
		DestroyNearField(!pacer_abandoned);

		ShutdownChains(pacer_abandoned);
		if (vk_alive)
			delete s.clamp_rt;
		s.clamp_rt = nullptr;
		if (g_gs_device)
		{
			delete s.cast_rt;
			s.cast_dl.reset();
		}
		else
		{
			(void)s.cast_dl.release();
		}
		s.cast_rt = nullptr;

		if (vk_alive)
		{
			for (u32 i = 0; i < NUM_CMD_BUFFERS; i++)
			{
				if (s.fences[i] != VK_NULL_HANDLE)
				{
					vkDestroyFence(h.device, s.fences[i], nullptr);
					s.fences[i] = VK_NULL_HANDLE;
				}
			}
			if (s.cmd_pool != VK_NULL_HANDLE)
			{
				vkFreeCommandBuffers(h.device, s.cmd_pool, NUM_CMD_BUFFERS, s.cmd_buffers);
				vkDestroyCommandPool(h.device, s.cmd_pool, nullptr);
			}
		}
		else
		{
			for (u32 i = 0; i < NUM_CMD_BUFFERS; i++)
				s.fences[i] = VK_NULL_HANDLE;
		}
		s.cmd_pool = VK_NULL_HANDLE;
		for (u32 i = 0; i < NUM_CMD_BUFFERS; i++)
		{
			s.cmd_buffers[i] = VK_NULL_HANDLE;
			s.fence_submitted[i] = false;
		}
		s.next_cmd_buffer = 0;

		s.initialized = false;

		if (pacer_abandoned)
			XRSession::ParkHandlesForAbandonedPacer();

		Console.WriteLn("(VR) Compositor shut down.");
	}

	static void GameEndDrop()
	{
		GameEndChains();
		DropClampTarget();
		if (ScreenProjector::IsInitialized())
			ScreenProjector::Shutdown();
		s.lag_follower = LagMatch::Follower{};
		s.shape_smoother = ScreenCurve::ShapeSmoother{};
		s.blend_tall_min_deg = 1.0e9f;
		s.blend_tall_max_deg = -1.0e9f;
		Console.WriteLn("(VR) wp window: the closed game's partial window (%u presents, %u declared) is dropped; the "
							"next game counts its own.",
				s.wpc.Presents(), s.wpc.declared);
		VR::OneCopyVisit::Run::ResetWindow(s.wpc);
		s.wp_pairs = 0;
		s.wp_head.Reset();
		if (const std::uint32_t entered = DisplayFit::GlassesRouteEntries(); entered > 0)
			Console.WriteLn("(VR) glasses route: entered %u times since the emulator started.", entered);
	}


	void DropScreenLayer()
	{
		if (!s.initialized)
			return;
		if (s.present_thread != std::thread::id{} && std::this_thread::get_id() != s.present_thread)
		{
			Console.Error("(VR) Game ended: the screen layer's drop ran OFF the GS thread (the thread that presents); it must "
						  "be queued there (VMManager::Shutdown's steps).");
			pxAssertMsg(false, "XRCompositor::DropScreenLayer off the GS thread");
		}
		GameEndDrop();
	}
#else
	bool Initialize()
	{
		Console.Error("(VR) Compositor requires the Vulkan renderer; running flat.");
		return false;
	}

	void Shutdown() {}

	void EndOfFrame(GSTexture* , u32 ) {}

	void DropScreenLayer() {}
#endif

	void UpdateScreenParams(float distance_m, float height_m, float arc_deg, float vertical_offset_m,
		bool follow_head, float fit_fill, float flat_distance_m)
	{
		std::lock_guard<std::mutex> lock(s_screen_mutex);
		s_screen_params.fit_fill = fit_fill;
		s_screen_params.distance = distance_m;
		s_screen_params.flat_distance = (flat_distance_m > 0.0f) ? flat_distance_m : distance_m;
		s_screen_params.height = height_m;
		s_screen_params.arc_deg = arc_deg;
		s_screen_params.voffset = vertical_offset_m;
		s_screen_params.follow_head = follow_head;
	}

	void UpdateScreenLag(s64 lag_ns, u8 axes)
	{
		std::lock_guard<std::mutex> lock(s_screen_mutex);
		s_screen_params.lag_ns = lag_ns;
		s_screen_params.lag_axes = axes;
	}

	void NoteGameVsync(bool new_frame)
	{
#ifdef ENABLE_VULKAN
		if (s.initialized)
			s.lag_follower.OnGameVsync(new_frame);
#else
		(void)new_frame;
#endif
	}

	void UpdateGlassesWorldFit(bool on)
	{
		std::lock_guard<std::mutex> lock(s_screen_mutex);
		s_screen_params.glasses_world_fit = on;
	}

	void UpdateScreenAspectRule(bool follow_patch_aspect)
	{
		std::lock_guard<std::mutex> lock(s_screen_mutex);
		s_screen_params.follow_patch_aspect = follow_patch_aspect;
	}

	void UpdateScreenShape(std::optional<ScreenCurve::Shape> game_page, ScreenCurve::Shape global)
	{
		std::lock_guard<std::mutex> lock(s_screen_mutex);
		s_screen_params.game_shape = game_page;
		s_screen_params.global_shape = global;
	}

	void PublishProfileShape(std::optional<ScreenCurve::Shape> shape, int scene_rule, bool from_scene_entry, std::string_view scene_label,
		std::optional<ScreenCurve::Shape> whole_game)
	{
		{
			std::lock_guard<std::mutex> lock(s_screen_mutex);
			s_screen_params.profile_scene_label.assign(scene_label.data(), scene_label.size());
		}
		const s32 code = !shape.has_value() ? 0xFF : (shape.value() == ScreenCurve::Shape::Curved ? 1 : 0);
		const s32 rule = (std::min(std::max(scene_rule, -1), 0xFFFE) + 1) << 8;
		const s32 whole = !whole_game.has_value() ? 0 : (whole_game.value() == ScreenCurve::Shape::Curved ? 2 : 1);
		s_profile_shape.store(code | rule | (whole << 24) | ((shape.has_value() && from_scene_entry) ? (1 << 30) : 0),
			std::memory_order_release);
	}

	void UpdateShapeHold(std::optional<int> profile_hold_ms)
	{
		const int ms = profile_hold_ms.has_value() ? std::clamp(profile_hold_ms.value(), 0, ScreenCurve::kShapeHoldMsMax) :
		                                             ScreenCurve::kShapeHoldMsDefault;
		const s32 v = ms | (profile_hold_ms.has_value() ? (1 << 16) : 0);
		static std::atomic<bool> s_hold_logged{false};
		if (s_shape_hold.exchange(v, std::memory_order_acq_rel) != v || !s_hold_logged.exchange(true))
			Console.WriteLn("(VR) Screen shape hold: %d ms (%s); blend %d ms.", ms,
				profile_hold_ms.has_value() ? "the profile's screen.shapeHoldMs" : "the default", ScreenCurve::kShapeBlendMsDefault);
	}

	void PublishProjectionShape(std::optional<ScreenCurve::Shape> fallback, int override_index, ScreenCurve::Shape override_shape)
	{
		s32 v = 0;
		if (fallback.has_value())
		{
			v = (fallback.value() == ScreenCurve::Shape::Curved) ? 2 : 1;
			if (override_index >= 0)
				v |= ((override_shape == ScreenCurve::Shape::Curved) ? 4 : 0) | ((std::min(override_index, 0xFFFE) + 1) << 8);
		}
		s_projection_shape.store(v, std::memory_order_release);
	}

	void UpdateScreenCurve(ScreenCurve::Fallback fallback, ScreenCurve::Force force, float projector_supersample,
		bool projector_depth)
	{
		std::lock_guard<std::mutex> lock(s_screen_mutex);
		s_screen_params.curve_fallback = fallback;
		s_screen_params.force_fallback = force;
		s_screen_params.projector_supersample = projector_supersample;
		s_screen_params.projector_depth = projector_depth;
	}

	void RequestScreenReanchor()
	{
		s_reanchor_requested.store(true, std::memory_order_release);
	}

	void RequestScreenReanchorBy(int asker)
	{
		s_reanchor_asker.store(asker, std::memory_order_release);
		s_reanchor_requested.store(true, std::memory_order_release);
	}

	bool UiPanelWantsPixels()
	{
		return s.ui_wants_pixels && XRSession::HasSession();
	}

	void SetUiPanelSource(GSTexture* panel)
	{
		s.ui_source = panel;
	}

	void RequestUiRecentre()
	{
		s_ui_recentre_requested.store(true, std::memory_order_release);
	}

	bool IsReanchorRequested()
	{
		return s_reanchor_requested.load(std::memory_order_acquire);
	}


	void ReanchorHead(HeadPose::Snapshot* head, bool* position_valid)
	{
		(void)head;
		(void)position_valid;
	}

	ScreenAnchor GetScreenAnchor()
	{
		std::lock_guard<std::mutex> lock(s_screen_mutex);
		return s_anchor_snapshot;
	}

	std::optional<float> PresentedScreenHfovDeg()
	{
		const float v = s_presented_hfov_deg.load(std::memory_order_relaxed);
		return std::isfinite(v) ? std::optional<float>(v) : std::nullopt;
	}

	bool RuntimeLossDetected()
	{
#ifdef ENABLE_VULKAN
		return s.pacer_lost.load(std::memory_order_acquire) || s.frame_lost.load(std::memory_order_acquire);
#else
		return false;
#endif
	}

	u64 GetPacedFramesConsumed()
	{
#ifdef ENABLE_VULKAN
		return s.paced_frames_consumed.load(std::memory_order_relaxed);
#else
		return 0;
#endif
	}
}
