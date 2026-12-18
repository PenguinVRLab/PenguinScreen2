// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "VR/DisplayFit.h"
#include "VR/FrameStamp.h"

#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <utility>

namespace VR::WorldProjection
{
	struct Quat
	{
		float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
	};

	inline Quat QuatMul(const Quat& a, const Quat& b)
	{
		return Quat{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
			a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
	}

	inline Quat QuatAboutX(float rad) { return Quat{std::sin(rad * 0.5f), 0.0f, 0.0f, std::cos(rad * 0.5f)}; }
	inline Quat QuatAboutY(float rad) { return Quat{0.0f, std::sin(rad * 0.5f), 0.0f, std::cos(rad * 0.5f)}; }
	inline Quat QuatAboutZ(float rad) { return Quat{0.0f, 0.0f, std::sin(rad * 0.5f), std::cos(rad * 0.5f)}; }
	inline Quat QuatConj(const Quat& q) { return Quat{-q.x, -q.y, -q.z, q.w}; }

	inline float QuatAngleDeg(const Quat& a, const Quat& b)
	{
		const Quat d = QuatMul(QuatConj(a), b);
		const float n = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
		return 2.0f * std::atan2(n, std::fabs(d.w)) * (180.0f / 3.14159265358979f);
	}

	struct Mat3
	{
		float m[9] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
	};

	inline Mat3 Mat3FromGuestRows(const float raw16[16])
	{
		Mat3 r;
		for (int row = 0; row < 3; row++)
			for (int col = 0; col < 3; col++)
				r.m[row * 3 + col] = raw16[row * 4 + col];
		return r;
	}

	inline bool IsRotation(const Mat3& a)
	{
		for (float v : a.m)
			if (!std::isfinite(v))
				return false;
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
			{
				const float d = a.m[i * 3] * a.m[j * 3] + a.m[i * 3 + 1] * a.m[j * 3 + 1] + a.m[i * 3 + 2] * a.m[j * 3 + 2];
				if (std::fabs(d - (i == j ? 1.0f : 0.0f)) > 5e-3f)
					return false;
			}
		const float det = a.m[0] * (a.m[4] * a.m[8] - a.m[5] * a.m[7]) - a.m[1] * (a.m[3] * a.m[8] - a.m[5] * a.m[6]) +
			a.m[2] * (a.m[3] * a.m[7] - a.m[4] * a.m[6]);
		return std::fabs(det - 1.0f) <= 5e-3f;
	}

	inline Quat QuatFromMat3(const Mat3& a)
	{
		const float* m = a.m;
		const float tr = m[0] + m[4] + m[8];
		Quat q;
		if (tr > 0.0f)
		{
			const float s = std::sqrt(tr + 1.0f) * 2.0f;
			q = Quat{(m[7] - m[5]) / s, (m[2] - m[6]) / s, (m[3] - m[1]) / s, 0.25f * s};
		}
		else if (m[0] > m[4] && m[0] > m[8])
		{
			const float s = std::sqrt(1.0f + m[0] - m[4] - m[8]) * 2.0f;
			q = Quat{0.25f * s, (m[1] + m[3]) / s, (m[2] + m[6]) / s, (m[7] - m[5]) / s};
		}
		else if (m[4] > m[8])
		{
			const float s = std::sqrt(1.0f + m[4] - m[0] - m[8]) * 2.0f;
			q = Quat{(m[1] + m[3]) / s, 0.25f * s, (m[5] + m[7]) / s, (m[2] - m[6]) / s};
		}
		else
		{
			const float s = std::sqrt(1.0f + m[8] - m[0] - m[4]) * 2.0f;
			q = Quat{(m[2] + m[6]) / s, (m[5] + m[7]) / s, 0.25f * s, (m[3] - m[1]) / s};
		}
		const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
		return Quat{q.x / n, q.y / n, q.z / n, q.w / n};
	}

	inline Mat3 Mat3Mul(const Mat3& a, const Mat3& b)
	{
		Mat3 r;
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
				r.m[i * 3 + j] = a.m[i * 3] * b.m[j] + a.m[i * 3 + 1] * b.m[3 + j] + a.m[i * 3 + 2] * b.m[6 + j];
		return r;
	}

	inline Mat3 Mat3Transpose(const Mat3& a)
	{
		Mat3 r;
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
				r.m[i * 3 + j] = a.m[j * 3 + i];
		return r;
	}

	inline Mat3 Mat3FromQuat(const Quat& q)
	{
		const float x = q.x, y = q.y, z = q.z, w = q.w;
		Mat3 r;
		r.m[0] = 1 - 2 * (y * y + z * z), r.m[1] = 2 * (x * y - z * w), r.m[2] = 2 * (x * z + y * w);
		r.m[3] = 2 * (x * y + z * w), r.m[4] = 1 - 2 * (x * x + z * z), r.m[5] = 2 * (y * z - x * w);
		r.m[6] = 2 * (x * z - y * w), r.m[7] = 2 * (y * z + x * w), r.m[8] = 1 - 2 * (x * x + y * y);
		return r;
	}

	struct Euler
	{
		float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
	};
	inline Euler EulerFromMat3(const Mat3& a)
	{
		constexpr float kDeg = 180.0f / 3.14159265358979f;
		const float sp = std::fmax(-1.0f, std::fmin(1.0f, -a.m[5]));
		return Euler{std::atan2(a.m[2], a.m[8]) * kDeg, std::asin(sp) * kDeg, std::atan2(a.m[3], a.m[4]) * kDeg};
	}

	inline Quat QuatFromEuler(const Euler& e)
	{
		constexpr float kRad = 3.14159265358979f / 180.0f;
		return QuatMul(QuatMul(QuatAboutY(e.yaw * kRad), QuatAboutX(e.pitch * kRad)), QuatAboutZ(e.roll * kRad));
	}

	enum class FrustumModel : std::uint8_t
	{
		Degrees = 0,
		Constant = 1,
		Invtan = 2,
	};

	inline constexpr float kInvtanWordMin = 0.05f;
	inline constexpr float kInvtanWordMax = 20.0f;

	struct ViewModel
	{
		float yaw_sign = 1.0f;
		float pitch_sign = 1.0f;
		float tan_x = 0.0f;
		float tan_y = 0.0f;
		FrustumModel model = FrustumModel::Degrees;
	};

	struct DeclaredView
	{
		Quat orientation;
		float tan_left = 0.0f, tan_right = 0.0f, tan_up = 0.0f, tan_down = 0.0f;
	};

	inline bool Frustum(float fov_word_deg, const ViewModel& m, DeclaredView* out)
	{
		constexpr float kRad = 3.14159265358979f / 180.0f;
		if (!(m.tan_x > 0.0f) || !(m.tan_y > 0.0f))
			return false;
		float t = 1.0f;
		if (m.model == FrustumModel::Invtan)
		{
			if (!std::isfinite(fov_word_deg) || fov_word_deg <= kInvtanWordMin || fov_word_deg >= kInvtanWordMax)
				return false;
			t = 1.0f / fov_word_deg;
		}
		else if (m.model == FrustumModel::Degrees
		)
		{
			if (!std::isfinite(fov_word_deg) || fov_word_deg <= 1.0f || fov_word_deg >= 179.0f)
				return false;
			t = std::tan(fov_word_deg * kRad * 0.5f);
		}
		out->tan_right = m.tan_x * t;
		out->tan_left = -out->tan_right;
		out->tan_up = m.tan_y * t;
		out->tan_down = -out->tan_up;
		return true;
	}

	inline bool Declare(float yaw_deg, float pitch_deg, float yaw_rest_deg, float pitch_rest_deg, float fov_word_deg,
		const ViewModel& m, const Quat& reference, DeclaredView* out)
	{
		constexpr float kRad = 3.14159265358979f / 180.0f;
		if (!std::isfinite(yaw_deg) || !std::isfinite(pitch_deg) || !std::isfinite(yaw_rest_deg) ||
			!std::isfinite(pitch_rest_deg))
			return false;
		if (!Frustum(fov_word_deg, m, out))
			return false;
		const float y = m.yaw_sign * yaw_deg * kRad, y0 = m.yaw_sign * yaw_rest_deg * kRad;
		const float p = m.pitch_sign * pitch_deg * kRad, p0 = m.pitch_sign * pitch_rest_deg * kRad;
		const Quat rel = QuatMul(QuatMul(QuatAboutX(-p0), QuatAboutY(y - y0)), QuatAboutX(p));
		out->orientation = QuatMul(reference, rel);
		return true;
	}

	inline constexpr float kRollOffToleranceDeg = 0.01f;

	inline bool DeclareRotation(const Mat3& drawn, bool roll_declared, float fov_word_deg, const ViewModel& m,
		const Quat& reference, DeclaredView* out, Euler* euler = nullptr)
	{
		if (!IsRotation(drawn))
			return false;
		const Euler e = EulerFromMat3(drawn);
		if (euler)
			*euler = e;
		if (!roll_declared && std::fabs(e.roll) > kRollOffToleranceDeg)
			return false;
		if (!Frustum(fov_word_deg, m, out))
			return false;
		out->orientation = QuatMul(reference, QuatFromMat3(drawn));
		return true;
	}

	inline constexpr std::uint32_t kNoFbp = 0xFFFFFFFFu;

	inline std::uint32_t ShownFbp(bool en1, bool en2, std::uint32_t fbp1, std::uint32_t fbp2)
	{
		if (en1 && en2)
		{
			if (fbp1 == fbp2)
				return fbp1;
			return kNoFbp;
		}
		if (!en1 && !en2)
			return kNoFbp;
		return en2 ? fbp2 : fbp1;
	}

	struct Basis
	{
		std::int8_t axis[3] = {1, 2, 3};
	};

	inline bool BasisValid(const Basis& b)
	{
		int seen = 0;
		int perm[3];
		int sign = 1;
		for (int i = 0; i < 3; i++)
		{
			const int a = b.axis[i] < 0 ? -b.axis[i] : b.axis[i];
			if (a < 1 || a > 3 || (seen & (1 << a)))
				return false;
			seen |= 1 << a;
			perm[i] = a - 1;
			sign *= (b.axis[i] < 0) ? -1 : 1;
		}
		int inv = 0;
		for (int i = 0; i < 3; i++)
			for (int j = i + 1; j < 3; j++)
				inv += perm[i] > perm[j] ? 1 : 0;
		return sign * ((inv % 2) ? -1 : 1) == 1;
	}

	inline Mat3 CameraFromRows(const float rows[9], const Basis& b)
	{
		Mat3 r;
		for (int i = 0; i < 3; i++)
		{
			const int row = (b.axis[i] < 0 ? -b.axis[i] : b.axis[i]) - 1;
			const float s = b.axis[i] < 0 ? -1.0f : 1.0f;
			for (int c = 0; c < 3; c++)
				r.m[c * 3 + i] = s * rows[row * 3 + c];
		}
		return r;
	}

	enum class HookBody : std::uint8_t
	{
		Pre = 0,
		Rest = 1,
	};

	inline constexpr float kRestAxisToleranceDeg = 2.0f;
	inline constexpr float kRestMaxRollDeg = 15.0f;

	struct RestK
	{
		bool checked = false;
		bool ok = false;
		float lean_deg = 0.0f, lean_yaw_deg = 0.0f, lean_pitch_deg = 0.0f, roll_deg = 0.0f, turn_deg = 0.0f;
	};

	inline RestK MeasureRestK(const Mat3& k)
	{
		constexpr float kDeg = 180.0f / 3.14159265358979f;
		RestK r;
		r.checked = true;
		r.lean_deg = std::acos(std::fmax(-1.0f, std::fmin(1.0f, k.m[8]))) * kDeg;
		r.lean_yaw_deg = std::atan2(k.m[2], k.m[8]) * kDeg;
		r.lean_pitch_deg = std::atan2(k.m[5], k.m[8]) * kDeg;
		r.roll_deg = std::atan2(k.m[3], k.m[0]) * kDeg;
		r.turn_deg = std::acos(std::fmax(-1.0f, std::fmin(1.0f, (k.m[0] + k.m[4] + k.m[8] - 1.0f) * 0.5f))) * kDeg;
		return r;
	}

	inline bool HookRestConsistent(const Mat3& k)
	{
		constexpr float kRad = 3.14159265358979f / 180.0f;
		if (!IsRotation(k) || !(k.m[8] >= std::cos(kRestAxisToleranceDeg * kRad)))
			return false;
		return std::fabs(std::atan2(k.m[3], k.m[0])) <= kRestMaxRollDeg * kRad;
	}

	inline bool HookRotation(const Mat3& pre, const Mat3& drawn, const Mat3* lever, HookBody body, Mat3* out,
		RestK* measured = nullptr)
	{
		if (!IsRotation(pre) || !IsRotation(drawn))
			return false;
		const Mat3 a = Mat3Mul(Mat3Transpose(pre), drawn);
		if (body == HookBody::Pre)
		{
			*out = a;
			return true;
		}
		if (!lever || !IsRotation(*lever))
			return false;
		const Mat3 k = Mat3Mul(Mat3Transpose(*lever), a);
		const bool consistent = HookRestConsistent(k);
		if (measured)
		{
			*measured = MeasureRestK(k);
			measured->ok = consistent;
		}
		if (!consistent)
			return false;
		*out = Mat3Mul(Mat3Mul(Mat3Transpose(a), *lever), a);
		return true;
	}

	struct Visit
	{
		std::uint64_t seq = 0;
		std::uint32_t base = 0;
		float pre[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
		float lever[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
		bool has_lever = false;
	};

	enum class NoViewWhy : std::uint8_t
	{
		None = 0,
		Camera,
		Rotation,
		Reference,
		Frustum,
		Count
	};

	struct Pose
	{
		float yaw_deg = 0.0f;
		float pitch_deg = 0.0f;
		float fov_word = std::numeric_limits<float>::quiet_NaN();
		bool declarable = false;
		std::uint32_t ee_vsync = 0;
		DeclaredView view{};
		float position[3] = {0.0f, 0.0f, 0.0f};
		bool has_view = false;
		float roll_deg = 0.0f;
		bool matrix = false;
		Quat lever{};
		Quat head{};
		bool has_head = false;
		float yaw_rest = 0.0f, pitch_rest = 0.0f;
		bool yaw_anchored = false, pitch_anchored = false;
		std::uint32_t visit_vsync = 0;
		std::uint8_t no_view = 0;
		Quat orientation_only{};
		bool has_orientation_only = false;
		bool rolled = false;
		RestK rest_k{};
		bool held = false;
		float squeeze = 1.0f;
		float gain = 1.0f;

		bool operator==(const Pose& o) const
		{
			return yaw_deg == o.yaw_deg && pitch_deg == o.pitch_deg && roll_deg == o.roll_deg &&
			       declarable == o.declarable && squeeze == o.squeeze && gain == o.gain &&
			       (fov_word == o.fov_word || (std::isnan(fov_word) && std::isnan(o.fov_word)));
		}
	};

	struct GlassesFit
	{
		float tan_x = 0.0f;
		float tan_y = 0.0f;
		bool follow_pitch = false;
		bool On() const { return tan_x > 0.0f && tan_y > 0.0f; }
	};

	inline float SqueezeFor(float fov_word, const ViewModel& m, const GlassesFit& fit)
	{
		VR::DisplayFit::EnterGlassesRoute();
		if (!fit.On())
			return 1.0f;
		DeclaredView v;
		if (!Frustum(fov_word, m, &v))
			return std::numeric_limits<float>::quiet_NaN();
		return std::fmax(1.0f, std::fmax(std::fabs(v.tan_right) / fit.tan_x, std::fabs(v.tan_up) / fit.tan_y));
	}

	inline void ApplyGlassesFit(Pose* p, const Quat& reference, float gain, float squeeze, float extra_pitch_deg)
	{
		VR::DisplayFit::EnterGlassesRoute();
		if (!(gain > 0.0f) || !std::isfinite(gain))
			gain = 1.0f;
		if (!(squeeze > 0.0f) || !std::isfinite(squeeze))
			squeeze = 1.0f;
		p->gain = gain;
		p->squeeze = squeeze;
		if (gain == 1.0f && squeeze == 1.0f && extra_pitch_deg == 0.0f)
			return;
		const auto turn_back = [gain](const Quat& q, float extra) {
			Euler e = EulerFromMat3(Mat3FromQuat(q));
			e.yaw /= gain;
			e.pitch = e.pitch / gain + extra;
			return QuatFromEuler(e);
		};
		const Quat from_reference{-reference.x, -reference.y, -reference.z, reference.w};
		if (p->has_view)
		{
			p->view.orientation = QuatMul(reference, turn_back(QuatMul(from_reference, p->view.orientation), extra_pitch_deg));
			p->view.tan_left /= squeeze;
			p->view.tan_right /= squeeze;
			p->view.tan_up /= squeeze;
			p->view.tan_down /= squeeze;
		}
		if (p->has_orientation_only)
			p->orientation_only = QuatMul(reference, turn_back(QuatMul(from_reference, p->orientation_only), extra_pitch_deg));
		if (p->has_head)
			p->lever = turn_back(p->lever, 0.0f);
	}

	struct Presented
	{
		PresentDecision<Pose> decision{};
		std::uint32_t display_fbp = 0;
		std::uint32_t vsync_age = 0;
		bool declares = false;
		float far_shift_ndc = 0.0f;
	};

	struct Timing
	{
		static constexpr int kMaxAges = 4;
		std::uint32_t frame_ages[kMaxAges] = {2, 0, 0, 0};
		bool latch_first_draw = false;
		std::uint32_t read_to_draw = 0;
		bool latch_closing = false;

		std::uint32_t LargestAge() const
		{
			std::uint32_t m = 0;
			for (std::uint32_t a : frame_ages)
				m = a > m ? a : m;
			return m;
		}
		bool AgeDeclared(std::uint32_t vsyncs) const
		{
			for (std::uint32_t a : frame_ages)
				if (a != 0 && a == vsyncs)
					return true;
			return false;
		}
		static Timing OneAge(std::uint32_t age)
		{
			Timing t;
			t.frame_ages[0] = age;
			return t;
		}
	};

	class Stamps
	{
	public:
		static constexpr std::uint32_t kNoBuffer = kNoFbp;

		explicit Stamps(std::uint64_t max_age = FrameStampMachine<Pose>::kDefaultMaxAge, std::uint32_t frame_age = 2)
			: m_machine(max_age)
			, m_timing(Timing::OneAge(frame_age))
		{
		}

		void SetFrameAge(std::uint32_t frame_age) { SetTiming(Timing::OneAge(frame_age)); }

		void SetTiming(const Timing& t)
		{
			m_timing = t;
			const std::uint64_t largest = t.LargestAge();
			m_machine.SetMaxAge(largest > FrameStampMachine<Pose>::kDefaultMaxAge ? largest :
			                                                                        FrameStampMachine<Pose>::kDefaultMaxAge);
		}
		const Timing& GetTiming() const { return m_timing; }

		void OnDraw(std::uint32_t frame_fbp, std::uint32_t display_fbp)
		{
			if (m_timing.latch_closing)
			{
				ClosingDraw(frame_fbp, display_fbp);
				return;
			}
			if (display_fbp == kNoBuffer || frame_fbp != display_fbp)
				return;
			if (!m_drew_display)
				m_interval_far = far_shift ? far_shift() : 0.0f;
			m_drew_display = true;
			if (m_timing.latch_first_draw && m_have_mark && !m_machine.IsLatchOpen())
				LatchFromRing();
		}

		std::function<float()> far_shift;

		void OnMark(const Pose& pose, std::uint32_t display_fbp)
		{
			if (m_timing.latch_closing)
			{
				ClosingMark(pose, display_fbp);
				return;
			}
			if (m_drew_display && display_fbp != kNoBuffer)
			{
				if (m_machine.IsLatchOpen())
				{
					m_far[m_far_next % kRing] = {m_machine.CurrentLatch().latch_seq, m_interval_far};
					m_far_next++;
				}
				m_machine.OnClose(display_fbp);
			}
			m_drew_display = false;
			m_last_mark = pose.ee_vsync;
			m_have_mark = true;
			if (!m_timing.latch_first_draw)
			{
				m_machine.OnLatch(pose, 0, false);
				return;
			}
			m_machine.DropLatch();
			m_ring[m_ring_next % kRing] = pose;
			m_ring_used[m_ring_next % kRing] = true;
			m_ring_next++;
		}

		Presented OnPresent(std::uint32_t display_fbp)
		{
			Presented out;
			out.display_fbp = display_fbp;
			if (display_fbp == kNoBuffer)
				return out;
			if (m_timing.latch_closing)
				RememberDisplay(display_fbp);
			out.decision = m_machine.OnPresent(display_fbp);
			if (out.decision.source != StampSource::None && m_have_mark)
				out.vsync_age = m_last_mark - out.decision.stamp.pose.ee_vsync;
			const bool on_time = m_have_mark && out.decision.source != StampSource::None &&
				m_timing.AgeDeclared(out.vsync_age);
			out.declares = out.decision.Declares() && out.decision.stamp.pose.declarable && on_time;
			if (out.decision.source != StampSource::None)
				for (const FarRecord& f : m_far)
					if (f.latch_seq != 0 && f.latch_seq == out.decision.stamp.latch_seq)
						out.far_shift_ndc = f.far_shift;
			return out;
		}

		void Invalidate(XrFrameOnInvalidate xr = XrFrameOnInvalidate::Keep)
		{
			m_machine.Invalidate(xr);
			m_drew_display = false;
			ClearRing();
			ClearClosing();
		}

		void SetEnabled(bool on)
		{
			m_machine.SetEnabled(on);
			m_drew_display = false;
			ClearRing();
			ClearClosing();
		}
		bool IsEnabled() const { return m_machine.IsEnabled(); }

		const FrameStampMachine<Pose>& Machine() const { return m_machine; }

	private:
		static constexpr std::uint32_t kRing = 16;

		void ClearRing()
		{
			for (bool& u : m_ring_used)
				u = false;
		}

		void LatchFromRing()
		{
			const std::uint32_t delay = m_timing.read_to_draw;
			Pose pose;
			pose.declarable = false;
			pose.ee_vsync = m_last_mark >= delay ? m_last_mark - delay : 0;
			if (m_last_mark >= delay)
			{
				for (std::uint32_t i = 0; i < kRing; i++)
				{
					if (m_ring_used[i] && m_ring[i].ee_vsync == m_last_mark - delay)
					{
						pose = m_ring[i];
						break;
					}
				}
			}
			m_machine.OnLatch(pose, 0, false);
		}

		static constexpr int kKnown = 4;
		static constexpr int kCounted = 8;
		static constexpr std::uint32_t kClosingMinDraws = 2;

		void ClearClosing()
		{
			m_counted_n = 0;
			m_prev_main = kNoBuffer;
			m_have_prev_pose = false;
			m_pending_main = kNoBuffer;
		}

		void RememberDisplay(std::uint32_t fbp)
		{
			if (fbp == kNoBuffer)
				return;
			for (int i = 0; i < m_known_n; i++)
				if (m_known[i] == fbp)
					return;
			if (m_known_n < kKnown)
				m_known[m_known_n++] = fbp;
			else
				m_known[(m_known_next++) % kKnown] = fbp;
		}
		bool IsDisplay(std::uint32_t fbp) const
		{
			for (int i = 0; i < m_known_n; i++)
				if (m_known[i] == fbp)
					return true;
			return false;
		}

		void ClosingDraw(std::uint32_t frame_fbp, std::uint32_t display_fbp)
		{
			RememberDisplay(display_fbp);
			for (int i = 0; i < m_counted_n; i++)
			{
				if (m_counted[i].fbp == frame_fbp)
				{
					m_counted[i].draws++;
					return;
				}
			}
			if (m_counted_n < kCounted)
				m_counted[m_counted_n++] = DrawCount{frame_fbp, 1};
		}

		std::uint32_t IntervalMain() const
		{
			std::uint32_t best = kNoBuffer, best_n = 0, second_n = 0;
			for (int i = 0; i < m_counted_n; i++)
			{
				if (!IsDisplay(m_counted[i].fbp))
					continue;
				if (m_counted[i].draws > best_n)
				{
					second_n = best_n;
					best_n = m_counted[i].draws;
					best = m_counted[i].fbp;
				}
				else if (m_counted[i].draws > second_n)
					second_n = m_counted[i].draws;
			}
			return (best_n >= kClosingMinDraws && best_n > second_n) ? best : kNoBuffer;
		}

		void LatchAndClose(const Pose& pose, std::uint32_t fbp)
		{
			m_machine.DropLatch();
			m_machine.OnLatch(pose, 0, false);
			m_machine.OnClose(fbp);
		}

		void ClosingMark(const Pose& pose, std::uint32_t display_fbp)
		{
			RememberDisplay(display_fbp);
			m_last_mark = pose.ee_vsync;
			m_have_mark = true;
			const std::uint32_t main = IntervalMain();
			m_counted_n = 0;
			if (main != kNoBuffer && main != m_prev_main)
			{
				LatchAndClose(pose, main);
			}
			m_prev_main = main;
			m_prev_pose = pose;
			m_have_prev_pose = true;
		}

		struct DrawCount
		{
			std::uint32_t fbp = 0;
			std::uint32_t draws = 0;
		};
		std::uint32_t m_known[kKnown]{};
		int m_known_n = 0;
		int m_known_next = 0;
		DrawCount m_counted[kCounted]{};
		int m_counted_n = 0;
		std::uint32_t m_prev_main = kNoBuffer;
		Pose m_prev_pose{};
		bool m_have_prev_pose = false;
		std::uint32_t m_pending_main = kNoBuffer;

		FrameStampMachine<Pose> m_machine;
		Timing m_timing{};
		std::uint32_t m_last_mark = 0;
		bool m_have_mark = false;
		bool m_drew_display = false;
		Pose m_ring[kRing]{};
		bool m_ring_used[kRing]{};
		std::uint32_t m_ring_next = 0;
		struct FarRecord
		{
			std::uint64_t latch_seq = 0;
			float far_shift = 0.0f;
		};
		float m_interval_far = 0.0f;
		FarRecord m_far[kRing]{};
		std::uint32_t m_far_next = 0;
	};

	struct LayerInputs
	{
		bool present_declares = false;
		bool split = false;
		bool projector = false;
		bool chain_released = false;
		bool copied_this_visit = false;
		float display_vfov_deg = 0.0f;
		DisplayFit::Fit fit{};
		float far_shift_ndc = 0.0f;
		bool layered = false;
		bool right_copied_this_visit = false;
		bool held = false;
		bool held_image_current = false;
		bool new_frame = true;
		bool newest_world = false;
	};

	inline bool LayerDeclares(const LayerInputs& in)
	{
		if (!in.present_declares || in.split || !in.chain_released)
			return false;
		if (!in.copied_this_visit)
			return false;
		return true;
	}

	inline bool FeedsScreenChains(bool projector, bool wp_game_side_on)
	{
		return !projector || wp_game_side_on;
	}

	inline bool ProjectorDraws(bool projector, bool wp_declares)
	{
		return projector && !wp_declares;
	}

	inline int LayerEyes(const LayerInputs& in)
	{
		const float s = in.far_shift_ndc;
		return (in.layered && std::isfinite(s) && s > 0.0f && s < 1.0f) ? 2 : 1;
	}

	inline bool LayerDeclaresStereo(const LayerInputs& in)
	{
		if (!LayerDeclares(in))
			return false;
		if (LayerEyes(in) == 2 && !in.right_copied_this_visit)
			return false;
		return true;
	}

	struct VisitPlan
	{
		bool projector = false;
		bool wp_on = false;
		bool declaring = false;
		bool chains_live = true;
		bool feeds_chains = true;
		bool copies_to_ring = false;
		bool primes_chains = false;
		bool declares = false;
		int eyes = 1;
		bool holds = false;
		bool screen_allowed = true;
		bool projector_draws = false;
	};

	struct VisitFacts
	{
		bool present_declares = false;
		bool split = false;
		bool chains_primed = false;
	};

	struct CopyTargets
	{
		bool chains = false;
		bool ring = false;
	};

	inline CopyTargets PlanCopy(bool projector, bool wp_on, bool declaring, bool chains_primed)
	{
		(void)chains_primed;
		CopyTargets t;
		if (!projector)
			t.chains = true;
		else if (!wp_on)
			t.ring = true;
		else if (declaring)
			t.chains = true;
		else
			t.ring = true;
		return t;
	}

	inline VisitPlan PlanVisit(bool projector, bool wp_on, const VisitFacts& f = VisitFacts{})
	{
		VisitPlan p;
		p.projector = projector;
		p.wp_on = wp_on;
		p.declaring = wp_on && f.present_declares && !f.split;
		p.chains_live = FeedsScreenChains(projector, wp_on);
		const CopyTargets t = PlanCopy(projector, wp_on, p.declaring, f.chains_primed);
		p.feeds_chains = t.chains && p.chains_live;
		p.copies_to_ring = t.ring;
		p.primes_chains = projector && wp_on && !p.declaring && !f.chains_primed;
		p.screen_allowed = !p.declaring;
		p.projector_draws = ProjectorDraws(projector, !p.screen_allowed);
		return p;
	}

	inline void PlanLayer(VisitPlan& p, LayerInputs in)
	{
		in.projector = p.projector;
		p.declares = false;
		p.holds = false;
		p.eyes = 1;
		in.present_declares = p.declaring;
		in.split = false;
		if (p.wp_on)
		{
			p.eyes = LayerEyes(in);
			p.declares = LayerDeclaresStereo(in);
		}
		bool image_current = in.held_image_current;
		bool world_shown = p.declaring || (!in.new_frame && in.newest_world);
		p.holds = world_shown && !p.declares && in.held && image_current && in.newest_world;
		p.screen_allowed = !world_shown;
		bool verdict = !p.screen_allowed;
		p.projector_draws = ProjectorDraws(p.projector, verdict);
	}

	inline std::uint32_t EyeChain(std::uint32_t view)
	{
		return view;
	}

	struct EyeView
	{
		DeclaredView view{};
		float position[3] = {0.0f, 0.0f, 0.0f};
	};

	inline bool DeclareEyes(const DeclaredView& mono, const float head_position[3], float far_shift_ndc,
		const float eye_offset[2][3], EyeView out[2])
	{
		if (!std::isfinite(far_shift_ndc) || far_shift_ndc < 0.0f || far_shift_ndc >= 1.0f)
			return false;
		const float half = 0.5f * (mono.tan_right - mono.tan_left);
		const Mat3 o = Mat3FromQuat(mono.orientation);
		for (int e = 0; e < 2; e++)
		{
			const float nose = (e == 0) ? 1.0f : -1.0f;
			const float shift = nose * far_shift_ndc * half;
			out[e].view = mono;
			out[e].view.tan_left = mono.tan_left + shift;
			out[e].view.tan_right = mono.tan_right + shift;
			for (int i = 0; i < 3; i++)
			{
				const float off = o.m[i * 3 + 0] * eye_offset[e][0] + o.m[i * 3 + 1] * eye_offset[e][1] +
					o.m[i * 3 + 2] * eye_offset[e][2];
				if (!std::isfinite(off))
					return false;
				out[e].position[i] = head_position[i] + off;
			}
		}
		return true;
	}

	inline float ConvergenceDistanceM(float ipd_m, float far_shift_ndc, float half_tan)
	{
		const float k = 2.0f * far_shift_ndc * half_tan;
		return (k > 0.0f && std::isfinite(k) && std::isfinite(ipd_m)) ? ipd_m / k : 0.0f;
	}

	inline float FovUnionDeg(float l0, float r0, float l1, float r1)
	{
		if (!std::isfinite(l0) || !std::isfinite(r0) || !std::isfinite(l1) || !std::isfinite(r1))
			return 0.0f;
		const float left = std::fmin(0.0f, std::fmin(l0, l1));
		const float right = std::fmax(0.0f, std::fmax(r0, r1));
		const float deg = (right - left) * (180.0f / 3.14159265358979323846f);
		return (deg > 0.0f && deg < 360.0f) ? deg : 0.0f;
	}

	inline float LateFovUnionDeg(float known_union_deg, bool glasses_launch, float l0, float r0, float l1, float r1)
	{
		if (known_union_deg > 0.0f)
			return known_union_deg;
		if (glasses_launch)
			return known_union_deg;
		return FovUnionDeg(l0, r0, l1, r1);
	}

	struct DeclaredLayer
	{
		EyeView eye[2]{};
		std::uint32_t chain[2] = {0u, 0u};
	};

	class LayerHold;
	class ChainImage;
	struct ChainRelease;
	inline void ChainDestroyed(ChainImage& chain, LayerHold& hold);

	class LayerHold
	{
	public:
		LayerHold() = default;
		LayerHold(const LayerHold&) = delete;
		LayerHold& operator=(const LayerHold&) = delete;

		void Declare(const DeclaredLayer& l, const std::uint64_t now[2])
		{
			valid = true;
			layer = l;
			generation[0] = now[0];
			generation[1] = now[1];
		}
		bool Valid() const { return valid; }
		const DeclaredLayer& Layer() const { return layer; }
		bool ImageCurrent(const std::uint64_t now[2]) const
		{
			if (!valid)
				return false;
			for (int v = 0; v < 2; v++)
			{
				const std::uint32_t c = layer.chain[v] & 1u;
				if (now[c] != generation[c])
					return false;
			}
			return true;
		}

	private:
		void Forget() { valid = false; }
		friend void ChainDestroyed(ChainImage& chain, LayerHold& hold);
		bool valid = false;
		DeclaredLayer layer{};
		std::uint64_t generation[2] = {0u, 0u};
	};


	class PictureMemory;
	class VisitLanded;
	inline VisitLanded NoteLanded(PictureMemory& m, LayerHold& hold, const VisitPlan& p, bool ring_published, bool chain_copied);
	inline void SessionStart(PictureMemory& picture);

	class PictureMemory
	{
	public:
		enum class Kind : std::uint8_t
		{
			None,
			Screen,
			World,
		};
		PictureMemory() = default;
		PictureMemory(const PictureMemory&) = delete;
		PictureMemory& operator=(const PictureMemory&) = delete;
		bool NewestWorld() const { return newest == Kind::World; }
		bool LandedThisVisit() const { return landed_this_visit; }

	private:
		void Landed(bool world)
		{
			newest = world ? Kind::World : Kind::Screen;
			landed_this_visit = true;
		}
		void Reset()
		{
			newest = Kind::None;
			landed_this_visit = false;
		}
		friend VisitLanded NoteLanded(PictureMemory& m, LayerHold& hold, const VisitPlan& p, bool ring_published, bool chain_copied);
		friend void SessionStart(PictureMemory& picture);
		Kind newest = Kind::None;
		bool landed_this_visit = false;
	};

	class VisitLanded
	{
	public:
		const PictureMemory& Picture() const { return *picture; }
		const LayerHold& Hold() const { return *hold; }

	private:
		VisitLanded(const PictureMemory& m, const LayerHold& h)
			: picture(&m)
			, hold(&h)
		{
		}
		friend VisitLanded NoteLanded(PictureMemory& m, LayerHold& hold, const VisitPlan& p, bool ring_published, bool chain_copied);
		const PictureMemory* picture;
		const LayerHold* hold;
	};

	inline VisitLanded NoteLanded(PictureMemory& m, LayerHold& hold, const VisitPlan& p, bool ring_published, bool chain_copied)
	{
		m.landed_this_visit = false;
		if (p.projector)
		{
			if (ring_published)
				m.Landed(false);
			else if (chain_copied && p.declaring)
				m.Landed(true);
		}
		else if (chain_copied)
			m.Landed(p.declaring);
		return VisitLanded(m, hold);
	}

	inline void SessionStart(PictureMemory& picture)
	{
		picture.Reset();
	}

	inline void PlanLayer(VisitPlan& p, LayerInputs in, const LayerHold& hold, const std::uint64_t generation[2],
		const PictureMemory& picture)
	{
		in.held = hold.Valid();
		in.held_image_current = hold.ImageCurrent(generation);
		in.new_frame = picture.LandedThisVisit();
		in.newest_world = picture.NewestWorld();
		PlanLayer(p, in);
	}

	class PlannedVisit
	{
	public:
		explicit PlannedVisit(const VisitPlan& p)
			: plan(p)
		{
		}
		const VisitPlan& Plan() const { return plan; }
		void Layer(const LayerInputs& in, const std::uint64_t generation[2], const VisitLanded& landed)
		{
			PlanLayer(plan, in, landed.Hold(), generation, landed.Picture());
		}

	private:
		VisitPlan plan;
	};

	inline bool AfterRelease(bool release_ok, bool submitted, std::uint64_t& generation)
	{
		if (release_ok)
			generation++;
		return release_ok && submitted;
	}

	struct ChainRelease
	{
		bool released = false;
		bool landed = false;
	};

	template <typename Release>
	ChainRelease ReleaseChainImage(ChainImage& chain, bool submitted, bool prime, Release&& release);

	class ChainImage
	{
	public:
		ChainImage() = default;
		ChainImage(const ChainImage&) = delete;
		ChainImage& operator=(const ChainImage&) = delete;
		bool EverReleased() const { return ever_released; }
		bool Unwritten() const { return unwritten; }
		std::uint64_t Generation() const { return release_gen; }
		std::uint32_t Primes() const { return primes; }

	private:
		template <typename Release>
		friend ChainRelease ReleaseChainImage(ChainImage& chain, bool submitted, bool prime, Release&& release);
		friend void ChainDestroyed(ChainImage& chain, LayerHold& hold);
		bool ever_released = false;
		bool unwritten = false;
		std::uint64_t release_gen = 0;
		std::uint32_t primes = 0;
	};

	template <typename Release>
	inline ChainRelease ReleaseChainImage(ChainImage& chain, bool submitted, bool prime, Release&& release)
	{
		ChainRelease r;
		r.released = release();
		r.landed = AfterRelease(r.released, submitted && !prime, chain.release_gen);
		if (r.released && prime)
		{
			chain.ever_released = true;
			chain.unwritten = true;
			chain.primes++;
		}
		else if (r.landed)
		{
			chain.ever_released = true;
			chain.unwritten = false;
		}
		else if (r.released)
		{
			chain.unwritten = true;
		}
		return r;
	}

	inline bool ChainShowsAFrame(const ChainImage& chain)
	{
		bool unwritten = chain.Unwritten();
		return chain.EverReleased() && !unwritten;
	}

	inline void ChainDestroyed(ChainImage& chain, LayerHold& hold)
	{
		chain.ever_released = false;
		chain.unwritten = false;
		chain.primes = 0;
		chain.release_gen++;
		hold.Forget();
	}

	inline const DeclaredLayer* LayerToSubmit(const VisitPlan& p, const DeclaredLayer& fresh, const LayerHold& hold)
	{
		if (p.declares)
			return &fresh;
		if (p.holds && hold.Valid())
		{
			return &hold.Layer();
		}
		return nullptr;
	}

	struct PatternBar
	{
		std::int32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0;
		float ndc_x = 0.0f;
		float d = 0.0f;
	};
	inline constexpr int kPatternBars = 3;

	inline bool StereoPatternBars(std::uint32_t layer, float far_shift_ndc, std::uint32_t w, std::uint32_t h,
		PatternBar out[kPatternBars])
	{
		if (w < 16 || h < 16 || !std::isfinite(far_shift_ndc) || far_shift_ndc < 0.0f || far_shift_ndc >= 1.0f)
			return false;
		const float sign = (layer == 0) ? -1.0f : 1.0f;
		const float ds[kPatternBars] = {far_shift_ndc, 0.5f * far_shift_ndc, 0.0f};
		const std::int32_t bw = static_cast<std::int32_t>(w / 160 > 2 ? w / 160 : 2);
		const std::int32_t bh = static_cast<std::int32_t>(h / 6);
		for (int k = 0; k < kPatternBars; k++)
		{
			PatternBar& b = out[k];
			b.d = ds[k];
			b.ndc_x = sign * ds[k];
			const float cx = (b.ndc_x + 1.0f) * 0.5f * static_cast<float>(w);
			b.x0 = static_cast<std::int32_t>(std::lround(cx - 0.5f * static_cast<float>(bw)));
			b.x1 = b.x0 + bw;
			const std::int32_t cy = static_cast<std::int32_t>(h) * (k + 1) / 4;
			b.y0 = cy - bh / 2;
			b.y1 = b.y0 + bh;
		}
		return true;
	}

	inline constexpr float kHeadCheckToleranceDeg = 0.01f;

	inline Quat HeadOnAxes(const Quat& head_rel, bool pitch, bool roll)
	{
		Euler e = EulerFromMat3(Mat3FromQuat(head_rel));
		if (!pitch)
			e.pitch = 0.0f;
		if (!roll)
			e.roll = 0.0f;
		return QuatFromEuler(e);
	}

	inline float HeadResidualDeg(const Pose& p)
	{
		return p.has_head ? QuatAngleDeg(p.lever, p.head) : -1.0f;
	}

	struct LimitWatch
	{
		bool At(const Pose& p)
		{
			VR::DisplayFit::EnterGlassesRoute();
			const Euler l = EulerFromMat3(Mat3FromQuat(p.lever)), h = EulerFromMat3(Mat3FromQuat(p.head));
			const bool yaw_ok = m_yaw.Excused(l.yaw, h.yaw), pitch_ok = m_pitch.Excused(l.pitch, h.pitch);
			return yaw_ok && pitch_ok && (m_yaw.stopped || m_pitch.stopped);
		}

	private:
		struct Axis
		{
			float lever = 0.0f, head = 0.0f;
			bool has = false, stopped = false;
			float stop[2] = {0.0f, 0.0f};
			bool Excused(float l, float h)
			{
				const bool same = has && std::fabs(l - lever) < 0.002f;
				const bool past = l * h >= 0.0f && std::fabs(h) > std::fabs(l) + kHeadCheckToleranceDeg;
				float& known = stop[l > 0.0f ? 1 : 0];
				stopped = past && ((same && (stopped || std::fabs(h - head) > 0.02f)) || (known != 0.0f && std::fabs(l - known) < 0.002f));
				if (stopped)
					known = l;
				lever = l;
				head = h;
				has = true;
				return stopped || std::fabs(l - h) <= kHeadCheckToleranceDeg;
			}
		};
		Axis m_yaw, m_pitch;
	};

	struct HeadTally
	{
		std::uint32_t at_limit = 0;
		LimitWatch limit{};
		bool fitted = false;
		std::uint32_t checked = 0;
		std::uint32_t within = 0;
		float worst = 0.0f;
		void Add(const Pose& p)
		{
			const float r = HeadResidualDeg(p);
			if (r < 0.0f)
				return;
			if (p.squeeze != 1.0f && AtLimit(p))
			{
				at_limit++;
				return;
			}
			checked++;
			if (r <= kHeadCheckToleranceDeg)
				within++;
			worst = std::fmax(worst, r);
		}
		void Reset()
		{
			if (fitted)
			{
				ResetOnGlasses();
				return;
			}
			*this = HeadTally{};
		}

	private:
		bool AtLimit(const Pose& p)
		{
			fitted = true;
			return limit.At(p);
		}
		void ResetOnGlasses()
		{
			VR::DisplayFit::EnterGlassesRoute();
			const LimitWatch keep = limit;
			*this = HeadTally{};
			limit = keep;
			fitted = true;
		}
	};

	struct Source
	{
		enum class Drawn : std::uint8_t
		{
			Copy = 0,
			Matrix = 1,
			Hook = 2,
			LookAt = 3,
			HookAim = 4,
		};
		enum class Body : std::uint8_t
		{
			Anchored = 0,
			Identity = 1,
			Latched = 2,
			MinusOwn = 3,
		};
		Drawn drawn = Drawn::Copy;
		std::uint32_t yaw_address = 0;
		bool has_pitch = false;
		std::uint32_t pitch_address = 0;
		bool has_fov_readback = false;
		std::uint32_t fov_readback = 0;
		bool fov_readback_relative = false;
		Body yaw_body = Body::Anchored;
		std::uint32_t yaw_op = 0;
		Body pitch_body = Body::Latched;
		std::uint32_t pitch_op = 0;
		std::uint32_t matrix_address = 0;
		std::uint32_t look_eye_offset = 0;
		std::uint32_t look_target_offset = 0;
		bool roll_declared = false;
		bool has_view = false;
		ViewModel model{};
		std::uint32_t frame_age = 0;
		std::uint32_t write_to_read = 1;
		std::uint32_t frame_ages[Timing::kMaxAges] = {0, 0, 0, 0};
		bool latch_first_draw = false;
		std::uint32_t read_to_draw = 0;
		bool latch_closing = false;
		std::uint32_t hook_offset = 0;
		Basis basis{};
		HookBody hook_body = HookBody::Pre;
		std::uint32_t visit_max_age = 4;
		bool hold_configured = false;
		std::uint32_t hold_frames = 0;
		std::uint32_t hold_enter = 1;
		bool unmeasured = false;

		Timing StampTiming() const
		{
			Timing t;
			if (frame_ages[0] != 0)
				for (int i = 0; i < Timing::kMaxAges; i++)
					t.frame_ages[i] = frame_ages[i];
			else
				t = Timing::OneAge(frame_age);
			t.latch_first_draw = latch_first_draw;
			t.read_to_draw = read_to_draw;
			t.latch_closing = latch_closing;
			return t;
		}
	};

	struct AimVisit;

	class EeSources
	{
	public:
		virtual ~EeSources() = default;
		virtual std::optional<float> F32(std::uint32_t address) = 0;
		virtual bool GatesPass() = 0;
		virtual bool AnchoredBase(std::uint32_t op, float* base) = 0;
		virtual bool Reference(Quat* orientation, float position[3]) = 0;
		virtual bool Head(Quat* head_rel) = 0;
		virtual float HeadGain() { return 1.0f; }
		virtual GlassesFit Fit() { return {}; }
		virtual void GlassesRouteOff() {}
		virtual bool LastVisit(Visit* visit)
		{
			(void)visit;
			return false;
		}
		virtual bool LastAimVisit(AimVisit* visit)
		{
			(void)visit;
			return false;
		}
		virtual bool PublishedAim(float* yaw_deg, float* pitch_deg)
		{
			(void)yaw_deg;
			(void)pitch_deg;
			return false;
		}
		virtual bool Base(std::uint32_t* base)
		{
			(void)base;
			return false;
		}
		virtual bool DeltaTotal(std::uint32_t op, float* total)
		{
			(void)op;
			(void)total;
			return false;
		}
	};

	struct OwnTotals
	{
		bool has_yaw = false;
		bool has_pitch = false;
		float yaw = 0.0f;
		float pitch = 0.0f;
	};

	inline bool LookAtAngles(const float eye[3], const float target[3], float* yaw_deg, float* pitch_deg)
	{
		constexpr float kDeg = 180.0f / 3.14159265358979f;
		const float dx = target[0] - eye[0], dy = target[1] - eye[1], dz = target[2] - eye[2];
		const float h = std::sqrt(dx * dx + dz * dz);
		if (!std::isfinite(h) || !std::isfinite(dy) || (h == 0.0f && dy == 0.0f))
			return false;
		*yaw_deg = std::atan2(dx, dz) * kDeg;
		*pitch_deg = std::atan2(dy, h) * kDeg;
		return true;
	}

	struct AimVisit
	{
		std::uint64_t seq = 0;
		float yaw_deg = 0.0f;
		float pitch_deg = 0.0f;
		float e0_deg = 0.0f;
		float e1_deg = 0.0f;
		bool acted = false;
		std::uint32_t visits = 1;
		float e0_spread_deg = 0.0f;
	};

	inline constexpr float kAimE0SpreadDeg = 0.05f;

	struct AimRead
	{
		bool has_visit = false;
		AimVisit visit{};
		std::uint32_t visit_vsync = 0;
		bool before_recenter = false;
	};

	inline Pose ReadAimPose(const Source& src, EeSources& in, std::uint32_t seq, const AimRead& ar, const Quat* head)
	{
		Pose pose;
		pose.ee_vsync = seq;
		if (src.has_fov_readback)
			pose.fov_word = in.F32(src.fov_readback).value_or(std::numeric_limits<float>::quiet_NaN());
		if (!ar.has_visit)
			return pose;
		pose.visit_vsync = ar.visit_vsync;
		float yaw = ar.visit.yaw_deg, e1 = ar.visit.e1_deg;
		const float e0 = ar.visit.e0_deg;
		const float pitch = e1, pitch_rest = e0;
		pose.yaw_deg = yaw;
		pose.pitch_deg = pitch;
		pose.yaw_rest = 0.0f;
		pose.pitch_rest = pitch_rest;
		Quat ref_q;
		float ref_p[3] = {0.0f, 0.0f, 0.0f};
		if (src.has_view && in.Reference(&ref_q, ref_p) &&
			Declare(yaw, pitch, 0.0f, pitch_rest, pose.fov_word, src.model, ref_q, &pose.view))
		{
			pose.has_view = true;
			pose.position[0] = ref_p[0];
			pose.position[1] = ref_p[1];
			pose.position[2] = ref_p[2];
		}
		if (head && ar.visit.acted)
		{
			constexpr float kRad = 3.14159265358979f / 180.0f;
			const float ly = src.model.yaw_sign * ar.visit.yaw_deg;
			const float lp = src.has_pitch ? src.model.pitch_sign * ar.visit.pitch_deg : 0.0f;
			pose.lever = QuatMul(QuatAboutY(ly * kRad), QuatAboutX(lp * kRad));
			pose.head = HeadOnAxes(*head, src.has_pitch, false);
			pose.has_head = true;
		}
		const bool fresh = seq >= ar.visit_vsync && seq - ar.visit_vsync <= src.visit_max_age;
		const bool one_camera = ar.visit.visits <= 1 || ar.visit.e0_spread_deg <= kAimE0SpreadDeg;
		pose.declarable = fresh && !ar.before_recenter && ar.visit.acted && one_camera && !src.unmeasured &&
			pose.has_view && in.GatesPass();
		return pose;
	}

	struct HookRead
	{
		bool has_visit = false;
		Visit visit{};
		std::uint32_t visit_vsync = 0;
		bool before_recenter = false;
	};

	inline Pose ReadHookPose(const Source& src, EeSources& in, std::uint32_t seq, const HookRead& hr, const Quat* head)
	{
		Pose pose;
		pose.ee_vsync = seq;
		pose.matrix = true;
		if (src.has_fov_readback && !src.fov_readback_relative)
			pose.fov_word = in.F32(src.fov_readback).value_or(std::numeric_limits<float>::quiet_NaN());
		if (!hr.has_visit)
			return pose;
		pose.visit_vsync = hr.visit_vsync;
		const bool fresh_visit = seq >= hr.visit_vsync && seq - hr.visit_vsync <= src.visit_max_age;
		Mat3 lever;
		for (int i = 0; i < 9; i++)
			lever.m[i] = hr.visit.lever[i];
		bool lever_ok = true;
		if (hr.visit.has_lever && !src.roll_declared && IsRotation(lever))
			lever_ok = std::fabs(EulerFromMat3(lever).roll) <= kRollOffToleranceDeg;
		pose.rolled = !lever_ok;
		const bool why_counts = fresh_visit && !hr.before_recenter && lever_ok;
		float rows[9];
		bool ok = hr.visit.base != 0;
		for (int r = 0; r < 3 && ok; r++)
			for (int c = 0; c < 3 && ok; c++)
			{
				const std::optional<float> v =
					in.F32(hr.visit.base + src.hook_offset + static_cast<std::uint32_t>((r * 4 + c) * 4));
				ok = v.has_value();
				rows[r * 3 + c] = v.value_or(0.0f);
			}
		if (!ok)
		{
			if (why_counts)
				pose.no_view = static_cast<std::uint8_t>(NoViewWhy::Camera);
			return pose;
		}
		const Mat3 pre = CameraFromRows(hr.visit.pre, src.basis);
		const Mat3 drawn = CameraFromRows(rows, src.basis);
		Mat3 rel;
		if (!HookRotation(pre, drawn, hr.visit.has_lever ? &lever : nullptr, src.hook_body, &rel, &pose.rest_k))
		{
			if (why_counts)
				pose.no_view = static_cast<std::uint8_t>(NoViewWhy::Rotation);
			return pose;
		}
		const bool fresh = seq >= hr.visit_vsync && seq - hr.visit_vsync <= src.visit_max_age;
		const bool after_recenter = !hr.before_recenter;
		Quat ref_q;
		float ref_p[3] = {0.0f, 0.0f, 0.0f};
		const Euler e = EulerFromMat3(rel);
		pose.yaw_deg = e.yaw;
		pose.pitch_deg = e.pitch;
		pose.roll_deg = e.roll;
		const bool ref_ok = src.has_view && in.Reference(&ref_q, ref_p);
		if (ref_ok && Frustum(pose.fov_word, src.model, &pose.view))
		{
			pose.view.orientation = QuatMul(ref_q, QuatFromMat3(rel));
			pose.has_view = true;
			pose.position[0] = ref_p[0];
			pose.position[1] = ref_p[1];
			pose.position[2] = ref_p[2];
		}
		else if (why_counts)
		{
			pose.no_view = static_cast<std::uint8_t>(ref_ok ? NoViewWhy::Frustum : NoViewWhy::Reference);
			if (ref_ok)
			{
				pose.orientation_only = QuatMul(ref_q, QuatFromMat3(rel));
				pose.has_orientation_only = true;
			}
		}
		if (head && hr.visit.has_lever && IsRotation(lever))
		{
			pose.lever = QuatFromMat3(lever);
			pose.head = HeadOnAxes(*head, true, src.roll_declared);
			pose.has_head = true;
		}
		pose.declarable = fresh && after_recenter && lever_ok && pose.has_view && in.GatesPass();
		return pose;
	}

	inline Pose ReadPose(const Source& src, EeSources& in, std::uint32_t seq, const Quat* head,
		const OwnTotals* own = nullptr)
	{
		Pose pose;
		pose.ee_vsync = seq;
		if (src.has_fov_readback && !src.fov_readback_relative)
			pose.fov_word = in.F32(src.fov_readback).value_or(std::numeric_limits<float>::quiet_NaN());
		Quat ref_q;
		float ref_p[3] = {0.0f, 0.0f, 0.0f};
		if (src.drawn == Source::Drawn::Matrix)
		{
			float raw[16];
			bool ok = true;
			for (int r = 0; r < 3 && ok; r++)
				for (int c = 0; c < 3 && ok; c++)
				{
					const std::optional<float> v = in.F32(src.matrix_address + static_cast<std::uint32_t>((r * 4 + c) * 4));
					ok = v.has_value();
					raw[r * 4 + c] = v.value_or(0.0f);
				}
			pose.matrix = true;
			pose.declarable = ok && in.GatesPass();
			if (ok)
			{
				const Mat3 drawn = Mat3FromGuestRows(raw);
				Euler e;
				pose.has_view = src.has_view && in.Reference(&ref_q, ref_p) &&
					DeclareRotation(drawn, src.roll_declared, pose.fov_word, src.model, ref_q, &pose.view, &e);
				if (!pose.has_view)
					e = EulerFromMat3(drawn);
				pose.yaw_deg = e.yaw;
				pose.pitch_deg = e.pitch;
				pose.roll_deg = e.roll;
				if (head && IsRotation(drawn))
				{
					pose.lever = QuatFromMat3(drawn);
					pose.head = HeadOnAxes(*head, true, src.roll_declared);
					pose.has_head = true;
				}
			}
		}
		else
		{
			bool read_ok = false;
			if (src.drawn == Source::Drawn::LookAt)
			{
				std::uint32_t base = 0;
				float p[6];
				read_ok = in.Base(&base) && base != 0;
				if (read_ok && src.has_fov_readback && src.fov_readback_relative)
					pose.fov_word = in.F32(base + src.fov_readback).value_or(std::numeric_limits<float>::quiet_NaN());
				for (int i = 0; i < 6 && read_ok; i++)
				{
					const std::uint32_t off = (i < 3 ? src.look_eye_offset : src.look_target_offset) + static_cast<std::uint32_t>((i % 3) * 4);
					const std::optional<float> v = in.F32(base + off);
					read_ok = v.has_value();
					p[i] = v.value_or(0.0f);
				}
				read_ok = read_ok && LookAtAngles(p, p + 3, &pose.yaw_deg, &pose.pitch_deg);
				if (!src.has_pitch)
					pose.pitch_deg = 0.0f;
			}
			else
			{
				const std::optional<float> yaw = in.F32(src.yaw_address);
				const std::optional<float> pitch = src.has_pitch ? in.F32(src.pitch_address) : std::optional<float>(0.0f);
				pose.yaw_deg = yaw.value_or(0.0f);
				pose.pitch_deg = pitch.value_or(0.0f);
				read_ok = yaw.has_value() && pitch.has_value();
			}
			pose.declarable = read_ok && in.GatesPass();

			float yaw_rest = 0.0f, pitch_rest = pose.pitch_deg;
			bool rests = src.has_view && read_ok;
			if (rests && src.yaw_body == Source::Body::Anchored)
				pose.yaw_anchored = rests = in.AnchoredBase(src.yaw_op, &yaw_rest);
			else if (rests && src.yaw_body == Source::Body::MinusOwn)
			{
				rests = own && own->has_yaw;
				yaw_rest = rests ? pose.yaw_deg - own->yaw : 0.0f;
			}
			if (rests && src.pitch_body == Source::Body::Anchored)
				pose.pitch_anchored = rests = in.AnchoredBase(src.pitch_op, &pitch_rest);
			else if (src.pitch_body == Source::Body::Identity)
				pitch_rest = 0.0f;
			else if (rests && src.pitch_body == Source::Body::MinusOwn)
			{
				rests = own && own->has_pitch;
				pitch_rest = rests ? pose.pitch_deg - own->pitch : 0.0f;
			}
			pose.yaw_rest = yaw_rest;
			pose.pitch_rest = pitch_rest;
			if (rests && in.Reference(&ref_q, ref_p))
				pose.has_view = Declare(pose.yaw_deg, pose.pitch_deg, yaw_rest, pitch_rest, pose.fov_word, src.model,
					ref_q, &pose.view);
			if (rests && head)
			{
				constexpr float kRad = 3.14159265358979f / 180.0f;
				const float ly = src.model.yaw_sign * (pose.yaw_deg - yaw_rest);
				const float lp = src.has_pitch ? src.model.pitch_sign * (pose.pitch_deg - pitch_rest) : 0.0f;
				pose.lever = QuatMul(QuatAboutY(ly * kRad), QuatAboutX(lp * kRad));
				pose.head = HeadOnAxes(*head, src.has_pitch && src.pitch_body != Source::Body::Latched, false);
				pose.has_head = true;
			}
		}
		if (pose.has_view)
		{
			pose.position[0] = ref_p[0];
			pose.position[1] = ref_p[1];
			pose.position[2] = ref_p[2];
		}
		pose.declarable = pose.declarable && pose.has_view;
		return pose;
	}

	class GsSide
	{
	public:
		void SetActive(bool on, std::uint32_t frame_age) { SetActive(on, Timing::OneAge(frame_age)); }
		void SetActive(bool on, const Timing& timing)
		{
			m_active = on;
			m_stamps.SetTiming(timing);
			m_stamps.SetEnabled(on);
			m_last = Presented{};
		}
		bool Active() const { return m_active; }

		void Invalidate(bool clear_last)
		{
			m_stamps.Invalidate(XrFrameOnInvalidate::Keep);
			if (clear_last)
				m_last = Presented{};
		}

		void RendererSwitch()
		{
			m_stamps.Invalidate(XrFrameOnInvalidate::Drop);
			m_last = Presented{};
		}

		std::function<std::uint32_t()> display_fbp;

		void SetFarShift(std::function<float()> f) { m_stamps.far_shift = std::move(f); }

		void Mark(const Pose& pose)
		{
			m_stamps.OnMark(pose, display_fbp ? display_fbp() : Stamps::kNoBuffer);
			m_last_mark = pose.ee_vsync;
		}
		void Draw(std::uint32_t frame_fbp, std::uint32_t display_fbp) { m_stamps.OnDraw(frame_fbp, display_fbp); }
		Presented Present(std::uint32_t display_fbp)
		{
			m_last = m_stamps.OnPresent(display_fbp);
			return m_last;
		}
		const Presented& Last() const { return m_last; }
		std::uint32_t LastMark() const { return m_last_mark; }
		const Stamps& StampsRef() const { return m_stamps; }

	private:
		Stamps m_stamps;
		bool m_active = false;
		std::uint32_t m_last_mark = 0;
		Presented m_last{};
	};

	struct DeclareHold
	{
		static constexpr std::uint32_t kWindow = 300;
		bool configured = false;
		std::uint32_t frames = 0;
		std::uint32_t enter = 1;

		void Configure(bool on, std::uint32_t h, std::uint32_t k)
		{
			if (on == configured && h == frames && k == enter)
				return;
			configured = on;
			frames = h;
			enter = k < 1 ? 1 : k;
			Forget();
			Restart();
			m_have_prev = false;
		}
		void Forget()
		{
			m_showing = false;
			m_have_last = false;
			m_bad = 0;
			m_good = 0;
		}

		Pose Step(const Pose& raw, bool gates, bool refused)
		{
			Pose out = raw;
			if (!configured)
				return out;
			reads++;
			if (!raw.declarable)
			{
				if (!gates)
					not_gates++;
				else if (refused)
					not_refused++;
				else if (raw.no_view != 0 && raw.no_view < static_cast<std::uint8_t>(NoViewWhy::Count))
					no_view[raw.no_view]++;
				else if (raw.rolled)
					not_rolled++;
				else
					not_visit++;
			}
			else
				raw_declarable++;
			if (!gates || refused)
			{
				Forget();
				out.declarable = false;
			}
			else if (raw.declarable)
			{
				m_bad = 0;
				m_good++;
				m_last = raw;
				m_have_last = true;
				if (!m_showing && m_good >= enter)
					m_showing = true;
				out.declarable = m_showing;
				if (!m_showing)
					waited++;
			}
			else
			{
				m_good = 0;
				const bool may_hold = raw.no_view != 0 && !raw.rolled;
				if (m_showing && m_have_last && m_bad < frames && may_hold)
				{
					m_bad++;
					out.declarable = true;
					out.held = true;
					out.has_view = true;
					out.view = m_last.view;
					if (raw.has_orientation_only)
						out.view.orientation = raw.orientation_only;
					for (int i = 0; i < 3; i++)
						out.position[i] = m_last.position[i];
					out.has_head = false;
					held++;
				}
				else
				{
					if (m_showing)
						dropped++;
					m_showing = false;
					m_bad = 0;
				}
			}
			if (m_have_prev && out.declarable != m_prev_out)
				flips++;
			if (m_have_prev && raw.declarable != m_prev_raw)
				raw_flips++;
			m_prev_out = out.declarable;
			m_prev_raw = raw.declarable;
			m_have_prev = true;
			if (out.declarable)
				declared++;
			return out;
		}

		bool Full() const { return reads >= kWindow; }
		void Restart()
		{
			reads = declared = flips = raw_flips = held = dropped = waited = 0;
			raw_declarable = not_gates = not_refused = not_rolled = not_visit = 0;
			for (std::uint32_t& n : no_view)
				n = 0;
		}

		std::uint32_t reads = 0, declared = 0, flips = 0, raw_flips = 0, held = 0, dropped = 0, waited = 0;
		std::uint32_t no_view[static_cast<int>(NoViewWhy::Count)] = {};
		std::uint32_t raw_declarable = 0, not_gates = 0, not_refused = 0, not_rolled = 0, not_visit = 0;

	private:
		bool m_showing = false;
		bool m_have_last = false;
		Pose m_last{};
		std::uint32_t m_bad = 0, m_good = 0;
		bool m_prev_out = false, m_prev_raw = false, m_have_prev = false;
	};

	class EeSide
	{
	public:
		using GsWork = std::function<void(GsSide&)>;
		using Post = std::function<void(GsWork)>;

		std::optional<Pose> Vsync(const Source* src, bool wanted, EeSources& in, const Post& post)
		{
			const std::uint32_t seq = m_seq++;
			Quat head;
			const bool has_head = in.Head(&head);
			m_heads[seq % kHeadRing] = head;
			m_head_ok[seq % kHeadRing] = has_head;
			m_head_seq[seq % kHeadRing] = seq;
			const GlassesFit fit = in.Fit();
			const bool glasses = fit.On();
			if (glasses || m_glasses.on)
				GlassesVsync(fit, seq, in);

			const bool want = (src != nullptr) && wanted;
			if (want != m_enabled)
			{
				m_enabled = want;
				m_toggles++;
				const Timing timing = want ? src->StampTiming() : Timing::OneAge(0);
				post([want, timing](GsSide& gs) { gs.SetActive(want, timing); });
			}
			if (!want)
			{
				if (m_glasses.on)
					m_glasses.squeeze = 1.0f;
				m_hold.Forget();
				return std::nullopt;
			}

			Quat ref_q;
			float ref_p[3];
			bool recentered = false;
			if (in.Reference(&ref_q, ref_p) &&
				(ref_q.x != m_ref.x || ref_q.y != m_ref.y || ref_q.z != m_ref.z || ref_q.w != m_ref.w))
			{
				m_ref = ref_q;
				recentered = true;
				m_last_recenter = seq;
				post([](GsSide& gs) { gs.Invalidate(false); });
			}

			const auto head_at = [this](std::uint32_t w) -> const Quat* {
				if (m_head_ok[w % kHeadRing] && m_head_seq[w % kHeadRing] == w)
					return &m_heads[w % kHeadRing];
				return nullptr;
			};
			Pose pose;
			if (src->drawn == Source::Drawn::Hook)
			{
				Visit v;
				if (in.LastVisit(&v) && (!m_have_visit || v.seq != m_visit.seq) && VisitAfterLoad(v.seq))
				{
					m_visit = v;
					m_visit_vsync = seq;
					m_have_visit = true;
				}
				HookRead hr;
				hr.has_visit = m_have_visit;
				hr.visit = m_visit;
				hr.visit_vsync = m_visit_vsync;
				hr.before_recenter = m_visit_vsync == 0 || m_visit_vsync - 1 < m_last_recenter;
				pose = ReadHookPose(*src, in, seq, hr, m_visit_vsync > 0 ? head_at(m_visit_vsync - 1) : nullptr);
			}
			else if (src->drawn == Source::Drawn::HookAim)
			{
				AimVisit a;
				if (in.LastAimVisit(&a) && (!m_have_aim || a.seq != m_aim.seq) && VisitAfterLoad(a.seq))
				{
					m_aim = a;
					m_aim_vsync = seq;
					m_have_aim = true;
				}
				AimRead ar;
				ar.has_visit = m_have_aim;
				ar.visit = m_aim;
				ar.visit_vsync = m_aim_vsync;
				ar.before_recenter = m_aim_vsync == 0 || m_aim_vsync - 1 < m_last_recenter;
				pose = ReadAimPose(*src, in, seq, ar, m_aim_vsync > 0 ? head_at(m_aim_vsync - 1) : nullptr);
			}
			else
			{
				OwnTotals now;
				if (src->yaw_body == Source::Body::MinusOwn)
					now.has_yaw = in.DeltaTotal(src->yaw_op, &now.yaw);
				if (src->has_pitch && src->pitch_body == Source::Body::MinusOwn)
					now.has_pitch = in.DeltaTotal(src->pitch_op, &now.pitch);
				m_own[seq % kHeadRing] = now;
				m_own_seq[seq % kHeadRing] = seq;
				m_own_ok[seq % kHeadRing] = true;
				const std::uint32_t w = seq - src->write_to_read;
				const OwnTotals* own = (seq >= src->write_to_read && m_own_ok[w % kHeadRing] && m_own_seq[w % kHeadRing] == w) ?
					&m_own[w % kHeadRing] : nullptr;
				pose = ReadPose(*src, in, seq, seq >= src->write_to_read ? head_at(seq - src->write_to_read) : nullptr, own);
			}
			if (glasses)
				GlassesRead(&pose, *src, fit, seq);
			bool rebased = false;
			if (pose.yaw_anchored)
			{
				rebased = m_have_yaw_rest && pose.yaw_rest != m_yaw_rest;
				m_yaw_rest = pose.yaw_rest;
				m_have_yaw_rest = true;
			}
			if (pose.pitch_anchored)
			{
				rebased = rebased || (m_have_pitch_rest && pose.pitch_rest != m_pitch_rest);
				m_pitch_rest = pose.pitch_rest;
				m_have_pitch_rest = true;
			}
			if (recentered || rebased)
			{
				m_refuse_reads = src->write_to_read > 1 ? src->write_to_read : 1;
			}
			bool refused_now = recentered || rebased;
			if (m_refuse_reads > 0)
			{
				pose.declarable = false;
				m_refuse_reads--;
				refused_now = true;
			}
			m_hold.Configure(src->hold_configured, src->hold_frames, src->hold_enter);
			if (m_hold.configured)
			{
				const Pose shown = m_hold.Step(pose, in.GatesPass(), refused_now);
				post([shown](GsSide& gs) { gs.Mark(shown); });
				return pose;
			}
			post([pose](GsSide& gs) { gs.Mark(pose); });
			return pose;
		}

		DeclareHold& Hold() { return m_hold; }

		void Skip() { m_seq++; }

		void StateLoaded(const Post& post)
		{
			if (m_enabled)
				post([](GsSide& gs) { gs.Invalidate(true); });
			if (m_have_visit && m_visit.seq > m_load_floor)
				m_load_floor = m_visit.seq;
			m_load_pending = true;
			m_have_visit = false;
			m_visit = Visit{};
			m_visit_vsync = 0;
			if (m_have_aim && m_aim.seq > m_load_floor)
				m_load_floor = m_aim.seq;
			m_have_aim = false;
			m_aim = AimVisit{};
			m_aim_vsync = 0;
			for (bool& ok : m_own_ok)
				ok = false;
			m_hold.Forget();
		}

		float Squeeze() const { return m_glasses.squeeze; }
		bool GlassesRoute() const { return m_glasses.on; }

		bool Enabled() const { return m_enabled; }
		std::uint32_t Toggles() const { return m_toggles; }

	private:
		static constexpr std::uint32_t kHeadRing = 16;
		std::uint32_t m_seq = 0;
		OwnTotals m_own[kHeadRing]{};
		std::uint32_t m_own_seq[kHeadRing]{};
		bool m_own_ok[kHeadRing]{};
		bool m_enabled = false;
		std::uint32_t m_toggles = 0;
		Quat m_ref{0.0f, 0.0f, 0.0f, 1.0f};
		std::uint32_t m_refuse_reads = 0;
		DeclareHold m_hold{};
		bool VisitAfterLoad(std::uint64_t seq)
		{
			if (m_load_pending)
			{
				m_load_pending = false;
				if (seq > m_load_floor)
					m_load_floor = seq;
				return false;
			}
			return seq > m_load_floor;
		}

		std::uint32_t m_last_recenter = 0;
		std::uint64_t m_load_floor = 0;
		bool m_load_pending = false;
		Visit m_visit{};
		std::uint32_t m_visit_vsync = 0;
		bool m_have_visit = false;
		AimVisit m_aim{};
		std::uint32_t m_aim_vsync = 0;
		bool m_have_aim = false;
		float m_yaw_rest = 0.0f, m_pitch_rest = 0.0f;
		bool m_have_yaw_rest = false, m_have_pitch_rest = false;
		struct Glasses
		{
			bool on = false;
			float squeeze = 1.0f;
			float gain[kHeadRing]{};
			std::uint32_t gain_seq[kHeadRing]{};
			bool gain_ok[kHeadRing]{};
		};
		Glasses m_glasses;

		void GlassesVsync(const GlassesFit& fit, std::uint32_t seq, EeSources& in)
		{
			VR::DisplayFit::EnterGlassesRoute();
			if (!fit.On())
			{
				m_glasses = Glasses{};
				in.GlassesRouteOff();
				return;
			}
			m_glasses.on = true;
			m_glasses.gain[seq % kHeadRing] = in.HeadGain();
			m_glasses.gain_seq[seq % kHeadRing] = seq;
			m_glasses.gain_ok[seq % kHeadRing] = true;
		}

		std::uint32_t GlassesWritten(const Source& src, std::uint32_t seq) const
		{
			if (src.drawn == Source::Drawn::Hook)
				return m_visit_vsync > 0 ? m_visit_vsync - 1 : seq;
			if (src.drawn == Source::Drawn::HookAim)
				return m_aim_vsync > 0 ? m_aim_vsync - 1 : seq;
			return seq >= src.write_to_read ? seq - src.write_to_read : seq;
		}

		void GlassesRead(Pose* pose, const Source& src, const GlassesFit& fit, std::uint32_t seq)
		{
			VR::DisplayFit::EnterGlassesRoute();
			const std::uint32_t written = GlassesWritten(src, seq), slot = written % kHeadRing;
			const float squeeze = SqueezeFor(pose->fov_word, src.model, fit);
			if (std::isfinite(squeeze))
				m_glasses.squeeze = squeeze;
			const bool known = m_head_seq[slot] == written && m_head_ok[slot];
			const float gain = (m_glasses.gain_ok[slot] && m_glasses.gain_seq[slot] == written) ? m_glasses.gain[slot] : 1.0f;
			const bool turns_pitch = src.drawn == Source::Drawn::Hook || src.drawn == Source::Drawn::Matrix ||
				(src.has_pitch && (src.drawn == Source::Drawn::HookAim || src.pitch_body != Source::Body::Latched));
			const float follow = (fit.On() && fit.follow_pitch && !turns_pitch && known) ?
				EulerFromMat3(Mat3FromQuat(m_heads[slot])).pitch : 0.0f;
			ApplyGlassesFit(pose, m_ref, gain, m_glasses.squeeze, follow);
		}

		Quat m_heads[kHeadRing]{};
		bool m_head_ok[kHeadRing]{};
		std::uint32_t m_head_seq[kHeadRing]{};
	};
}
