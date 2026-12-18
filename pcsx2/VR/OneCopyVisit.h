// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "VR/WorldProjectionCore.h"
#include "VR/SwapchainWait.h"

#include <cstdint>

namespace VR::OneCopyVisit
{
	enum class CopyResult
	{
		Copied,
		Skipped,
		TimeoutZeroLayer
	};

	enum class EyeWait
	{
		Ready,
		NotReady,
		Skipped,
	};

	struct State
	{
		VR::WorldProjection::ChainImage* image[2] = {nullptr, nullptr};
		VR::WorldProjection::LayerHold* hold = nullptr;
		VR::WorldProjection::PictureMemory* picture = nullptr;
	};

	struct VisitInput
	{
		bool projector = false;
		bool entered_projector = false;
		bool wp_on = false;
		bool render = false;
		std::uint32_t frame_w = 0;
		std::uint32_t frame_h = 0;
		bool layered = false;
		bool stereo = false;
		std::uint32_t mono_chain = 0;
		bool split = false;
		int split_mode = 0;
		int split_local_view = 0;
		bool split_stereo_on = false;
		VR::WorldProjection::Presented present{};
		float eye_offset[2][3] = {};
		float display_vfov_deg = 0.0f;
	};

	struct FrameFacts
	{
		bool projector = false;
		bool entered_projector = false;
		bool gs_active = false;
		bool should_render = false;
		bool has_frame = false;
		std::uint32_t frame_w = 0, frame_h = 0;
		std::uint32_t array_layers = 0;
		std::uint32_t eye = 0;
		std::uint32_t mono_eye = 2;
		bool split_active = false;
		int split_mode = 0;
		int split_local_view = 0;
		bool split_stereo_on = false;
		float split_rect[2][4] = {};
		VR::WorldProjection::Presented present{};
		float eye_offset[2][3] = {};
		float display_vfov_deg = 0.0f;
	};

	struct RingSourcePlan
	{
		std::uint32_t index = 0;
		std::uint32_t layer = 0;
		std::int32_t x = 0, y = 0, w = 0, h = 0;
	};

	struct RingPublishPlan
	{
		bool publish = false;
		std::uint32_t frame_w = 0, frame_h = 0;
		std::uint32_t count = 0;
		RingSourcePlan src[4];
	};

	struct PrimeLineState
	{
		std::uint32_t nondecl_since_chains = 0;
		bool done = false;
	};

	struct PrimeLine
	{
		bool print = false;
		std::uint32_t before = 0;
	};

	struct Overlays
	{
		bool screens = false;
		bool levers = false;
		bool ui = false;
		bool hands = false;
	};

	enum class ScreenBranch : std::uint8_t
	{
		None,
		NoPicture,
		Split,
		Stereo,
		Mono,
	};

	struct VisitOutcome
	{
		VR::WorldProjection::VisitPlan plan{};
		int cl_copy[2] = {-1, -1};
		bool force_zero_layers = false;
		bool to_chains = false;
		bool to_ring = false;
		std::uint32_t primed = 0;
		bool layer_stage = false;
		bool wp_submit = false;
		VR::WorldProjection::DeclaredLayer wp_layer{};
		bool per_eye = false;
		bool l0 = false, l1 = false;
		ScreenBranch screen = ScreenBranch::None;
		std::uint32_t screen_chain = 0;
		bool split_stereo = false;
		int split_mode = 0;
		int split_local_view = 0;
		bool projector_draws = false;
	};

	class ChainBackend
	{
	public:
		virtual ~ChainBackend() = default;
		virtual void BeforeDestroy() = 0;
		virtual void DestroySwapchain(std::uint32_t chain) = 0;
		virtual void AfterDestroy() = 0;
		virtual void ForgetSwapchain(std::uint32_t chain, bool destroy) = 0;
		virtual void ForgetAcquires(std::uint32_t chain) = 0;
	};

	struct CopyCounts
	{
		std::uint32_t declared = 0, flat = 0, nopic = 0;
		std::uint32_t chains = 0, ring = 0, both = 0, declaring = 0, fresh = 0, held = 0, nopicture = 0;
		std::uint32_t screen_on_declaring = 0, primed = 0, blank_world = 0, screen_on_world = 0;
		std::uint32_t Presents() const { return declared + flat + nopic; }
	};

	constexpr std::uint32_t kCopiesWindowPresents = 300;

	class VisitBackend : public ChainBackend
	{
	public:
		virtual void DestroyAllSwapchains() = 0;
		virtual void Planned(const VR::WorldProjection::VisitPlan& plan, bool render) = 0;
		virtual bool PublishRing() = 0;
		virtual bool ChainsSizedFor(std::uint32_t w, std::uint32_t h) = 0;
		virtual bool EnsureChains(std::uint32_t w, std::uint32_t h, bool stereo) = 0;
		virtual EyeWait AcquireAndWait(std::uint32_t chain) = 0;
		virtual bool SubmitCopy(std::uint32_t chain, std::uint32_t src_layer) = 0;
		virtual bool Release(std::uint32_t chain) = 0;
		virtual bool RingHasSource(std::uint32_t index) = 0;
	};

	class LayerSink
	{
	public:
		virtual ~LayerSink() = default;
		virtual void Projection(const VR::WorldProjection::DeclaredLayer& layer) = 0;
		virtual void ScreenLayer(std::uint32_t chain, XrEyeVisibility vis) = 0;
		virtual void SplitBegin() = 0;
		virtual void SplitLayer(std::uint32_t chain, XrEyeVisibility vis, int viewport) = 0;
		virtual void ProjectorDraw() = 0;
	};

	template <typename P, typename S, typename B, typename L, typename D>
	class LambdaSink final : public LayerSink
	{
	public:
		LambdaSink(P& p, S& s, B& b, L& l, D& d)
			: m_p(p)
			, m_s(s)
			, m_b(b)
			, m_l(l)
			, m_d(d)
		{
		}
		void Projection(const VR::WorldProjection::DeclaredLayer& layer) override { m_p(layer); }
		void ScreenLayer(std::uint32_t chain, XrEyeVisibility vis) override { m_s(chain, vis); }
		void SplitBegin() override { m_b(); }
		void SplitLayer(std::uint32_t chain, XrEyeVisibility vis, int viewport) override { m_l(chain, vis, viewport); }
		void ProjectorDraw() override { m_d(); }

	private:
		P& m_p;
		S& m_s;
		B& m_b;
		L& m_l;
		D& m_d;
	};

	template <typename P, typename S, typename B, typename L, typename D>
	LambdaSink<P, S, B, L, D> MakeSink(P& p, S& s, B& b, L& l, D& d)
	{
		return LambdaSink<P, S, B, L, D>(p, s, b, l, d);
	}

}

#include "VR/OneCopyVisitRun.h"
