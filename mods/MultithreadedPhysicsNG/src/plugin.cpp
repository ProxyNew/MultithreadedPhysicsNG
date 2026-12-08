// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 CreationKitMcp. This program is free software: you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
// later version. It comes with no warranty; see ../../../LICENSE.txt.
//
// The SKSE plugin: its log, the ini, and the messages each install step waits for.
#include "mpng.h"

namespace mpng {

// The ini's log switch, read once at load: the install, OFF, setting and chain lines.
bool g_logStartup = true;
void OnMessage(SKSE::MessagingInterface::Message* message) {
    static bool loaded = false;
    if (message->type == SKSE::MessagingInterface::kPostLoad) {
        if (g_mt) AddMenuPage();
        return;
    }
    if (message->type == SKSE::MessagingInterface::kPostLoadGame || message->type == SKSE::MessagingInterface::kNewGame) {
        if (g_offBox.empty() && !std::exchange(loaded, true)) Recheck();  // the second check
        return;
    }
    if (message->type != SKSE::MessagingInterface::kDataLoaded) return;
    if (g_offBox.empty()) {
        Recheck();
        SwitchOn();
    }
    // The box resolves IDs through CommonLib's database, which ends the game when its file is missing: on 1.5.97 and VR
    // the plugin needs none, so it asks for the box on 1.5.97 only when the file CommonLib loads is there, and not on VR.
    else if (REL::Module::IsAE() || (REL::Module::IsSE() && std::filesystem::exists("Data/SKSE/Plugins/version-1-5-97-0.bin"))) RE::DebugMessageBox(g_offBox.c_str());
}

// Documents\My Games\Skyrim Special Edition (Skyrim VR on VR)\SKSE\MultithreadedPhysicsNG.log as SKSE finds it (SHGetFolderPathA), else beside the
// DLL; neither means no log.
std::shared_ptr<spdlog::sinks::sink> LogSink() {
    const auto open = [](std::filesystem::path log) -> std::shared_ptr<spdlog::sinks::sink> {
        try {
            auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(log.string(), true);
            g_menuIni = log.replace_filename(L"MultithreadedPhysicsNG_Menu.ini");  // the in-game switch's saved choice
            return sink;
        } catch (...) { return nullptr; }
    };
    char documents[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, documents))) {
        const char* game = GetModuleHandleW(L"SkyrimVR.exe") ? "Skyrim VR" : "Skyrim Special Edition";  // before SKSE::Init: no REL
        if (auto sink = open(std::string(documents) + "\\My Games\\" + game + "\\SKSE\\MultithreadedPhysicsNG.log")) return sink;
    }
    wchar_t dll[MAX_PATH]{};
    if (GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), dll, MAX_PATH)) return open(std::filesystem::path(dll).replace_filename(L"MultithreadedPhysicsNG.log"));
    return nullptr;
}

void OpenLog() {
    auto sink = LogSink();
    auto logger = sink ? std::make_shared<spdlog::logger>("global", std::move(sink)) : std::make_shared<spdlog::logger>("global");
    logger->set_level(spdlog::level::info);
    logger->flush_on(spdlog::level::info);
    logger->set_pattern("[%T.%e] [%L] %v");
    spdlog::set_default_logger(std::move(logger));
}

}  // namespace mpng

using namespace mpng;


SKSEPluginInfo(
    .Version = REL::Version(std::string_view(MT_VERSION)),
    .Name = "MultithreadedPhysicsNG",
    .Author = "CreationKitMcp",
    .StructCompatibility = SKSE::StructCompatibility::Independent);

SKSEPluginLoad(const SKSE::LoadInterface* skse) {
    OpenLog();
    SKSE::Init(skse, {.log = false});
    wchar_t dll[MAX_PATH]{};
    GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), dll, MAX_PATH);
    const auto ini = std::filesystem::path(dll).replace_filename(L"MultithreadedPhysicsNG.ini");
    g_logStartup = GetPrivateProfileIntW(L"General", L"LogStartup", 1, ini.c_str());
    const auto version = REL::Module::get().version();
    if (std::ranges::find(kGames, version) == std::end(kGames)) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": game {} is not 1.4.15.0 (VR), 1.5.97.0, 1.6.640.0, 1.6.1170.0 or 1.7.104.0: nothing installed", version.string());
        return true;
    }
    if (!GetPrivateProfileIntW(L"General", L"Enabled", 1, ini.c_str())) {
        if (g_logStartup) SKSE::log::info(MT_NAME ": Enabled=0 in MultithreadedPhysicsNG.ini: nothing installed");
        return true;
    }
    g_workers = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"Workers", 2, ini.c_str())), 1, kMaxWorkers);
    measure::Load(ini.c_str());
    const bool timeFix = GetPrivateProfileIntW(L"General", L"TimeChangeFix", 1, ini.c_str());
    if (g_logStartup) SKSE::log::info(MT_NAME " on game {}: Enabled=1 Workers={} TimeChangeFix={}",
                    version.string("."), g_workers, timeFix ? 1 : 0);
    g_mt = Install();
    if (g_mt) InstallTimeChangeFix(timeFix);
    if (g_mt || !g_offBox.empty()) SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
    return true;
}
