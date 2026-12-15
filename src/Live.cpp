/*
 * Open Papyrus Profiler
 * Copyright (c) 2026 CageTV
 *
 * Released under the Apache License, version 2.0; see LICENSE.
 */
#include "PCH.h"
#include "Live.h"
#include "Profiler.h"

#include <deque>

namespace Live
{
	namespace
	{
		constexpr std::size_t kHistory = 180;  // seconds kept for the graph
		constexpr double      kSmooth = 0.4;   // weight of the newest second in the "right now" lists
		constexpr std::size_t kRows = 40;

		std::atomic<std::int64_t> g_lastTouch{ 0 };  // steady_clock ms
		std::atomic<bool>         g_overlay{ false };

		std::mutex          g_lock;  // guards everything below
		View                g_view;
		std::deque<float>   g_hist, g_sliceHist;

		std::int64_t NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		struct Smoothed
		{
			double ms{ 0 };
			double slices{ 0 };
			double calls{ 0 };
		};

		void Loop()
		{
			Profiler::Snapshot                    prev;
			bool                                  havePrev = false;
			std::int64_t                          prevAt = 0;
			std::unordered_map<std::string, Smoothed> fn, sc;

			for (;;) {
				std::this_thread::sleep_for(250ms);
				const auto now = NowMs();
				const bool want = g_overlay.load() || (now - g_lastTouch.load()) < 2000;
				Profiler::SetLiveMeasuring(want);
				{
					std::lock_guard g(g_lock);
					g_view.measuring = want;
				}
				if (!want) {
					havePrev = false;  // the first second after a pause has nothing to compare with
					continue;
				}
				if (havePrev && now - prevAt < 1000) {
					continue;
				}
				auto cur = Profiler::TakeSnapshot();
				if (!havePrev) {
					prev = std::move(cur);
					prevAt = now;
					havePrev = true;
					continue;
				}
				const double dt = static_cast<double>(now - prevAt) / 1000.0;
				const double tpm = Profiler::TicksPerMs();

				std::unordered_map<std::string, Smoothed> nowFn, nowSc;
				double        totalMs = 0, totalSlices = 0, totalCalls = 0;
				for (const auto& [key, r] : cur.rows) {
					std::uint64_t dTicks = r.ticks, dSlices = r.slices, dCalls = r.calls;
					if (const auto p = prev.rows.find(key); p != prev.rows.end()) {
						dTicks = r.ticks >= p->second.ticks ? r.ticks - p->second.ticks : 0;
						dSlices = r.slices >= p->second.slices ? r.slices - p->second.slices : 0;
						dCalls = r.calls >= p->second.calls ? r.calls - p->second.calls : 0;
					}
					if (dSlices == 0 && dCalls == 0) {
						continue;
					}
					const double ms = static_cast<double>(dTicks) / tpm / dt;
					nowFn[key] = { ms, static_cast<double>(dSlices) / dt, static_cast<double>(dCalls) / dt };
					auto& s = nowSc[r.script];
					s.ms += ms;
					s.slices += static_cast<double>(dSlices) / dt;
					s.calls += static_cast<double>(dCalls) / dt;
					totalCalls += static_cast<double>(dCalls) / dt;
					totalMs += ms;
					totalSlices += static_cast<double>(dSlices) / dt;
				}
				const auto blend = [](std::unordered_map<std::string, Smoothed>& smooth, const std::unordered_map<std::string, Smoothed>& latest) {
					for (auto& [k, v] : smooth) {
						v.ms *= (1.0 - kSmooth);
						v.slices *= (1.0 - kSmooth);
						v.calls *= (1.0 - kSmooth);
					}
					for (const auto& [k, v] : latest) {
						auto& s = smooth[k];
						s.ms += kSmooth * v.ms;
						s.slices += kSmooth * v.slices;
						s.calls += kSmooth * v.calls;
					}
					for (auto it = smooth.begin(); it != smooth.end();) {
						it = it->second.ms < 0.0005 && it->second.slices < 0.01 && it->second.calls < 0.01 ? smooth.erase(it) : std::next(it);
					}
				};
				blend(fn, nowFn);
				blend(sc, nowSc);

				const auto top = [](const std::unordered_map<std::string, Smoothed>& m, bool a_byCalls) {
					std::vector<Item> out;
					out.reserve(m.size());
					for (const auto& [k, v] : m) {
						out.push_back({ k, v.ms, v.slices, v.calls });
					}
					std::sort(out.begin(), out.end(), [a_byCalls](const Item& a, const Item& b) { return a_byCalls ? a.callsPerSec > b.callsPerSec : a.msPerSec > b.msPerSec; });
					if (out.size() > kRows) {
						out.resize(kRows);
					}
					return out;
				};
				auto topFn = top(fn, false);
				auto topSc = top(sc, false);
				auto topFnCalls = top(fn, true);
				auto topScCalls = top(sc, true);

				{
					std::lock_guard g(g_lock);
					g_hist.push_back(static_cast<float>(totalMs));
					g_sliceHist.push_back(static_cast<float>(totalSlices));
					while (g_hist.size() > kHistory) {
						g_hist.pop_front();
						g_sliceHist.pop_front();
					}
					g_view.history.assign(g_hist.begin(), g_hist.end());
					g_view.sliceHistory.assign(g_sliceHist.begin(), g_sliceHist.end());
					g_view.msNow = totalMs;
					g_view.slicesNow = totalSlices;
					g_view.callsNow = totalCalls;
					g_view.countingCalls = Profiler::CountingCalls();
					double sum = 0;
					for (float f : g_hist) {
						sum += f;
					}
					g_view.msAverage = g_hist.empty() ? 0 : sum / static_cast<double>(g_hist.size());
					g_view.threads = cur.threads;
					g_view.scripts = std::move(topSc);
					g_view.functions = std::move(topFn);
					g_view.scriptsByCalls = std::move(topScCalls);
					g_view.functionsByCalls = std::move(topFnCalls);
				}
				prev = std::move(cur);
				prevAt = now;
			}
		}
	}

	void Start()
	{
		static std::atomic<bool> started{ false };
		if (!started.exchange(true)) {
			std::thread(Loop).detach();
		}
	}

	void Touch() { g_lastTouch.store(NowMs()); }

	void SetOverlay(bool a_on) { g_overlay.store(a_on); }

	View Get()
	{
		std::lock_guard g(g_lock);
		return g_view;
	}
}
