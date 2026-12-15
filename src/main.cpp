/*
 * Open Papyrus Profiler
 * Copyright (c) 2026 CageTV
 *
 * Released under the Apache License, version 2.0; see LICENSE.
 */
#include "PCH.h"
#include "Profiler.h"
#include "Live.h"
#include "UI.h"

namespace
{
	void SetupLog()
	{
		const auto dir = SKSE::log::log_directory();
		if (!dir) {
			return;
		}
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*dir / "OpenPapyrusProfiler.log").string(), true);
		auto log = std::make_shared<spdlog::logger>("OpenPapyrusProfiler", std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		log->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
		spdlog::set_default_logger(std::move(log));
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostPostLoad:
			try {
				Profiler::Install();
				if (Profiler::Hooked()) {
					Live::Start();
				}
			} catch (const std::exception& e) {
				SKSE::log::error("install failed: {}", e.what());
			}
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			UI::Register();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			Profiler::OnGameLoaded();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SetupLog();
	SKSE::log::info("OpenPapyrusProfiler 1.0.1, game {}", REL::Module::get().version().string());
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
