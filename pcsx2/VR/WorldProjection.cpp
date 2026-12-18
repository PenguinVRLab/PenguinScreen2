// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0+

#include "VR/WorldProjection.h"

#include "VR/CameraDriver.h"
#include "VR/ExecHook.h"
#include "VR/GuestRam.h"
#include "VR/StereoState.h"
#include "VR/VRManager.h"
#include "VR/VRProfileDB.h"

#include "GS/Renderers/Common/GSRenderer.h"
#include "Config.h"
#include "Host.h"
#include "MTGS.h"
#include "Memory.h"
#include "VMManager.h"

#include "common/Console.h"
#include "common/SettingsInterface.h"

#include "fmt/format.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace
{
	using namespace VR::WorldProjection;

	std::atomic<bool> s_game_on{false};
	std::string s_logged;

	EeSide s_ee;
	const VR::ProfileDB::ProjectionProfile* s_ee_last_profile = nullptr;
	u64 s_ee_head_seq = 0;

	enum class HookState : int
	{
		Idle = 0,
		Queued = 1,
		Armed = 2,
		Refused = 3,
	};
	std::atomic<int> s_hook_state{static_cast<int>(HookState::Idle)};
	u32 s_hook_pc = 0;
	u64 s_hook_retry = 0;
	u64 s_hook_vsyncs = 0;

	GsSide s_gs;
	[[maybe_unused]] const bool s_gs_bound = [] {
		s_gs.display_fbp = []() { return g_gs_renderer ? g_gs_renderer->VRDisplayFbp() : Stamps::kNoBuffer; };
		s_gs.SetFarShift([]() { return VR::StereoState::Get().FarField(); });
		return true;
	}();

	std::mutex s_present_mutex;
	Presented s_last_present;

	void SetLastPresent(const Presented& p)
	{
		std::lock_guard<std::mutex> lock(s_present_mutex);
		s_last_present = p;
	}


	Source ToSource(const VR::ProfileDB::ProjectionProfile& p)
	{
		using PP = VR::ProfileDB::ProjectionProfile;
		Source s;
		s.drawn = (p.drawn == PP::Drawn::Matrix) ? Source::Drawn::Matrix :
		          (p.drawn == PP::Drawn::LookAt) ? Source::Drawn::LookAt : Source::Drawn::Copy;
		s.look_eye_offset = p.look_eye_offset;
		s.look_target_offset = p.look_target_offset;
		s.yaw_address = p.yaw_address;
		s.has_pitch = p.pitch_address.has_value();
		s.pitch_address = p.pitch_address.value_or(0);
		s.has_fov_readback = p.fov_readback.has_value();
		s.fov_readback = p.fov_readback.value_or(0);
		s.fov_readback_relative = p.fov_readback_relative;
		const auto body = [](PP::Body b) {
			return b == PP::Body::Identity ? Source::Body::Identity :
			       b == PP::Body::MinusOwn ? Source::Body::MinusOwn : Source::Body::Anchored;
		};
		s.yaw_body = body(p.yaw_body);
		s.yaw_op = p.yaw_op.value_or(0);
		if (!s.has_pitch || (!p.general && !p.pitch_op.has_value()))
			s.pitch_body = Source::Body::Latched;
		else
			s.pitch_body = body(p.pitch_body);
		s.pitch_op = p.pitch_op.value_or(0);
		s.matrix_address = p.matrix_address;
		s.roll_declared = p.roll_declared;
		s.has_view = p.view;
		s.model = ViewModel{p.yaw_sign, p.pitch_sign, p.tan_x, p.tan_y,
			(p.frustum_model == PP::FrustumModel::Constant) ? FrustumModel::Constant :
			(p.frustum_model == PP::FrustumModel::Invtan)   ? FrustumModel::Invtan : FrustumModel::Degrees};
		s.unmeasured = !p.unmeasured.empty();
		s.frame_age = p.frame_age;
		s.write_to_read = p.write_to_read;
		for (size_t i = 0; i < p.frame_ages.size() && i < static_cast<size_t>(Timing::kMaxAges); i++)
			s.frame_ages[i] = p.frame_ages[i];
		s.latch_first_draw = p.latch_first_draw;
		s.read_to_draw = p.read_to_draw;
		s.latch_closing = p.latch_closing;
		s.hold_configured = p.hold_configured;
		s.hold_frames = p.hold_frames;
		s.hold_enter = p.hold_enter;
		if (p.drawn == PP::Drawn::Hook)
		{
			s.drawn = Source::Drawn::Hook;
			s.hook_offset = p.hook_offset;
			for (int i = 0; i < 3; i++)
				s.basis.axis[i] = p.hook_basis[i];
			s.hook_body = (p.hook_body == PP::HookBody::Rest) ? HookBody::Rest : HookBody::Pre;
			s.visit_max_age = p.visit_max_age;
		}
		if (p.drawn == PP::Drawn::HookAim)
		{
			s.drawn = Source::Drawn::HookAim;
			s.visit_max_age = p.visit_max_age;
		}
		return s;
	}

	class LiveSources final : public EeSources
	{
	public:
		explicit LiveSources(const std::vector<VR::ProfileDB::CameraGuard>& when)
			: m_when(when)
		{
		}
		std::optional<float> F32(u32 address) override
		{
			return VR::GuestRam::DecodeGuestValue(m_ee, address, VR::ProfileDB::CameraEncoding::F32);
		}
		bool GatesPass() override { return VR::GuestRam::GuardListPass(m_ee, m_when); }
		bool AnchoredBase(u32 op, float* base) override { return VR::CameraDriver::AnchoredBase(op, base); }
		bool Base(u32* base) override { return VR::CameraDriver::ResolvedBaseNow(base); }
		bool DeltaTotal(u32 op, float* total) override { return VR::CameraDriver::DeltaTotal(op, total); }
		bool Reference(Quat* q, float p[3]) override
		{
			float r[4];
			if (!VR::CameraDriver::Reference(r, p))
				return false;
			*q = Quat{r[0], r[1], r[2], r[3]};
			return true;
		}
		float HeadGain() override { return VR::CameraDriver::HeadGain(); }
		void GlassesRouteOff() override { VR::CameraDriver::ForgetHeadGain(); }
		GlassesFit Fit() override
		{
			const VR::DisplayFit::WorldTarget t = VR::DisplayFit::GetWorldTarget();
			return {t.tan_x, t.tan_y, EmuConfig.VR.GlassesWorldFollowPitch};
		}
		bool LastVisit(Visit* v) override
		{
			if (m_hook_pc == 0)
				return false;
			VR::ExecVisitRecord r;
			if (!VR::ExecHookLastVisit(m_hook_pc, &r))
				return false;
			v->seq = r.seq;
			v->base = r.base;
			for (int i = 0; i < 9; i++)
			{
				v->pre[i] = r.pre[i];
				v->lever[i] = r.lever[i];
			}
			v->has_lever = r.has_lever;
			return true;
		}
		void SetHookPc(u32 pc) { m_hook_pc = pc; }
		bool LastAimVisit(AimVisit* v) override
		{
			if (m_aim_pc == 0)
				return false;
			VR::ExecAimInterval r;
			if (!VR::ExecHookAimInterval(m_aim_pc, &r))
				return false;
			constexpr float kDeg = 180.0f / 3.14159265358979f;
			v->seq = r.newest.seq;
			v->yaw_deg = r.newest.yaw_rad * kDeg;
			v->pitch_deg = r.newest.pitch_rad * kDeg;
			v->e0_deg = r.newest.e0 * kDeg;
			v->e1_deg = r.newest.e1 * kDeg;
			v->acted = r.newest.acted;
			v->visits = r.visits;
			v->e0_spread_deg = r.e0_spread * kDeg;
			return true;
		}
		bool PublishedAim(float* yaw_deg, float* pitch_deg) override
		{
			constexpr float kDeg = 180.0f / 3.14159265358979f;
			float y = 0.0f, p = 0.0f;
			if (m_aim_pc == 0 || !VR::ExecHookPublishedAim(m_aim_pc, &y, &p))
				return false;
			*yaw_deg = y * kDeg;
			*pitch_deg = p * kDeg;
			return true;
		}
		void SetAimPc(u32 pc) { m_aim_pc = pc; }
		bool Head(Quat* q) override
		{
			float h[4];
			u64 seq = 0;
			if (!VR::CameraDriver::HeadRelative(h, &seq) || seq == s_ee_head_seq)
				return false;
			s_ee_head_seq = seq;
			*q = Quat{h[0], h[1], h[2], h[3]};
			return true;
		}

	private:
		EEMemoryInterface m_ee;
		const std::vector<VR::ProfileDB::CameraGuard>& m_when;
		u32 m_hook_pc = 0;
		u32 m_aim_pc = 0;
	};

	void ManageRecordHook(const VR::ProfileDB::ProjectionProfile* proj, bool on)
	{
		s_hook_vsyncs++;
		const bool want = on && proj && proj->drawn == VR::ProfileDB::ProjectionProfile::Drawn::Hook;
		const HookState st = static_cast<HookState>(s_hook_state.load());
		if (!want || (st != HookState::Idle && s_hook_pc != proj->hook_pc))
		{
			if (st != HookState::Idle)
			{
				s_hook_state.store(static_cast<int>(HookState::Idle));
				s_hook_pc = 0;
				Host::RunOnCPUThread([]() { VR::ExecHookClearAll(VR::ExecOwner::Projection); });
			}
			if (!want)
				return;
		}
		if (st == HookState::Refused && s_hook_vsyncs >= s_hook_retry)
			s_hook_state.store(static_cast<int>(HookState::Idle));
		if (static_cast<HookState>(s_hook_state.load()) != HookState::Idle)
			return;
		if (memRead32(proj->hook_pc) != proj->hook_expect)
			return;
		VR::ExecHookSpec spec;
		spec.pc = proj->hook_pc;
		spec.expect_op = proj->hook_expect;
		spec.action = VR::ExecAction::Record;
		spec.reg = proj->hook_reg;
		spec.record_offset = proj->hook_offset;
		spec.record_lever = proj->lever_address;
		spec.owner = VR::ExecOwner::Projection;
		int g = 0;
		for (const VR::ProfileDB::CameraGuard& w : proj->when)
		{
			if (w.is_chain || g >= VR::EXEC_GATES_MAX)
				continue;
			spec.gates[g].address = w.ee_address;
			spec.gates[g].equals = w.equals;
			spec.gates[g].width = w.width;
			spec.gates[g].not_equals = w.not_equals;
			g++;
		}
		s_hook_pc = proj->hook_pc;
		s_hook_state.store(static_cast<int>(HookState::Queued));
		Host::RunOnCPUThread([spec]() {
			const bool ok = VR::ExecHookArm(spec) >= 0;
			Console.WriteLn(ok ? fmt::format("(VR) world projection: visit record armed at {:#010x}.", spec.pc) :
			                     fmt::format("(VR) world projection: visit record at {:#010x} REFUSED; retrying once a second.", spec.pc));
			s_hook_state.store(static_cast<int>(ok ? HookState::Armed : HookState::Refused));
		});
		s_hook_retry = s_hook_vsyncs + 60;
	}

	GateTally s_tally;
	const std::vector<VR::ProfileDB::CameraGuard>* s_tally_proj = nullptr;
	std::vector<std::vector<VR::ProfileDB::CameraGuard>> s_tally_single;

	void TallyRead(const VR::ProfileDB::ProjectionProfile& proj, const std::vector<VR::ProfileDB::CameraGuard>& gates,
		const Pose& pose)
	{
		if (s_tally_proj != &gates)
		{
			s_tally_proj = &gates;
			s_tally_single.clear();
			const int n = static_cast<int>(std::min<size_t>(gates.size(), GateTally::kMaxGates));
			std::uint32_t addr[GateTally::kMaxGates], eq[GateTally::kMaxGates];
			std::uint8_t width[GateTally::kMaxGates];
			bool ne[GateTally::kMaxGates], chain[GateTally::kMaxGates];
			for (int i = 0; i < n; i++)
			{
				const VR::ProfileDB::CameraGuard& g = gates[i];
				s_tally_single.push_back({g});
				addr[i] = g.is_chain ? g.pointer_addr : g.ee_address;
				eq[i] = g.equals;
				width[i] = static_cast<std::uint8_t>(g.width);
				ne[i] = g.not_equals;
				chain[i] = g.is_chain;
			}
			s_tally.Begin(n, addr, eq, width, ne, chain);
		}
		EEMemoryInterface ee;
		bool held[GateTally::kMaxGates];
		std::uint32_t value[GateTally::kMaxGates];
		for (int i = 0; i < s_tally.count; i++)
		{
			held[i] = VR::GuestRam::GuardListPass(ee, s_tally_single[i]);
			const VR::ProfileDB::CameraGuard& g = gates[i];
			value[i] = g.is_chain ? 0u : (g.width == 1) ? ee.Read8(g.ee_address) : (g.width == 2) ? ee.Read16(g.ee_address) : ee.Read32(g.ee_address);
		}
		WhyNot why = WhyNot::Declarable;
		if (!pose.declarable)
		{
			const bool hook = proj.drawn == VR::ProfileDB::ProjectionProfile::Drawn::Hook ||
				proj.drawn == VR::ProfileDB::ProjectionProfile::Drawn::HookAim;
			if (hook && pose.visit_vsync == 0)
				why = WhyNot::NoVisit;
			else if (hook && (pose.ee_vsync < pose.visit_vsync || pose.ee_vsync - pose.visit_vsync > proj.visit_max_age))
				why = WhyNot::StaleVisit;
			else if (!pose.has_view)
				why = WhyNot::NoView;
			else
				why = WhyNot::Refused;
		}
		s_tally.Add(held, value, pose.declarable, why);
		if (s_tally.Full())
		{
			Console.WriteLn(s_tally.Line());
			s_tally.Restart();
		}
	}

	void PostToGs(EeSide::GsWork work)
	{
		MTGS::RunOnGSThread([work = std::move(work)]() {
			work(s_gs);
			SetLastPresent(s_gs.Last());
		});
	}
}

namespace
{
	struct LastInputs
	{
		bool valid = false;
		std::string serial, pick_text;
		VR::ViewTier::Pick pick;
		VR::ViewTier::Set offered = 0;
		bool has_profile = false;
		bool vr = false;
		bool stereo_on = true, head_camera_on = true;
	};
	LastInputs s_last;

	struct SessionPick
	{
		bool valid = false;
		std::string serial;
		VR::ViewTier::Tier tier = VR::ViewTier::Tier::Screen;
	};
	SessionPick s_session_pick;

	VR::ViewTier::Decision s_decision;
	bool s_decision_valid = false;
	std::atomic<std::uint8_t> s_tier_in_use{static_cast<std::uint8_t>(VR::ViewTier::Tier::None)};

	void DecideNow(bool warn)
	{
		namespace VT = VR::ViewTier;
		VT::Inputs in;
		in.vr = s_last.vr;
		in.serial = s_last.serial;
		in.offered = s_last.offered;
		in.pick = s_last.pick;
		in.pick.text = s_last.pick_text;
		in.stereo_on = s_last.stereo_on;
		in.head_camera_on = s_last.head_camera_on;
		const VT::Decision d = VT::Decide(in);
		s_decision = d;
		s_decision_valid = s_last.has_profile;
		s_tier_in_use.store(static_cast<std::uint8_t>(s_last.has_profile ? d.in_use : VT::Tier::None));
		s_game_on.store(s_last.has_profile && d.ProjectionOn());
		if (warn && s_last.has_profile && d.pick_ignored)
			Console.Warning(VT::PickIgnoredLine(in.pick, in.offered, d.wanted));
		if (!s_last.has_profile || !s_last.vr || VT::Trim(in.serial).empty())
		{
			s_logged.clear();
			return;
		}
		const std::string key = fmt::format("{}/{}/{}", s_last.serial, static_cast<int>(d.in_use), static_cast<int>(d.source));
		if (key == s_logged)
			return;
		s_logged = key;
		Console.WriteLn(VT::VerdictLine(d, s_last.serial));
	}
}

namespace VR::WorldProjection
{
	void OnSettingsOrGame(const std::string& serial, const ProfileDB::Profile* profile)
	{
		namespace VT = VR::ViewTier;
		LastInputs l;
		{
			auto lock = Host::GetSettingsLock();
			const SettingsInterface* game = Host::Internal::GetGameSettingsLayer();
			l.pick = VT::ReadPick(game, &l.pick_text);
		}
		l.valid = true;
		l.serial = serial;
		l.has_profile = profile != nullptr;
		bool vm_starting = VMManager::GetState() == VMState::Initializing;
		if (s_session_pick.valid && !VT::SessionPickHolds(s_session_pick.serial, serial, profile != nullptr, vm_starting))
			s_session_pick = SessionPick{};
		if (s_session_pick.valid)
		{
			l.pick_text = VT::Name(s_session_pick.tier);
			l.pick.present = true;
		}
		l.offered = profile ? profile->OfferedTiers() : VT::Bit(VT::Tier::Screen);
		l.vr = EffectiveVREnabled(EmuConfig.VR.Enable);
		l.stereo_on = EmuConfig.VR.StereoMode;
		l.head_camera_on = EmuConfig.VR.HeadCamera;
		s_last = std::move(l);
		DecideNow(true);
	}
}

namespace VR::WorldProjection
{
namespace
{
	void ApplyPickWith(ViewTier::Tier t, void (*apply)())
	{
		namespace VT = VR::ViewTier;
		{
			auto lock = Host::GetSettingsLock();
			SettingsInterface* game = Host::Internal::GetGameSettingsLayer();
			if (game)
				VT::WritePick(game, t);
		}
		if (s_last.valid)
		{
			s_session_pick.valid = true;
			s_session_pick.serial = s_last.serial;
			s_session_pick.tier = t;
			s_last.pick_text = VT::Name(t);
			s_last.pick.present = true;
		}
		if (s_last.valid)
			DecideNow(true);
		if (apply)
			apply();
	}
}


	bool LastDecision(ViewTier::Decision* d, ViewTier::Set* offered)
	{
		if (!s_decision_valid)
			return false;
		*d = s_decision;
		*offered = s_last.offered;
		return true;
	}

	ViewTier::Tier TierInUse()
	{
		return static_cast<ViewTier::Tier>(s_tier_in_use.load(std::memory_order_relaxed));
	}

	void ApplyMenuPick(ViewTier::Tier t)
	{
		void (*apply)() = &VR::UpdateSettings;
		ApplyPickWith(t, apply);
	}

	const char* CameraGateInUse(bool head_camera_on, bool vm_running, bool pose_valid)
	{
		ViewTier::Tier view = TierInUse();
		return ViewTier::CameraGate(head_camera_on, vm_running, pose_valid, view);
	}

	DisplayFit::Fit HeadFitInUse()
	{
		return ViewTier::HeadFit(DisplayFit::Get(), TierInUse());
	}

	float HeadGainInUse()
	{
		VR::DisplayFit::EnterGlassesRoute();
		return (TierInUse() == ViewTier::Tier::Projection && s_ee.Enabled()) ? s_ee.Squeeze() : 1.0f;
	}

	VisitPlan PlanVisitNow(bool projector, const VisitFacts& facts)
	{
		return PlanVisit(projector, GsActive(), facts);
	}

	void OnEeVsync()
	{
		VR::ExecHookNoteVsync();
		if (!s_game_on.load(std::memory_order_relaxed) && !s_ee.Enabled())
		{
			s_ee.Skip();
			return;
		}

		const ProfileDB::ProjectionProfile* proj = nullptr;
		const VMState vm = VMManager::GetState();
		if ((vm == VMState::Running || vm == VMState::Paused) && EffectiveVREnabled(EmuConfig.VR.Enable))
		{
			ProfileDB::EnsureLoaded();
			const ProfileDB::Profile* profile = ProfileDB::Lookup(VMManager::GetDiscSerial(), VMManager::GetDiscCRC());
			if (profile && profile->projection.has_value())
				proj = &profile->projection.value();
		}
		const bool wanted = s_game_on.load(std::memory_order_relaxed);
		const bool was = s_ee.Enabled();

		static const std::vector<ProfileDB::CameraGuard> s_no_gates;
		Source src = proj ? ToSource(*proj) : Source{};
		const std::vector<ProfileDB::CameraGuard>* gates = proj ? &proj->when : &s_no_gates;
		{
			static int s_scene_logged = -1;
			static const ProfileDB::ProjectionProfile* s_scene_proj = nullptr;
			if (proj != s_scene_proj)
			{
				s_scene_proj = proj;
				s_scene_logged = -1;
			}
			int scene = -1;
			if (proj && !proj->scenes.empty())
			{
				EEMemoryInterface ee;
				const GuestRam::ProjectionScenePick pick = GuestRam::PickProjectionScene(ee, *proj);
				if (pick.index >= 0)
				{
					const ProfileDB::ProjectionProfile::Scene& sc = proj->scenes[static_cast<size_t>(pick.index)];
					scene = pick.index;
					src.yaw_address = pick.yaw;
					if (sc.pitch_offset.has_value())
						src.pitch_address = pick.pitch;
					src.fov_readback = pick.fov;
					src.yaw_op = sc.yaw_op;
					if (sc.pitch_op.has_value())
						src.pitch_op = sc.pitch_op.value();
					gates = &sc.when;
				}
			}
			if (scene != s_scene_logged)
			{
				if (scene >= 0)
					Console.WriteLn(fmt::format("(VR) world projection: scene '{}': the camera's copies at {:#010x} (yaw).",
						proj->scenes[static_cast<size_t>(scene)].label, src.yaw_address));
				else if (s_scene_logged >= 0)
					Console.WriteLn("(VR) world projection: no scene; the block's own addresses.");
				s_scene_logged = scene;
			}
		}
		LiveSources live(*gates);
		ManageRecordHook(proj, wanted && proj != nullptr);
		if (proj && proj->drawn == ProfileDB::ProjectionProfile::Drawn::Hook &&
			static_cast<HookState>(s_hook_state.load()) == HookState::Armed)
			live.SetHookPc(proj->hook_pc);
		if (proj && proj->drawn == ProfileDB::ProjectionProfile::Drawn::HookAim)
			live.SetAimPc(proj->hook_pc);
		const std::optional<Pose> read = s_ee.Vsync(proj ? &src : nullptr, wanted, live, PostToGs);
		{
			static bool s_fit_route = false;
			if (s_ee.GlassesRoute() || s_fit_route)
			{
				VR::DisplayFit::EnterGlassesRoute();
				static float s_fit_last = 1.0f, s_fit_logged = 1.0f;
				static int s_fit_still = 0;
				s_fit_route = s_ee.GlassesRoute();
				if (!s_fit_route)
				{
					if (s_fit_logged != 1.0f)
						Console.WriteLn("(VR) world projection glasses fit: off; the game's world at its true size.");
					s_fit_last = s_fit_logged = 1.0f;
					s_fit_still = 0;
				}
				else
				{
					const float squeeze = s_ee.Squeeze();
					s_fit_still = std::fabs(squeeze - s_fit_last) < 0.002f ? std::min(s_fit_still + 1, 1000) : 0;
					s_fit_last = squeeze;
					if (read.has_value() && s_fit_still >= 30 && std::fabs(squeeze - s_fit_logged) >= 0.01f)
					{
						s_fit_logged = squeeze;
						const VR::DisplayFit::WorldTarget t = VR::DisplayFit::GetWorldTarget();
						constexpr float kDeg = 180.0f / 3.14159265358979f;
						if (squeeze == 1.0f)
							Console.WriteLn("(VR) world projection glasses fit: off; the game's world at its true size.");
						else
							Console.WriteLn(fmt::format("(VR) world projection glasses fit: the picture x{:.2f} smaller, into {:.1f} x {:.1f} deg; "
														"the game turns x{:.2f} the head{}.",
								squeeze, 2.0f * std::atan(t.tan_x) * kDeg, 2.0f * std::atan(t.tan_y) * kDeg, squeeze,
								EmuConfig.VR.GlassesWorldFollowPitch ? "; a game without up and down follows the head there" : ""));
					}
				}
			}
		}
		if (proj && read.has_value())
			TallyRead(*proj, *gates, read.value());
		else
			s_tally_proj = nullptr;
		{
			static RestTally s_rest;
			if (proj && read.has_value() && proj->drawn == ProfileDB::ProjectionProfile::Drawn::Hook &&
				proj->hook_body == ProfileDB::ProjectionProfile::HookBody::Rest)
			{
				s_rest.Add(read.value());
				if (s_rest.Full())
				{
					Console.WriteLn(s_rest.Line());
					Console.WriteLn(s_rest.StepsLine(src.visit_max_age));
					s_rest.Restart();
				}
			}
		}
		if (s_ee.Hold().configured && s_ee.Hold().Full())
		{
			Console.WriteLn(HoldLine(s_ee.Hold()));
			s_ee.Hold().Restart();
		}

		if (s_ee.Enabled() != was)
			Console.WriteLn(s_ee.Enabled() ?
								"(VR) world projection: on; each present whose stamp is on time is shown as a projection layer." :
								"(VR) world projection: off; every stamp forgotten.");
		if (!s_ee.Enabled())
			s_ee_last_profile = nullptr;
		else if (proj != s_ee_last_profile)
		{
			s_ee_last_profile = proj;
			using PP = ProfileDB::ProjectionProfile;
			const bool matrix = proj->drawn == PP::Drawn::Matrix || proj->drawn == PP::Drawn::Hook;
			if (!proj->unmeasured.empty())
			{
				std::string names;
				for (const std::string& n : proj->unmeasured)
					names += (names.empty() ? "" : ", ") + n;
				Console.Error(fmt::format("(VR) world projection: REFUSED to declare: the profile's projection block lists "
										  "unmeasured values ({}); every present shows the screen until they are measured.", names));
			}
			std::string ages = std::to_string(proj->frame_age);
			for (size_t i = 1; i < proj->frame_ages.size(); i++)
				ages += fmt::format(",{}", proj->frame_ages[i]);
			Console.WriteLn(fmt::format("(VR) world projection: source {} ({}{}), frustum {}, frame age {}{}.",
				proj->drawn == PP::Drawn::Hook ? (proj->hook_body == PP::HookBody::Rest ? "hook (rest)" : "hook (pre)") :
				proj->drawn == PP::Drawn::LookAt ? (proj->yaw_body == PP::Body::MinusOwn ? "lookAt (minusOwn)" : "lookAt") :
				proj->drawn == PP::Drawn::HookAim ? "aim hook (hookPre)" :
				                                   (matrix ? "matrix" : "copy"),
				proj->general ? "axes:" : "flat keys", matrix ? (proj->roll_declared ? ", roll declared" : ", roll 0") : "",
				proj->frustum_model == PP::FrustumModel::Constant ? "constant" :
			proj->frustum_model == PP::FrustumModel::Invtan   ? "invtan" : "degrees", ages,
				proj->latch_first_draw ? fmt::format(", first-draw latch {} marks back", proj->read_to_draw) :
				proj->latch_closing    ? std::string(", closing latch (the read at the mark that closes the frame's first interval, closed into the buffer drawn)") :
				                         std::string()));
		}
	}

	void OnStateLoaded()
	{
		VR::ExecHookForgetVisits(VR::ExecOwner::Projection);
		VR::ExecHookForgetVisits(VR::ExecOwner::Look);
		s_ee.StateLoaded(PostToGs);
	}

	void OnReset()
	{
		OnStateLoaded();
	}

	void OnGameEnded()
	{
		OnEeVsync();
	}

	void OnRendererSwitch()
	{
		if (!s_gs.Active())
			return;
		s_gs.RendererSwitch();
		SetLastPresent(s_gs.Last());
	}

	bool EeEnabled()
	{
		return s_ee.Enabled();
	}

	bool GsActive()
	{
		return s_gs.Active();
	}

	void OnGsDraw(u32 frame_fbp, u32 display_fbp)
	{
		s_gs.Draw(frame_fbp, display_fbp);
	}

	void OnGsPresent(u32 display_fbp)
	{
		const Presented p = s_gs.Present(display_fbp);
		SetLastPresent(p);
	}

	Presented LastPresent()
	{
		std::lock_guard<std::mutex> lock(s_present_mutex);
		return s_last_present;
	}
}
