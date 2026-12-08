// The in-game switch: a page in SKSE Menu Framework.
#include "mpng.h"

namespace mpng {

// The in-game page (SKSE Menu Framework, optional): the switch, and "off for this session" after a safety switch-off.
bool (*g_checkbox)(const char*, bool*) = nullptr;     // igCheckbox (cimgui)
void (*g_text)(const char*, const char*) = nullptr;   // igTextUnformatted
void __stdcall MenuPage() {
    const bool safety = g_sessionOff.load(std::memory_order_relaxed);  // the box shows a safety switch-off; a click on it is logged, not saved
    bool on = !safety && !g_userOff.load(std::memory_order_relaxed);
    if (g_checkbox("Multithreaded physics", &on)) {
        if (!safety) SetUserOff(!on, "in-game menu");
        else SKSE::log::info(MT_NAME ": in-game switch: stays off: the mod switched multithreading off for safety this session (the OFF line above says why); your saved choice is unchanged");
    }
    if (safety) g_text("Off for this session (safety switch-off): see MultithreadedPhysicsNG.log", nullptr);
}
// At kPostLoad, before SMF renders. Any SMF version: AddSectionItem, igCheckbox and igTextUnformatted found by name; one
// missing, no page. A saved "off" applies only with the page, so the box that set it can always clear it.
void AddMenuPage() {
    const auto smf = GetModuleHandleW(L"SKSEMenuFramework");
    if (!smf) return;
    const auto add = reinterpret_cast<void (*)(const char*, void(__stdcall*)())>(GetProcAddress(smf, "AddSectionItem"));
    g_checkbox = reinterpret_cast<decltype(g_checkbox)>(GetProcAddress(smf, "igCheckbox"));
    g_text = reinterpret_cast<decltype(g_text)>(GetProcAddress(smf, "igTextUnformatted"));
    if (!add || !g_checkbox || !g_text) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": in-game menu: SKSE Menu Framework lacks AddSectionItem, igCheckbox or igTextUnformatted: no page");
        return;
    }
    add("Multithreaded Physics NG/Settings", &MenuPage);
    if (g_logStartup) SKSE::log::info(MT_NAME ": in-game menu: SKSE Menu Framework page added");
    if (!g_menuIni.empty() && !GetPrivateProfileIntW(L"General", L"Multithreaded", 1, g_menuIni.c_str())) {
        g_userOff = true;
        SKSE::log::info(MT_NAME ": multithreaded step: off by the in-game switch (saved)");
    }
}

}  // namespace mpng
