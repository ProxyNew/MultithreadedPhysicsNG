// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 CreationKitMcp. This program is free software: you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
// later version. It comes with no warranty; see LICENSE.txt.
//
// SA solver arena (with multithreading, under another Havok memory system only: Engine Fixes' bOverrideHavokMemorySystem).
// The game's Havok gives the constraint solver's buffers from one region only the solver uses. Engine Fixes gives each one
// as an ordinary heap block beside every other allocation in the process, so a stale write or an early free that the
// solver's own region keeps harmless lands in a live solver buffer (a crash in the 0/8 batch, likely). The solver
// allocator the stepping thread's memory router holds (router +0x68; one object every thread shares under Engine Fixes)
// gets its vtable's BufAlloc (+0x18) and BufFree (+0x20) replaced. Every call is passed on unchanged but:
//   - an alloc returning to one of the solver's three callers (the integrate job 81096 +0x74 and its retry +0x110, the
//     solve given no buffer 62314 +0xA9; the same offsets on every image) gets a 16-aligned bump in one region of twice
//     SolverBufferMB MB, committed here (the bump holds every buffer of a step, where the engine's free list holds only
//     those live at once: 7.3 MB a step in the 1 Dec battle); a buffer that does not fit comes from the memory system;
//   - a free inside the region frees nothing and counts the region's live blocks down.
// After each physics step (RunMt's) the stepping thread resets the bump, only when no region block is live. The step
// has waited for its jobs, and the single-thread solve runs inside it, so a buffer freed early in a step is not
// reused before the step ends. The bump and the live count share one atomic word: a reset never races an alloc. A block
// never freed keeps the region from resetting, so from when it is full every buffer comes from the memory system, as
// without the arena. The TOI resource manager's 128 KB buffer (81077 +0x51), one per TOI event and partly allocated
// outside the multithreaded step, stays with the memory system: in the bump it filled 8 MB in one step, and its solve
// is the single-thread one Engine Fixes users run without this plugin, not the 0/8 batch.
// A bitmap after the region marks each live block's first 16 bytes (set at alloc, cleared at free). A free whose mark is
// already clear (the game freed the block twice) counts nothing down, so the live count stays exact and no reset reuses
// a live block, and sets the word's sticky bit: no more resets this session (a later stale free could otherwise hit a
// block reused after a reset); the region then fills and forwards as above.
// One warning each: the first step end with a block live, the first alloc that finds the region full, a free twice.
//
// SO solver overflow route (the game's own memory system, any simulation type). Each step first checks the largest
// island's solver estimate against the whole solver buffer (the memory system's vtable +0x38, the hkSolverAllocator
// at +0xE0: end +0x10 minus start +8): the multithreaded step (AE 80478 +0x110) then hits Havok's int3 (the world
// asserts on running out of solver memory and has no memory watchdog), the single-thread one (hkpContinuousSimulation)
// returns a memory failure the game retries for ever. That check answers yes, and the solver allocator's BufAlloc
// (+0x18) gives an ask that can never fit the buffer (more than its whole size, where the stock alloc returns null and
// the integrate job would wait for ever) a block of its own from VirtualAlloc; BufFree (+0x20) releases a block outside
// the buffer. The solver uses the block as it uses a buffer from the buffer: same size, only through its own pointer,
// freed by its caller's BufFree when its job ends. An ask that fits once other islands free theirs waits as stock.
// One warning, the first time a block is given.
#define NOMINMAX
#include "SKSE/SKSE.h"

#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>
#include <string_view>

std::uintptr_t Read(std::uintptr_t at);  // havok_threads.cpp
bool Bytes(std::uintptr_t at, std::string_view bytes);
std::uintptr_t ModuleOf(std::uintptr_t at);  // the DLL holding `at`, 0 for the game

namespace {

using namespace std::literals;
using Addr = std::uintptr_t;
using AllocFn = void* (*)(void*, std::int32_t&);
using FreeFn = void (*)(void*, void*, std::int32_t);

Addr g_sites[3];                    // the solver's callers, by return address
Addr g_base = 0, g_end = 0;         // the region; none: every call is passed on
std::atomic<std::uint64_t>* g_bits; // after the region: a bit per 16 bytes, set while a block starting there is live
std::atomic<std::uint64_t> g_word;  // sticky << 63 | live blocks << 32 | bytes bumped
constexpr std::uint64_t kBlock = 1ull << 32, kSticky = 1ull << 63;
AllocFn g_alloc;
FreeFn g_free;
const char* g_log;
std::atomic_flag g_full, g_live, g_used, g_twice;  // one line each

void* BufAlloc(void* self, std::int32_t& n) {
    const auto ret = reinterpret_cast<Addr>(_ReturnAddress());
    if (n > 0 && (ret == g_sites[0] || ret == g_sites[1] || ret == g_sites[2])) {
        const auto size = (static_cast<std::uint64_t>(n) + 15) & ~15ull;
        auto w = g_word.load();
        while (g_base + (w & 0xFFFFFFFF) + size <= g_end)
            if (g_word.compare_exchange_weak(w, w + kBlock + size)) {
                g_bits[(w & 0xFFFFFFFF) >> 10] |= 1ull << ((w >> 4) & 63);  // counted live first: no reset until its free
                return reinterpret_cast<void*>(g_base + (w & 0xFFFFFFFF));
            }
        if (g_log && !g_full.test_and_set())
            SKSE::log::warn("{}: solver arena: region full ({} KB bumped, {} KB asked), so solver buffers that do not fit come "
                            "from the memory system until its next reset", g_log, (w & 0xFFFFFFFF) / 1024, size / 1024);
    }
    return g_alloc(self, n);  // the size stays as asked, as the memory system leaves it
}
void BufFree(void* self, void* p, std::int32_t n) {
    if (const auto at = reinterpret_cast<Addr>(p) - g_base; at < g_end - g_base) {
        const auto bit = 1ull << ((at >> 4) & 63);  // one fetch_and: of two frees of a block, exactly one finds the bit
        if (g_bits[at >> 10].fetch_and(~bit) & bit) g_word -= kBlock;
        else g_word |= kSticky;
    } else
        g_free(self, p, n);
}

FreeFn g_soFree;
AllocFn g_soAlloc;
const char* g_soLog;
std::atomic_flag g_soUsed;

bool Fits(void*, std::int32_t) { return true; }  // a buffer past the solver buffer comes from OverflowAlloc
void* OverflowAlloc(void* self, std::int32_t& n) {
    if (void* p = g_soAlloc(self, n)) return p;
    const auto a = reinterpret_cast<Addr>(self);
    const auto size = static_cast<std::int64_t>(Read(a + 0x10) - Read(a + 8));
    if (n <= size) return nullptr;  // fits once other buffers are freed: the caller waits, as stock
    if (g_soLog && !g_soUsed.test_and_set())
        SKSE::log::warn("{}: solver overflow: an island's solver estimate of {} KB passes the {} KB solver buffer, so its buffer "
                        "(and any later such one) comes from its own memory, freed when its solve ends", g_soLog, n / 1024, size / 1024);
    return VirtualAlloc(nullptr, static_cast<SIZE_T>(n), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}
void OverflowFree(void* self, void* p, std::int32_t n) {
    const auto a = reinterpret_cast<Addr>(self), at = reinterpret_cast<Addr>(p);
    if (!p || (at >= Read(a + 8) && at < Read(a + 0x10))) g_soFree(self, p, n);
    else VirtualFree(p, 0, MEM_RELEASE);
}

}  // namespace

// After each physics step, on the stepping thread.
void ResetSolverArena() {
    auto w = g_word.load();
    if (w & kSticky) {
        if (g_log && !g_twice.test_and_set()) SKSE::log::warn("{}: solver arena: a buffer was freed twice; no more resets this session", g_log);
        return;
    }
    while (w && w < kBlock && !g_word.compare_exchange_weak(w, 0)) {}
    if (w && w < kBlock && g_log && !g_used.test_and_set())  // proof the hooks serve the solver
        SKSE::log::info("{}: solver arena: serving the solver (reset after {} KB)", g_log, w / 1024);
    if (w >= kBlock && g_log && !g_live.test_and_set())
        SKSE::log::warn("{}: solver arena: {} solver buffers live at a step's end, so it is not reset then; once it is full, "
                        "buffers come from the memory system", g_log, w >> 32);
}

// At kDataLoaded, with multithreading installed, when the Havok memory system's vtable `systemVtable` lies in a DLL.
// `integrateJob`, `solve`: 81096 and 62314; `mb`: SolverBufferMB; `log` the prefix of runtime lines, or null.
// Returns the install line's part. Installs nothing when a caller's bytes differ or the router's solver allocator is not
// the memory system's (its vtable in another module).
std::string InstallSolverArena(Addr integrateJob, Addr solve, Addr systemVtable, int mb, const char* log) {
    const auto off = [](std::string_view why) {
        return std::format("; solver arena off ({}): SolverBufferMB and the stack fix do not apply under another memory system", why);
    };
    // mov ecx,[rip+tls]; mov edi,eax; mov [rsp+40h],eax; call [TlsGetValue]; lea rdx,[rsp+44h]; mov [rsp+44h],edi;
    // mov rcx,[rax+68h]; mov r8,[rcx]; call [r8+18h]
    const Addr first = integrateJob + 0x74;
    if (!REL::make_pattern<"8B 0D ?? ?? ?? ?? 8B F8 89 44 24 40 FF 15 ?? ?? ?? ?? 48 8D 54 24 44 89 7C 24 44 48 8B 48 68 4C 8B 01 41 FF 50 18">().match(first - 0x26) ||
        !Bytes(integrateJob + 0x110 - 10, "\x48\x8B\x48\x68\x48\x8B\x01\xFF\x50\x18"sv) || !Bytes(solve + 0xA9 - 10, "\x48\x8B\x48\x68\x48\x8B\x01\xFF\x50\x18"sv))
        return off("a solver allocator call differs");
    const auto tls = first - 0x20 + *reinterpret_cast<const std::int32_t*>(first - 0x24);  // the memory router's TLS index
    const auto router = reinterpret_cast<Addr>(TlsGetValue(*reinterpret_cast<const DWORD*>(tls)));
    const Addr allocator = router ? Read(router + 0x68) : 0, vtable = allocator ? Read(allocator) : 0;
    if (!vtable || ModuleOf(vtable) != ModuleOf(systemVtable)) return off("the solver allocator is not the memory system's");
    const auto bytes = static_cast<std::size_t>(mb) << 21;
    const auto region = reinterpret_cast<Addr>(VirtualAlloc(nullptr, bytes + bytes / 128, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!region) return off(std::format("{} MB not committed", 2 * mb));
    g_sites[0] = first, g_sites[1] = integrateJob + 0x110, g_sites[2] = solve + 0xA9;
    g_base = region, g_end = region + bytes, g_log = log, g_bits = reinterpret_cast<std::atomic<std::uint64_t>*>(g_end);
    g_alloc = reinterpret_cast<AllocFn>(Read(vtable + 0x18));
    g_free = reinterpret_cast<FreeFn>(Read(vtable + 0x20));
    // The free first: an arena block can then never reach the memory system's free.
    const void* hooks[] = {reinterpret_cast<const void*>(&BufAlloc), reinterpret_cast<const void*>(&BufFree)};
    REL::safe_write(vtable + 0x20, &hooks[1], sizeof(void*));
    REL::safe_write(vtable + 0x18, &hooks[0], sizeof(void*));
    return std::format("; solver arena {} MB under another memory system (the stack fix does not apply)", 2 * mb);
}

// At kDataLoaded, when the Havok memory system `system` is the game's (its vtable in the exe). Returns the install line's
// part. Installs nothing when the memory system's check or the solver allocator's alloc is not the game's.
std::string InstallSolverOverflow(Addr system, const char* log) {
    const Addr vtable = Read(system), check = Read(vtable + 0x38), allocator = system + 0xE0, solverVtable = Read(allocator);
    const Addr alloc = Read(solverVtable + 0x18), free = Read(solverVtable + 0x20);
    // BufFree sits 16 bytes after BufAlloc on every image. add rcx,0E0h; jmp: the solver allocator's check, mov r8d,[rcx+10h]; sub r8d,[rcx+8]; cmp edx,r8d; setle al; ret
    if (ModuleOf(check) || ModuleOf(solverVtable) || ModuleOf(alloc) || free != alloc + 0x10 || !Bytes(check, "\x48\x81\xC1\xE0\x00\x00\x00\xE9"sv) ||
        !Bytes(check + 12 + *reinterpret_cast<const std::int32_t*>(check + 8), "\x44\x8B\x41\x10\x44\x2B\x41\x08\x41\x3B\xD0\x0F\x9E\xC0\xC3"sv) ||
        !Bytes(alloc, "\x45\x33\xC0\xE9"sv)) {  // xor r8d,r8d; jmp: the buffer alloc
        if (log) SKSE::log::warn("{}: solver overflow route is OFF (the rest is on): another mod changed the memory system's solver check or "
                                 "the solver allocator's buffer alloc or free", log);
        return "; solver overflow route off";
    }
    g_soAlloc = reinterpret_cast<AllocFn>(alloc), g_soFree = reinterpret_cast<FreeFn>(free), g_soLog = log;
    // The free first, the check last: a block of its own never reaches the stock free, and the check passes only with both.
    const void* hooks[] = {reinterpret_cast<const void*>(&OverflowFree), reinterpret_cast<const void*>(&OverflowAlloc),
                           reinterpret_cast<const void*>(&Fits)};
    REL::safe_write(solverVtable + 0x20, &hooks[0], sizeof(void*));
    REL::safe_write(solverVtable + 0x18, &hooks[1], sizeof(void*));
    REL::safe_write(vtable + 0x38, &hooks[2], sizeof(void*));
    return "; solver overflow route";
}
