// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0+

#ifndef ONE_COPY_VISIT_RUN_H
#define ONE_COPY_VISIT_RUN_H

namespace VR::OneCopyVisit::Run
{
	inline void DestroyChains(ChainBackend& b, State& st)
	{
		b.BeforeDestroy();
		for (std::uint32_t i = 0; i < 2; i++)
		{
			b.DestroySwapchain(i);
			VR::WorldProjection::ChainDestroyed(*st.image[i], *st.hold);
		}
		b.AfterDestroy();
	}

	inline void GameEndChains(ChainBackend& b, State& st)
	{
		DestroyChains(b, st);
		VR::WorldProjection::SessionStart(*st.picture);
	}

	inline void SessionStartChains(ChainBackend& b, State& st)
	{
		for (std::uint32_t i = 0; i < 2; i++)
		{
			b.ForgetSwapchain(i, false);
			b.ForgetAcquires(i);
			VR::WorldProjection::ChainDestroyed(*st.image[i], *st.hold);
		}
		VR::WorldProjection::SessionStart(*st.picture);
	}

	inline void ShutdownChains(ChainBackend& b, State& st, bool abandoned)
	{
		for (std::uint32_t i = 0; i < 2; i++)
		{
			b.ForgetSwapchain(i, !abandoned);
			b.ForgetAcquires(i);
			VR::WorldProjection::ChainDestroyed(*st.image[i], *st.hold);
		}
	}

	inline void CountVisit(CopyCounts& c, const VisitOutcome& out, std::uint32_t screen_layers)
	{
		const VR::WorldProjection::VisitPlan& plan = out.plan;
		const bool declared = out.layer_stage && plan.declares;
		const bool submitted = out.layer_stage && out.wp_submit;
		bool fresh = declared;
		if (submitted)
			c.declared++;
		else if (!plan.screen_allowed)
			c.nopic++;
		else
			c.flat++;
		c.chains += out.to_chains ? 1u : 0u;
		c.ring += out.to_ring ? 1u : 0u;
		c.both += (out.to_chains && out.to_ring) ? 1u : 0u;
		c.primed += out.primed;
		if (!plan.declaring && !plan.screen_allowed)
			c.blank_world++;
		if (!plan.screen_allowed && screen_layers > 0)
			c.screen_on_world++;
		if (plan.declaring)
		{
			c.declaring++;
			if (fresh)
				c.fresh++;
			else if (submitted)
				c.held++;
			else
				c.nopicture++;
			c.screen_on_declaring += (screen_layers > 0) ? 1u : 0u;
		}
	}


	inline bool FrameLayered(const FrameFacts& f) { return f.has_frame && f.array_layers >= 2; }
	inline bool FrameStereo(const FrameFacts& f) { return FrameLayered(f) || (f.eye != f.mono_eye); }

	inline VisitInput MakeVisitInput(const FrameFacts& f)
	{
		VisitInput in;
		in.projector = f.projector;
		in.entered_projector = f.entered_projector;
		in.wp_on = f.gs_active;
		in.render = f.should_render && f.has_frame;
		in.frame_w = f.has_frame ? f.frame_w : 0u;
		in.frame_h = f.has_frame ? f.frame_h : 0u;
		in.layered = FrameLayered(f);
		in.stereo = FrameStereo(f);
		in.mono_chain = (f.eye != f.mono_eye) ? f.eye : 0u;
		in.split = f.split_active;
		in.split_mode = f.split_mode;
		in.split_local_view = f.split_local_view;
		in.split_stereo_on = f.split_stereo_on;
		in.present = f.present;
		for (std::uint32_t e = 0; e < 2; e++)
			for (std::uint32_t i = 0; i < 3; i++)
				in.eye_offset[e][i] = f.eye_offset[e][i];
		in.display_vfov_deg = f.display_vfov_deg;
		return in;
	}

	inline Overlays OverlaysOf(const VisitOutcome& out)
	{
		const bool on = !out.force_zero_layers;
		Overlays o;
		o.screens = on;
		o.levers = on;
		o.ui = on;
		o.hands = on;
		return o;
	}

	inline std::uint32_t ScreenLayers(const VisitOutcome& out, std::uint32_t from, std::uint32_t now)
	{
		std::uint32_t n = now - from - ((out.layer_stage && out.wp_submit) ? 1u : 0u);
		return n;
	}

	inline bool WindowFull(const CopyCounts& c) { return c.Presents() >= kCopiesWindowPresents; }
	inline void ResetWindow(CopyCounts& c)
	{
		c = CopyCounts{};
	}

	inline RingPublishPlan PlanRingPublish(const FrameFacts& f)
	{
		RingPublishPlan p;
		bool go = f.should_render && f.has_frame;
		if (!go)
			return p;
		const std::uint32_t w = f.frame_w, h = f.frame_h;
		if (w == 0 || h == 0)
			return p;
		p.publish = true;
		p.frame_w = w;
		p.frame_h = h;
		const bool layered = FrameLayered(f);
		const auto add = [&p](std::uint32_t index, std::uint32_t layer, std::int32_t x, std::int32_t y, std::int32_t cw,
							 std::int32_t ch) {
			if (p.count < 4)
				p.src[p.count++] = RingSourcePlan{index, layer, x, y, cw, ch};
		};
		if (f.split_active)
		{
			for (int vp = 0; vp < 2; vp++)
			{
				bool skip = f.split_mode == 2 && vp != f.split_local_view;
				if (skip)
					continue;
				std::int32_t rx = static_cast<std::int32_t>(f.split_rect[vp][0] * static_cast<std::int32_t>(w));
				std::int32_t ry = static_cast<std::int32_t>(f.split_rect[vp][1] * static_cast<std::int32_t>(h));
				std::int32_t rw = static_cast<std::int32_t>(f.split_rect[vp][2] * static_cast<std::int32_t>(w));
				std::int32_t rh = static_cast<std::int32_t>(f.split_rect[vp][3] * static_cast<std::int32_t>(h));
				rx += 1;
				ry += 1;
				rw -= 2;
				rh -= 2;
				if (rw < 2 || rh < 2)
					continue;
				add(static_cast<std::uint32_t>(2 * vp), 0, rx, ry, rw, rh);
				if (layered)
					add(static_cast<std::uint32_t>(2 * vp + 1), 1, rx, ry, rw, rh);
			}
		}
		else
		{
			add(0, 0, 0, 0, static_cast<std::int32_t>(w), static_cast<std::int32_t>(h));
			if (layered)
				add(1, 1, 0, 0, static_cast<std::int32_t>(w), static_cast<std::int32_t>(h));
		}
		return p;
	}

	inline bool RingPublished(const RingPublishPlan& p)
	{
		bool r = p.publish;
		return r;
	}

	inline PrimeLine StepPrimeLine(PrimeLineState& st, const VR::WorldProjection::VisitPlan& plan, bool render)
	{
		PrimeLine pl;
		bool due = plan.projector && plan.declaring && !st.done;
		if (due)
		{
			st.done = true;
			pl.print = true;
			pl.before = st.nondecl_since_chains;
		}
		if (plan.wp_on && !plan.declaring && render)
			st.nondecl_since_chains++;
		return pl;
	}

	inline void ResetPrimeLine(PrimeLineState& st)
	{
		st = PrimeLineState{};
	}

	inline bool ChainWaitingForPrime(bool wait_pending, const VR::WorldProjection::ChainImage& image)
	{
		return wait_pending && !image.EverReleased();
	}

	inline std::uint32_t ProjectorEyeMask(XrEyeVisibility vis)
	{
		return (vis == XR_EYE_VISIBILITY_LEFT) ? 1u : (vis == XR_EYE_VISIBILITY_RIGHT) ? 2u : 3u;
	}

	inline bool PrimeChain(VisitBackend& b, VR::WorldProjection::ChainImage& image, std::uint32_t chain)
	{
		if (image.EverReleased())
			return true;
		if (b.AcquireAndWait(chain) != EyeWait::Ready)
			return false;
		bool prime = true, submitted = false;
		const VR::WorldProjection::ChainRelease rel =
			VR::WorldProjection::ReleaseChainImage(image, submitted, prime, [&]() { return b.Release(chain); });
		return rel.released;
	}

	inline CopyResult CopyAndRelease(VisitBackend& b, VR::WorldProjection::ChainImage& image, std::uint32_t chain,
		std::uint32_t src_layer)
	{
		const bool submitted = b.SubmitCopy(chain, src_layer);
		bool recorded_submitted = submitted;
		const VR::WorldProjection::ChainRelease rel =
			VR::WorldProjection::ReleaseChainImage(image, recorded_submitted, false, [&]() { return b.Release(chain); });
		if (!rel.released)
			return CopyResult::Skipped;
		return rel.landed ? CopyResult::Copied : CopyResult::Skipped;
	}

	inline CopyResult CopyToSwapchain(VisitBackend& b, VR::WorldProjection::ChainImage& image, std::uint32_t chain,
		std::uint32_t src_layer)
	{
		switch (b.AcquireAndWait(chain))
		{
			case EyeWait::Ready:
				return CopyAndRelease(b, image, chain, src_layer);
			case EyeWait::NotReady:
				return CopyResult::TimeoutZeroLayer;
			case EyeWait::Skipped:
			default:
				return CopyResult::Skipped;
		}
	}

	inline VisitOutcome RunVisit(VisitBackend& b, State& st, const VisitInput& in)
	{
		namespace WP = VR::WorldProjection;
		VisitOutcome out;
		out.split_mode = in.split_mode;
		out.split_local_view = in.split_local_view;
		const bool render = in.render;
		const std::uint32_t w = in.frame_w, h = in.frame_h;

		WP::VisitFacts facts;
		facts.present_declares = in.present.declares;
		facts.split = in.split;
		facts.chains_primed = st.image[0]->EverReleased() && (!in.layered || st.image[1]->EverReleased());
		bool wp_on = in.wp_on;
		WP::PlannedVisit visit(WP::PlanVisit(in.projector, wp_on, facts));
		const WP::VisitPlan& plan = visit.Plan();
		if (in.entered_projector && !plan.chains_live)
			b.DestroyAllSwapchains();
		b.Planned(plan, render);

		bool ring = plan.copies_to_ring;
		if (ring)
			out.to_ring = b.PublishRing();

		bool prime = plan.primes_chains && render;
		if (prime)
		{
			if (w > 0 && h > 0 && b.ChainsSizedFor(w, h) && b.EnsureChains(w, h, in.stereo))
			{
				std::uint32_t prime_n = in.layered ? 2u : 1u;
				for (std::uint32_t l = 0; l < prime_n; l++)
					if (!st.image[l]->EverReleased() && PrimeChain(b, *st.image[l], l))
						out.primed++;
			}
		}

		if (plan.feeds_chains && render)
		{
			if (w > 0 && h > 0 && b.EnsureChains(w, h, in.stereo))
			{
				if (in.layered)
				{
					const EyeWait waits[2] = {b.AcquireAndWait(0), b.AcquireAndWait(1)};
					const SwapchainWait::PairPlan pair =
						SwapchainWait::PlanEyePair(waits[0] == EyeWait::Ready, waits[1] == EyeWait::Ready);
					for (std::uint32_t l = 0; l < 2; l++)
					{
						CopyResult r;
						if (pair.copy[l] && waits[l] == EyeWait::Ready)
							r = CopyAndRelease(b, *st.image[l], l, l);
						else
							r = (waits[l] == EyeWait::Skipped) ? CopyResult::Skipped : CopyResult::TimeoutZeroLayer;
						out.cl_copy[l] = static_cast<int>(r);
						if (r == CopyResult::TimeoutZeroLayer && !st.image[l]->EverReleased())
							out.force_zero_layers = true;
					}
				}
				else
				{
					const std::uint32_t ci = in.mono_chain & 1u;
					const CopyResult r = CopyToSwapchain(b, *st.image[ci], ci, 0);
					out.cl_copy[ci] = static_cast<int>(r);
					if (r == CopyResult::TimeoutZeroLayer && !st.image[ci]->EverReleased())
						out.force_zero_layers = true;
				}
			}
			bool clear_zero = in.projector;
			if (clear_zero)
				out.force_zero_layers = false;
			out.to_chains = out.cl_copy[0] == static_cast<int>(CopyResult::Copied) ||
				out.cl_copy[1] == static_cast<int>(CopyResult::Copied);
		}

		bool landed_ring = out.to_ring, landed_chains = out.to_chains;
		const WP::VisitLanded landed = WP::NoteLanded(*st.picture, *st.hold, plan, landed_ring, landed_chains);

		if (!out.force_zero_layers)
		{
			out.layer_stage = true;
			WP::LayerInputs wpin;
			std::uint64_t wp_gen[2] = {st.image[0]->Generation(), st.image[1]->Generation()};
			if (plan.wp_on)
			{
				const std::uint32_t wci = st.image[0]->EverReleased() ? 0u : 1u;
				wpin.present_declares = in.present.declares;
				wpin.split = in.split;
				wpin.chain_released = st.image[wci]->EverReleased();
				wpin.copied_this_visit = out.cl_copy[wci] == static_cast<int>(CopyResult::Copied);
				wpin.display_vfov_deg = in.display_vfov_deg;
				wpin.far_shift_ndc = in.present.far_shift_ndc;
				wpin.layered = in.layered;
				wpin.right_copied_this_visit = out.cl_copy[1] == static_cast<int>(CopyResult::Copied);
			}
			visit.Layer(wpin, wp_gen, landed);

			bool l0 = in.projector ? (b.RingHasSource(0) || b.RingHasSource(2)) : WP::ChainShowsAFrame(*st.image[0]);
			bool l1 = in.projector ? (b.RingHasSource(1) || b.RingHasSource(3)) : WP::ChainShowsAFrame(*st.image[1]);
			out.l0 = l0;
			out.l1 = l1;

			WP::DeclaredLayer fresh;
			const WP::Pose& wpp = in.present.decision.stamp.pose;
			if (plan.declaring)
			{
				const std::uint32_t ci = st.image[0]->EverReleased() ? 0u : 1u;
				WP::EyeView eyes[2];
				out.per_eye = (plan.eyes == 2) &&
					WP::DeclareEyes(wpp.view, wpp.position, in.present.far_shift_ndc, in.eye_offset, eyes);
				for (std::uint32_t v = 0; v < 2; v++)
				{
					if (out.per_eye)
						fresh.eye[v] = eyes[v];
					else
					{
						fresh.eye[v].view = wpp.view;
						for (int i = 0; i < 3; i++)
							fresh.eye[v].position[i] = wpp.position[i];
					}
					fresh.chain[v] = out.per_eye ? WP::EyeChain(v) : ci;
				}
				if (plan.declares)
					st.hold->Declare(fresh, wp_gen);
			}
			const WP::DeclaredLayer* submit = WP::LayerToSubmit(plan, fresh, *st.hold);
			out.wp_submit = (submit != nullptr);
			if (submit)
				out.wp_layer = *submit;

			bool screen_ok = plan.screen_allowed;
			if (submit)
				out.screen = ScreenBranch::None;
			else if (!screen_ok)
				out.screen = ScreenBranch::NoPicture;
			else if (in.split && (l0 || l1))
			{
				out.screen = ScreenBranch::Split;
				out.split_stereo = in.stereo && in.split_stereo_on && l0 && l1;
				out.screen_chain = l0 ? 0u : 1u;
			}
			else if (in.stereo && l0 && l1)
				out.screen = ScreenBranch::Stereo;
			else if (l0 || l1)
			{
				out.screen = ScreenBranch::Mono;
				out.screen_chain = l0 ? 0u : 1u;
			}

			bool projector_draws = plan.projector_draws;
			out.projector_draws = projector_draws;
		}
		out.plan = visit.Plan();
		return out;
	}

	inline void EmitLayers(const VisitOutcome& out, LayerSink& sink)
	{
		if (!out.layer_stage)
			return;
		if (out.wp_submit)
			sink.Projection(out.wp_layer);
		switch (out.screen)
		{
			case ScreenBranch::Split:
				sink.SplitBegin();
				for (int vp = 0; vp < 2; vp++)
				{
					bool skip_vp = out.split_mode == 2 && vp != out.split_local_view;
					if (skip_vp)
						continue;
					if (out.split_stereo)
					{
						sink.SplitLayer(0, XR_EYE_VISIBILITY_LEFT, vp);
						sink.SplitLayer(1, XR_EYE_VISIBILITY_RIGHT, vp);
					}
					else
						sink.SplitLayer(out.screen_chain, XR_EYE_VISIBILITY_BOTH, vp);
				}
				break;
			case ScreenBranch::Stereo:
				sink.ScreenLayer(0, XR_EYE_VISIBILITY_LEFT);
				sink.ScreenLayer(1, XR_EYE_VISIBILITY_RIGHT);
				break;
			case ScreenBranch::Mono:
				sink.ScreenLayer(out.screen_chain, XR_EYE_VISIBILITY_BOTH);
				break;
			case ScreenBranch::None:
			case ScreenBranch::NoPicture:
			default:
				break;
		}
		if (out.projector_draws)
			sink.ProjectorDraw();
	}
}

#endif
