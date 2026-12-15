/*
 * Open Papyrus Profiler
 * Copyright (c) 2026 CageTV
 *
 * Released under the Apache License, version 2.0; see LICENSE.
 */
#pragma once

namespace Profiler
{
	struct Config
	{
		bool enabled{ false };        // nothing is hooked unless this is true
		bool countCalls{ true };      // also count how often each function is called, and by whom
		bool autoCapture{ false };    // start one capture by itself after the first save has loaded
		int  skipSeconds{ 30 };       // after the save has loaded, before that capture starts (loading and start-up bursts are not what you want to see)
		int  captureSeconds{ 300 };   // length of that capture
		int  topN{ 60 };              // rows written to the log (the CSV files have every row)
	};

	struct Row
	{
		std::string   script;
		std::string   function;
		std::uint64_t slices{ 0 };
		std::uint64_t ticks{ 0 };
		std::uint64_t maxTicks{ 0 };
		std::uint64_t calls{ 0 };
	};

	// One caller -> callee pair ("(event)" as the caller means the engine or an event started the call)
	struct Edge
	{
		std::string   callerScript, callerFunction, calleeScript, calleeFunction;
		std::uint64_t calls{ 0 };
	};

	// Everything measured so far, merged over all threads, keyed by "script.function"
	struct Snapshot
	{
		std::unordered_map<std::string, Row> rows;
		std::uint64_t                        unknownSlices{ 0 };
		std::uint64_t                        unknownTicks{ 0 };
		std::size_t                          threads{ 0 };
		std::unordered_map<std::string, Edge> edges;  // only filled when asked for
	};

	// kPostPostLoad: reads the config; if profiling is switched on, finds Open Papyrus's Process function and hooks it
	void Install();
	// kPostLoadGame / kNewGame: lets the automatic capture start (once per session)
	void OnGameLoaded();

	const Config& Cfg();
	bool          Hooked();
	double        TicksPerMs();
	bool          CountingCalls();  // true when the call hook is in
	Snapshot      TakeSnapshot(bool a_withEdges = false);
	// Timing is only done while a capture runs or the live view is wanted; otherwise the hook just passes calls through
	void          SetLiveMeasuring(bool a_on);

	// ---- captures (a timed window that ends in two CSV files) ----
	enum class Phase : int
	{
		kIdle = 0,
		kWaiting = 1,
		kCapturing = 2,
		kDone = 3
	};
	struct CaptureStatus
	{
		Phase       phase{ Phase::kIdle };
		double      elapsed{ 0 };
		int         length{ 0 };
		int         skipLeft{ 0 };
		std::string files;     // the last report's file names
		std::string summary;   // one line about the last report
		std::vector<std::pair<std::string, double>> topScripts;  // name, ms (last report)
		std::vector<std::pair<std::string, std::uint64_t>> topCalled;  // name, calls (last report)
	};
	bool          StartCapture(int a_skipSeconds, int a_captureSeconds);  // false when one is already running
	void          StopCapture();                                          // ends it early and writes the report
	CaptureStatus GetCaptureStatus();
}
