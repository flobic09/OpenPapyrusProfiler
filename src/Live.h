/*
 * Open Papyrus Profiler
 * Copyright (c) 2026 CageTV
 *
 * Released under the Apache License, version 2.0; see LICENSE.
 */
#pragma once

// The rolling view: once a second the numbers measured so far are compared with the second before, and the differences are kept as a
// short history and as "heaviest right now" lists. It only measures while somebody looks (a page is open, or the overlay is on).
namespace Live
{
	struct Item
	{
		std::string name;
		double      msPerSec{ 0 };      // smoothed over the last few seconds
		double      slicesPerSec{ 0 };
		double      callsPerSec{ 0 };
	};

	struct View
	{
		bool               measuring{ false };
		std::vector<float> history;       // script time in ms per second, oldest first
		std::vector<float> sliceHistory;  // script slices per second
		double             msNow{ 0 };
		double             msAverage{ 0 };  // over the history
		double             slicesNow{ 0 };
		double             callsNow{ 0 };
		bool               countingCalls{ false };
		std::size_t        threads{ 0 };
		std::vector<Item>  scripts;       // heaviest first
		std::vector<Item>  functions;     // heaviest first, as "Script.Function"
		std::vector<Item>  scriptsByCalls;    // most called first
		std::vector<Item>  functionsByCalls;
	};

	void Start();               // starts the sampling thread (call once the profiler is hooked)
	void Touch();               // a page calls this every frame it is drawn: keeps the measuring on
	void SetOverlay(bool a_on); // the overlay keeps the measuring on while it is shown
	View Get();
}
