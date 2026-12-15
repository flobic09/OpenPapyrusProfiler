/*
 * Open Papyrus Profiler
 * Copyright (c) 2026 CageTV
 *
 * Released under the Apache License, version 2.0; see LICENSE.
 */
#include "PCH.h"
#include "UI.h"
#include "Live.h"
#include "Profiler.h"

#include "SKSEMenuFramework.h"

#include <nlohmann/json.hpp>

namespace UI
{
	namespace
	{
		using namespace ImGuiMCP;

		std::string g_selected;  // the script whose functions are listed

		// Sizes and overlay choices, kept in Data/SKSE/Plugins/OpenPapyrusProfiler.ui.json (written when a slider or box changes)
		struct Settings
		{
			int   rankBy{ 0 };           // 0 time, 1 calls
			int   graphHeight{ 140 };
			int   scriptRows{ 12 };
			int   functionRows{ 12 };
			bool  overlay{ false };
			int   overlayCorner{ 1 };    // 0 top-left, 1 top-right, 2 bottom-left, 3 bottom-right
			int   overlayRows{ 5 };
			int   overlayWidth{ 300 };
			float overlayOpacity{ 0.55f };
			bool  overlayGraph{ true };
			int   overlayMargin{ 16 };
		} g_set;

		const std::filesystem::path kSettingsFile = "Data/SKSE/Plugins/OpenPapyrusProfiler.ui.json";

		void LoadSettings()
		{
			std::error_code ec;
			if (!std::filesystem::exists(kSettingsFile, ec)) {
				return;
			}
			try {
				std::ifstream in(kSettingsFile);
				const auto    j = nlohmann::json::parse(in, nullptr, true, true);
				g_set.rankBy = std::clamp(j.value("rankBy", g_set.rankBy), 0, 1);
				g_set.graphHeight = std::clamp(j.value("graphHeight", g_set.graphHeight), 40, 600);
				g_set.scriptRows = std::clamp(j.value("scriptRows", g_set.scriptRows), 3, 40);
				g_set.functionRows = std::clamp(j.value("functionRows", g_set.functionRows), 3, 40);
				g_set.overlay = j.value("overlay", g_set.overlay);
				g_set.overlayCorner = std::clamp(j.value("overlayCorner", g_set.overlayCorner), 0, 3);
				g_set.overlayRows = std::clamp(j.value("overlayRows", g_set.overlayRows), 1, 15);
				g_set.overlayWidth = std::clamp(j.value("overlayWidth", g_set.overlayWidth), 160, 800);
				g_set.overlayOpacity = std::clamp(j.value("overlayOpacity", g_set.overlayOpacity), 0.1f, 1.0f);
				g_set.overlayGraph = j.value("overlayGraph", g_set.overlayGraph);
				g_set.overlayMargin = std::clamp(j.value("overlayMargin", g_set.overlayMargin), 0, 200);
			} catch (const std::exception& e) {
				SKSE::log::warn("{} could not be read ({}); defaults are used", kSettingsFile.string(), e.what());
			}
		}

		void SaveSettings()
		{
			try {
				nlohmann::json j;
				j["rankBy"] = g_set.rankBy;
				j["graphHeight"] = g_set.graphHeight;
				j["scriptRows"] = g_set.scriptRows;
				j["functionRows"] = g_set.functionRows;
				j["overlay"] = g_set.overlay;
				j["overlayCorner"] = g_set.overlayCorner;
				j["overlayRows"] = g_set.overlayRows;
				j["overlayWidth"] = g_set.overlayWidth;
				j["overlayOpacity"] = g_set.overlayOpacity;
				j["overlayGraph"] = g_set.overlayGraph;
				j["overlayMargin"] = g_set.overlayMargin;
				std::ofstream out(kSettingsFile);
				out << j.dump(2);
			} catch (...) {
			}
			Live::SetOverlay(g_set.overlay);
		}

		void Heading(const char* a_text) { TextColored(ImVec4(0.50f, 0.70f, 1.0f, 1.0f), "%s", a_text); }

		void Line(const std::string& a_text) { TextUnformatted(a_text.c_str()); }

		void Tip(const char* a_text)
		{
			if (IsItemHovered()) {
				SetTooltip("%s", a_text);
			}
		}

		bool NotReady()
		{
			if (Profiler::Hooked()) {
				return false;
			}
			TextWrapped("Profiling is off, so there is nothing to show.");
			TextWrapped("To switch it on, set \"enabled\": true in Data/SKSE/Plugins/OpenPapyrusProfiler.json and restart the game. Open Papyrus must be installed, "
						"with its OpenPapyrus.pdb next to OpenPapyrus.dll; the SKSE log (OpenPapyrusProfiler.log) says what is missing.");
			return true;
		}

		void RenderTable(const char* a_id, const std::vector<Live::Item>& a_items, bool a_byCalls, bool a_showCalls, bool a_selectable, const std::string& a_filter, int a_rows)
		{
			if (!BeginTable(a_id, a_showCalls ? 5 : 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY, ImVec2(0, (static_cast<float>(a_rows) + 1.3f) * GetFrameHeightWithSpacing()))) {
				return;
			}
			TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3.0f);
			TableSetupColumn("ms / s", ImGuiTableColumnFlags_WidthFixed, 70.0f);
			TableSetupColumn("% of a core", ImGuiTableColumnFlags_WidthFixed, 85.0f);
			TableSetupColumn("slices / s", ImGuiTableColumnFlags_WidthFixed, 80.0f);
			if (a_showCalls) {
				TableSetupColumn("calls / s", ImGuiTableColumnFlags_WidthFixed, 80.0f);
			}
			TableHeadersRow();
			double a_top = 0;
			for (const auto& it : a_items) {
				a_top = std::max(a_top, a_byCalls ? it.callsPerSec : it.msPerSec);
			}
			int shown = 0;
			for (const auto& it : a_items) {
				if (!a_filter.empty() && it.name.rfind(a_filter + ".", 0) != 0) {
					continue;
				}
				if (++shown > a_rows) {
					break;
				}
				TableNextRow();
				TableNextColumn();
				PushID(it.name.c_str());
				if (a_selectable) {
					if (Selectable(it.name.c_str(), g_selected == it.name, ImGuiSelectableFlags_SpanAllColumns)) {
						g_selected = g_selected == it.name ? std::string() : it.name;
					}
				} else {
					TextUnformatted(it.name.c_str());
				}
				PopID();
				TableNextColumn();
				Line(std::format("{:.2f}", it.msPerSec));
				TableNextColumn();
				ProgressBar(a_top > 0 ? static_cast<float>((a_byCalls ? it.callsPerSec : it.msPerSec) / a_top) : 0.0f, ImVec2(-FLT_MIN, 0), std::format("{:.3f}%", it.msPerSec / 10.0).c_str());
				TableNextColumn();
				Line(std::format("{:.0f}", it.slicesPerSec));
				if (a_showCalls) {
					TableNextColumn();
					Line(std::format("{:.0f}", it.callsPerSec));
				}
			}
			EndTable();
		}

		void __stdcall RenderLive()
		{
			if (NotReady()) {
				return;
			}
			Live::Touch();
			const auto v = Live::Get();
			bool       changed = false;
			changed |= Checkbox("Show the small on-screen overlay", &g_set.overlay);
			SameLine();
			TextDisabled("(more under Settings)");
			Heading("Script load right now");
			if (v.history.empty()) {
				TextDisabled("Collecting the first seconds...");
				return;
			}
			Line(std::format("{:.1f} ms of script time per second ({:.2f}% of one core), {:.0f} slices per second{}, average over this graph {:.1f} ms/s, {} thread(s)", v.msNow,
				v.msNow / 10.0, v.slicesNow, v.countingCalls ? std::format(", {:.0f} function calls per second", v.callsNow) : std::string(), v.msAverage, v.threads));
			PlotLines("##load", v.history.data(), static_cast<int>(v.history.size()), 0, "script time, ms per second (last 3 minutes)", 0.0f, FLT_MAX, ImVec2(-1, static_cast<float>(g_set.graphHeight)));
			Tip("Wall-clock time of the script slices Open Papyrus ran, per second. It includes the moments a worker was paused by other game threads, so use it to rank what is heavy, not as exact CPU cost.");

			Separator();
			if (v.countingCalls) {
				static const char* ranks[] = { "script time", "number of calls" };
				changed |= Combo("Rank by", &g_set.rankBy, ranks, 2);
			}
			Heading(g_set.rankBy == 1 && v.countingCalls ? "Most called scripts (click one to list its functions)" : "Heaviest scripts (click one to list its functions)");
			const bool byCalls = v.countingCalls && g_set.rankBy == 1;
			RenderTable("##scripts", byCalls ? v.scriptsByCalls : v.scripts, byCalls, v.countingCalls, true, std::string(), g_set.scriptRows);

			Separator();
			Heading(g_selected.empty() ? (g_set.rankBy == 1 && v.countingCalls ? "Most called functions" : "Heaviest functions") : std::format("Functions of {}", g_selected).c_str());
			RenderTable("##functions", byCalls ? v.functionsByCalls : v.functions, byCalls, v.countingCalls, false, g_selected, g_set.functionRows);

			Separator();
			Heading("Sizes");
			changed |= SliderInt("Graph height", &g_set.graphHeight, 40, 600);
			changed |= SliderInt("Rows in the scripts table", &g_set.scriptRows, 3, 40);
			changed |= SliderInt("Rows in the functions table", &g_set.functionRows, 3, 40);
			if (changed) {
				SaveSettings();
			}
		}

		void __stdcall RenderSettings()
		{
			bool changed = false;
			Heading("On-screen overlay");
			TextWrapped("A small box that stays on screen while you play and lists the heaviest scripts right now. It only measures while it is shown, and it is off by default.");
			changed |= Checkbox("Show the overlay", &g_set.overlay);
			changed |= Checkbox("Show the load graph in the overlay", &g_set.overlayGraph);
			static const char* corners[] = { "Top left", "Top right", "Bottom left", "Bottom right" };
			changed |= Combo("Corner", &g_set.overlayCorner, corners, 4);
			changed |= SliderInt("Scripts listed", &g_set.overlayRows, 1, 15);
			changed |= SliderInt("Width", &g_set.overlayWidth, 160, 800);
			changed |= SliderInt("Distance from the screen edge", &g_set.overlayMargin, 0, 200);
			changed |= SliderFloat("Background opacity", &g_set.overlayOpacity, 0.1f, 1.0f, "%.2f");
			Separator();
			Heading("Live page sizes");
			changed |= SliderInt("Graph height", &g_set.graphHeight, 40, 600);
			changed |= SliderInt("Rows in the scripts table", &g_set.scriptRows, 3, 40);
			changed |= SliderInt("Rows in the functions table", &g_set.functionRows, 3, 40);
			if (Button("Reset to defaults")) {
				g_set = Settings{};
				changed = true;
			}
			if (changed) {
				SaveSettings();
			}
		}

		void __stdcall RenderOverlay()
		{
			if (!g_set.overlay || !Profiler::Hooked()) {
				return;
			}
			const auto v = Live::Get();
			const auto* vp = GetMainViewport();
			const float m = static_cast<float>(g_set.overlayMargin);
			const bool  right = g_set.overlayCorner == 1 || g_set.overlayCorner == 3;
			const bool  bottom = g_set.overlayCorner >= 2;
			SetNextWindowPos(ImVec2(vp->Pos.x + (right ? vp->Size.x - m : m), vp->Pos.y + (bottom ? vp->Size.y - m : m)), ImGuiCond_Always,
				ImVec2(right ? 1.0f : 0.0f, bottom ? 1.0f : 0.0f));
			SetNextWindowSize(ImVec2(static_cast<float>(g_set.overlayWidth), 0.0f), ImGuiCond_Always);
			SetNextWindowBgAlpha(g_set.overlayOpacity);
			constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoNav |
			                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove;
			if (Begin("##OpenPapyrusProfilerOverlay", nullptr, flags)) {
				Line(std::format("Papyrus  {:.1f} ms/s  ({:.2f}%)  {:.0f} slices/s", v.msNow, v.msNow / 10.0, v.slicesNow));
				if (g_set.overlayGraph && !v.history.empty()) {
					PlotLines("##ovload", v.history.data(), static_cast<int>(v.history.size()), 0, nullptr, 0.0f, FLT_MAX, ImVec2(-1, 34));
				}
				const double top = v.scripts.empty() ? 0.0 : v.scripts.front().msPerSec;
				int          n = 0;
				for (const auto& it : v.scripts) {
					if (++n > g_set.overlayRows) {
						break;
					}
					ProgressBar(top > 0 ? static_cast<float>(it.msPerSec / top) : 0.0f, ImVec2(-1, 0), std::format("{}  {:.2f}", it.name, it.msPerSec).c_str());
				}
			}
			End();
		}

		void __stdcall RenderCapture()
		{
			if (NotReady()) {
				return;
			}
			static int skip = 0;
			static int length = 120;
			const auto s = Profiler::GetCaptureStatus();

			Heading("Capture");
			TextWrapped("A capture measures for a fixed time and writes two CSV files (per function and per script) to the SKSE log folder. A checkpoint is written every 15 seconds, so closing the game early still leaves the numbers.");
			switch (s.phase) {
			case Profiler::Phase::kIdle:
				TextDisabled("No capture has run yet this session.");
				break;
			case Profiler::Phase::kWaiting:
				Line(std::format("Starts in {} s...", s.skipLeft));
				break;
			case Profiler::Phase::kCapturing:
				Line(std::format("Capturing: {:.0f} of {} s", s.elapsed, s.length));
				ProgressBar(s.length > 0 ? static_cast<float>(s.elapsed / s.length) : 0.0f, ImVec2(-FLT_MIN, 0));
				break;
			case Profiler::Phase::kDone:
				Line(std::format("Finished: {:.0f} s", s.elapsed));
				break;
			}

			const bool running = s.phase == Profiler::Phase::kWaiting || s.phase == Profiler::Phase::kCapturing;
			SliderInt("Start after (seconds)", &skip, 0, 120);
			SliderInt("Length (seconds)", &length, 10, 600);
			if (!running) {
				if (Button("Start a capture")) {
					Profiler::StartCapture(skip, length);
				}
			} else if (Button("Stop now and write the report")) {
				Profiler::StopCapture();
			}

			if (!s.summary.empty()) {
				Separator();
				Heading("Last report");
				Line(s.summary);
				Line("Files: " + s.files);
				if (!s.topCalled.empty() && BeginTable("##capcalls", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
					TableSetupColumn("Most called function", ImGuiTableColumnFlags_WidthStretch, 3.0f);
					TableSetupColumn("calls", ImGuiTableColumnFlags_WidthFixed, 90.0f);
					TableHeadersRow();
					for (const auto& [name, n] : s.topCalled) {
						TableNextRow();
						TableNextColumn();
						TextUnformatted(name.c_str());
						TableNextColumn();
						Line(std::format("{}", n));
					}
					EndTable();
				}
				if (!s.topScripts.empty() && BeginTable("##captop", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
					TableSetupColumn("Script", ImGuiTableColumnFlags_WidthStretch, 3.0f);
					TableSetupColumn("total ms", ImGuiTableColumnFlags_WidthFixed, 90.0f);
					TableHeadersRow();
					for (const auto& [name, ms] : s.topScripts) {
						TableNextRow();
						TableNextColumn();
						TextUnformatted(name.c_str());
						TableNextColumn();
						Line(std::format("{:.1f}", ms));
					}
					EndTable();
				}
			}
		}
	}

	void Register()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			SKSE::log::info("SKSE Menu Framework is not installed: no menu pages (CSV reports still work)");
			return;
		}
		SKSEMenuFramework::SetSection("Open Papyrus Profiler");
		SKSEMenuFramework::AddSectionItem("Live", RenderLive);
		SKSEMenuFramework::AddSectionItem("Capture", RenderCapture);
		SKSEMenuFramework::AddSectionItem("Settings", RenderSettings);
		LoadSettings();
		Live::SetOverlay(g_set.overlay);
		SKSEMenuFramework::AddHudElement(RenderOverlay);
		SKSE::log::info("menu pages added to the SKSE Menu Framework");
	}
}
