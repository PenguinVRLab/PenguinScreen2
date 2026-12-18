// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#pragma once

#include "common/Pcsx2Types.h"

#include <atomic>
#include <cstddef>
#include <cstdio>

namespace VR::XRFrameStats
{
	constexpr s64 kNsPerMs = 1000000;
	constexpr s64 kNsPerSec = 1000000000;
	constexpr s64 kDefaultPeriodNs = 5 * kNsPerSec;
	constexpr s64 kLeadRangeNs = kNsPerSec;

	struct Timing
	{
		u64 count = 0;
		s64 sum_ns = 0;
		s64 max_ns = 0;

		void Add(s64 ns)
		{
			if (ns < 0)
				ns = 0;
			count++;
			sum_ns += ns;
			if (ns > max_ns)
				max_ns = ns;
		}
		double MeanMs() const { return count ? static_cast<double>(sum_ns) / static_cast<double>(count) / kNsPerMs : 0.0; }
		double MaxMs() const { return static_cast<double>(max_ns) / kNsPerMs; }
	};

	struct Line
	{
		s64 span_ns = 0;
		u64 submits = 0;
		u64 gs_frames = 0;
		u64 nostate = 0;
		u64 stale = 0;
		u64 zero = 0;
		u64 owed = 0;
		u64 period_samples = 0;
		s64 period_sum_ns = 0;
		Timing wait, begin, end;
		u64 lead_count = 0;
		s64 lead_sum_ns = 0;
		s64 lead_min_ns = 0;
		s64 lead_max_ns = 0;
		u64 lead_bad = 0;
		u32 layers = 0;
		u64 layer_changes = 0;

		double SpanS() const { return static_cast<double>(span_ns) / kNsPerSec; }
		double Rate(u64 n) const { return span_ns > 0 ? static_cast<double>(n) / SpanS() : 0.0; }
		double DisplayHz() const
		{
			return period_sum_ns > 0 ? static_cast<double>(period_samples) * kNsPerSec / static_cast<double>(period_sum_ns) : 0.0;
		}
		double LeadMeanMs() const { return lead_count ? static_cast<double>(lead_sum_ns) / static_cast<double>(lead_count) / kNsPerMs : 0.0; }
	};

	class Stats
	{
	public:
		void Reset(s64 now_ns)
		{
			m_line = Line{};
			m_period_start_ns = now_ns;
			m_started = true;
			m_last_layers_valid = false;
			m_last_layers = 0;
			m_begin_start_ns = m_end_start_ns = 0;
			m_wait_count.store(0, std::memory_order_relaxed);
			m_wait_sum_ns.store(0, std::memory_order_relaxed);
			m_wait_max_ns.store(0, std::memory_order_relaxed);
			m_period_samples.store(0, std::memory_order_relaxed);
			m_period_sum_ns.store(0, std::memory_order_relaxed);
		}

		void SetPeriodNs(s64 ns) { m_period_ns = ns > 0 ? ns : kDefaultPeriodNs; }

		void OnWait(s64 call_ns, s64 return_ns, s64 predicted_display_period_ns)
		{
			s64 d = return_ns - call_ns;
			if (d < 0)
				d = 0;
			m_wait_count.fetch_add(1, std::memory_order_relaxed);
			m_wait_sum_ns.fetch_add(d, std::memory_order_relaxed);
			s64 prev = m_wait_max_ns.load(std::memory_order_relaxed);
			while (d > prev && !m_wait_max_ns.compare_exchange_weak(prev, d, std::memory_order_relaxed))
			{
			}
			if (predicted_display_period_ns > 0)
			{
				m_period_samples.fetch_add(1, std::memory_order_relaxed);
				m_period_sum_ns.fetch_add(predicted_display_period_ns, std::memory_order_relaxed);
			}
		}

		void OnGsFrame(s64 now_ns)
		{
			if (!m_started)
				Reset(now_ns);
			m_line.gs_frames++;
		}
		void OnNoFrameState() { m_line.nostate++; }
		void OnOwedSettled() { m_line.owed++; }

		void OnBeginCall(s64 now_ns) { m_begin_start_ns = now_ns; }
		void OnBeginReturn(s64 now_ns, s64 predicted_display_time_ns, s64 xr_now_ns)
		{
			m_line.begin.Add(now_ns - m_begin_start_ns);
			const s64 lead = predicted_display_time_ns - xr_now_ns;
			if (lead > kLeadRangeNs || lead < -kLeadRangeNs)
			{
				m_line.lead_bad++;
				return;
			}
			if (m_line.lead_count == 0 || lead < m_line.lead_min_ns)
				m_line.lead_min_ns = lead;
			if (m_line.lead_count == 0 || lead > m_line.lead_max_ns)
				m_line.lead_max_ns = lead;
			m_line.lead_count++;
			m_line.lead_sum_ns += lead;
		}

		void OnStale() { m_line.stale++; }

		void OnEndCall(s64 now_ns) { m_end_start_ns = now_ns; }
		void OnEndReturn(s64 now_ns, u32 layer_count)
		{
			m_line.end.Add(now_ns - m_end_start_ns);
			m_line.submits++;
			if (layer_count == 0)
				m_line.zero++;
			if (m_last_layers_valid && layer_count != m_last_layers)
				m_line.layer_changes++;
			m_last_layers = layer_count;
			m_last_layers_valid = true;
			m_line.layers = layer_count;
		}

		bool TakeLine(s64 now_ns, Line& out)
		{
			if (!m_started || now_ns - m_period_start_ns < m_period_ns)
				return false;
			out = m_line;
			out.span_ns = now_ns - m_period_start_ns;
			out.wait.count = m_wait_count.exchange(0, std::memory_order_relaxed);
			out.wait.sum_ns = m_wait_sum_ns.exchange(0, std::memory_order_relaxed);
			out.wait.max_ns = m_wait_max_ns.exchange(0, std::memory_order_relaxed);
			out.period_samples = m_period_samples.exchange(0, std::memory_order_relaxed);
			out.period_sum_ns = m_period_sum_ns.exchange(0, std::memory_order_relaxed);
			const u32 keep_layers = m_line.layers;
			m_line = Line{};
			m_line.layers = keep_layers;
			m_period_start_ns = now_ns;
			return true;
		}

	private:
		Line m_line;
		s64 m_period_ns = kDefaultPeriodNs;
		s64 m_period_start_ns = 0;
		bool m_started = false;
		bool m_last_layers_valid = false;
		u32 m_last_layers = 0;
		s64 m_begin_start_ns = 0;
		s64 m_end_start_ns = 0;

		std::atomic<u64> m_wait_count{0};
		std::atomic<s64> m_wait_sum_ns{0};
		std::atomic<s64> m_wait_max_ns{0};
		std::atomic<u64> m_period_samples{0};
		std::atomic<s64> m_period_sum_ns{0};
	};

	inline int Format(const Line& l, char* buf, std::size_t n)
	{
		char wait[32], begin[32], end[32], lead[48];
		const auto mm = [](const Timing& t, char* b, std::size_t bn) {
			if (t.count)
				std::snprintf(b, bn, "%.2f/%.2f", t.MeanMs(), t.MaxMs());
			else
				std::snprintf(b, bn, "-");
		};
		mm(l.wait, wait, sizeof(wait));
		mm(l.begin, begin, sizeof(begin));
		mm(l.end, end, sizeof(end));
		if (l.lead_count)
			std::snprintf(lead, sizeof(lead), "%.1f/%.1f/%.1f", static_cast<double>(l.lead_min_ns) / kNsPerMs,
				l.LeadMeanMs(), static_cast<double>(l.lead_max_ns) / kNsPerMs);
		else
			std::snprintf(lead, sizeof(lead), "-");
		return std::snprintf(buf, n,
			"(VR) Frames: v1 span_s=%.2f submits_hz=%.1f display_hz=%.1f gs_hz=%.1f nostate=%llu stale=%llu zero=%llu "
			"owed=%llu wait_ms=%s begin_ms=%s end_ms=%s lead_ms=%s lead_bad=%llu layers=%u layer_changes=%llu",
			l.SpanS(), l.Rate(l.submits), l.DisplayHz(), l.Rate(l.gs_frames), static_cast<unsigned long long>(l.nostate),
			static_cast<unsigned long long>(l.stale), static_cast<unsigned long long>(l.zero),
			static_cast<unsigned long long>(l.owed), wait, begin, end, lead, static_cast<unsigned long long>(l.lead_bad),
			l.layers, static_cast<unsigned long long>(l.layer_changes));
	}
}
