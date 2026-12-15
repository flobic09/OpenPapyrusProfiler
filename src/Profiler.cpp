/*
 * Open Papyrus Profiler
 * Copyright (c) 2026 CageTV
 *
 * Released under the Apache License, version 2.0; see LICENSE.
 */
#include "PCH.h"
#include "Profiler.h"
#include "Symbols.h"

#include <MinHook.h>
#include <nlohmann/json.hpp>

namespace Profiler
{
	namespace
	{
		Config g_cfg;
		bool   g_hooked{ false };

		Config LoadConfig()
		{
			Config cfg;
			std::error_code ec;
			const std::filesystem::path file = "Data/SKSE/Plugins/OpenPapyrusProfiler.json";
			if (!std::filesystem::exists(file, ec)) {
				return cfg;
			}
			try {
				std::ifstream in(file);
				const auto    j = nlohmann::json::parse(in, nullptr, true, true);
				cfg.enabled = j.value("enabled", cfg.enabled);
				cfg.countCalls = j.value("countCalls", cfg.countCalls);
				cfg.autoCapture = j.value("autoCapture", cfg.autoCapture);
				cfg.skipSeconds = std::clamp(j.value("skipSeconds", cfg.skipSeconds), 0, 3600);
				cfg.captureSeconds = std::clamp(j.value("captureSeconds", cfg.captureSeconds), 5, 3600);
				cfg.topN = std::clamp(j.value("topN", cfg.topN), 1, 1000);
			} catch (const std::exception& e) {
				SKSE::log::error("config {} could not be read ({}); profiling stays off", file.string(), e.what());
				cfg.enabled = false;
			}
			return cfg;
		}

		// ---- the numbers -------------------------------------------------------------------------------------------------------------

		struct Stat
		{
			std::string   script;
			std::string   function;
			std::uint64_t slices{ 0 };
			std::uint64_t ticks{ 0 };
			std::uint64_t maxTicks{ 0 };
		};

		struct CallKey
		{
			const void* caller;
			const void* calleeType;
			const void* calleeName;
			bool        operator==(const CallKey& o) const { return caller == o.caller && calleeType == o.calleeType && calleeName == o.calleeName; }
		};
		struct CallKeyHash
		{
			std::size_t operator()(const CallKey& k) const
			{
				std::size_t h = std::hash<const void*>()(k.caller);
				h = h * 1099511628211ull ^ std::hash<const void*>()(k.calleeType);
				h = h * 1099511628211ull ^ std::hash<const void*>()(k.calleeName);
				return h;
			}
		};
		struct CallStat
		{
			std::string   callerScript, callerFunction, calleeScript, calleeFunction;
			std::uint64_t count{ 0 };
		};

		// One per thread that runs script slices. Only that thread writes (under its own mutex), and the readers (live view, report) hold
		// that mutex for a moment while they copy, so the hot path only ever waits for a copy of a few hundred small entries.
		struct ThreadTable
		{
			std::mutex                            lock;
			std::unordered_map<const void*, Stat> stats;
			std::unordered_map<CallKey, CallStat, CallKeyHash> calls;
			std::uint64_t                         unknownSlices{ 0 };
			std::uint64_t                         unknownTicks{ 0 };
		};

		std::mutex                g_tablesLock;
		std::vector<ThreadTable*> g_tables;  // never freed: the worker threads live as long as the game
		thread_local ThreadTable* t_table{ nullptr };

		ThreadTable* Table()
		{
			if (!t_table) {
				t_table = new ThreadTable();
				std::lock_guard g(g_tablesLock);
				g_tables.push_back(t_table);
			}
			return t_table;
		}

		std::atomic<bool> g_capturing{ false };
		std::atomic<bool> g_live{ false };
		void (*g_origProcess)(void*) = nullptr;
		using AttemptFn = int (*)(void*, RE::BSTSmartPointer<RE::BSScript::Stack>&, const RE::BSTSmartPointer<RE::BSScript::Internal::IFuncCallQuery>&, bool);
		AttemptFn g_origAttempt = nullptr;
		bool      g_countCalls{ false };

		// ---- reading what a tasklet is about to run ----------------------------------------------------------------------------------

		// Plain memory only (no objects with destructors) so that __try is allowed: a bad pointer gives nullptr instead of a crash
		const RE::BSScript::IFunction* ReadFunction(void* a_tasklet, const char*& a_script, const char*& a_function)
		{
			__try {
				const auto* tasklet = static_cast<RE::BSScript::Internal::CodeTasklet*>(a_tasklet);
				const auto* stack = tasklet->stack;
				if (!stack || !stack->top) {
					return nullptr;
				}
				const auto* fn = stack->top->owningFunction.get();
				if (!fn) {
					return nullptr;
				}
				a_script = fn->GetObjectTypeName().c_str();
				a_function = fn->GetName().c_str();
				return fn;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return nullptr;
			}
		}

		// ---- the hook ----------------------------------------------------------------------------------------------------------------

		inline std::uint64_t Now()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return static_cast<std::uint64_t>(t.QuadPart);
		}

		void HookProcess(void* a_tasklet)
		{
			if (!g_capturing.load(std::memory_order_relaxed) && !g_live.load(std::memory_order_relaxed)) {
				g_origProcess(a_tasklet);
				return;
			}
			// Everything about the slice is read BEFORE it runs: a finished stack frees its tasklet, so a_tasklet must not be touched afterwards
			const char* script = nullptr;
			const char* function = nullptr;
			const void* key = ReadFunction(a_tasklet, script, function);
			auto*       table = Table();
			Stat*       stat = nullptr;
			if (key) {
				std::lock_guard g(table->lock);
				auto            it = table->stats.find(key);
				if (it == table->stats.end()) {
					// names are copied now, while the function is known to be alive
					it = table->stats.emplace(key, Stat{ script ? script : "?", function ? function : "?", 0, 0, 0 }).first;
				}
				stat = &it->second;  // unordered_map elements keep their address when others are added
			}
			const auto t0 = Now();
			g_origProcess(a_tasklet);
			const auto dt = Now() - t0;
			{
				std::lock_guard g(table->lock);
				if (stat) {
					++stat->slices;
					stat->ticks += dt;
					stat->maxTicks = std::max(stat->maxTicks, dt);
				} else {
					++table->unknownSlices;
					table->unknownTicks += dt;
				}
			}
		}

		// ---- the call hook -------------------------------------------------------------------------------------------------------------

		struct CallInfo
		{
			const void* caller{ nullptr };
			const void* calleeType{ nullptr };
			const void* calleeName{ nullptr };
			char        callerScript[96]{};
			char        callerFunction[96]{};
			char        calleeScript[96]{};
			char        calleeFunction[96]{};
		};

		void CopyName(char (&a_dst)[96], const char* a_src)
		{
			if (!a_src) {
				a_src = "?";
			}
			std::size_t i = 0;
			for (; i < 95 && a_src[i]; ++i) {
				a_dst[i] = a_src[i];
			}
			a_dst[i] = '\0';
		}

		// Has objects with destructors, so it cannot hold the __try itself
		__declspec(noinline) bool ReadCallInner(RE::BSScript::Stack* a_stack, const RE::BSTSmartPointer<RE::BSScript::Internal::IFuncCallQuery>& a_query, CallInfo& a_out)
		{
			RE::BSScript::Internal::IFuncCallQuery::CallType callType{};
			RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> typeInfo;
			RE::BSScript::Variable                           self;
			RE::BSScrapArray<RE::BSScript::Variable>         args;
			RE::BSFixedString                                name;
			if (!a_query->GetFunctionCallInfo(callType, typeInfo, name, self, args) || !typeInfo.get()) {
				return false;
			}
			a_out.calleeType = typeInfo.get();
			a_out.calleeName = name.c_str();
			CopyName(a_out.calleeScript, typeInfo.get()->GetName());
			CopyName(a_out.calleeFunction, name.c_str());
			a_out.caller = nullptr;
			CopyName(a_out.callerScript, "(event)");
			CopyName(a_out.callerFunction, "(engine or event)");
			if (a_stack) {
				// A native function never makes calls: when its own frame is still on top, the caller is the script frame below it
				const RE::BSScript::StackFrame* frame = a_stack->top;
				for (int guard = 0; frame && guard < 4; ++guard) {
					const auto* fn = frame->owningFunction.get();
					if (fn && fn->GetIsNative() && frame->previousFrame) {
						frame = frame->previousFrame;
						continue;
					}
					if (fn) {
						a_out.caller = fn;
						CopyName(a_out.callerScript, fn->GetObjectTypeName().c_str());
						CopyName(a_out.callerFunction, fn->GetName().c_str());
					}
					break;
				}
			}
			return true;
		}

		bool ReadCall(RE::BSScript::Stack* a_stack, const RE::BSTSmartPointer<RE::BSScript::Internal::IFuncCallQuery>& a_query, CallInfo& a_out)
		{
			__try {
				return ReadCallInner(a_stack, a_query, a_out);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		int HookAttempt(void* a_vm, RE::BSTSmartPointer<RE::BSScript::Stack>& a_stack, const RE::BSTSmartPointer<RE::BSScript::Internal::IFuncCallQuery>& a_query, bool a_fromTasklets)
		{
			if ((!g_capturing.load(std::memory_order_relaxed) && !g_live.load(std::memory_order_relaxed)) || !a_stack.get() || !a_query.get()) {
				return g_origAttempt(a_vm, a_stack, a_query, a_fromTasklets);
			}
			CallInfo   info;
			const bool ok = ReadCall(a_stack.get(), a_query, info);  // read before the call: it may hand the stack on to another thread
			const int  status = g_origAttempt(a_vm, a_stack, a_query, a_fromTasklets);
			// 0 = a script function started, 1 = the call finished (natives), 2 = stalled: it is tried again later and counted then
			if (ok && status != 2) {
				auto*           table = Table();
				std::lock_guard g(table->lock);
				auto            it = table->calls.find({ info.caller, info.calleeType, info.calleeName });
				if (it == table->calls.end()) {
					it = table->calls.emplace(CallKey{ info.caller, info.calleeType, info.calleeName },
						CallStat{ info.callerScript, info.callerFunction, info.calleeScript, info.calleeFunction, 0 }).first;
				}
				++it->second.count;
			}
			return status;
		}

		// ---- the capture and its report ----------------------------------------------------------------------------------------------

		struct Capture
		{
			std::atomic<int>    phase{ static_cast<int>(Phase::kIdle) };
			std::atomic<bool>   cancel{ false };
			std::atomic<double> elapsed{ 0 };
			std::atomic<int>    length{ 0 };
			std::atomic<int>    skipLeft{ 0 };
			std::mutex          lock;  // guards the strings and the list below
			std::string         files;
			std::string         summary;
			std::vector<std::pair<std::string, double>> topScripts;
			std::vector<std::pair<std::string, std::uint64_t>> topCalled;
		} g_cap;

		std::string Timestamp()
		{
			const auto  now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
			std::tm     tm{};
			localtime_s(&tm, &now);
			char buf[32]{};
			std::strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &tm);
			return buf;
		}

		// a_stamp names the files; a_final false = a checkpoint written while the capture is still running (the files are overwritten each time).
		// Only what was measured after a_baseline is reported.
		void WriteReport(double a_captureSeconds, const std::string& a_stamp, bool a_final, const Snapshot& a_baseline)
		{
			const double ticksPerMs = TicksPerMs();
			Snapshot     now = TakeSnapshot(true);
			const auto   sub = [](std::uint64_t a, std::uint64_t b) { return a >= b ? a - b : 0; };

			std::vector<Row> rows;
			std::uint64_t    totalSlices = 0, totalTicks = 0, totalCalls = 0;
			for (auto& [k, r] : now.rows) {
				if (const auto b = a_baseline.rows.find(k); b != a_baseline.rows.end()) {
					r.slices = sub(r.slices, b->second.slices);
					r.ticks = sub(r.ticks, b->second.ticks);
					r.calls = sub(r.calls, b->second.calls);
				}
				if (r.slices == 0 && r.calls == 0) {
					continue;
				}
				totalSlices += r.slices;
				totalTicks += r.ticks;
				totalCalls += r.calls;
				rows.push_back(r);
			}
			const std::uint64_t unknownSlices = sub(now.unknownSlices, a_baseline.unknownSlices);
			const std::uint64_t unknownTicks = sub(now.unknownTicks, a_baseline.unknownTicks);
			totalSlices += unknownSlices;
			totalTicks += unknownTicks;
			std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.ticks != b.ticks ? a.ticks > b.ticks : a.calls > b.calls; });

			std::unordered_map<std::string, Row> byScript;
			for (const auto& r : rows) {
				auto& s = byScript[r.script];
				s.script = r.script;
				s.slices += r.slices;
				s.ticks += r.ticks;
				s.calls += r.calls;
				s.maxTicks = std::max(s.maxTicks, r.maxTicks);
			}
			std::vector<Row> scripts;
			for (auto& [k, r] : byScript) {
				scripts.push_back(std::move(r));
			}
			std::sort(scripts.begin(), scripts.end(), [](const Row& a, const Row& b) { return a.ticks != b.ticks ? a.ticks > b.ticks : a.calls > b.calls; });

			std::vector<Edge> edges;
			for (auto& [k, e] : now.edges) {
				if (const auto b = a_baseline.edges.find(k); b != a_baseline.edges.end()) {
					e.calls = sub(e.calls, b->second.calls);
				}
				if (e.calls > 0) {
					edges.push_back(e);
				}
			}
			std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.calls > b.calls; });

			const auto dir = SKSE::log::log_directory();
			if (!dir) {
				return;
			}
			const auto ms = [&](std::uint64_t t) { return static_cast<double>(t) / ticksPerMs; };
			const auto percent = [&](std::uint64_t t) { return a_captureSeconds > 0 ? 100.0 * ms(t) / (a_captureSeconds * 1000.0) : 0.0; };
			const auto perSec = [&](std::uint64_t c) { return a_captureSeconds > 0 ? static_cast<double>(c) / a_captureSeconds : 0.0; };

			const auto fnFile = *dir / std::format("OpenPapyrusProfiler_{}_functions.csv", a_stamp);
			{
				std::ofstream out(fnFile);
				out << "script,function,slices,total_ms,percent_of_one_core,avg_us_per_slice,max_us_since_start,calls,calls_per_s\n";
				for (const auto& r : rows) {
					out << std::format("{},{},{},{:.3f},{:.4f},{:.2f},{:.1f},{},{:.2f}\n", r.script, r.function, r.slices, ms(r.ticks), percent(r.ticks),
						r.slices ? ms(r.ticks) * 1000.0 / static_cast<double>(r.slices) : 0.0, ms(r.maxTicks) * 1000.0, r.calls, perSec(r.calls));
				}
			}
			const auto scFile = *dir / std::format("OpenPapyrusProfiler_{}_scripts.csv", a_stamp);
			{
				std::ofstream out(scFile);
				out << "script,slices,total_ms,percent_of_one_core,max_us_since_start,calls,calls_per_s\n";
				for (const auto& r : scripts) {
					out << std::format("{},{},{:.3f},{:.4f},{:.1f},{},{:.2f}\n", r.script, r.slices, ms(r.ticks), percent(r.ticks), ms(r.maxTicks) * 1000.0, r.calls, perSec(r.calls));
				}
			}
			std::filesystem::path cFile;
			if (g_countCalls) {
				cFile = *dir / std::format("OpenPapyrusProfiler_{}_callers.csv", a_stamp);
				std::ofstream out(cFile);
				out << "caller_script,caller_function,callee_script,callee_function,calls\n";
				for (const auto& e : edges) {
					out << std::format("{},{},{},{},{}\n", e.callerScript, e.callerFunction, e.calleeScript, e.calleeFunction, e.calls);
				}
			}

			std::string line = std::format("{:.0f} s captured, {} slices on {} thread(s), {:.1f} ms of script time ({:.3f}% of one core)", a_captureSeconds, totalSlices, now.threads, ms(totalTicks), percent(totalTicks));
			if (g_countCalls) {
				line += std::format(", {} function calls ({:.0f} per second)", totalCalls, perSec(totalCalls));
			}
			{
				std::lock_guard g(g_cap.lock);
				g_cap.files = fnFile.filename().string() + " / " + scFile.filename().string() + (cFile.empty() ? "" : " / " + cFile.filename().string());
				g_cap.summary = line;
				g_cap.topScripts.clear();
				for (std::size_t i = 0; i < scripts.size() && i < 10; ++i) {
					g_cap.topScripts.emplace_back(scripts[i].script, ms(scripts[i].ticks));
				}
				g_cap.topCalled.clear();
				std::vector<const Row*> byCalls;
				for (const auto& r : rows) {
					byCalls.push_back(&r);
				}
				std::sort(byCalls.begin(), byCalls.end(), [](const Row* a, const Row* b) { return a->calls > b->calls; });
				for (std::size_t i = 0; i < byCalls.size() && i < 10 && byCalls[i]->calls > 0; ++i) {
					g_cap.topCalled.emplace_back(byCalls[i]->script + "." + byCalls[i]->function, byCalls[i]->calls);
				}
			}
			if (!a_final) {
				SKSE::log::info("checkpoint: {}", line);
				return;
			}
			SKSE::log::info("report: {}; {} slices ({:.1f} ms) could not be attributed", line, unknownSlices, ms(unknownTicks));
			SKSE::log::info("report: wall-clock time per slice, so it includes the moments a worker thread was paused by other game threads");
			SKSE::log::info("report: top scripts by time:");
			for (std::size_t i = 0; i < scripts.size() && i < static_cast<std::size_t>(g_cfg.topN); ++i) {
				SKSE::log::info("  {:>9.2f} ms  {:>7.4f}%  {:>9} slices  {:>9} calls  {}", ms(scripts[i].ticks), percent(scripts[i].ticks), scripts[i].slices, scripts[i].calls, scripts[i].script);
			}
			SKSE::log::info("report: top functions by time:");
			for (std::size_t i = 0; i < rows.size() && i < static_cast<std::size_t>(g_cfg.topN); ++i) {
				SKSE::log::info("  {:>9.2f} ms  {:>7.4f}%  {:>9} slices  {:>9} calls  {}.{}", ms(rows[i].ticks), percent(rows[i].ticks), rows[i].slices, rows[i].calls, rows[i].script, rows[i].function);
			}
			if (g_countCalls) {
				std::vector<const Row*> byCalls;
				for (const auto& r : rows) {
					byCalls.push_back(&r);
				}
				std::sort(byCalls.begin(), byCalls.end(), [](const Row* a, const Row* b) { return a->calls > b->calls; });
				SKSE::log::info("report: most called functions:");
				for (std::size_t i = 0; i < byCalls.size() && i < static_cast<std::size_t>(g_cfg.topN); ++i) {
					SKSE::log::info("  {:>9} calls  {:>8.1f}/s  {}.{}", byCalls[i]->calls, perSec(byCalls[i]->calls), byCalls[i]->script, byCalls[i]->function);
				}
			}
			SKSE::log::info("report: written to {}, {}{}", fnFile.string(), scFile.string(), cFile.empty() ? std::string() : ", " + cFile.string());
		}

		bool SleepOrCancel(int a_seconds)
		{
			for (int i = 0; i < a_seconds * 4; ++i) {
				if (g_cap.cancel.load()) {
					return false;
				}
				std::this_thread::sleep_for(250ms);
			}
			return !g_cap.cancel.load();
		}

		void CaptureThread(int a_skip, int a_seconds)
		{
			SKSE::log::info("capture: starts in {} s, runs {} s", a_skip, a_seconds);
			g_cap.skipLeft = a_skip;
			for (int s = a_skip; s > 0 && !g_cap.cancel.load(); --s) {
				g_cap.skipLeft = s;
				std::this_thread::sleep_for(1s);
			}
			g_cap.skipLeft = 0;
			if (g_cap.cancel.load()) {
				g_cap.phase = static_cast<int>(Phase::kIdle);
				SKSE::log::info("capture: cancelled before it started");
				return;
			}
			const Snapshot baseline = TakeSnapshot(true);  // measured since profiling began; only what comes after this point is reported
			const auto     begin = std::chrono::steady_clock::now();
			const auto     end = begin + std::chrono::seconds(a_seconds);
			const auto     stamp = Timestamp();
			g_capturing.store(true);
			g_cap.phase = static_cast<int>(Phase::kCapturing);
			SKSE::log::info("capture: started");
			auto nextCheckpoint = begin + 15s;
			while (std::chrono::steady_clock::now() < end && !g_cap.cancel.load()) {
				std::this_thread::sleep_for(250ms);
				const auto now = std::chrono::steady_clock::now();
				g_cap.elapsed = std::chrono::duration<double>(now - begin).count();
				if (now >= nextCheckpoint && now < end) {
					nextCheckpoint += 15s;
					try {
						WriteReport(g_cap.elapsed, stamp, false, baseline);
					} catch (const std::exception& e) {
						SKSE::log::error("checkpoint failed: {}", e.what());
					}
				}
			}
			g_capturing.store(false);
			const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
			std::this_thread::sleep_for(500ms);  // slices that were already running finish and book their numbers
			SKSE::log::info("capture: {}", g_cap.cancel.load() ? "stopped early" : "finished");
			try {
				WriteReport(seconds, stamp, true, baseline);
			} catch (const std::exception& e) {
				SKSE::log::error("report failed: {}", e.what());
			}
			g_cap.elapsed = seconds;
			g_cap.phase = static_cast<int>(Phase::kDone);
		}
	}

	const Config& Cfg() { return g_cfg; }
	bool          Hooked() { return g_hooked; }
	bool          CountingCalls() { return g_countCalls; }

	double TicksPerMs()
	{
		static const double v = [] {
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			return static_cast<double>(f.QuadPart) / 1000.0;
		}();
		return v;
	}

	Snapshot TakeSnapshot(bool a_withEdges)
	{
		Snapshot                  snap;
		std::lock_guard           g(g_tablesLock);
		for (auto* t : g_tables) {
			std::lock_guard tg(t->lock);
			if (!t->stats.empty() || t->unknownSlices) {
				++snap.threads;
			}
			snap.unknownSlices += t->unknownSlices;
			snap.unknownTicks += t->unknownTicks;
			for (const auto& [key, s] : t->stats) {
				auto& r = snap.rows[s.script + "." + s.function];
				r.script = s.script;
				r.function = s.function;
				r.slices += s.slices;
				r.ticks += s.ticks;
				r.maxTicks = std::max(r.maxTicks, s.maxTicks);
			}
			for (const auto& [key, c] : t->calls) {
				auto& r = snap.rows[c.calleeScript + "." + c.calleeFunction];
				if (r.script.empty()) {
					r.script = c.calleeScript;
					r.function = c.calleeFunction;
				}
				r.calls += c.count;
				if (a_withEdges) {
					auto& e = snap.edges[c.callerScript + "." + c.callerFunction + "\t" + c.calleeScript + "." + c.calleeFunction];
					e.callerScript = c.callerScript;
					e.callerFunction = c.callerFunction;
					e.calleeScript = c.calleeScript;
					e.calleeFunction = c.calleeFunction;
					e.calls += c.count;
				}
			}
		}
		return snap;
	}

	void SetLiveMeasuring(bool a_on) { g_live.store(a_on, std::memory_order_relaxed); }

	bool StartCapture(int a_skipSeconds, int a_captureSeconds)
	{
		if (!g_hooked) {
			return false;
		}
		const auto p = static_cast<Phase>(g_cap.phase.load());
		if (p == Phase::kWaiting || p == Phase::kCapturing) {
			return false;
		}
		g_cap.cancel = false;
		g_cap.elapsed = 0;
		g_cap.length = a_captureSeconds;
		g_cap.phase = static_cast<int>(Phase::kWaiting);
		std::thread(CaptureThread, a_skipSeconds, a_captureSeconds).detach();
		return true;
	}

	void StopCapture() { g_cap.cancel = true; }

	CaptureStatus GetCaptureStatus()
	{
		CaptureStatus s;
		s.phase = static_cast<Phase>(g_cap.phase.load());
		s.elapsed = g_cap.elapsed.load();
		s.length = g_cap.length.load();
		s.skipLeft = g_cap.skipLeft.load();
		std::lock_guard g(g_cap.lock);
		s.files = g_cap.files;
		s.summary = g_cap.summary;
		s.topScripts = g_cap.topScripts;
		s.topCalled = g_cap.topCalled;
		return s;
	}

	void Install()
	{
		g_cfg = LoadConfig();
		if (!g_cfg.enabled) {
			SKSE::log::info("profiling is off (set \"enabled\": true in Data/SKSE/Plugins/OpenPapyrusProfiler.json to use it); nothing is hooked");
			return;
		}
		std::string error;
		const auto  found = Symbols::ResolveFunctions({ "Engine::BSScript::Internal::CodeTasklet::Process", "Engine::BSScript::Internal::VirtualMachine::AttemptFunctionCall" }, error);
		if (!found) {
			SKSE::log::error("cannot profile: {}", error);
			return;
		}
		const auto proc = found->find("Engine::BSScript::Internal::CodeTasklet::Process");
		if (proc == found->end()) {
			SKSE::log::error("cannot profile: CodeTasklet::Process is not in OpenPapyrus.pdb (an Open Papyrus build this tool does not know)");
			return;
		}
		SKSE::log::info("Open Papyrus found at {}; Process at 0x{:X} ({} bytes)", proc->second.modulePath, proc->second.address, proc->second.size);
		if (const auto s = MH_Initialize(); s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED) {
			SKSE::log::error("cannot profile: MinHook failed to start ({})", MH_StatusToString(s));
			return;
		}
		void* target = reinterpret_cast<void*>(proc->second.address);
		if (const auto s = MH_CreateHook(target, reinterpret_cast<void*>(&HookProcess), reinterpret_cast<void**>(&g_origProcess)); s != MH_OK) {
			SKSE::log::error("cannot profile: the hook could not be made ({})", MH_StatusToString(s));
			return;
		}
		if (const auto s = MH_EnableHook(target); s != MH_OK) {
			SKSE::log::error("cannot profile: the hook could not be switched on ({})", MH_StatusToString(s));
			return;
		}
		if (g_cfg.countCalls) {
			const auto call = found->find("Engine::BSScript::Internal::VirtualMachine::AttemptFunctionCall");
			if (call == found->end()) {
				SKSE::log::warn("call counts are off: VirtualMachine::AttemptFunctionCall is not in OpenPapyrus.pdb (time per script still works)");
			} else {
				void* t2 = reinterpret_cast<void*>(call->second.address);
				if (MH_CreateHook(t2, reinterpret_cast<void*>(&HookAttempt), reinterpret_cast<void**>(&g_origAttempt)) == MH_OK && MH_EnableHook(t2) == MH_OK) {
					g_countCalls = true;
					SKSE::log::info("call counts on; AttemptFunctionCall at 0x{:X} ({} bytes)", call->second.address, call->second.size);
				} else {
					SKSE::log::warn("call counts are off: the call hook could not be made");
				}
			}
		}
		g_hooked = true;
		SKSE::log::info("hooked; the hook only passes calls through until a capture runs or the live view is open");
	}

	void OnGameLoaded()
	{
		static std::atomic<bool> started{ false };
		if (!g_hooked || !g_cfg.autoCapture || started.exchange(true)) {
			return;
		}
		StartCapture(g_cfg.skipSeconds, g_cfg.captureSeconds);
	}
}
