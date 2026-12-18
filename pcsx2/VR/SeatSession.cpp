// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/SeatSession.h"
#include "VR/SeatCast.h"
#include "VR/SeatRecenter.h"
#include "VR/SeatScreen.h"
#include "VR/SeatProjector.h"
#include "VR/VRManager.h"
#include "VR/XRSwapchainFormat.h"
#include "VR/SwapchainWait.h"
#include "VR/XRFrameHealth.h"
#include "VR/PredictGuard.h"
#include "VR/RuntimeClock.h"
#include "VR/XRExtensions.h"
#include "VR/PadXRActions.h"
#include "VR/PadXRHeadsetPad.h"
#include "VR/VRInput.h"
#include "seatkit/sk_seathost.h"

#include "common/Console.h"
#include "common/Image.h"
#include "common/Path.h"
#include "common/FileSystem.h"

#include "fmt/format.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr_platform.h>

#include <dlfcn.h>
#include <sys/stat.h>
#include <time.h>
#include <fstream>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace VR::SeatSession
{
	namespace
	{
		struct XrNegotiateLoaderInfo_
		{
			u32 structType;
			u32 structVersion;
			size_t structSize;
			u32 minInterfaceVersion;
			u32 maxInterfaceVersion;
			XrVersion minApiVersion;
			XrVersion maxApiVersion;
		};
		struct XrNegotiateRuntimeRequest_
		{
			u32 structType;
			u32 structVersion;
			size_t structSize;
			u32 runtimeInterfaceVersion;
			XrVersion runtimeApiVersion;
			PFN_xrGetInstanceProcAddr getInstanceProcAddr;
		};
		using PFN_negotiate = XrResult(XRAPI_PTR*)(const XrNegotiateLoaderInfo_*, XrNegotiateRuntimeRequest_*);

		struct XrFns
		{
			void* lib = nullptr;
			PFN_xrGetInstanceProcAddr gipa = nullptr;
#define XFN(name) PFN_xr##name name = nullptr
			XFN(CreateInstance);
			XFN(EnumerateInstanceExtensionProperties);
			XFN(DestroyInstance);
			XFN(GetSystem);
			XFN(GetSystemProperties);
			XFN(CreateSession);
			XFN(DestroySession);
			XFN(CreateReferenceSpace);
			XFN(DestroySpace);
			XFN(PollEvent);
			XFN(BeginSession);
			XFN(EndSession);
			XFN(WaitFrame);
			XFN(BeginFrame);
			XFN(EndFrame);
			XFN(CreateSwapchain);
			XFN(DestroySwapchain);
			XFN(EnumerateSwapchainFormats);
			XFN(EnumerateSwapchainImages);
			XFN(AcquireSwapchainImage);
			XFN(WaitSwapchainImage);
			XFN(ReleaseSwapchainImage);
			XFN(LocateViews);
			XFN(LocateSpace);
			XFN(EnumerateViewConfigurationViews);
			XFN(StringToPath);
			XFN(PathToString);
			XFN(CreateActionSet);
			XFN(DestroyActionSet);
			XFN(CreateAction);
			XFN(DestroyAction);
			XFN(SuggestInteractionProfileBindings);
			XFN(AttachSessionActionSets);
			XFN(CreateActionSpace);
			XFN(SyncActions);
			XFN(GetActionStateBoolean);
			XFN(GetActionStateFloat);
			XFN(GetActionStateVector2f);
			XFN(GetCurrentInteractionProfile);
			XFN(ApplyHapticFeedback);
			XFN(StopHapticFeedback);
#undef XFN
			bool has_input = false;
			RuntimeClock::ConvertFn ConvertRuntimeClock = nullptr;
			bool has_runtime_clock = false;

			bool Negotiate(const std::string& manifest)
			{
				const std::string libpath = RuntimeLibFromManifest(manifest);
				if (libpath.empty())
				{
					Console.Error("(VR) SeatSession: no library_path in runtime manifest '%s'", manifest.c_str());
					return false;
				}
				lib = dlopen(libpath.c_str(), RTLD_NOW | RTLD_LOCAL);
				if (!lib)
				{
					Console.Error("(VR) SeatSession: dlopen('%s') failed: %s", libpath.c_str(), dlerror());
					return false;
				}
				auto negotiate = reinterpret_cast<PFN_negotiate>(dlsym(lib, "xrNegotiateLoaderRuntimeInterface"));
				if (!negotiate)
				{
					Console.Error("(VR) SeatSession: runtime lacks xrNegotiateLoaderRuntimeInterface");
					return false;
				}
				XrNegotiateLoaderInfo_ li = {};
				li.structType = 1;
				li.structVersion = 1;
				li.structSize = sizeof(li);
				li.minInterfaceVersion = 1;
				li.maxInterfaceVersion = 1;
				li.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
				li.maxApiVersion = XR_MAKE_VERSION(1, 0, 0x3ffu);
				XrNegotiateRuntimeRequest_ rr = {};
				rr.structType = 3;
				rr.structVersion = 1;
				rr.structSize = sizeof(rr);
				if (XR_FAILED(negotiate(&li, &rr)) || !rr.getInstanceProcAddr)
				{
					Console.Error("(VR) SeatSession: runtime negotiation failed");
					return false;
				}
				gipa = rr.getInstanceProcAddr;
#define LOADN(name) 	if (XR_FAILED(gipa(XR_NULL_HANDLE, "xr" #name, reinterpret_cast<PFN_xrVoidFunction*>(&name))) || !(name)) 	{ 		name = nullptr; 	}
				LOADN(CreateInstance);
				LOADN(EnumerateInstanceExtensionProperties);
#undef LOADN
				return CreateInstance != nullptr;
			}

			bool LoadForInstance(XrInstance inst)
			{
#define LOADN(name) 	if (XR_FAILED(gipa(inst, "xr" #name, reinterpret_cast<PFN_xrVoidFunction*>(&name))) || !(name)) 		return false
				LOADN(DestroyInstance);
				LOADN(GetSystem);
				LOADN(CreateSession);
				LOADN(DestroySession);
				LOADN(CreateReferenceSpace);
				LOADN(DestroySpace);
				LOADN(PollEvent);
				LOADN(BeginSession);
				LOADN(EndSession);
				LOADN(WaitFrame);
				LOADN(BeginFrame);
				LOADN(EndFrame);
				LOADN(CreateSwapchain);
				LOADN(DestroySwapchain);
				LOADN(EnumerateSwapchainFormats);
				LOADN(EnumerateSwapchainImages);
				LOADN(AcquireSwapchainImage);
				LOADN(WaitSwapchainImage);
				LOADN(ReleaseSwapchainImage);
#undef LOADN
				if (XR_FAILED(gipa(inst, "xrGetSystemProperties", reinterpret_cast<PFN_xrVoidFunction*>(&GetSystemProperties))))
					GetSystemProperties = nullptr;
				if (XR_FAILED(gipa(inst, "xrLocateViews", reinterpret_cast<PFN_xrVoidFunction*>(&LocateViews))))
					LocateViews = nullptr;
				if (XR_FAILED(gipa(inst, "xrLocateSpace", reinterpret_cast<PFN_xrVoidFunction*>(&LocateSpace))))
					LocateSpace = nullptr;
				if (XR_FAILED(gipa(inst, "xrEnumerateViewConfigurationViews",
						reinterpret_cast<PFN_xrVoidFunction*>(&EnumerateViewConfigurationViews))))
					EnumerateViewConfigurationViews = nullptr;
				ConvertRuntimeClock = nullptr;
				if (has_runtime_clock && XR_FAILED(gipa(inst, PredictGuard::kClockFunction,
											 reinterpret_cast<PFN_xrVoidFunction*>(&ConvertRuntimeClock))))
					ConvertRuntimeClock = nullptr;
				LoadInputForInstance(inst);
				return true;
			}

			void LoadInputForInstance(XrInstance inst)
			{
				has_input = false;
#define LOADI(name) 	if (XR_FAILED(gipa(inst, "xr" #name, reinterpret_cast<PFN_xrVoidFunction*>(&name))) || !(name)) 		return
				LOADI(StringToPath);
				LOADI(PathToString);
				LOADI(CreateActionSet);
				LOADI(DestroyActionSet);
				LOADI(CreateAction);
				LOADI(DestroyAction);
				LOADI(SuggestInteractionProfileBindings);
				LOADI(AttachSessionActionSets);
				LOADI(CreateActionSpace);
				LOADI(SyncActions);
				LOADI(GetActionStateBoolean);
				LOADI(GetActionStateFloat);
				LOADI(GetActionStateVector2f);
				LOADI(GetCurrentInteractionProfile);
#undef LOADI
				has_input = true;
				if (XR_FAILED(gipa(inst, "xrApplyHapticFeedback", reinterpret_cast<PFN_xrVoidFunction*>(&ApplyHapticFeedback))))
					ApplyHapticFeedback = nullptr;
				if (XR_FAILED(gipa(inst, "xrStopHapticFeedback", reinterpret_cast<PFN_xrVoidFunction*>(&StopHapticFeedback))))
					StopHapticFeedback = nullptr;
			}

			void Unload()
			{
				if (lib)
					dlclose(lib);
				*this = {};
			}
		};

		static_assert(static_cast<int>(State::Idle) == SK_STATE_IDLE && static_cast<int>(State::Connecting) == SK_STATE_CONNECTING &&
					  static_cast<int>(State::Waiting) == SK_STATE_WAITING && static_cast<int>(State::Running) == SK_STATE_RUNNING &&
					  static_cast<int>(State::Failed) == SK_STATE_FAILED);
		static_assert(kStopJoinTimeout.count() == SK_STOP_JOIN_TIMEOUT_MS);
		void SetState(int seat, State s) { sk_seat_set_state(seat, static_cast<sk_state>(s)); }
		bool SeatRun(int seat) { return sk_seat_should_run(seat) != 0; }
		std::atomic<unsigned> s_started_mask{0};
		constexpr XrDuration kSeatImageWaitNs = 100'000'000;

		struct VkFns
		{
			PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
#define FN(name) PFN_vk##name name = nullptr
			FN(GetPhysicalDeviceQueueFamilyProperties);
			FN(GetPhysicalDeviceMemoryProperties);
			FN(GetDeviceQueue);
			FN(CreateCommandPool);
			FN(DestroyCommandPool);
			FN(AllocateCommandBuffers);
			FN(CreateFence);
			FN(DestroyFence);
			FN(ResetFences);
			FN(WaitForFences);
			FN(CreateBuffer);
			FN(DestroyBuffer);
			FN(GetBufferMemoryRequirements);
			FN(AllocateMemory);
			FN(FreeMemory);
			FN(BindBufferMemory);
			FN(MapMemory);
			FN(BeginCommandBuffer);
			FN(EndCommandBuffer);
			FN(CmdPipelineBarrier);
			FN(CmdCopyBufferToImage);
			FN(QueueSubmit);
			FN(DeviceWaitIdle);
			FN(DestroyDevice);
			FN(DestroyInstance);
#undef FN

			void* lib = nullptr;

			bool LoadBase()
			{
				lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
				if (!lib)
					lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
				if (!lib)
					return false;
				GetInstanceProcAddr =
					reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
				return GetInstanceProcAddr != nullptr;
			}

			bool LoadForInstance(VkInstance inst)
			{
#define LOADI(name) \
	name = reinterpret_cast<PFN_vk##name>(GetInstanceProcAddr(inst, "vk" #name)); \
	if (!(name)) \
		return false
				LOADI(GetPhysicalDeviceQueueFamilyProperties);
				LOADI(GetPhysicalDeviceMemoryProperties);
				LOADI(GetDeviceQueue);
				LOADI(CreateCommandPool);
				LOADI(DestroyCommandPool);
				LOADI(AllocateCommandBuffers);
				LOADI(CreateFence);
				LOADI(DestroyFence);
				LOADI(ResetFences);
				LOADI(WaitForFences);
				LOADI(CreateBuffer);
				LOADI(DestroyBuffer);
				LOADI(GetBufferMemoryRequirements);
				LOADI(AllocateMemory);
				LOADI(FreeMemory);
				LOADI(BindBufferMemory);
				LOADI(MapMemory);
				LOADI(BeginCommandBuffer);
				LOADI(EndCommandBuffer);
				LOADI(CmdPipelineBarrier);
				LOADI(CmdCopyBufferToImage);
				LOADI(QueueSubmit);
				LOADI(DeviceWaitIdle);
				LOADI(DestroyDevice);
				LOADI(DestroyInstance);
#undef LOADI
				return true;
			}

			void Unload()
			{
				if (lib)
					dlclose(lib);
				*this = {};
			}
		};

		struct ProjFns
		{
#define FN(name) PFN_vk##name name = nullptr
			FN(GetPhysicalDeviceProperties);
			FN(CreateImage);
			FN(DestroyImage);
			FN(GetImageMemoryRequirements);
			FN(BindImageMemory);
			FN(CreateImageView);
			FN(DestroyImageView);
			FN(CreateRenderPass);
			FN(DestroyRenderPass);
			FN(CreateFramebuffer);
			FN(DestroyFramebuffer);
			FN(CreateShaderModule);
			FN(DestroyShaderModule);
			FN(CreatePipelineLayout);
			FN(DestroyPipelineLayout);
			FN(CreateGraphicsPipelines);
			FN(DestroyPipeline);
			FN(CreateDescriptorSetLayout);
			FN(DestroyDescriptorSetLayout);
			FN(CreateDescriptorPool);
			FN(DestroyDescriptorPool);
			FN(AllocateDescriptorSets);
			FN(UpdateDescriptorSets);
			FN(CreateSampler);
			FN(DestroySampler);
			FN(CmdBeginRenderPass);
			FN(CmdEndRenderPass);
			FN(CmdBindPipeline);
			FN(CmdBindDescriptorSets);
			FN(CmdSetViewport);
			FN(CmdSetScissor);
			FN(CmdDraw);
			FN(CmdCopyImageToBuffer);
#undef FN
		};

		struct SeatProj
		{
			bool failed = false;
			const char* why = nullptr;
			bool ready = false;
			ProjFns f;
			VkRenderPass render_pass = VK_NULL_HANDLE;
			VkDescriptorSetLayout ds_layout = VK_NULL_HANDLE;
			VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
			VkPipeline pipeline = VK_NULL_HANDLE;
			VkSampler sampler = VK_NULL_HANDLE;
			VkDescriptorPool ds_pool = VK_NULL_HANDLE;
			VkDescriptorSet ds[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
			VkBuffer ubo = VK_NULL_HANDLE;
			VkDeviceMemory ubo_mem = VK_NULL_HANDLE;
			u8* ubo_map = nullptr;
			VkDeviceSize ubo_stride = 0;
			VkImage src[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
			VkDeviceMemory src_mem[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
			VkImageView src_view[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
			u32 src_w[2] = {0, 0}, src_h[2] = {0, 0};
			u32 src_count = 0;
			bool have_sources = false;
			u32 img_w = 0, img_h = 0;
			XrSwapchain swapchain = XR_NULL_HANDLE;
			u32 sc_w = 0, sc_h = 0;
			std::vector<XrSwapchainImageVulkanKHR> images;
			std::vector<VkImageView> views;
			std::vector<VkFramebuffer> framebuffers;
			XrCompositionLayerProjection layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
			XrCompositionLayerProjectionView pviews[2] = {
				{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
			bool logged_ready = false;
			bool warned_locate = false;
			bool warned_render = false;
			bool ever_released = false;
			XrCompositionLayerProjectionView new_views[2] = {
				{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
			vrsp_cylinder last_cyl{};
			VR::SeatProjector::View drawn[2] = {};
			VR::SeatProjector::View kept[2] = {};
			bool drawn_set = false;
			VR::SeatProjector::View released[2] = {};
			bool warned_upload = false;
			bool wait_pending = false;
			u32 pending_index = 0;
		};

		struct SeatInputXr
		{
			bool ok = false;
			XrActionSet core = XR_NULL_HANDLE;
			XrActionSet padxr = XR_NULL_HANDLE;
			std::array<XrAction, 15> core_actions{};
			std::array<XrAction, 2> pad_haptic{};
			XrPath gamepad = XR_NULL_PATH;
			int gamepad_logged = -1;
			std::array<XrAction, PadXR::HeadsetPad::Fill::kInputCount> pad_inputs{};
			bool pad_present = false;
			std::string pad_profile;
			int pad_logged = -1;
			std::array<XrAction, PadXRActions::ActionCount> padxr_actions{};
			XrPath hands[2] = {XR_NULL_PATH, XR_NULL_PATH};
			XrSpace aim[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
			XrSpace grip[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
			std::array<std::string, 2> profiles;
			u32 ticks = 0;
			int last_active = -1;
			bool warned_sync = false;
			PadXRActions::EventMachine events;
			bool recenter_own = false;
			bool oq9_logged = false;
			u32 logged_buttons = ~0u;
		};

		struct Stack
		{
			int seat = 0;
			VkFns fn;
			SeatProj proj;
			SeatInputXr in;
			std::string system_name;
			XrFns xr;
			XrInstance instance = XR_NULL_HANDLE;
			XrSystemId system = XR_NULL_SYSTEM_ID;
			XrSession session = XR_NULL_HANDLE;
			XrSpace space = XR_NULL_HANDLE;
			XrSpace view_space = XR_NULL_HANDLE;
			SeatRecenter::Anchor anchor;
			bool recenter_refused_logged = false;
			bool has_cylinder = false;
			XrSwapchain swapchain = XR_NULL_HANDLE;
			u32 chain_w = 0, chain_h = 0;
			u32 chain_generation = 0;
			int64_t format = 0;
			bool swap_rb = false;
			std::vector<XrSwapchainImageVulkanKHR> images;
			SeatScreen::Held held;
			std::string screen_line;
			bool no_projector_logged = false;
			std::string draw_line;
			int draw_logged_layout = -1;
			u32 draw_logged_w = 0;
			u32 draw_logged_h = 0;

			VkInstance vk_instance = VK_NULL_HANDLE;
			VkPhysicalDevice vk_phys = VK_NULL_HANDLE;
			VkDevice vk_device = VK_NULL_HANDLE;
			VkQueue vk_queue = VK_NULL_HANDLE;
			u32 vk_queue_family = 0;
			VkCommandPool vk_pool = VK_NULL_HANDLE;
			VkCommandBuffer vk_cmd = VK_NULL_HANDLE;
			VkFence vk_fence = VK_NULL_HANDLE;
			VkBuffer staging = VK_NULL_HANDLE;
			VkDeviceMemory staging_mem = VK_NULL_HANDLE;
			void* staging_map = nullptr;
			size_t staging_size = 0;

			bool session_running = false;
			std::string dir;
			std::string sock;
			const char* fail_reason = nullptr;
		};

		bool XrOk(XrResult r, const char* what)
		{
			if (XR_SUCCEEDED(r))
				return true;
			Console.Error("(VR) SeatSession: %s failed (%d)", what, static_cast<int>(r));
			return false;
		}

		bool VkOk(VkResult r, const char* what)
		{
			if (r == VK_SUCCESS)
				return true;
			Console.Error("(VR) SeatSession: %s failed (%d)", what, static_cast<int>(r));
			return false;
		}

		class ScopedSeatDir
		{
		public:
			ScopedSeatDir(int seat, const std::string& dir)
				: m_seat(seat)
				, m_begun(sk_seat_bind_begin(seat, dir.c_str()) != 0)
			{
			}
			~ScopedSeatDir()
			{
				if (m_begun)
					sk_seat_bind_end(m_seat);
			}
			bool Begun() const { return m_begun; }

		private:
			int m_seat;
			bool m_begun;
		};

		std::string FindRuntimeSocket(const std::string& dir)
		{
			if (dir.empty())
				return {};
			for (const char* rel : {"/wivrn/comp_ipc", "/monado_comp_ipc", "/penguinscreen2-monado/comp_ipc"})
			{
				const std::string p = dir + rel;
				struct stat sb;
				if (stat(p.c_str(), &sb) == 0 && S_ISSOCK(sb.st_mode))
					return p;
			}
			return {};
		}

		bool SocketPresent(const std::string& path)
		{
			struct stat sb;
			return !path.empty() && stat(path.c_str(), &sb) == 0;
		}

		void DestroySeatInput(Stack& st)
		{
			SeatInputXr& in = st.in;
			for (int hand = 0; hand < 2; hand++)
			{
				for (XrSpace* s : {&in.aim[hand], &in.grip[hand]})
				{
					if (*s != XR_NULL_HANDLE && st.xr.DestroySpace)
						st.xr.DestroySpace(*s);
					*s = XR_NULL_HANDLE;
				}
			}
			for (XrActionSet* set : {&in.padxr, &in.core})
			{
				if (*set != XR_NULL_HANDLE && st.xr.DestroyActionSet)
					st.xr.DestroyActionSet(*set);
				*set = XR_NULL_HANDLE;
			}
			in = SeatInputXr{};
		}

		XrActionType SeatActionType(PadXRActions::Component::Kind kind)
		{
			using K = PadXRActions::Component::Kind;
			switch (kind)
			{
				case K::Pose: return XR_ACTION_TYPE_POSE_INPUT;
				case K::Float: return XR_ACTION_TYPE_FLOAT_INPUT;
				case K::Vec2: return XR_ACTION_TYPE_VECTOR2F_INPUT;
				case K::Haptic: return XR_ACTION_TYPE_VIBRATION_OUTPUT;
				case K::Bool: break;
			}
			return XR_ACTION_TYPE_BOOLEAN_INPUT;
		}

		bool SeatCreateAction(Stack& st, XrActionSet set, XrActionType type, const char* name, const char* localized, XrAction* out)
		{
			XrActionCreateInfo ci = {XR_TYPE_ACTION_CREATE_INFO};
			ci.actionType = type;
			std::strncpy(ci.actionName, name, XR_MAX_ACTION_NAME_SIZE - 1);
			std::strncpy(ci.localizedActionName, localized, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
			ci.countSubactionPaths = 2;
			ci.subactionPaths = st.in.hands;
			return XR_SUCCEEDED(st.xr.CreateAction(set, &ci, out));
		}

		bool CreateSeatInput(Stack& st, int seat)
		{
			namespace PA = PadXRActions;
			SeatInputXr& in = st.in;
			const auto refuse = [&](const char* why) {
				Console.Warning("(VR) Seat input: seat %d has no controller input: %s. Its screen still runs.", seat, why);
				DestroySeatInput(st);
				return false;
			};
			if (!st.xr.has_input)
				return refuse("its runtime lacks an action function");
			if (XR_FAILED(st.xr.StringToPath(st.instance, PA::kLeftHand, &in.hands[0])) ||
				XR_FAILED(st.xr.StringToPath(st.instance, PA::kRightHand, &in.hands[1])))
				return refuse("xrStringToPath(hand) failed");
			{
				XrActionSetCreateInfo si = {XR_TYPE_ACTION_SET_CREATE_INFO};
				std::strncpy(si.actionSetName, "pcsx2_vr", XR_MAX_ACTION_SET_NAME_SIZE - 1);
				std::strncpy(si.localizedActionSetName, "PCSX2 VR", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
				si.priority = 0;
				if (XR_FAILED(st.xr.CreateActionSet(st.instance, &si, &in.core)))
					return refuse("xrCreateActionSet(pcsx2_vr) failed");
			}
			const auto& defs = SeatInput::CoreActions();
			for (size_t i = 0; i < defs.size(); i++)
				if (!SeatCreateAction(st, in.core, SeatActionType(defs[i].kind), defs[i].name, defs[i].localized, &in.core_actions[i]))
					return refuse("a core action could not be created");
			if (XR_SUCCEEDED(st.xr.StringToPath(st.instance, SeatInput::kGamepadUserPath, &in.gamepad)))
			{
				for (int motor = 0; motor < 2; motor++)
				{
					XrActionCreateInfo ci = {XR_TYPE_ACTION_CREATE_INFO};
					ci.actionType = XR_ACTION_TYPE_VIBRATION_OUTPUT;
					std::strncpy(ci.actionName, SeatInput::kGamepadHapticAction[motor], XR_MAX_ACTION_NAME_SIZE - 1);
					std::strncpy(ci.localizedActionName, SeatInput::kGamepadHapticLocalized[motor], XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
					ci.countSubactionPaths = 0;
					if (XR_FAILED(st.xr.CreateAction(in.core, &ci, &in.pad_haptic[motor])))
						in.pad_haptic[motor] = XR_NULL_HANDLE;
				}
				bool inputs_ok = true;
				for (size_t i = 0; inputs_ok && i < PadXR::HeadsetPad::Fill::kInputCount; i++)
				{
					const PadXR::HeadsetPad::Fill::InputDef& d = PadXR::HeadsetPad::Fill::InputDefs()[i];
					XrActionCreateInfo ci = {XR_TYPE_ACTION_CREATE_INFO};
					ci.actionType = d.analog ? XR_ACTION_TYPE_FLOAT_INPUT : XR_ACTION_TYPE_BOOLEAN_INPUT;
					std::strncpy(ci.actionName, d.action, XR_MAX_ACTION_NAME_SIZE - 1);
					std::strncpy(ci.localizedActionName, d.localized, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
					ci.countSubactionPaths = 0;
					inputs_ok = XR_SUCCEEDED(st.xr.CreateAction(in.core, &ci, &in.pad_inputs[i]));
				}
				if (!inputs_ok)
				{
					for (XrAction& action : in.pad_inputs)
					{
						if (action != XR_NULL_HANDLE && st.xr.DestroyAction)
							st.xr.DestroyAction(action);
						action = XR_NULL_HANDLE;
					}
					Console.Warning("(VR) Headset pad: seat %d's gamepad input actions could not be created; no headset pad.", seat);
				}
			}
			else
				in.gamepad = XR_NULL_PATH;
			{
				XrActionSetCreateInfo si = {XR_TYPE_ACTION_SET_CREATE_INFO};
				std::strncpy(si.actionSetName, PA::kActionSetName, XR_MAX_ACTION_SET_NAME_SIZE - 1);
				std::strncpy(si.localizedActionSetName, PA::kActionSetLocalizedName, XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
				si.priority = PA::kActionSetPriority;
				bool padxr_ok = XR_SUCCEEDED(st.xr.CreateActionSet(st.instance, &si, &in.padxr));
				for (int i = 0; padxr_ok && i < PA::ActionCount; i++)
				{
					const PA::ActionDef& def = PA::Actions()[i];
					padxr_ok = SeatCreateAction(st, in.padxr,
						def.type == PA::ActionType::Vector2 ? XR_ACTION_TYPE_VECTOR2F_INPUT : XR_ACTION_TYPE_BOOLEAN_INPUT,
						def.name, def.localized, &in.padxr_actions[i]);
				}
				if (!padxr_ok)
				{
					if (in.padxr != XR_NULL_HANDLE)
						st.xr.DestroyActionSet(in.padxr);
					in.padxr = XR_NULL_HANDLE;
					in.padxr_actions = {};
					Console.Warning("(VR) Seat input: seat %d has no padxr set; its controllers run on the core set alone.", seat);
				}
			}
			const auto action_named = [&](const std::string& name) -> XrAction {
				for (size_t i = 0; i < defs.size(); i++)
					if (name == defs[i].name)
						return in.core_actions[i];
				const int id = PA::FindAction(name);
				return (id < PA::ActionCount) ? in.padxr_actions[id] : XR_NULL_HANDLE;
			};
			bool any_ok = false;
			for (const std::string& profile : SeatInput::Profiles())
			{
				const PA::SubmitFn submit = [&](const std::vector<PA::Binding>& list) {
					std::vector<XrActionSuggestedBinding> b;
					for (const PA::Binding& e : list)
					{
						XrPath path = XR_NULL_PATH;
						const XrAction a = action_named(e.action);
						if (a == XR_NULL_HANDLE || XR_FAILED(st.xr.StringToPath(st.instance, e.path.c_str(), &path)))
							continue;
						b.push_back({a, path});
					}
					XrPath pp = XR_NULL_PATH;
					if (XR_FAILED(st.xr.StringToPath(st.instance, profile.c_str(), &pp)))
						return false;
					XrInteractionProfileSuggestedBinding sb = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
					sb.interactionProfile = pp;
					sb.countSuggestedBindings = static_cast<u32>(b.size());
					sb.suggestedBindings = b.data();
					if (XR_FAILED(st.xr.SuggestInteractionProfileBindings(st.instance, &sb)))
						return false;
					Console.WriteLn("(VR) Seat input: seat %d suggested %zu controller bindings for %s.", seat, b.size(), profile.c_str());
					return true;
				};
				const std::vector<PA::Binding> padxr = in.padxr != XR_NULL_HANDLE ? PA::DefaultPadXRBindings(profile) : std::vector<PA::Binding>{};
				const PA::SuggestResult r = PA::SuggestWithRetry(profile, PA::CoreBindings(profile), padxr, submit);
				if (!r.log.empty())
					Console.Warning("(VR) Seat input: seat %d: %s", seat, r.log.c_str());
				any_ok = any_ok || r.outcome != PA::SuggestOutcome::Refused;
			}
			if (!any_ok)
				return refuse("its runtime accepted no interaction profile's bindings");
			const bool pad_out = in.pad_haptic[0] != XR_NULL_HANDLE && in.pad_haptic[1] != XR_NULL_HANDLE;
			const bool pad_in = in.pad_inputs[0] != XR_NULL_HANDLE;
			if (pad_out || pad_in)
			{
				const auto pad_action = [&in](const std::string& name) -> XrAction {
					for (int motor = 0; motor < 2; motor++)
						if (name == SeatInput::kGamepadHapticAction[motor])
							return in.pad_haptic[motor];
					for (size_t i = 0; i < PadXR::HeadsetPad::Fill::kInputCount; i++)
						if (name == PadXR::HeadsetPad::Fill::InputDefs()[i].action)
							return in.pad_inputs[i];
					return XR_NULL_HANDLE;
				};
				std::vector<XrActionSuggestedBinding> b;
				size_t outputs = 0, inputs = 0;
				for (const PA::Binding& e : SeatInput::GamepadBindings())
				{
					XrPath path = XR_NULL_PATH;
					const XrAction a = pad_action(e.action);
					if (a == XR_NULL_HANDLE || XR_FAILED(st.xr.StringToPath(st.instance, e.path.c_str(), &path)))
						continue;
					b.push_back({a, path});
					(e.path.find("/output/") != std::string::npos ? outputs : inputs)++;
				}
				XrPath pp = XR_NULL_PATH;
				XrInteractionProfileSuggestedBinding sb = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
				sb.countSuggestedBindings = static_cast<u32>(b.size());
				sb.suggestedBindings = b.data();
				const bool complete = (!pad_out || outputs == 2) && (!pad_in || inputs == PadXR::HeadsetPad::Fill::kInputCount);
				const bool ok = complete && XR_SUCCEEDED(st.xr.StringToPath(st.instance, SeatInput::kGamepadProfile, &pp)) &&
								(sb.interactionProfile = pp, XR_SUCCEEDED(st.xr.SuggestInteractionProfileBindings(st.instance, &sb)));
				if (ok && inputs == 0)
					Console.WriteLn("(VR) Seat input: seat %d suggested 2 gamepad rumble outputs for %s (no gamepad input).", seat,
						SeatInput::kGamepadProfile);
				else if (ok)
					Console.WriteLn("(VR) Headset pad: seat %d suggested %zu gamepad inputs and %zu rumble outputs for %s (one suggestion).",
						seat, inputs, outputs, SeatInput::kGamepadProfile);
				else
				{
					in.pad_haptic = {};
					in.pad_inputs = {};
					Console.Warning("(VR) Seat input: seat %d: the runtime rejected %s; its game rumble goes to its controllers only.",
						seat, SeatInput::kGamepadProfile);
					if (pad_in)
						Console.Warning("(VR) Headset pad: seat %d: the runtime rejected %s; no headset pad on this seat.", seat,
							SeatInput::kGamepadProfile);
				}
			}
			const XrActionSet sets[2] = {in.core, in.padxr};
			XrSessionActionSetsAttachInfo ai = {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
			ai.countActionSets = in.padxr != XR_NULL_HANDLE ? 2u : 1u;
			ai.actionSets = sets;
			if (XR_FAILED(st.xr.AttachSessionActionSets(st.session, &ai)))
				return refuse("xrAttachSessionActionSets failed");
			for (int hand = 0; hand < 2; hand++)
			{
				XrActionSpaceCreateInfo sci = {XR_TYPE_ACTION_SPACE_CREATE_INFO};
				sci.subactionPath = in.hands[hand];
				sci.poseInActionSpace.orientation.w = 1.0f;
				sci.action = in.core_actions[0];
				if (XR_FAILED(st.xr.CreateActionSpace(st.session, &sci, &in.aim[hand])))
					in.aim[hand] = XR_NULL_HANDLE;
				sci.action = in.core_actions[1];
				if (XR_FAILED(st.xr.CreateActionSpace(st.session, &sci, &in.grip[hand])))
					in.grip[hand] = XR_NULL_HANDLE;
			}
			in.ok = true;
			Console.WriteLn("(VR) Seat input: seat %d controllers bound on its own instance (core set%s); published as PadXR seat %d.",
				seat, in.padxr != XR_NULL_HANDLE ? " + padxr" : "", SeatInput::SlotForCastSeat(seat));
			return true;
		}

		void SeatHapticTick(Stack& st, int seat, int slot)
		{
			static const int kHaptic = SeatInput::CoreActionIndex("haptic");
			const XrAction haptic = kHaptic >= 0 ? st.in.core_actions[static_cast<size_t>(kHaptic)] : XR_NULL_HANDLE;
			const auto apply = [&](XrAction action, XrPath sub, float amplitude, float seconds) -> XrResult {
				if (!st.xr.ApplyHapticFeedback || action == XR_NULL_HANDLE)
					return XR_ERROR_FUNCTION_UNSUPPORTED;
				XrHapticVibration vibration = {XR_TYPE_HAPTIC_VIBRATION};
				vibration.amplitude = amplitude;
				vibration.duration = static_cast<XrDuration>(static_cast<double>(seconds) * 1e9);
				vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
				XrHapticActionInfo info = {XR_TYPE_HAPTIC_ACTION_INFO};
				info.action = action;
				info.subactionPath = sub;
				return st.xr.ApplyHapticFeedback(st.session, &info, reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
			};
			const auto stop = [&](XrAction action, XrPath sub) {
				if (!st.xr.StopHapticFeedback || action == XR_NULL_HANDLE)
					return;
				XrHapticActionInfo info = {XR_TYPE_HAPTIC_ACTION_INFO};
				info.action = action;
				info.subactionPath = sub;
				st.xr.StopHapticFeedback(st.session, &info);
			};
			for (int hand = 0; hand < 2; hand++)
			{
				const SeatInput::HandFrame f = SeatInput::TakeHandFrame(slot, hand);
				if (f.level > 0.f)
					apply(haptic, st.in.hands[hand], f.level, SeatInput::kLevelPulseSeconds);
				else if (f.stop)
					stop(haptic, st.in.hands[hand]);
				if (!f.pulse)
					continue;
				const XrResult r = apply(haptic, st.in.hands[hand], f.pulse_amplitude, f.pulse_seconds);
				(void)r;
			}
			const SeatInput::GamepadFrame pad = SeatInput::TakeGamepadFrame(slot);
			for (int motor = 0; motor < 2; motor++)
			{
				if (pad.level[motor] > 0.f)
					apply(st.in.pad_haptic[motor], XR_NULL_PATH, pad.level[motor], SeatInput::kLevelPulseSeconds);
				else if (pad.stop[motor])
					stop(st.in.pad_haptic[motor], XR_NULL_PATH);
			}
		}

		bool SeatReadBool(const Stack& st, XrAction a, XrPath sub)
		{
			XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
			gi.action = a;
			gi.subactionPath = sub;
			XrActionStateBoolean s = {XR_TYPE_ACTION_STATE_BOOLEAN};
			return a != XR_NULL_HANDLE && XR_SUCCEEDED(st.xr.GetActionStateBoolean(st.session, &gi, &s)) &&
				   s.isActive == XR_TRUE && s.currentState == XR_TRUE;
		}

		float SeatReadFloat(const Stack& st, XrAction a, XrPath sub)
		{
			XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
			gi.action = a;
			gi.subactionPath = sub;
			XrActionStateFloat s = {XR_TYPE_ACTION_STATE_FLOAT};
			if (a == XR_NULL_HANDLE || XR_FAILED(st.xr.GetActionStateFloat(st.session, &gi, &s)) || s.isActive != XR_TRUE)
				return 0.f;
			return std::isfinite(s.currentState) ? s.currentState : 0.f;
		}

		XrVector2f SeatReadVector2(const Stack& st, XrAction a, XrPath sub)
		{
			XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
			gi.action = a;
			gi.subactionPath = sub;
			XrActionStateVector2f s = {XR_TYPE_ACTION_STATE_VECTOR2F};
			if (a == XR_NULL_HANDLE || XR_FAILED(st.xr.GetActionStateVector2f(st.session, &gi, &s)) || s.isActive != XR_TRUE ||
				!std::isfinite(s.currentState.x) || !std::isfinite(s.currentState.y))
				return {0.f, 0.f};
			return s.currentState;
		}

		bool SeatLocate(const Stack& st, XrSpace space, XrTime time, VRPose* out, std::array<float, 3>* velocity)
		{
			if (space == XR_NULL_HANDLE || time == 0 || !st.xr.LocateSpace)
				return false;
			XrSpaceVelocity v = {XR_TYPE_SPACE_VELOCITY};
			XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION, velocity ? &v : nullptr};
			if (XR_FAILED(st.xr.LocateSpace(space, st.space, time, &loc)))
				return false;
			constexpr XrSpaceLocationFlags kValid = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
			if ((loc.locationFlags & kValid) == kValid)
			{
				out->orientation_xyzw = {loc.pose.orientation.x, loc.pose.orientation.y, loc.pose.orientation.z, loc.pose.orientation.w};
				out->position_xyz = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
				out->valid = true;
			}
			if (velocity && (v.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT) != 0)
				*velocity = {v.linearVelocity.x, v.linearVelocity.y, v.linearVelocity.z};
			return true;
		}

		void SeatHeadsetPadFill(Stack& st, int seat, int slot, bool focused)
		{
			namespace FL = PadXR::HeadsetPad::Fill;
			SeatInputXr& in = st.in;
			FL::Raw raw;
			if (focused && in.pad_inputs[0] != XR_NULL_HANDLE)
			{
				for (size_t i = 0; i < FL::kInputCount; i++)
				{
					XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
					gi.action = in.pad_inputs[i];
					if (FL::InputDefs()[i].analog)
					{
						XrActionStateFloat fs = {XR_TYPE_ACTION_STATE_FLOAT};
						if (XR_SUCCEEDED(st.xr.GetActionStateFloat(st.session, &gi, &fs)))
						{
							raw.active[i] = fs.isActive == XR_TRUE;
							raw.value[i] = fs.currentState;
						}
					}
					else
					{
						XrActionStateBoolean bs = {XR_TYPE_ACTION_STATE_BOOLEAN};
						if (XR_SUCCEEDED(st.xr.GetActionStateBoolean(st.session, &gi, &bs)))
						{
							raw.active[i] = bs.isActive == XR_TRUE;
							raw.value[i] = bs.currentState == XR_TRUE ? 1.0f : 0.0f;
						}
					}
				}
			}
			const bool live = SeatRun(seat);
			const FL::Result r = FL::Decide(live && in.pad_present, focused, raw);
			FL::Apply(static_cast<u32>(slot), r);
			if (const std::string line = FL::LogLineIfChanged(seat, r.set, in.pad_profile, &in.pad_logged); !line.empty())
				Console.WriteLn("%s", line.c_str());
		}

		void SeatInputTick(Stack& st, int seat, XrTime time)
		{
			namespace PA = PadXRActions;
			SeatInputXr& in = st.in;
			const int slot = SeatInput::SlotForCastSeat(seat);
			if (!in.ok || slot < 0)
				return;
			const XrActiveActionSet active_sets[2] = {{in.core, XR_NULL_PATH}, {in.padxr, XR_NULL_PATH}};
			XrActionsSyncInfo si = {XR_TYPE_ACTIONS_SYNC_INFO};
			si.countActiveActionSets = in.padxr != XR_NULL_HANDLE ? 2u : 1u;
			si.activeActionSets = active_sets;
			const XrResult sr = st.xr.SyncActions(st.session, &si);
			if (XR_FAILED(sr))
			{
				if (!in.warned_sync)
				{
					in.warned_sync = true;
					Console.Warning("(VR) Seat input: seat %d xrSyncActions failed (%d); its input reads neutral. Logged once.",
						seat, static_cast<int>(sr));
				}
				SeatInput::PublishNeutralIfActive(slot);
				SeatHeadsetPadFill(st, seat, slot, false);
				return;
			}
			const bool active = sr == XR_SUCCESS;
			if (in.last_active != static_cast<int>(active))
			{
				in.last_active = static_cast<int>(active);
				Console.WriteLn("(VR) Seat input: seat %d controller actions %s (session %sfocused).", seat,
					active ? "active" : "inactive", active ? "" : "not ");
			}
			if ((in.ticks++ % 90) == 0)
			{
				std::array<std::string, 2> names;
				for (int hand = 0; hand < 2; hand++)
				{
					XrInteractionProfileState ps = {XR_TYPE_INTERACTION_PROFILE_STATE};
					char buf[XR_MAX_PATH_LENGTH] = {};
					u32 len = 0;
					if (XR_SUCCEEDED(st.xr.GetCurrentInteractionProfile(st.session, in.hands[hand], &ps)) &&
						ps.interactionProfile != XR_NULL_PATH &&
						XR_SUCCEEDED(st.xr.PathToString(st.instance, ps.interactionProfile, sizeof(buf), &len, buf)))
						names[hand].assign(buf, len > 0 ? len - 1 : 0);
				}
				if (names != in.profiles)
				{
					in.profiles = names;
					Console.WriteLn("(VR) Seat input: seat %d interaction profile: left=%s right=%s", seat,
						names[0].empty() ? "none" : names[0].c_str(), names[1].empty() ? "none" : names[1].c_str());
				}
				bool pad = false;
				in.pad_profile.clear();
				if ((in.pad_haptic[0] != XR_NULL_HANDLE || in.pad_inputs[0] != XR_NULL_HANDLE) && in.gamepad != XR_NULL_PATH)
				{
					XrInteractionProfileState ps = {XR_TYPE_INTERACTION_PROFILE_STATE};
					char buf[XR_MAX_PATH_LENGTH] = {};
					u32 len = 0;
					if (XR_SUCCEEDED(st.xr.GetCurrentInteractionProfile(st.session, in.gamepad, &ps)) &&
						ps.interactionProfile != XR_NULL_PATH &&
						XR_SUCCEEDED(st.xr.PathToString(st.instance, ps.interactionProfile, sizeof(buf), &len, buf)))
					{
						in.pad_profile.assign(buf, len > 0 ? len - 1 : 0);
						pad = in.pad_profile == SeatInput::kGamepadProfile;
					}
				}
				in.pad_present = pad;
				SeatInput::SetGamepadActive(slot, pad);
				if (static_cast<int>(pad) != in.gamepad_logged)
				{
					in.gamepad_logged = static_cast<int>(pad);
					Console.WriteLn("(VR) Seat input: seat %d gamepad %s; its game rumble goes to %s.", seat,
						pad ? "active" : "not active", pad ? "its controllers and the gamepad" : "its controllers");
				}
			}

			SeatHeadsetPadFill(st, seat, slot, active);

			VRInputSnapshot snap;
			snap.actions_active = active;
			const auto& A = in.core_actions;
			for (int hand = 0; hand < 2; hand++)
			{
				VRHandState& h = snap.hands[hand];
				const XrPath sub = in.hands[hand];
				h.a = SeatReadBool(st, A[2], sub);
				h.b = SeatReadBool(st, A[3], sub);
				h.x = SeatReadBool(st, A[4], sub);
				h.y = SeatReadBool(st, A[5], sub);
				h.menu = SeatReadBool(st, A[6], sub);
				h.thumbstick_click = SeatReadBool(st, A[7], sub);
				h.trigger = SeatReadFloat(st, A[8], sub);
				h.grip = SeatReadFloat(st, A[9], sub);
				const XrVector2f stick = SeatReadVector2(st, A[10], sub);
				h.thumbstick_x = stick.x;
				h.thumbstick_y = stick.y;
				SeatLocate(st, in.aim[hand], time, &h.aim_pose, nullptr);
				SeatLocate(st, in.grip[hand], time, &h.grip_pose, &h.grip_linear_velocity);
				snap.hand_profile[hand] = PA::ClassifyProfile(in.profiles[hand]);
			}
			SeatLocate(st, st.view_space, time, &snap.head_pose, nullptr);


			PA::ActionState padxr;
			padxr.active = active && in.padxr != XR_NULL_HANDLE;
			if (in.padxr != XR_NULL_HANDLE)
			{
				for (int hand = 0; hand < 2; hand++)
				{
					PA::HandActions& h = padxr.hands[hand];
					const XrPath sub = in.hands[hand];
					h.system = SeatReadBool(st, in.padxr_actions[PA::System], sub);
					h.menu_select = SeatReadBool(st, in.padxr_actions[PA::MenuSelect], sub);
					h.menu_back = SeatReadBool(st, in.padxr_actions[PA::MenuBack], sub);
					h.talk = SeatReadBool(st, in.padxr_actions[PA::Talk], sub);
					const XrVector2f nav = SeatReadVector2(st, in.padxr_actions[PA::MenuNavigate], sub);
					h.navigate_x = nav.x;
					h.navigate_y = nav.y;
				}
			}
			const s64 now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
			const u32 ev = in.events.Step(padxr.SystemHeld(), padxr.active, false, now_ms);
			if (ev & PA::EventRecentre)
				in.recenter_own = true;
			if ((ev & (PA::EventMenuOpen | PA::EventMenuClose)) && !in.oq9_logged)
			{
				in.oq9_logged = true;
				Console.WriteLn("(VR) Seat input: seat %d system short press: no action is assigned to it yet. Logged once.", seat);
			}
			if (SeatRun(seat))
				SeatInput::Publish(slot, PA::CoreSnapshotToPublish(snap, padxr), padxr);
			SeatHapticTick(st, seat, slot);

		}

		bool CreateStack(Stack& st, int seat)
		{
			const std::string dir = VR::ResolveSeatRuntimeDir(seat);
			st.dir = dir;
			st.seat = seat;
			if (seat > 1 && dir.empty())
			{
				Console.Error("(VR) SeatSession: seat %d has no runtime dir (--vr-seat-dirs or [VR] XrSeatRuntimeDirs) — not starting.", seat);
				return false;
			}
			if (!st.fn.LoadBase())
			{
				Console.Error("(VR) SeatSession: could not dlopen libvulkan.");
				return false;
			}
			const std::string manifest = VR::ResolveSeatRuntimeJson(seat);
			if (manifest.empty())
			{
				Console.Error("(VR) SeatSession: no usable runtime manifest for seat %d: not starting (a named one that is missing is reported above; with none named, set XR_RUNTIME_JSON or [VR] XrSeatRuntimeJsons).", seat);
				return false;
			}
			if (!st.xr.Negotiate(manifest))
				return false;

			{
				ScopedSeatDir bind(seat, dir);
				if (!bind.Begun())
					return false;
				XrInstanceCreateInfo ici = {XR_TYPE_INSTANCE_CREATE_INFO};
				std::strncpy(ici.applicationInfo.applicationName, "PenguinScreen2-Seat", XR_MAX_APPLICATION_NAME_SIZE - 1);
				std::strncpy(ici.applicationInfo.engineName, "PenguinScreen2", XR_MAX_ENGINE_NAME_SIZE - 1);
				ici.applicationInfo.applicationVersion = 1;
				ici.applicationInfo.engineVersion = 1;
				ici.applicationInfo.apiVersion = XR_API_VERSION_1_0;
				std::vector<XrExtensionProperties> props;
				if (st.xr.EnumerateInstanceExtensionProperties)
				{
					u32 n = 0;
					if (XR_SUCCEEDED(st.xr.EnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr)) && n > 0)
					{
						props.assign(n, {XR_TYPE_EXTENSION_PROPERTIES});
						if (XR_SUCCEEDED(st.xr.EnumerateInstanceExtensionProperties(nullptr, n, &n, props.data())))
							props.resize(n);
						else
							props.clear();
					}
				}
				std::vector<const char*> offered;
				for (const XrExtensionProperties& ep : props)
					offered.push_back(ep.extensionName);
				const char* binding = ChooseVulkanBinding(offered.data(), offered.size());
				if (!binding)
				{
					Console.Error("(VR) SeatSession: seat %d's runtime does not offer XR_KHR_vulkan_enable2 (%zu "
								  "extension(s) offered); the seat has no other Vulkan binding — not starting.",
						seat, offered.size());
					return false;
				}
				Console.WriteLn("(VR) SeatSession: seat %d Vulkan binding: %s.", seat, binding);
				const char* exts[3] = {binding, nullptr, nullptr};
				ici.enabledExtensionCount = 1;
				for (const char* name : offered)
				{
					if (name && std::strcmp(name, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME) == 0)
					{
						exts[ici.enabledExtensionCount++] = XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME;
						st.has_cylinder = true;
						break;
					}
				}
				st.xr.has_runtime_clock = false;
				for (const char* name : offered)
				{
					if (name && std::strcmp(name, XRExtensions::kRuntimeClock) == 0)
					{
						exts[ici.enabledExtensionCount++] = XRExtensions::kRuntimeClock;
						st.xr.has_runtime_clock = true;
						break;
					}
				}
				ici.enabledExtensionNames = exts;
				if (!XrOk(st.xr.CreateInstance(&ici, &st.instance), "xrCreateInstance(seat)"))
					return false;
				st.sock = FindRuntimeSocket(dir);
				Console.WriteLn("(VR) SeatSession: seat %d instance up (runtime dir %s; socket %s)", seat,
					dir.empty() ? "<default>" : dir.c_str(), st.sock.empty() ? "<none found>" : st.sock.c_str());

			}
			if (!sk_seat_bind_phase_wait(seat))
				return false;
			if (!st.xr.LoadForInstance(st.instance))
			{
				Console.Error("(VR) SeatSession: XR function table incomplete.");
				return false;
			}
			{
				XrSystemGetInfo sgi2 = {XR_TYPE_SYSTEM_GET_INFO};
				sgi2.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
				XrResult sr = XR_ERROR_FORM_FACTOR_UNAVAILABLE;
				SetState(seat, State::Waiting);
				while (SeatRun(seat))
				{
					sr = st.xr.GetSystem(st.instance, &sgi2, &st.system);
					if (XR_SUCCEEDED(sr))
						break;
					Observation o;
					o.get_system = sr;
					o.socket_seen = !st.sock.empty();
					o.socket_now = SocketPresent(st.sock);
					if ((st.fail_reason = RuntimeFailure(o)) != nullptr)
						return false;
					std::this_thread::sleep_for(std::chrono::seconds(1));
				}
				if (!XR_SUCCEEDED(sr))
					return false;
			}
			sk_seat_set_max_image_width(seat, 0);
			if (st.xr.GetSystemProperties)
			{
				XrSystemProperties sp = {XR_TYPE_SYSTEM_PROPERTIES};
				if (XR_SUCCEEDED(st.xr.GetSystemProperties(st.instance, st.system, &sp)))
				{
					st.system_name = sp.systemName;
					sk_seat_set_max_image_width(seat, sp.graphicsProperties.maxSwapchainImageWidth);
					Console.WriteLn("(VR) SeatSession: seat %d runtime's widest swapchain image: %u x %u px.", seat,
						sp.graphicsProperties.maxSwapchainImageWidth, sp.graphicsProperties.maxSwapchainImageHeight);
				}
			}

			PFN_xrGetVulkanGraphicsRequirements2KHR pGetReq = nullptr;
			PFN_xrCreateVulkanInstanceKHR pCreateInst = nullptr;
			PFN_xrGetVulkanGraphicsDevice2KHR pGetDev = nullptr;
			PFN_xrCreateVulkanDeviceKHR pCreateDev = nullptr;
#define LOADX(fnname, var) \
	if (!XrOk(st.xr.gipa(st.instance, fnname, reinterpret_cast<PFN_xrVoidFunction*>(&var)), fnname)) \
		return false
			LOADX("xrGetVulkanGraphicsRequirements2KHR", pGetReq);
			LOADX("xrCreateVulkanInstanceKHR", pCreateInst);
			LOADX("xrGetVulkanGraphicsDevice2KHR", pGetDev);
			LOADX("xrCreateVulkanDeviceKHR", pCreateDev);
#undef LOADX

			XrGraphicsRequirementsVulkanKHR req = {XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
			if (!XrOk(pGetReq(st.instance, st.system, &req), "xrGetVulkanGraphicsRequirements2KHR"))
				return false;

			VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
			ai.pApplicationName = "PenguinScreen2-Seat";
			ai.apiVersion = VK_API_VERSION_1_1;
			VkInstanceCreateInfo vici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
			vici.pApplicationInfo = &ai;
			XrVulkanInstanceCreateInfoKHR xici = {XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
			xici.systemId = st.system;
			xici.pfnGetInstanceProcAddr = st.fn.GetInstanceProcAddr;
			xici.vulkanCreateInfo = &vici;
			VkResult vkr = VK_SUCCESS;
			if (!XrOk(pCreateInst(st.instance, &xici, &st.vk_instance, &vkr), "xrCreateVulkanInstanceKHR") ||
				!VkOk(vkr, "vkCreateInstance(seat)"))
				return false;
			if (!st.fn.LoadForInstance(st.vk_instance))
			{
				Console.Error("(VR) SeatSession: vulkan function table incomplete.");
				return false;
			}

			XrVulkanGraphicsDeviceGetInfoKHR gdi = {XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
			gdi.systemId = st.system;
			gdi.vulkanInstance = st.vk_instance;
			if (!XrOk(pGetDev(st.instance, &gdi, &st.vk_phys), "xrGetVulkanGraphicsDevice2KHR"))
				return false;

			u32 qf_count = 0;
			st.fn.GetPhysicalDeviceQueueFamilyProperties(st.vk_phys, &qf_count, nullptr);
			std::vector<VkQueueFamilyProperties> qf(qf_count);
			st.fn.GetPhysicalDeviceQueueFamilyProperties(st.vk_phys, &qf_count, qf.data());
			st.vk_queue_family = 0;
			for (u32 i = 0; i < qf_count; i++)
			{
				if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
				{
					st.vk_queue_family = i;
					break;
				}
			}
			const float prio = 1.0f;
			VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
			qci.queueFamilyIndex = st.vk_queue_family;
			qci.queueCount = 1;
			qci.pQueuePriorities = &prio;
			VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
			dci.queueCreateInfoCount = 1;
			dci.pQueueCreateInfos = &qci;
			XrVulkanDeviceCreateInfoKHR xdci = {XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
			xdci.systemId = st.system;
			xdci.pfnGetInstanceProcAddr = st.fn.GetInstanceProcAddr;
			xdci.vulkanPhysicalDevice = st.vk_phys;
			xdci.vulkanCreateInfo = &dci;
			if (!XrOk(pCreateDev(st.instance, &xdci, &st.vk_device, &vkr), "xrCreateVulkanDeviceKHR") ||
				!VkOk(vkr, "vkCreateDevice(seat)"))
				return false;
			st.fn.GetDeviceQueue(st.vk_device, st.vk_queue_family, 0, &st.vk_queue);

			XrGraphicsBindingVulkanKHR gb = {XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
			gb.instance = st.vk_instance;
			gb.physicalDevice = st.vk_phys;
			gb.device = st.vk_device;
			gb.queueFamilyIndex = st.vk_queue_family;
			gb.queueIndex = 0;
			XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO};
			sci.next = &gb;
			sci.systemId = st.system;
			if (!XrOk(st.xr.CreateSession(st.instance, &sci, &st.session), "xrCreateSession(seat)"))
				return false;

			XrReferenceSpaceCreateInfo rci = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
			rci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
			rci.poseInReferenceSpace.orientation.w = 1.0f;
			if (!XrOk(st.xr.CreateReferenceSpace(st.session, &rci, &st.space), "xrCreateReferenceSpace(seat)"))
				return false;
			{
				XrReferenceSpaceCreateInfo vci = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
				vci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
				vci.poseInReferenceSpace.orientation.w = 1.0f;
				if (!XR_SUCCEEDED(st.xr.CreateReferenceSpace(st.session, &vci, &st.view_space)))
					st.view_space = XR_NULL_HANDLE;
			}
			CreateSeatInput(st, seat);

			{
				u32 fn = 0;
				std::vector<int64_t> formats;
				if (XR_SUCCEEDED(st.xr.EnumerateSwapchainFormats(st.session, 0, &fn, nullptr)) && fn > 0)
				{
					formats.resize(fn);
					if (!XrOk(st.xr.EnumerateSwapchainFormats(st.session, fn, &fn, formats.data()),
							"xrEnumerateSwapchainFormats(seat)"))
						return false;
					formats.resize(fn);
				}
				std::string offered;
				char name[32];
				for (int64_t f : formats)
				{
					offered += XRSwapchainFormat::FormatName(f, name, sizeof(name));
					offered += ' ';
				}
				const XRSwapchainFormat::Choice pick = ChooseSwapchainFormat(formats.data(), formats.size(), false
				);
				if (pick.rung == XRSwapchainFormat::Rung::Unsupported)
				{
					Console.Error("(VR) SeatSession: seat %d: no offered swapchain format is reachable by a built "
								  "conversion rung. Offered: %s. Not starting.",
						seat, offered.c_str());
					return false;
				}
				st.format = pick.format;
				st.swap_rb = (pick.rung == XRSwapchainFormat::Rung::BlitSwizzle);
				Console.WriteLn("(VR) SeatSession: seat %d swapchain format: %s via %s%s (%s; offered: %s).", seat,
					XRSwapchainFormat::FormatName(pick.format, name, sizeof(name)), XRSwapchainFormat::RungName(pick.rung),
					st.swap_rb ? " (red/blue swapped on the CPU)" : "",
					pick.srgb ? "sRGB, gamma correct" : "UNORM, brightness may be off", offered.c_str());
			}

			VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
			pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
			pci.queueFamilyIndex = st.vk_queue_family;
			if (!VkOk(st.fn.CreateCommandPool(st.vk_device, &pci, nullptr, &st.vk_pool), "vkCreateCommandPool"))
				return false;
			VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
			cai.commandPool = st.vk_pool;
			cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			cai.commandBufferCount = 1;
			if (!VkOk(st.fn.AllocateCommandBuffers(st.vk_device, &cai, &st.vk_cmd), "vkAllocateCommandBuffers"))
				return false;
			VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
			if (!VkOk(st.fn.CreateFence(st.vk_device, &fci, nullptr, &st.vk_fence), "vkCreateFence"))
				return false;
			return true;
		}

		bool EnsureSwapchain(Stack& st, u32 w, u32 h)
		{
			if (st.swapchain != XR_NULL_HANDLE && st.chain_w == w && st.chain_h == h)
				return true;
			if (st.swapchain != XR_NULL_HANDLE)
			{
				st.xr.DestroySwapchain(st.swapchain);
				st.swapchain = XR_NULL_HANDLE;
				st.images.clear();
			}
			st.chain_generation++;
			XrSwapchainCreateInfo ci = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
			ci.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
			ci.format = st.format;
			ci.sampleCount = 1;
			ci.width = w;
			ci.height = h;
			ci.faceCount = 1;
			ci.arraySize = 1;
			ci.mipCount = 1;
			if (!XrOk(st.xr.CreateSwapchain(st.session, &ci, &st.swapchain), "xrCreateSwapchain(seat)"))
				return false;
			u32 n = 0;
			st.xr.EnumerateSwapchainImages(st.swapchain, 0, &n, nullptr);
			st.images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
			if (!XrOk(st.xr.EnumerateSwapchainImages(st.swapchain, n, &n,
					reinterpret_cast<XrSwapchainImageBaseHeader*>(st.images.data())),
					"xrEnumerateSwapchainImages(seat)"))
				return false;
			st.chain_w = w;
			st.chain_h = h;
			Console.WriteLn("(VR) SeatSession: swapchain %ux%u (%zu images)", w, h, st.images.size());
			return true;
		}

		bool EnsureStaging(Stack& st, size_t bytes)
		{
			if (st.staging != VK_NULL_HANDLE && st.staging_size >= bytes)
				return true;
			if (st.staging != VK_NULL_HANDLE)
			{
				st.fn.DestroyBuffer(st.vk_device, st.staging, nullptr);
				st.fn.FreeMemory(st.vk_device, st.staging_mem, nullptr);
				st.staging = VK_NULL_HANDLE;
				st.staging_map = nullptr;
			}
			VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
			bci.size = bytes;
			bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
			if (!VkOk(st.fn.CreateBuffer(st.vk_device, &bci, nullptr, &st.staging), "vkCreateBuffer(staging)"))
				return false;
			VkMemoryRequirements mr;
			st.fn.GetBufferMemoryRequirements(st.vk_device, st.staging, &mr);
			VkPhysicalDeviceMemoryProperties mp;
			st.fn.GetPhysicalDeviceMemoryProperties(st.vk_phys, &mp);
			u32 type = UINT32_MAX;
			for (u32 i = 0; i < mp.memoryTypeCount; i++)
			{
				const VkMemoryPropertyFlags want =
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
				if ((mr.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
				{
					type = i;
					break;
				}
			}
			if (type == UINT32_MAX)
				return false;
			VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
			mai.allocationSize = mr.size;
			mai.memoryTypeIndex = type;
			if (!VkOk(st.fn.AllocateMemory(st.vk_device, &mai, nullptr, &st.staging_mem), "vkAllocateMemory(staging)") ||
				!VkOk(st.fn.BindBufferMemory(st.vk_device, st.staging, st.staging_mem, 0), "vkBindBufferMemory") ||
				!VkOk(st.fn.MapMemory(st.vk_device, st.staging_mem, 0, VK_WHOLE_SIZE, 0, &st.staging_map), "vkMapMemory"))
				return false;
			st.staging_size = bytes;
			return true;
		}

		u32 FindMemType(const Stack& st, u32 bits, VkMemoryPropertyFlags want)
		{
			VkPhysicalDeviceMemoryProperties mp;
			st.fn.GetPhysicalDeviceMemoryProperties(st.vk_phys, &mp);
			for (u32 i = 0; i < mp.memoryTypeCount; i++)
			{
				if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
					return i;
			}
			return UINT32_MAX;
		}

		bool ProjLoadFns(Stack& st)
		{
			ProjFns& f = st.proj.f;
#define LOADP(name) \
	f.name = reinterpret_cast<PFN_vk##name>(st.fn.GetInstanceProcAddr(st.vk_instance, "vk" #name)); \
	if (!f.name) \
		return false
			LOADP(GetPhysicalDeviceProperties);
			LOADP(CreateImage);
			LOADP(DestroyImage);
			LOADP(GetImageMemoryRequirements);
			LOADP(BindImageMemory);
			LOADP(CreateImageView);
			LOADP(DestroyImageView);
			LOADP(CreateRenderPass);
			LOADP(DestroyRenderPass);
			LOADP(CreateFramebuffer);
			LOADP(DestroyFramebuffer);
			LOADP(CreateShaderModule);
			LOADP(DestroyShaderModule);
			LOADP(CreatePipelineLayout);
			LOADP(DestroyPipelineLayout);
			LOADP(CreateGraphicsPipelines);
			LOADP(DestroyPipeline);
			LOADP(CreateDescriptorSetLayout);
			LOADP(DestroyDescriptorSetLayout);
			LOADP(CreateDescriptorPool);
			LOADP(DestroyDescriptorPool);
			LOADP(AllocateDescriptorSets);
			LOADP(UpdateDescriptorSets);
			LOADP(CreateSampler);
			LOADP(DestroySampler);
			LOADP(CmdBeginRenderPass);
			LOADP(CmdEndRenderPass);
			LOADP(CmdBindPipeline);
			LOADP(CmdBindDescriptorSets);
			LOADP(CmdSetViewport);
			LOADP(CmdSetScissor);
			LOADP(CmdDraw);
			LOADP(CmdCopyImageToBuffer);
#undef LOADP
			return true;
		}

		void ProjFail(Stack& st, int seat, const char* why)
		{
			st.proj.failed = true;
			st.proj.why = why;
			Console.Warning("(VR) SeatSession: seat %d projector could not start (%s); the curve rule's projector answer is "
							"the flat quad on this seat.", seat, why);
		}

		bool ProjEnsurePass(Stack& st, int seat)
		{
			SeatProj& pj = st.proj;
			if (pj.ready)
				return true;
			if (pj.failed)
				return false;
			if (!st.xr.LocateViews || !st.xr.EnumerateViewConfigurationViews)
			{
				ProjFail(st, seat, "the runtime does not give xrLocateViews or xrEnumerateViewConfigurationViews");
				return false;
			}
			if (!ProjLoadFns(st))
			{
				ProjFail(st, seat, "a Vulkan function is missing");
				return false;
			}
			const ProjFns& f = pj.f;
			VkDevice dev = st.vk_device;
			const VkFormat fmt = static_cast<VkFormat>(st.format);

			VkAttachmentDescription att = {};
			att.format = fmt;
			att.samples = VK_SAMPLE_COUNT_1_BIT;
			att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
			att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			att.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
			VkSubpassDescription sub = {};
			sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			sub.colorAttachmentCount = 1;
			sub.pColorAttachments = &ref;
			VkRenderPassCreateInfo rpci = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
			rpci.attachmentCount = 1;
			rpci.pAttachments = &att;
			rpci.subpassCount = 1;
			rpci.pSubpasses = &sub;
			if (f.CreateRenderPass(dev, &rpci, nullptr, &pj.render_pass) != VK_SUCCESS)
			{
				ProjFail(st, seat, "vkCreateRenderPass failed");
				return false;
			}

			VkDescriptorSetLayoutBinding b[2] = {};
			b[0].binding = 0;
			b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			b[0].descriptorCount = 1;
			b[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
			b[1].binding = 1;
			b[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			b[1].descriptorCount = 4;
			b[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
			VkDescriptorSetLayoutCreateInfo dslci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
			dslci.bindingCount = 2;
			dslci.pBindings = b;
			VkPipelineLayoutCreateInfo plci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
			plci.setLayoutCount = 1;
			plci.pSetLayouts = &pj.ds_layout;
			if (f.CreateDescriptorSetLayout(dev, &dslci, nullptr, &pj.ds_layout) != VK_SUCCESS ||
				f.CreatePipelineLayout(dev, &plci, nullptr, &pj.pipeline_layout) != VK_SUCCESS)
			{
				ProjFail(st, seat, "the descriptor or pipeline layout could not be made");
				return false;
			}

			namespace SP = VR::SeatProjector;
			static_assert(SP::kVkVertexStageBit == static_cast<u32>(VK_SHADER_STAGE_VERTEX_BIT) &&
						  SP::kVkFragmentStageBit == static_cast<u32>(VK_SHADER_STAGE_FRAGMENT_BIT));
			VkShaderModule mods[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
			VkPipelineShaderStageCreateInfo stages[2] = {
				{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
			SP::MakePipelineStages(VkShaderModuleCreateInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}, mods, stages,
				[&](const VkShaderModuleCreateInfo& smci, VkShaderModule* module) {
					return f.CreateShaderModule(dev, &smci, nullptr, module) == VK_SUCCESS;
				});
			bool pipe_ok = false;
			if (mods[0] && mods[1])
			{
				VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
				VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
				ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
				VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
				vp.viewportCount = 1;
				vp.scissorCount = 1;
				VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
				rs.polygonMode = VK_POLYGON_MODE_FILL;
				rs.cullMode = VK_CULL_MODE_NONE;
				rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
				rs.lineWidth = 1.0f;
				VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
				ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
				VkPipelineColorBlendAttachmentState cba = {};
				cba.blendEnable = VK_FALSE;
				cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
				                     VK_COLOR_COMPONENT_A_BIT;
				VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
				cb.attachmentCount = 1;
				cb.pAttachments = &cba;
				const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
				VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
				ds.dynamicStateCount = 2;
				ds.pDynamicStates = dyn;
				VkGraphicsPipelineCreateInfo gp = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
				gp.stageCount = 2;
				gp.pStages = stages;
				gp.pVertexInputState = &vi;
				gp.pInputAssemblyState = &ia;
				gp.pViewportState = &vp;
				gp.pRasterizationState = &rs;
				gp.pMultisampleState = &ms;
				gp.pColorBlendState = &cb;
				gp.pDynamicState = &ds;
				gp.layout = pj.pipeline_layout;
				gp.renderPass = pj.render_pass;
				gp.subpass = 0;
				pipe_ok = (f.CreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gp, nullptr, &pj.pipeline) == VK_SUCCESS);
			}
			for (VkShaderModule m : mods)
			{
				if (m)
					f.DestroyShaderModule(dev, m, nullptr);
			}
			if (!pipe_ok)
			{
				ProjFail(st, seat, "its pipeline could not be made");
				return false;
			}

			VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
			sci.magFilter = VK_FILTER_LINEAR;
			sci.minFilter = VK_FILTER_LINEAR;
			sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
			sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			sci.maxLod = 0.0f;
			if (f.CreateSampler(dev, &sci, nullptr, &pj.sampler) != VK_SUCCESS)
			{
				ProjFail(st, seat, "vkCreateSampler failed");
				return false;
			}

			VkPhysicalDeviceProperties props = {};
			f.GetPhysicalDeviceProperties(st.vk_phys, &props);
			const VkDeviceSize align = std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 16);
			pj.ubo_stride = ((sizeof(vrsp_eye_uniforms) + align - 1) / align) * align;
			VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
			bci.size = pj.ubo_stride * 2;
			bci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
			if (st.fn.CreateBuffer(dev, &bci, nullptr, &pj.ubo) != VK_SUCCESS)
			{
				ProjFail(st, seat, "its uniform buffer could not be made");
				return false;
			}
			VkMemoryRequirements mr;
			st.fn.GetBufferMemoryRequirements(dev, pj.ubo, &mr);
			const u32 type = FindMemType(st, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
			VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
			mai.allocationSize = mr.size;
			mai.memoryTypeIndex = type;
			void* map = nullptr;
			if (type == UINT32_MAX || st.fn.AllocateMemory(dev, &mai, nullptr, &pj.ubo_mem) != VK_SUCCESS ||
				st.fn.BindBufferMemory(dev, pj.ubo, pj.ubo_mem, 0) != VK_SUCCESS ||
				st.fn.MapMemory(dev, pj.ubo_mem, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS)
			{
				ProjFail(st, seat, "its uniform memory could not be made");
				return false;
			}
			pj.ubo_map = static_cast<u8*>(map);

			const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8}};
			VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
			dpci.maxSets = 2;
			dpci.poolSizeCount = 2;
			dpci.pPoolSizes = sizes;
			const VkDescriptorSetLayout layouts[2] = {pj.ds_layout, pj.ds_layout};
			VkDescriptorSetAllocateInfo dsai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
			dsai.descriptorSetCount = 2;
			dsai.pSetLayouts = layouts;
			if (f.CreateDescriptorPool(dev, &dpci, nullptr, &pj.ds_pool) != VK_SUCCESS ||
				(dsai.descriptorPool = pj.ds_pool, f.AllocateDescriptorSets(dev, &dsai, pj.ds) != VK_SUCCESS))
			{
				ProjFail(st, seat, "its descriptor sets could not be made");
				return false;
			}
			pj.ready = true;
			Console.WriteLn("(VR) SeatSession: seat %d projector pass ready (the projector's shaders compiled for the seat's "
							"device).", seat);
			return true;
		}

		void ProjDestroySources(Stack& st)
		{
			SeatProj& pj = st.proj;
			for (int i = 0; i < 2; i++)
			{
				if (pj.src_view[i])
					pj.f.DestroyImageView(st.vk_device, pj.src_view[i], nullptr);
				if (pj.src[i])
					pj.f.DestroyImage(st.vk_device, pj.src[i], nullptr);
				if (pj.src_mem[i])
					st.fn.FreeMemory(st.vk_device, pj.src_mem[i], nullptr);
				pj.src_view[i] = VK_NULL_HANDLE;
				pj.src[i] = VK_NULL_HANDLE;
				pj.src_mem[i] = VK_NULL_HANDLE;
				pj.src_w[i] = pj.src_h[i] = 0;
			}
			pj.src_count = 0;
			pj.have_sources = false;
		}

		bool ProjEnsureSources(Stack& st, const VR::SeatProjector::Source* srcs, u32 count)
		{
			SeatProj& pj = st.proj;
			bool same = (pj.src_count == count);
			for (u32 i = 0; same && i < count; i++)
				same = (pj.src_w[i] == static_cast<u32>(srcs[i].w) && pj.src_h[i] == static_cast<u32>(srcs[i].h));
			if (same)
				return true;
			ProjDestroySources(st);
			for (u32 i = 0; i < count; i++)
			{
				VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
				ici.imageType = VK_IMAGE_TYPE_2D;
				ici.format = static_cast<VkFormat>(st.format);
				ici.extent = {static_cast<u32>(srcs[i].w), static_cast<u32>(srcs[i].h), 1};
				ici.mipLevels = 1;
				ici.arrayLayers = 1;
				ici.samples = VK_SAMPLE_COUNT_1_BIT;
				ici.tiling = VK_IMAGE_TILING_OPTIMAL;
				ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
				ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				if (pj.f.CreateImage(st.vk_device, &ici, nullptr, &pj.src[i]) != VK_SUCCESS)
					return false;
				VkMemoryRequirements mr;
				pj.f.GetImageMemoryRequirements(st.vk_device, pj.src[i], &mr);
				VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
				mai.allocationSize = mr.size;
				mai.memoryTypeIndex = FindMemType(st, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
				if (mai.memoryTypeIndex == UINT32_MAX ||
					st.fn.AllocateMemory(st.vk_device, &mai, nullptr, &pj.src_mem[i]) != VK_SUCCESS ||
					pj.f.BindImageMemory(st.vk_device, pj.src[i], pj.src_mem[i], 0) != VK_SUCCESS)
					return false;
				VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
				vci.image = pj.src[i];
				vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
				vci.format = ici.format;
				vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
				if (pj.f.CreateImageView(st.vk_device, &vci, nullptr, &pj.src_view[i]) != VK_SUCCESS)
					return false;
				pj.src_w[i] = static_cast<u32>(srcs[i].w);
				pj.src_h[i] = static_cast<u32>(srcs[i].h);
			}
			pj.src_count = count;
			for (int eye = 0; eye < 2; eye++)
			{
				VkDescriptorBufferInfo dbi = {pj.ubo, pj.ubo_stride * static_cast<VkDeviceSize>(eye), sizeof(vrsp_eye_uniforms)};
				VkDescriptorImageInfo dii[4];
				for (int k = 0; k < 4; k++)
					dii[k] = {pj.sampler, pj.src_view[(static_cast<u32>(k) < count) ? k : 0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
				VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
				w[0].dstSet = pj.ds[eye];
				w[0].dstBinding = 0;
				w[0].descriptorCount = 1;
				w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
				w[0].pBufferInfo = &dbi;
				w[1].dstSet = pj.ds[eye];
				w[1].dstBinding = 1;
				w[1].descriptorCount = 4;
				w[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
				w[1].pImageInfo = dii;
				pj.f.UpdateDescriptorSets(st.vk_device, 2, w, 0, nullptr);
			}
			return true;
		}

		bool ProjUpload(Stack& st, const VR::SeatProjector::Plan& plan, u32 stride)
		{
			SeatProj& pj = st.proj;
			if (!ProjEnsureSources(st, plan.sources, plan.source_count))
			{
				ProjDestroySources(st);
				return false;
			}
			VkCommandBufferBeginInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
			cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			st.fn.BeginCommandBuffer(st.vk_cmd, &cbi);
			for (u32 i = 0; i < pj.src_count; i++)
			{
				VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
				b.srcAccessMask = 0;
				b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
				b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				b.image = pj.src[i];
				b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
				st.fn.CmdPipelineBarrier(st.vk_cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
					0, nullptr, 0, nullptr, 1, &b);
				VkBufferImageCopy region = {};
				region.bufferOffset = static_cast<VkDeviceSize>(plan.sources[i].y) * stride + static_cast<VkDeviceSize>(plan.sources[i].x) * 4;
				region.bufferRowLength = stride / 4;
				region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				region.imageExtent = {pj.src_w[i], pj.src_h[i], 1};
				st.fn.CmdCopyBufferToImage(st.vk_cmd, st.staging, pj.src[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
				VkImageMemoryBarrier r = b;
				r.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				r.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				r.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
				r.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				st.fn.CmdPipelineBarrier(st.vk_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
					0, nullptr, 0, nullptr, 1, &r);
			}
			st.fn.EndCommandBuffer(st.vk_cmd);
			VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
			si.commandBufferCount = 1;
			si.pCommandBuffers = &st.vk_cmd;
			st.fn.ResetFences(st.vk_device, 1, &st.vk_fence);
			if (st.fn.QueueSubmit(st.vk_queue, 1, &si, st.vk_fence) != VK_SUCCESS)
				return false;
			st.fn.WaitForFences(st.vk_device, 1, &st.vk_fence, VK_TRUE, UINT64_MAX);
			pj.have_sources = true;
			return true;
		}

		void ProjDestroySwapchain(Stack& st)
		{
			SeatProj& pj = st.proj;
			for (VkFramebuffer fb : pj.framebuffers)
			{
				if (fb)
					pj.f.DestroyFramebuffer(st.vk_device, fb, nullptr);
			}
			for (VkImageView v : pj.views)
			{
				if (v)
					pj.f.DestroyImageView(st.vk_device, v, nullptr);
			}
			pj.framebuffers.clear();
			pj.views.clear();
			pj.images.clear();
			if (pj.swapchain != XR_NULL_HANDLE)
				st.xr.DestroySwapchain(pj.swapchain);
			pj.swapchain = XR_NULL_HANDLE;
			pj.wait_pending = false;
		}

		bool ProjEnsureSwapchain(Stack& st, int seat)
		{
			SeatProj& pj = st.proj;
			if (pj.swapchain != XR_NULL_HANDLE)
				return true;
			u32 n = 0;
			XrViewConfigurationView vcv[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
			if (XR_FAILED(st.xr.EnumerateViewConfigurationViews(st.instance, st.system,
					XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, vcv)) || n < 2)
			{
				ProjFail(st, seat, "xrEnumerateViewConfigurationViews failed");
				return false;
			}
			const u32 w = std::max(vcv[0].recommendedImageRectWidth, vcv[1].recommendedImageRectWidth);
			const u32 h = std::max(vcv[0].recommendedImageRectHeight, vcv[1].recommendedImageRectHeight);
			XrSwapchainCreateInfo ci = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
			ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
			ci.format = st.format;
			ci.sampleCount = 1;
			ci.width = w;
			ci.height = h;
			ci.faceCount = 1;
			ci.arraySize = 2;
			ci.mipCount = 1;
			if (w == 0 || h == 0 || XR_FAILED(st.xr.CreateSwapchain(st.session, &ci, &pj.swapchain)))
			{
				pj.swapchain = XR_NULL_HANDLE;
				ProjFail(st, seat, "its swapchain could not be made");
				return false;
			}
			u32 count = 0;
			st.xr.EnumerateSwapchainImages(pj.swapchain, 0, &count, nullptr);
			pj.images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
			if (count == 0 || XR_FAILED(st.xr.EnumerateSwapchainImages(pj.swapchain, count, &count,
								  reinterpret_cast<XrSwapchainImageBaseHeader*>(pj.images.data()))))
			{
				ProjDestroySwapchain(st);
				ProjFail(st, seat, "its swapchain images could not be listed");
				return false;
			}
			pj.views.assign(count * 2, VK_NULL_HANDLE);
			pj.framebuffers.assign(count * 2, VK_NULL_HANDLE);
			for (u32 i = 0; i < count; i++)
			{
				for (u32 eye = 0; eye < 2; eye++)
				{
					VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
					vci.image = pj.images[i].image;
					vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
					vci.format = static_cast<VkFormat>(st.format);
					vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, eye, 1};
					VkImageView& view = pj.views[i * 2 + eye];
					VkFramebufferCreateInfo fci = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
					fci.renderPass = pj.render_pass;
					fci.attachmentCount = 1;
					fci.width = w;
					fci.height = h;
					fci.layers = 1;
					if (pj.f.CreateImageView(st.vk_device, &vci, nullptr, &view) != VK_SUCCESS ||
						(fci.pAttachments = &view, pj.f.CreateFramebuffer(st.vk_device, &fci, nullptr, &pj.framebuffers[i * 2 + eye]) != VK_SUCCESS))
					{
						ProjDestroySwapchain(st);
						ProjFail(st, seat, "its framebuffers could not be made");
						return false;
					}
				}
			}
			pj.sc_w = w;
			pj.sc_h = h;
			Console.WriteLn("(VR) SeatSession: seat %d projector swapchain %ux%u x2 (the runtime's recommended view, %u images).",
				seat, w, h, count);
			return true;
		}


		bool ProjRenderInner(Stack& st, int seat, const SeatScreen::Plan& screen, XrSpace space, XrTime display_time);
		bool ProjRender(Stack& st, int seat, const SeatScreen::Plan& screen, XrSpace space, XrTime display_time)
		{
			SeatProj& pj = st.proj;
			pj.drawn_set = false;
			const bool ok = ProjRenderInner(st, seat, screen, space, display_time);
			if (pj.drawn_set)
				VR::SeatProjector::KeepOrAdopt(pj.kept, pj.drawn, ok);
			if (ok)
			{
				pj.released[0] = pj.drawn[0];
				pj.released[1] = pj.drawn[1];
			}
			for (int e = 0; e < 2; e++)
			{
				const VR::SeatProjector::View& k = pj.kept[e];
				pj.pviews[e].pose = {{k.pose.orientation.x, k.pose.orientation.y, k.pose.orientation.z, k.pose.orientation.w},
					{k.pose.position.x, k.pose.position.y, k.pose.position.z}};
				pj.pviews[e].fov = {k.fov.angle_left, k.fov.angle_right, k.fov.angle_up, k.fov.angle_down};
			}
			return ok;
		}
		bool ProjRenderInner(Stack& st, int seat, const SeatScreen::Plan& screen, XrSpace space, XrTime display_time)
		{
			SeatProj& pj = st.proj;
			const auto nothing = [&](const char* why) {
				if (!pj.warned_render)
				{
					pj.warned_render = true;
					Console.Warning("(VR) SeatSession: seat %d projector drew no layer: %s; the last image it released is shown "
									"again, at the pose it was drawn for (said once).", seat, why);
				}
				return false;
			};
			if (!pj.ready)
				return nothing("its pass is not up");
			if (!pj.have_sources)
				return nothing("no picture in its sources yet");
			if (!ProjEnsureSwapchain(st, seat))
				return false;
			XrViewLocateInfo vli = {XR_TYPE_VIEW_LOCATE_INFO};
			vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
			vli.displayTime = display_time;
			vli.space = space;
			XrViewState vs = {XR_TYPE_VIEW_STATE};
			XrView xv[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
			u32 n = 0;
			const XrResult lr = st.xr.LocateViews(st.session, &vli, &vs, 2, &n, xv);
			const XrViewStateFlags need = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
			if (XR_FAILED(lr) || n < 2 || (vs.viewStateFlags & need) != need)
			{
				if (!pj.warned_locate)
				{
					pj.warned_locate = true;
					Console.Warning("(VR) SeatSession: seat %d projector: xrLocateViews returned %d, flags 0x%llx; no screen "
									"layer this frame.", seat, static_cast<int>(lr), static_cast<unsigned long long>(vs.viewStateFlags));
				}
				return false;
			}
			float lq[2][4], lp[2][3], lf[2][4];
			for (int e = 0; e < 2; e++)
			{
				lq[e][0] = xv[e].pose.orientation.x; lq[e][1] = xv[e].pose.orientation.y;
				lq[e][2] = xv[e].pose.orientation.z; lq[e][3] = xv[e].pose.orientation.w;
				lp[e][0] = xv[e].pose.position.x; lp[e][1] = xv[e].pose.position.y; lp[e][2] = xv[e].pose.position.z;
				lf[e][0] = xv[e].fov.angleLeft; lf[e][1] = xv[e].fov.angleRight; lf[e][2] = xv[e].fov.angleUp;
				lf[e][3] = xv[e].fov.angleDown;
			}
			VR::SeatProjector::View views[2];
			VR::SeatProjector::ViewsFromLocated(lq, lp, lf, views);
			pj.drawn[0] = views[0];
			pj.drawn[1] = views[1];
			pj.drawn_set = true;
			const VR::SeatProjector::Plan plan = VR::SeatProjector::Build(screen, pj.img_w, pj.img_h, views,
				static_cast<int>(pj.sc_w), static_cast<int>(pj.sc_h));
			if (plan.list_error != VRSP_OK)
				return nothing("the projector core refused the screen's cylinder");
			if (!plan.eyes[0].draw && !plan.eyes[1].draw)
				return nothing("the screen is in neither eye's view");

			u32 idx = pj.pending_index;
			if (!pj.wait_pending)
			{
				XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
				if (XR_FAILED(st.xr.AcquireSwapchainImage(pj.swapchain, &ai, &idx)))
					return nothing("xrAcquireSwapchainImage failed");
				pj.pending_index = idx;
				pj.wait_pending = true;
			}
			XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
			wi.timeout = kSeatImageWaitNs;
			const XrResult wr = st.xr.WaitSwapchainImage(pj.swapchain, &wi);
			if (wr == XR_TIMEOUT_EXPIRED)
				return false;
			pj.wait_pending = false;
			if (XR_FAILED(wr))
				return nothing("xrWaitSwapchainImage failed");
			bool rendered = false;
			{
				VkCommandBufferBeginInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
				cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
				st.fn.BeginCommandBuffer(st.vk_cmd, &cbi);
				for (u32 eye = 0; eye < 2; eye++)
				{
					const VR::SeatProjector::Eye& e = plan.eyes[eye];
					std::memcpy(pj.ubo_map + pj.ubo_stride * eye, &e.u, sizeof(e.u));
					VkClearValue clear = {};
					clear.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
					VkRenderPassBeginInfo rpbi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
					rpbi.renderPass = pj.render_pass;
					rpbi.framebuffer = pj.framebuffers[idx * 2 + eye];
					rpbi.renderArea = {{e.rect.x, e.rect.y}, {static_cast<u32>(e.rect.w), static_cast<u32>(e.rect.h)}};
					rpbi.clearValueCount = 1;
					rpbi.pClearValues = &clear;
					pj.f.CmdBeginRenderPass(st.vk_cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
					if (e.draw)
					{
						pj.f.CmdBindPipeline(st.vk_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pj.pipeline);
						const VkViewport vp = {static_cast<float>(e.rect.x), static_cast<float>(e.rect.y),
							static_cast<float>(e.rect.w), static_cast<float>(e.rect.h), 0.0f, 1.0f};
						const VkRect2D sc = rpbi.renderArea;
						pj.f.CmdSetViewport(st.vk_cmd, 0, 1, &vp);
						pj.f.CmdSetScissor(st.vk_cmd, 0, 1, &sc);
						pj.f.CmdBindDescriptorSets(st.vk_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pj.pipeline_layout, 0, 1,
							&pj.ds[eye], 0, nullptr);
						pj.f.CmdDraw(st.vk_cmd, 3, 1, 0, 0);
					}
					pj.f.CmdEndRenderPass(st.vk_cmd);
					XrCompositionLayerProjectionView& v = pj.new_views[eye];
					v.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
					v.next = nullptr;
					v.pose = xv[eye].pose;
					v.fov = {e.declared.angle_left, e.declared.angle_right, e.declared.angle_up, e.declared.angle_down};
					v.subImage = {pj.swapchain, {{e.rect.x, e.rect.y}, {e.rect.w, e.rect.h}}, eye};
				}
				st.fn.EndCommandBuffer(st.vk_cmd);
				VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
				si.commandBufferCount = 1;
				si.pCommandBuffers = &st.vk_cmd;
				st.fn.ResetFences(st.vk_device, 1, &st.vk_fence);
				if (st.fn.QueueSubmit(st.vk_queue, 1, &si, st.vk_fence) == VK_SUCCESS)
				{
					st.fn.WaitForFences(st.vk_device, 1, &st.vk_fence, VK_TRUE, UINT64_MAX);
					rendered = true;
				}
			}
			XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
			const bool released = XR_SUCCEEDED(st.xr.ReleaseSwapchainImage(pj.swapchain, &ri));
			if (!rendered)
				return nothing("its draw could not be submitted");
			if (!released)
				return nothing("xrReleaseSwapchainImage failed");
			for (int e = 0; e < 2; e++)
			{
				pj.pviews[e].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
				pj.pviews[e].next = nullptr;
				pj.pviews[e].subImage = pj.new_views[e].subImage;
			}
			pj.ever_released = true;
			if (plan.list.count > 0)
				pj.last_cyl = plan.list.cyl[0];
			pj.layer.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION;
			pj.layer.next = nullptr;
			pj.layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
			pj.layer.space = space;
			pj.layer.viewCount = 2;
			pj.layer.views = pj.pviews;
			if (!pj.logged_ready)
			{
				pj.logged_ready = true;
				Console.WriteLn("(VR) SeatSession: seat %d projector drawing: %s, %u source(s), %ux%u per eye, the seat's own "
								"views, display rate.", seat, screen.stereo ? "stereo" : "mono", plan.source_count, pj.sc_w, pj.sc_h);
			}
			return true;
		}

		void ProjDestroy(Stack& st)
		{
			SeatProj& pj = st.proj;
			if (!pj.f.DestroyImage)
				return;
			ProjDestroySwapchain(st);
			ProjDestroySources(st);
			VkDevice dev = st.vk_device;
			if (pj.ds_pool)
				pj.f.DestroyDescriptorPool(dev, pj.ds_pool, nullptr);
			if (pj.ubo)
				st.fn.DestroyBuffer(dev, pj.ubo, nullptr);
			if (pj.ubo_mem)
				st.fn.FreeMemory(dev, pj.ubo_mem, nullptr);
			if (pj.sampler)
				pj.f.DestroySampler(dev, pj.sampler, nullptr);
			if (pj.pipeline)
				pj.f.DestroyPipeline(dev, pj.pipeline, nullptr);
			if (pj.pipeline_layout)
				pj.f.DestroyPipelineLayout(dev, pj.pipeline_layout, nullptr);
			if (pj.ds_layout)
				pj.f.DestroyDescriptorSetLayout(dev, pj.ds_layout, nullptr);
			if (pj.render_pass)
				pj.f.DestroyRenderPass(dev, pj.render_pass, nullptr);
			pj = SeatProj{};
		}

		void DestroyStack(Stack& st)
		{
			if (st.vk_device != VK_NULL_HANDLE && st.fn.DeviceWaitIdle)
				st.fn.DeviceWaitIdle(st.vk_device);
			if (st.vk_device != VK_NULL_HANDLE)
				ProjDestroy(st);
			if (st.swapchain != XR_NULL_HANDLE && st.xr.DestroySwapchain)
				st.xr.DestroySwapchain(st.swapchain);
			DestroySeatInput(st);
			if (st.view_space != XR_NULL_HANDLE && st.xr.DestroySpace)
				st.xr.DestroySpace(st.view_space);
			if (st.space != XR_NULL_HANDLE && st.xr.DestroySpace)
				st.xr.DestroySpace(st.space);
			if (st.session != XR_NULL_HANDLE && st.xr.DestroySession)
				st.xr.DestroySession(st.session);
			if (st.staging != VK_NULL_HANDLE)
			{
				st.fn.DestroyBuffer(st.vk_device, st.staging, nullptr);
				st.fn.FreeMemory(st.vk_device, st.staging_mem, nullptr);
			}
			if (st.vk_fence != VK_NULL_HANDLE)
				st.fn.DestroyFence(st.vk_device, st.vk_fence, nullptr);
			if (st.vk_pool != VK_NULL_HANDLE)
				st.fn.DestroyCommandPool(st.vk_device, st.vk_pool, nullptr);
			if (st.vk_device != VK_NULL_HANDLE)
				st.fn.DestroyDevice(st.vk_device, nullptr);
			if (st.vk_instance != VK_NULL_HANDLE && st.fn.DestroyInstance)
				st.fn.DestroyInstance(st.vk_instance, nullptr);
			if (st.instance != XR_NULL_HANDLE && st.xr.DestroyInstance)
				st.xr.DestroyInstance(st.instance);
			st.fn.Unload();
			st.xr.Unload();
			st = {};
		}

		const char* PumpEvents(Stack& st)
		{
			XrEventDataBuffer ev = {XR_TYPE_EVENT_DATA_BUFFER};
			XrResult pr;
			while ((pr = st.xr.PollEvent(st.instance, &ev)) == XR_SUCCESS)
			{
				Observation o;
				o.instance_loss = (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING);
				if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
					o.session_state = reinterpret_cast<const XrEventDataSessionStateChanged*>(&ev)->state;
				if (const char* why = RuntimeFailure(o))
					return why;
				if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
				{
					const auto* sc = reinterpret_cast<const XrEventDataSessionStateChanged*>(&ev);
					if (sc->state == XR_SESSION_STATE_READY && !st.session_running)
					{
						XrSessionBeginInfo bi = {XR_TYPE_SESSION_BEGIN_INFO};
						bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
						if (XrOk(st.xr.BeginSession(st.session, &bi), "xrBeginSession(seat)"))
						{
							st.session_running = true;
							Console.WriteLn("(VR) SeatSession: session RUNNING — seat screen live.");
							Console.WriteLn("(VR) Seat %d: session RUNNING (runtime dir %s).", st.seat,
								st.dir.empty() ? "<default>" : st.dir.c_str());
						}
					}
					else if (sc->state == XR_SESSION_STATE_STOPPING && st.session_running)
					{
						st.xr.EndSession(st.session);
						st.session_running = false;
						Console.WriteLn("(VR) SeatSession: session stopped by runtime.");
						Console.WriteLn("(VR) Seat %d: session stopped by its runtime.", st.seat);
					}
				}
				ev = {XR_TYPE_EVENT_DATA_BUFFER};
			}
			Observation o;
			o.poll = pr;
			return RuntimeFailure(o);
		}

		void Fail(int seat, const std::string& dir, const char* why)
		{
			SetState(seat, State::Failed);
			Console.Error("(VR) SeatSession: seat %d FAILED (%s); runtime dir %s. Not restarted. "
						  "The game and the primary headset continue.",
				seat, why, dir.empty() ? "<default>" : dir.c_str());
		}

		void ThreadBody(int seat);

		int64_t SeatRuntimeClockNow(const Stack& st)
		{
			return RuntimeClock::Now(st.instance, st.xr.ConvertRuntimeClock);
		}

		void ThreadMain(int seat)
		{
			try
			{
				ThreadBody(seat);
			}
			catch (const std::exception& e)
			{
				Console.Error("(VR) SeatSession: runtime exception — seat screen down (%s). "
							  "The game and the primary headset continue.", e.what());
				if (SeatRun(seat))
					Fail(seat, VR::ResolveSeatRuntimeDir(seat), "its runtime threw (the line above)");
			}
			catch (...)
			{
				Console.Error("(VR) SeatSession: unknown exception — seat screen down. "
							  "The game and the primary headset continue.");
				if (SeatRun(seat))
					Fail(seat, VR::ResolveSeatRuntimeDir(seat), "its runtime threw (the line above)");
			}
			sk_seat_set_up(seat, 0);
		}

		void ThreadBody(int seat)
		{
			Stack st;
			if (!CreateStack(st, seat))
			{
				const std::string dir = st.dir;
				const char* why = st.fail_reason;
				DestroyStack(st);
				SeatInput::Retire(SeatInput::SlotForCastSeat(seat));
				sk_seat_set_up(seat, 0);
				if (SeatRun(seat))
					Fail(seat, dir, why ? why : "its runtime could not be set up; the error is above");
				else
					SetState(seat, State::Idle);
				return;
			}
			sk_seat_set_up(seat, 1);
			struct SeatRecenterAsk
			{
				int seat;
				int load(std::memory_order) const { return sk_seat_recenter_pending(seat); }
				void store(int, std::memory_order) const { (void)sk_seat_take_recenter(seat); }
				int exchange(int, std::memory_order) const { return sk_seat_take_recenter(seat); }
			};
			const SeatRecenterAsk s_recenter_asker{seat};
			const std::string seat_dir = st.dir;
			auto next_sock_check = std::chrono::steady_clock::now();
			const char* failed = nullptr;

			std::vector<u8> frame_buf(SeatCast::kMaxFrameBytes);
			u64 last_seq = 0;
			SeatCast::Frame fr = {};
			XRFrameHealth::Streak streak;
			PredictGuard::State predict_guard;
			char predict_who[16];
			std::snprintf(predict_who, sizeof(predict_who), "seat %d", seat);
			bool predict_clock = st.xr.ConvertRuntimeClock != nullptr;
			{
				char line[160];
				PredictGuard::ModeLine(line, sizeof(line), predict_who, predict_clock);
				Console.WriteLn("%s", line);
			}
			SwapchainWait::FailureTracker wait_failures;
			bool wait_pending = false;
			u32 pending_index = 0;
			u32 pending_generation = 0;
			u32 released_generation = 0;
			bool lost = false;
			const auto loss = [&](XrResult res, const char* call) {
				Console.Error("(VR) SeatSession: %s failed (%d) — seat session lost; seat screen down. "
							  "The game and the primary headset continue.", call, static_cast<int>(res));
				lost = true;
				failed = "its frame calls kept failing: the session is lost";
			};

			while (SeatRun(seat))
			{
				sk_seat_heartbeat(seat);
				if ((failed = PumpEvents(st)) != nullptr)
					break;
				if (!st.sock.empty() && std::chrono::steady_clock::now() >= next_sock_check)
				{
					next_sock_check = std::chrono::steady_clock::now() + std::chrono::seconds(1);
					Observation o;
					o.socket_seen = true;
					o.socket_now = SocketPresent(st.sock);
					if ((failed = RuntimeFailure(o)) != nullptr)
						break;
				}
				SetState(seat, st.session_running ? State::Running : State::Waiting);
				if (!st.session_running)
				{
					SeatInput::PublishNeutralIfActive(SeatInput::SlotForCastSeat(seat));
					PadXR::HeadsetPad::Clear(static_cast<u32>(SeatInput::SlotForCastSeat(seat)));
					std::this_thread::sleep_for(std::chrono::milliseconds(50));
					continue;
				}

				XrFrameState fs = {XR_TYPE_FRAME_STATE};
				XrFrameWaitInfo fwi = {XR_TYPE_FRAME_WAIT_INFO};
				const XrResult wr = st.xr.WaitFrame(st.session, &fwi, &fs);
				if (streak.Record(wr))
				{
					loss(wr, "xrWaitFrame");
					break;
				}
				if (!XR_SUCCEEDED(wr))
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(50));
					continue;
				}
				const int64_t predict_now = PredictGuard::Now();
				const int64_t predict_now_xr = predict_clock ? SeatRuntimeClockNow(st) : 0;
				if (PredictGuard::ClockNotice(predict_guard, predict_clock, predict_now_xr, predict_now))
				{
					char line[200];
					PredictGuard::ClockLine(line, sizeof(line), predict_who, predict_guard);
					Console.Warning("%s", line);
				}
				{
					const PredictGuard::Result g = PredictGuard::Take(
						predict_guard, fs.predictedDisplayTime, fs.predictedDisplayPeriod, predict_now, predict_now_xr);
					if (g.log)
					{
						char line[320];
						PredictGuard::Line(line, sizeof(line), predict_who, g, predict_guard);
						Console.Warning("%s", line);
					}
					fs.predictedDisplayTime = g.time;
				}
				XrFrameBeginInfo fbi = {XR_TYPE_FRAME_BEGIN_INFO};
				XrResult br = st.xr.BeginFrame(st.session, &fbi);
				while (XR_FAILED(br) && br != XR_ERROR_SESSION_NOT_RUNNING && SeatRun(seat))
				{
					if (streak.Record(br))
					{
						loss(br, "xrBeginFrame");
						break;
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
					br = st.xr.BeginFrame(st.session, &fbi);
				}
				if (lost)
					break;
				streak.Record(br);
				if (!XR_SUCCEEDED(br))
					continue;

				SeatInputTick(st, seat, fs.predictedDisplayTime);

				if (s_recenter_asker.load(std::memory_order_acquire) != 0 || st.in.recenter_own)
				{
					if (!st.xr.LocateSpace || st.view_space == XR_NULL_HANDLE)
					{
						st.in.recenter_own = false;
						s_recenter_asker.store(0, std::memory_order_release);
						if (!st.recenter_refused_logged)
						{
							st.recenter_refused_logged = true;
							Console.Warning("(VR) Seat recenter: seat %d cannot recenter: its runtime %s.", seat,
								!st.xr.LocateSpace ? "has no xrLocateSpace" : "gave no VIEW space");
						}
					}
					else
					{
						XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
						const bool located = XR_SUCCEEDED(st.xr.LocateSpace(st.view_space, st.space, fs.predictedDisplayTime, &loc));
						SeatRecenter::Head head;
						head.qx = loc.pose.orientation.x;
						head.qy = loc.pose.orientation.y;
						head.qz = loc.pose.orientation.z;
						head.qw = loc.pose.orientation.w;
						head.px = loc.pose.position.x;
						head.py = loc.pose.position.y;
						head.pz = loc.pose.position.z;
						head.orientation_valid = located && (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
						head.position_valid = located && (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT);
						if (SeatRecenter::Reanchor(st.anchor, head, DisplayFit::Fit{}))
						{
							const int asker = s_recenter_asker.exchange(0, std::memory_order_acq_rel);
							if (asker != 0)
								Console.WriteLn("(VR) %s", SeatRecenter::FormatLine(seat, static_cast<SeatRecenter::Asker>(asker),
									st.anchor).c_str());
							else
								Console.WriteLn("(VR) Seat recenter: seat %d recentered its screen on its own system long hold.", seat);
							st.in.recenter_own = false;
						}
					}
				}

				const bool got = SeatCast::ConsumeLatest(seat, last_seq, frame_buf.data(), frame_buf.size(), &fr);
				bool have_image = (st.swapchain != XR_NULL_HANDLE && released_generation == st.chain_generation);
				const auto fill_staging = [&]() {
					if (!st.swap_rb)
					{
						std::memcpy(st.staging_map, fr.pixels, static_cast<size_t>(fr.stride) * fr.height);
					}
					else
					{
						const size_t words = static_cast<size_t>(fr.stride) / 4 * fr.height;
						const u32* in = reinterpret_cast<const u32*>(fr.pixels);
						u32* out = static_cast<u32*>(st.staging_map);
						for (size_t i = 0; i < words; i++)
							out[i] = XRSwapchainFormat::SwapRedBlue(in[i]);
					}
				};
				if (got)
				{
					last_seq = fr.seq;
					bool to_projector = false;
					{
						const SeatScreen::Held consumed = {fr.screen, fr.layout == SeatCast::Layout::SideBySide,
							fr.display_aspect, fr.width, fr.height};
						const SeatScreen::SeatInputs pin = SeatScreen::InputsFor(consumed, st.has_cylinder, !st.proj.failed);
						const SeatScreen::Plan pplan = SeatScreen::Decide(pin);
						if (pplan.shape == SeatScreen::Shape::Projector && ProjEnsurePass(st, seat) &&
							EnsureStaging(st, static_cast<size_t>(fr.stride) * fr.height))
						{
							fill_staging();
							VR::SeatProjector::View no_views[2] = {};
							const VR::SeatProjector::Plan sp = VR::SeatProjector::Build(pplan, fr.width, fr.height, no_views, 1, 1);
							const bool uploaded = ProjUpload(st, sp, fr.stride);
							if (!uploaded && !st.proj.warned_upload)
							{
								st.proj.warned_upload = true;
								Console.Warning("(VR) SeatSession: seat %d projector: a picture could not be uploaded to its sources "
												"(%s); it keeps showing the last picture it has (said once).", seat,
									st.proj.have_sources ? "the copy did not submit" : "its source images could not be made");
							}
							if (uploaded)
							{
								to_projector = true;
								st.proj.img_w = fr.width;
								st.proj.img_h = fr.height;
								st.held = SeatScreen::HeldAfter(st.held, consumed, true);
							}
						}
					}
					if (!to_projector && EnsureSwapchain(st, fr.width, fr.height) &&
						EnsureStaging(st, static_cast<size_t>(fr.stride) * fr.height))
					{
						fill_staging();
						if (wait_pending && pending_generation != st.chain_generation)
							wait_pending = false;
						if (!wait_pending)
						{
							u32 idx = 0;
							XrSwapchainImageAcquireInfo ac = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
							if (XR_SUCCEEDED(st.xr.AcquireSwapchainImage(st.swapchain, &ac, &idx)))
							{
								pending_index = idx;
								pending_generation = st.chain_generation;
								wait_pending = true;
							}
						}
						bool ready = false;
						if (wait_pending)
						{
							XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
							wi.timeout = kSeatImageWaitNs;
							const XrResult ir = st.xr.WaitSwapchainImage(st.swapchain, &wi);
							switch (SwapchainWait::OnWait(wait_failures, ir))
							{
								case SwapchainWait::Action::Use:
									wait_pending = false;
									ready = true;
									break;
								case SwapchainWait::Action::Reacquire:
									wait_pending = false;
									break;
								case SwapchainWait::Action::Lost:
									loss(ir, "xrWaitSwapchainImage");
									break;
								case SwapchainWait::Action::Hold:
								default:
									break;
							}
						}
						const u32 img_index = pending_index;
						if (ready)
						{
							VkCommandBufferBeginInfo cb = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
							cb.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
							st.fn.BeginCommandBuffer(st.vk_cmd, &cb);
							VkImageMemoryBarrier to_dst = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
							to_dst.srcAccessMask = 0;
							to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
							to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
							to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
							to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
							to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
							to_dst.image = st.images[img_index].image;
							to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
							st.fn.CmdPipelineBarrier(st.vk_cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
								VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_dst);
							VkBufferImageCopy region = {};
							region.bufferRowLength = fr.stride / 4;
							region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
							region.imageExtent = {fr.width, fr.height, 1};
							st.fn.CmdCopyBufferToImage(st.vk_cmd, st.staging, st.images[img_index].image,
								VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
							VkImageMemoryBarrier to_ro = to_dst;
							to_ro.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
							to_ro.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
							to_ro.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
							to_ro.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
							st.fn.CmdPipelineBarrier(st.vk_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
								VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_ro);
							st.fn.EndCommandBuffer(st.vk_cmd);
							VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
							si.commandBufferCount = 1;
							si.pCommandBuffers = &st.vk_cmd;
							st.fn.ResetFences(st.vk_device, 1, &st.vk_fence);
							st.fn.QueueSubmit(st.vk_queue, 1, &si, st.vk_fence);
							st.fn.WaitForFences(st.vk_device, 1, &st.vk_fence, VK_TRUE, UINT64_MAX);
							XrSwapchainImageReleaseInfo rel = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
							const bool released = XR_SUCCEEDED(st.xr.ReleaseSwapchainImage(st.swapchain, &rel));
							if (released)
								released_generation = st.chain_generation;
							SeatScreen::Held consumed = {fr.screen, fr.layout == SeatCast::Layout::SideBySide,
								fr.display_aspect, fr.width, fr.height};
							bool record_released = released;
							st.held = SeatScreen::HeldAfter(st.held, consumed, record_released);
							have_image = (released_generation == st.chain_generation);
						}
					}
				}

				XrCompositionLayerQuad quads[2] = {{XR_TYPE_COMPOSITION_LAYER_QUAD}, {XR_TYPE_COMPOSITION_LAYER_QUAD}};
				XrCompositionLayerCylinderKHR cyls[2] = {
					{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR}, {XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR}};
				const XrCompositionLayerBaseHeader* layers[2] = {};
				u32 layer_count = 0;
				if (have_image || st.proj.have_sources)
				{
					SeatScreen::SeatInputs sin = SeatScreen::InputsFor(st.held, st.has_cylinder, !st.proj.failed);
					sin.anchor = st.anchor;
					const SeatScreen::Plan plan = SeatScreen::Decide(sin);
					const XrSpace layer_space = (plan.follow_head && st.view_space != XR_NULL_HANDLE) ? st.view_space : st.space;
					if (plan.shape == SeatScreen::Shape::Projector)
					{
						const bool drawn = st.proj.have_sources && ProjRender(st, seat, plan, layer_space, fs.predictedDisplayTime);
						if (drawn || st.proj.ever_released)
						{
							layers[0] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&st.proj.layer);
							layer_count = 1;
						}
					}
					else if (st.proj.ever_released || st.proj.have_sources)
					{
						st.proj.ever_released = false;
						st.proj.have_sources = false;
					}
					for (u32 e = 0; plan.shape != SeatScreen::Shape::Projector && have_image && e < plan.count && e < 2; e++)
					{
						const SeatScreen::Layer& pl = plan.layers[e];
						const XrSwapchainSubImage sub = {st.swapchain, {{pl.rect_x, pl.rect_y}, {pl.rect_w, pl.rect_h}}, 0};
						const XrEyeVisibility vis = (pl.eye == 1) ? XR_EYE_VISIBILITY_LEFT :
						                            (pl.eye == 2) ? XR_EYE_VISIBILITY_RIGHT : XR_EYE_VISIBILITY_BOTH;
						const XrPosef pose = {{pl.quat[0], pl.quat[1], pl.quat[2], pl.quat[3]}, {pl.pos[0], pl.pos[1], pl.pos[2]}};
						if (plan.shape == SeatScreen::Shape::Cylinder)
						{
							XrCompositionLayerCylinderKHR& cyl = cyls[e];
							cyl.layerFlags = 0;
							cyl.space = layer_space;
							cyl.eyeVisibility = vis;
							cyl.subImage = sub;
							cyl.pose = pose;
							cyl.radius = pl.radius;
							cyl.centralAngle = pl.central_angle;
							cyl.aspectRatio = pl.aspect_ratio;
							layers[e] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&cyl);
						}
						else
						{
							XrCompositionLayerQuad& quad = quads[e];
							quad.layerFlags = 0;
							quad.space = layer_space;
							quad.eyeVisibility = vis;
							quad.subImage = sub;
							quad.pose = pose;
							quad.size = {pl.quad_w, pl.quad_h};
							layers[e] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
						}
					}
					if (plan.shape != SeatScreen::Shape::Projector)
						layer_count = have_image ? ((plan.count < 2) ? plan.count : 2) : 0;
					{
						char who[16];
						std::snprintf(who, sizeof(who), "seat %d", seat);
						SeatScreen::LineFacts facts = SeatScreen::SeatFacts(sin, plan);
						const float ax = plan.follow_head ? 0.0f : st.anchor.x;
						const float ay = plan.follow_head ? 0.0f : st.anchor.y;
						const float az = plan.follow_head ? 0.0f : st.anchor.z;
						if (layer_count > 0 && plan.shape == SeatScreen::Shape::Cylinder)
							SeatScreen::FactsFromCylinder(facts, cyls[0].radius, cyls[0].centralAngle, cyls[0].aspectRatio,
								cyls[0].pose.position.y - ay);
						else if (layer_count > 0 && plan.shape == SeatScreen::Shape::Quad)
							SeatScreen::FactsFromQuad(facts, quads[0].size.width, quads[0].size.height, quads[0].pose.position.x - ax,
								quads[0].pose.position.y - ay, quads[0].pose.position.z - az, quads[0].pose.orientation.x,
								quads[0].pose.orientation.y, quads[0].pose.orientation.z, quads[0].pose.orientation.w,
								sin.screen.voffset_m);
						else if (layer_count > 0 && plan.shape == SeatScreen::Shape::Projector)
							SeatScreen::FactsFromCylinder(facts, st.proj.last_cyl.radius, st.proj.last_cyl.central_angle,
								st.proj.last_cyl.aspect_ratio, st.proj.last_cyl.pose.position.y - ay);
						std::string line = SeatScreen::FormatLine(who, facts);
						if (SeatScreen::ShowsSomething(facts) && line != st.screen_line)
						{
							Console.WriteLn("(VR) Shared screen: %s", line.c_str());
							st.screen_line = std::move(line);
						}
						if (plan.no_projector && !st.no_projector_logged)
						{
							st.no_projector_logged = true;
							Console.WriteLn("(VR) Shared screen: seat %d's screen is flat while player 1's is curved: the seat's "
											"projector could not run: %s (cylinder layer %s, forceFallback=%s).",
								seat, st.proj.why ? st.proj.why : "unknown", st.has_cylinder ? "advertised" : "not advertised",
								ScreenCurve::ForceName(sin.screen.force_fallback));
						}
					}
					const bool sbs = plan.stereo;
					const u32 eye_w = SeatCast::EyeWidth(st.held.width, sbs);
					constexpr float kDeg = 180.0f / 3.14159265f;
					if (plan.shape == SeatScreen::Shape::Quad && plan.count > 0)
					{
						const float qw = plan.layers[0].quad_w;
						const float h = plan.layers[0].quad_h;
						const float aspect = (h > 0.0f) ? qw / h : 1.0f;
						const float dist = -plan.layers[0].pos[2];
						if (static_cast<int>(sbs) != st.draw_logged_layout || eye_w != st.draw_logged_w || st.chain_h != st.draw_logged_h ||
							!st.draw_line.empty())
						{
							st.draw_logged_layout = static_cast<int>(sbs);
							st.draw_logged_w = eye_w;
							st.draw_logged_h = st.chain_h;
							st.draw_line.clear();
							const float ang_h = 2.0f * std::atan(0.5f * h / dist) * kDeg;
							const float ang_w = 2.0f * std::atan(0.5f * qw / dist) * kDeg;
							if (sbs)
								Console.WriteLn("(VR) SeatSession: drawing stereo: two eye quads (LEFT reads the left half, RIGHT "
												"the right half), %ux%u each, shown %.2f m x %.2f m at %.1f m = %.1f x %.1f deg "
												"(display aspect %.3f).",
									eye_w, st.chain_h, qw, h, dist, ang_w, ang_h, aspect);
							else
								Console.WriteLn("(VR) SeatSession: drawing mono: one quad to both eyes, %ux%u, shown %.2f m x "
												"%.2f m at %.1f m = %.1f x %.1f deg (display aspect %.3f).",
									eye_w, st.chain_h, qw, h, dist, ang_w, ang_h, aspect);
							Console.WriteLn("(VR) Seat %d: drawing %s quads, %ux%u per eye.", seat, sbs ? "stereo" : "mono", eye_w,
								st.chain_h);
						}
					}
					else if (plan.shape == SeatScreen::Shape::Cylinder && plan.count > 0)
					{
						const SeatScreen::Layer& l0 = plan.layers[0];
						const float arc = l0.central_angle * kDeg;
						const float ch = (l0.aspect_ratio > 0.0f) ? l0.radius * l0.central_angle / l0.aspect_ratio : 0.0f;
						char buf[320];
						if (sbs)
							std::snprintf(buf, sizeof(buf), "(VR) SeatSession: drawing stereo: two eye cylinders (LEFT reads the left "
								"half, RIGHT the right half), %ux%u each, radius %.2f m, arc %.1f deg, %.2f m tall (aspect %.3f).",
								eye_w, st.chain_h, l0.radius, arc, ch, l0.aspect_ratio);
						else
							std::snprintf(buf, sizeof(buf), "(VR) SeatSession: drawing mono: one cylinder to both eyes, %ux%u, radius "
								"%.2f m, arc %.1f deg, %.2f m tall (aspect %.3f).",
								eye_w, st.chain_h, l0.radius, arc, ch, l0.aspect_ratio);
						if (st.draw_line != buf)
						{
							st.draw_line = buf;
							st.draw_logged_layout = -1;
							Console.WriteLn("%s", buf);
							Console.WriteLn("(VR) Seat %d: drawing %s cylinders, %ux%u per eye.", seat, sbs ? "stereo" : "mono",
								eye_w, st.chain_h);
						}
					}
				}
				XrFrameEndInfo fei = {XR_TYPE_FRAME_END_INFO};
				fei.displayTime = fs.predictedDisplayTime;
				fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
				fei.layerCount = layer_count;
				fei.layers = layer_count ? layers : nullptr;
				const XrResult er = st.xr.EndFrame(st.session, &fei);
				if (lost || streak.Record(er))
				{
					if (!lost)
						loss(er, "xrEndFrame");
					break;
				}
			}

			DestroyStack(st);
			SeatInput::Retire(SeatInput::SlotForCastSeat(seat));
			sk_seat_set_up(seat, 0);
			if (failed)
				Fail(seat, seat_dir, failed);
			else
				SetState(seat, State::Idle);
			Console.WriteLn("(VR) SeatSession: thread exited.");
		}
	}

	const char* StateName(State s)
	{
		switch (s)
		{
			case State::Idle: return "IDLE";
			case State::Connecting: return "CONNECTING";
			case State::Waiting: return "WAITING";
			case State::Running: return "RUNNING";
			case State::Failed: return "FAILED";
		}
		return "?";
	}

	namespace
	{
		int LowestSeat(unsigned mask)
		{
			for (int seat = 2; seat <= 4; seat++)
				if (mask & (1u << seat))
					return seat;
			return 0;
		}
	}

	State GetState(int seat)
	{
		return static_cast<State>(sk_seat_state(seat));
	}

	State GetState()
	{
		const int seat = LowestSeat(sk_armed_mask());
		return GetState(seat ? seat : 2);
	}

	const char* RuntimeFailure(const Observation& o)
	{
		if (o.poll < 0)
			return "its runtime's event queue failed (xrPollEvent): the server or its IPC is gone";
		if (o.instance_loss)
			return "its runtime announced instance loss";
		if (o.session_state == XR_SESSION_STATE_LOSS_PENDING)
			return "its session is being lost (LOSS_PENDING)";
		if (o.session_state == XR_SESSION_STATE_EXITING)
			return "its runtime ended the session (EXITING)";
		if (o.get_system == XR_ERROR_INSTANCE_LOST || o.get_system == XR_ERROR_RUNTIME_FAILURE ||
			o.get_system == XR_ERROR_RUNTIME_UNAVAILABLE)
			return "its runtime went away while the seat waited for its headset (xrGetSystem)";
		if (o.socket_seen && !o.socket_now)
			return "its runtime socket vanished from the seat dir: the server stopped";
		return nullptr;
	}

	std::string RuntimeLibFromManifest(const std::string& json_path)
	{
		std::ifstream f(json_path);
		if (!f.good())
			return {};
		std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
		const size_t key = text.find("\"library_path\"");
		if (key == std::string::npos)
			return {};
		const size_t colon = text.find(':', key);
		const size_t q1 = text.find('"', colon + 1);
		const size_t q2 = text.find('"', q1 + 1);
		if (q1 == std::string::npos || q2 == std::string::npos)
			return {};
		std::string lib = text.substr(q1 + 1, q2 - q1 - 1);
		if (lib.empty() || lib.find_first_of("/\\") == std::string::npos || lib[0] == '/')
			return lib;
		std::string dir = json_path;
		if (char* real = ::realpath(json_path.c_str(), nullptr))
		{
			dir = real;
			std::free(real);
		}
		const size_t slash = dir.rfind('/');
		if (slash == std::string::npos)
			return lib;
		return dir.substr(0, slash + 1) + lib;
	}

	const char* ChooseVulkanBinding(const char* const* offered, size_t count)
	{
		for (size_t i = 0; i < count; i++)
		{
			if (offered[i] && std::strcmp(offered[i], XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME) == 0)
				return XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME;
		}
		return nullptr;
	}

	XRSwapchainFormat::Choice ChooseSwapchainFormat(const int64_t* offered, size_t count, bool prefer_unorm)
	{
		return XRSwapchainFormat::Choose(offered, count, prefer_unorm);
	}

	bool JoinOrDetach(std::thread& t, const std::atomic<bool>& exited, std::chrono::milliseconds timeout)
	{
		if (!t.joinable())
			return true;
		const auto deadline = std::chrono::steady_clock::now() + timeout;
		while (!exited.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		if (exited.load(std::memory_order_acquire))
		{
			t.join();
			return true;
		}
		t.detach();
		return false;
	}

	namespace
	{
		void HostLog(void*, int level, const char* line)
		{
			if (level >= 2)
				Console.Error("%s", line);
			else if (level == 1)
				Console.Warning("%s", line);
			else
				Console.WriteLn("%s", line);
		}

		void HostSeatThread(void*, int seat)
		{
			ThreadMain(seat);
		}

		bool EnsureSeatKit()
		{
			static const sk_host_ops ops = [] {
				sk_host_ops o = {};
				o.struct_size = sizeof(o);
				o.abi_version = SK_ABI_VERSION;
				o.log = HostLog;
				o.application_name = "PenguinScreen2-Seat";
				o.engine_name = "PenguinScreen2";
				o.seat_thread = HostSeatThread;
				return o;
			}();
			return sk_init(&ops) != 0;
		}
	}

	void StartSeats(unsigned seat_mask)
	{
		seat_mask &= 0x1Cu;
		if (!seat_mask || !EnsureSeatKit())
			return;
		if (sk_armed_mask() != seat_mask)
			sk_arm(SK_MODE_SHARED, seat_mask);
		unsigned started = 0, stuck = 0;
		sk_seats_start(&started, &stuck);
		s_started_mask.fetch_or(started, std::memory_order_acq_rel);
		for (int seat = 2; seat <= 4; seat++)
		{
			if (stuck & (1u << seat))
				Console.Error("(VR) SeatSession: a previous seat thread is still stuck in its runtime; "
							  "not starting another beside it.");
		}
	}

	void Start(int seat)
	{
		if (seat >= 2 && seat <= 4)
			StartSeats(1u << seat);
	}

	void Stop()
	{
		const unsigned had = s_started_mask.exchange(0, std::memory_order_acq_rel);
		if (!had)
			return;
		const unsigned detached = sk_seats_stop();
		for (int seat = 2; seat <= 4; seat++)
		{
			if (detached & (1u << seat))
				Console.Error("(VR) SeatSession: the seat thread did not exit within %lld ms; detached it "
							  "(its runtime is stuck). VM shutdown continues.",
					static_cast<long long>(kStopJoinTimeout.count()));
		}
		for (int seat = 2; seat <= 4; seat++)
		{
			if (had & (1u << seat))
				SeatInput::Retire(SeatInput::SlotForCastSeat(seat));
		}
		SeatCast::Shutdown();
	}

	uint32_t MaxImageWidth()
	{
		return sk_shared_max_image_width();
	}

	unsigned CheckHung()
	{
		const unsigned hung = sk_seats_check_hung();
		for (int seat = 2; seat <= 4; seat++)
		{
			if (!(hung & (1u << seat)))
				continue;
			const std::string dir = VR::ResolveSeatRuntimeDir(seat);
			const std::string why = fmt::format("its runtime stopped answering: no frame for {} ms", SK_SEAT_HANG_MS);
			Console.Error("(VR) SeatSession: seat %d FAILED (%s); runtime dir %s. Not restarted. "
						  "The game and the primary headset continue.",
				seat, why.c_str(), dir.empty() ? "<default>" : dir.c_str());
		}
		return hung;
	}

	bool Running()
	{
		return sk_up_seat_mask() != 0;
	}

	unsigned LiveSeatMask()
	{
		return sk_live_seat_mask();
	}

	int LiveSeat()
	{
		return LowestSeat(sk_live_seat_mask());
	}

	void RequestRecenter(int asker)
	{
		if (asker != 0)
			sk_request_recenter(sk_armed_mask(), asker);
	}

	void RequestRecenterSeats(unsigned seat_mask, int asker)
	{
		if (asker != 0)
			sk_request_recenter(seat_mask, asker);
	}
}
