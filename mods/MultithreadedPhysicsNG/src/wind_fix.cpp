// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 CreationKitMcp. This program is free software: you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
// later version. It comes with no warranty; see LICENSE.txt.
//
// Game-bug patches, each written once (at kDataLoaded, TC at plugin load) after checking the bytes it replaces.
//
// WF wind fix (WindFix=1), a vanilla bug in every simulation type. Once per world update bhkWindListener's per-body push
// (AE 78186; 1.5.97 DB8410, VR E0D390) gives each wind-listed body an impulse F x dt x k, with k = (int)(dt x 59.88) + 1:
// 2 below 59.88 fps, 3 below 29.94, 4 below 19.96. At +0x87 `cvttss2si eax,xmm0` (F3 0F 2C C0) becomes `xor eax,eax`
// plus two nops (31 C0 90 90), so the following `inc eax` gives k = 1: the push per second at any frame rate is the
// game's above 60 fps. The function is reached only through its vtable, so the patch is inside its body, not at an entry.
//
// SS sparse split (with multithreading only; type 2 packs nothing). Type 3 packs unconnected components into one sparse
// island. When it reaches max(constraints, entities) >= world+0x124 (64), the integrate job (AE 81096) clears its sparse
// bits but requests the split only when its step counter & 3 is 0; the other 3 steps in 4 the request is lost, and the
// island, now plain, splits only on a removal's request. A resting heap packed with an awake body never sleeps. At
// +0x450 `jne +1Bh` (75 1B) becomes a 2-byte nop (66 90): every crossing splits, once (the island is no longer sparse).
// The patch is inside the job's body, not at an entry.
//
// RR retry row fix (with multithreading only), a Havok bug. When the solver's buffer ask is refused, the integrate job
// (AE 81096) retries: it sets its thread's hkThreadNumber (TLS) to 1, polls the job queue once without waiting, and puts
// its own number back. Thread number 1's queue row starts with the broadphase queue, so every retrying thread can take a
// broadphase piece of an island whose export job is still queued and spin in it waiting for that export: once all
// threads spin, nothing takes the export, a permanent freeze. At +0xA8 `mov edx,r15d` (41 8B D7, r15d = 1) becomes
// `mov edx,eax; nop` (8B D0 90): eax still holds the TlsGetValue result from +0x96 (+0x9C and +0xA2 write ecx and r15d
// only), so the retry polls with its own row; r15d stays 1 for the no-wait flag (+0xB4) and the requeue priority.
//
// TC time-change fix (TimeChangeFix=1), a vanilla bug in every simulation type; AE only (1.5.97 and VR retune from the step
// alone, with no GTM read).
// Each world update (AE 77851) retunes the solver with r = stepDt / (fMaxTime x GTM): iterations max(2, max(4, ceil(GTM x
// 3.9)) x r), tau 0.6 x (1 + w(r - 1)) and three fields from them. stepDt is fMaxTime x GTM (or a second max time x GTM),
// set when UpdateTimeManager (AE 36577) calls AE 77850 at +0xA6, so r is 1 (or that mode's fixed ratio) unless the GTM
// changed between that call and the step (console sgtm, a script, bow zoom, VATS slow time write it at once): then r =
// old / new GTM for that frame (sgtm 1 -> 0.2: 20 iterations at tau 3, a blow-up that wrapped Havok's 16-bit job count).
// The game's own GTM ramp runs before that call, so r = 1 there. The call goes through TimeStep, which keeps the GTM
// 77850 reads, and the update's one load of the GTM (+0x1F5, movss xmm1,[rip+GTM]) reads that copy: the retune matches
// the step it tunes, and the frame after a change retunes from the new step, as the game does. Its call site and load
// are used by this path only (no entry hook). Installed only with multithreading, as TimeChangeWatch runs at M.
#define NOMINMAX
#include "SKSE/SKSE.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>

std::uintptr_t RipTarget(std::uintptr_t at, std::size_t length);  // havok_threads.cpp
bool CallTo(std::uintptr_t at, std::uintptr_t target);

// At kDataLoaded. `log`: the log line prefix, or null for no line. Other bytes there (another mod, another image) are
// left as they are.
void InstallWindFix(const char* log) {
    const auto at = REL::Module::IsVR()   ? REL::Offset(0xE0D417).address()
                    : REL::Module::IsSE() ? REL::Offset(0xDB8497).address()
                                          : REL::ID(78186).address() + 0x87;
    constexpr std::uint8_t stock[] = {0xF3, 0x0F, 0x2C, 0xC0}, fixed[] = {0x31, 0xC0, 0x90, 0x90};
    const bool same = std::memcmp(reinterpret_cast<const void*>(at), stock, sizeof(stock)) == 0;
    if (same) REL::safe_write(at, fixed, sizeof(fixed));
    if (log) SKSE::log::info("{}: wind fix: {}", log, same ? "on" : "skipped, bytes differ");
}

// At kDataLoaded, with multithreading installed. `integrateJob`: 81096's address; `log` as InstallWindFix's.
void InstallSparseSplitFix(std::uintptr_t integrateJob, const char* log) {
    constexpr std::uint8_t stock[] = {0x3B, 0x88, 0x24, 0x01, 0x00, 0x00, 0x7C, 0x1C, 0x41, 0x80, 0xE0, 0xF3, 0xF6, 0xC2,
                                      0x03, 0x45, 0x88, 0x46, 0x31, 0x48, 0x8B, 0x95, 0x90, 0x05, 0x00, 0x00, 0x75, 0x1B},
                           fixed[] = {0x66, 0x90};
    const auto at = integrateJob + 0x436;
    const bool same = std::memcmp(reinterpret_cast<const void*>(at), stock, sizeof(stock)) == 0;
    if (same) REL::safe_write(at + 0x1A, fixed, sizeof(fixed));
    if (log) SKSE::log::info("{}: sparse split fix: {}", log, same ? "on" : "skipped, bytes differ");
}

// At kDataLoaded, with multithreading installed. Arguments as InstallSparseSplitFix's.
void InstallRetryRowFix(std::uintptr_t integrateJob, const char* log) {
    constexpr std::uint8_t stock[] = {0xFF, 0x15, 0, 0, 0, 0, 0x8B, 0x0D, 0, 0, 0, 0, 0x41, 0xBF, 0x01, 0x00, 0x00, 0x00, 0x41, 0x8B, 0xD7, 0x48, 0x8B, 0xF8},
                           mask[] = {1, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, fixed[] = {0x8B, 0xD0, 0x90};
    const auto at = integrateJob + 0x96;  // call [TlsGetValue]; mov ecx,[tls index]; mov r15d,1; mov edx,r15d; mov rdi,rax
    bool same = true;
    for (std::size_t i = 0; i < sizeof(stock); ++i) same &= !mask[i] || reinterpret_cast<const std::uint8_t*>(at)[i] == stock[i];
    if (same) REL::safe_write(at + 0x12, fixed, sizeof(fixed));
    if (log && same) SKSE::log::info("{}: retry row fix: on", log);
    else if (log) SKSE::log::warn("{}: retry row fix is OFF (the rest is on): the bytes at the integrate job +0xA8 differ", log);
}

namespace {
SKSE::Trampoline g_fixCode{"MultithreadedPhysicsNG fixes"};  // within 2 GB of the game's code: the load below reaches it
const float* g_gtm = nullptr;                                 // the game's global time multiplier
float* g_gtmUsed = nullptr;                                   // the GTM 77850 last read
void (*g_timeStep)(float, std::uintptr_t, std::uintptr_t) = nullptr;
std::atomic<std::uint32_t> g_timeSteps{0};  // TimeStep's calls: the main thread writes, the stepping thread reads
void TimeStep(float seconds, std::uintptr_t mode, std::uintptr_t vats) {  // rdx, r8 passed whole
    *g_gtmUsed = *g_gtm;
    g_timeSteps.store(g_timeSteps.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    g_timeStep(seconds, mode, vats);
}
std::atomic<bool> g_tcOn{false};
std::uintptr_t g_call = 0, g_load = 0;  // TC's call site and GTM load
const volatile std::uint32_t* g_frames = nullptr;  // the game's frame count (AE 380737): Main::Update (36564) adds 1 a frame
std::int32_t g_disp = 0;                // the load's original disp32
}  // namespace

// At plugin load (nothing runs yet). `log` as InstallWindFix's; `on`: the ini key.
void InstallTimeChangeFix(bool on, const char* log) {
    if (!on || !REL::Module::IsAE()) {
        if (log) SKSE::log::info("{}: time-change fix: {}", log, on ? "not needed (this game retunes from the step alone, no GTM read)" : "off (TimeChangeFix=0)");
        return;
    }
    const auto call = REL::ID(36577).address() + 0xA6, step = REL::ID(77850).address(), load = REL::ID(77851).address() + 0x1F5;
    constexpr std::uint8_t movss[] = {0xF3, 0x0F, 0x10, 0x0D}, next[] = {0x0F, 0x2E, 0xCF, 0x75, 0x05}, mulss[] = {0xF3, 0x0F, 0x59, 0x0D};
    auto same = CallTo(call, step) && !std::memcmp(reinterpret_cast<const void*>(load), movss, 4) &&
                !std::memcmp(reinterpret_cast<const void*>(load + 8), next, 5) && !std::memcmp(reinterpret_cast<const void*>(step + 0x20), mulss, 4) &&
                RipTarget(load, 8) == RipTarget(step + 0x20, 8);  // 77850's stepDt and the retune read the same GTM
    if (same) {
        g_fixCode.create(64);
        g_gtm = reinterpret_cast<const float*>(RipTarget(load, 8));
        g_gtmUsed = g_fixCode.allocate<float>();  // the first block: aligned
        *g_gtmUsed = *g_gtm;
        const auto disp = reinterpret_cast<std::intptr_t>(g_gtmUsed) - static_cast<std::intptr_t>(load + 8);
        if ((same = disp == static_cast<std::int32_t>(disp))) {
            const auto rel = static_cast<std::int32_t>(disp);
            g_timeStep = reinterpret_cast<decltype(g_timeStep)>(g_fixCode.write_call<5>(call, &TimeStep));
            std::memcpy(&g_disp, reinterpret_cast<const void*>(load + 4), 4);
            REL::safe_write(load + 4, &rel, sizeof(rel));
            g_frames = reinterpret_cast<const volatile std::uint32_t*>(REL::ID(380737).address());
            g_call = call, g_load = load, g_tcOn = true;
        }
    }
    if (log) SKSE::log::info("{}: time-change fix: {}", log, same ? "on (AE 36577+0xA6 call, AE 77851+0x1F5 load)" : "skipped, bytes differ (AE 36577+0xA6 or 77851+0x1F5)");
}

// At M before each step (RunMt), on the stepping thread: a job thread outdoors (Job_Cell_animations), while the main
// thread, which makes the time step call once a frame (UpdateTimeManager), waits for it. Main::Update adds 1 to the frame
// count and calls UpdateTimeManager once each, so 600 frames with world steps and no TimeStep call (10 s at 60 fps) mean
// a later hooker of the call no longer calls ours: the copy would stay at an old GTM. Frames, not steps: a cell load
// runs inside one Main::Update (its queued load, 40438, at the top) and steps the world there with no time step call,
// 600 steps in a 4 s load with 160 ragdolls and fMaxTime 0.0069 (job 1111c). The load reads the GTM again (its original
// disp32; this update passed it, and the main thread waits), once. Returns where the call now leads (for the log line),
// else 0.
std::uintptr_t TimeChangeWatch() {
    static std::atomic<std::uint32_t> seen{~0u}, since{0};  // TimeStep's count at the last step, the frame it last changed
    if (!g_tcOn.load(std::memory_order_relaxed)) return 0;
    const std::uint32_t n = g_timeSteps.load(std::memory_order_relaxed), f = *g_frames;
    if (n != seen.exchange(n, std::memory_order_relaxed)) since.store(f, std::memory_order_relaxed);
    if (f - since.load(std::memory_order_relaxed) < 600 || !g_tcOn.exchange(false)) return 0;
    REL::safe_write(g_load + 4, &g_disp, sizeof(g_disp));
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(g_load + 4), sizeof(g_disp));
    return *reinterpret_cast<const std::uint8_t*>(g_call) == 0xE8 ? RipTarget(g_call, 5) : g_call;
}
