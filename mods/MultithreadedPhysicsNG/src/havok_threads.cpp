// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 CreationKitMcp. This program is free software: you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
// later version. It comes with no warranty; see LICENSE.txt.
// Built on CommonLibSSE-NG (github.com/KatAfterDark/CommonLibSSE-NG, GPL-3.0-or-later with its EXCEPTIONS.md) at commit
// 896f6d02e465576b6d044b36fd441835aa9c8bf6. Build: pwsh -File build.ps1 -Project mods/MultithreadedPhysicsNG -CommonLibRoot <a checkout
// of that commit> -CacheRoot <an empty folder>, with Visual Studio 2022 (x64 C++ tools) and vcpkg (VCPKG_ROOT set).
//
// Multithreaded Physics NG 1.1.4: the own multithreaded Havok step of Skyrim SE 1.5.97, 1.6.640, 1.6.1170, 1.7.104 and VR 1.4.15 (simulation type 3,
// which the game contains and uses only when Skyrim.ini sets iSimType=4), switched on without a Skyrim.ini edit, with
// the repairs it needs.
// README.md has the ini keys, the sites and the known limits; the sites are checked first (all but 409554 and 389099),
// and any difference at load installs nothing and logs the site and the DLL whose code is there now (Diff).
//
// At load (no Havok thread runs and no physics world exists yet), every site but P2 (addresses of 1.6.1170):
//   G6 two triangle decoders, AE 80699 (00F1FBD0) and AE 80720 (00F20DF0), write a static scratch at 03290310 +
//      hkThreadNumber * 0x180 (12 slots, no lock). Every game thread that runs Havok jobs has number 0, so with type 3
//      up to seven threads share slot 0. Each decoder's TlsGetValue(hkThreadNumber) returns this thread's own slot in
//      a 128-slot copy of the table instead, whose address the decoder's lea now holds.
//   Q1 hkJobQueue's constructor (AE 64220), called at AE 79368 +0xF9 when the first type-3 step builds the queue.
//   G1 each pool worker's memory router init (AE 57052), called at AE 80691 +0x61.
//   S  bhkLifoAllocator's vtable (AE 240613) +0x08 blockAlloc and +0x10 blockFree.
//   P3 FOCollisionListener's vtable (AE 196248) slot 0, contactPointCallback (AE 25816).
//   G3 the acoustic listener's vtable (AE 196126) and the trap listener's (AE 196406), slots 7 and 8 each.
//   CL six Havok functions (AE 61706 to 61711) fire a body's contact listeners, then remove the null slots from its
//      listener list in place (u16 count at hkpEntity +0x298). Two job threads doing that on one body wrapped the
//      count to 0xFFFF and shifted 512 KB of physics heap 8 bytes down (a crash in about 4% of mass kills). Each
//      compaction's entry jump (js, at +0xED, +0xED, +0xEC, +0xFC, +0xFC, +0xFC) becomes jmp to the epilogue already
//      there: the fire functions only read the list, a removed listener's slot stays null and the next add reuses it.
//      The only ret of RemoveContactListener (AE 60845 +0x4A) jumps to TrimContactListeners instead, which drops
//      trailing null slots (CAS on the count, no entry moved), so the count is 0 exactly when no listener is left.
//   F  the contact listener fire functions, the world's (AE 61771 to 61773) and the entity's (AE 61706 to 61708): their
//      first 6 bytes jump to Locked (LockedIf skips the lock for a body with no listener), so every listener runs
//      one at a time, as in the single-threaded step. The world's compact its listener array in place too. C3 the same
//      for the entity's deprecated contact fires (AE 61709 to 61711) and the world's constraint-listener fires (AE 61769,
//      61770), each checked apart: a difference leaves that one unlocked with one warning.
//   M  the world update's call of the multithreaded step (AE 77851 +0x487 -> 61417): while it runs, F lend the world lock,
//      and the global BSSpinLock (AE 400406, checked by its taker AE 13293 +0xA), which MoveTo, InitHavok and DetachHavok
//      take, when the stepping thread holds it (indoors). H3: outdoors the job thread that queued the exterior step job
//      (AE 18870) holds it until that job ends; the job's world update call (+0x18) records that holder, so F lend it for
//      the whole job. H2: the helper (AE 13293) runs the holder's own take or release inside the listener lock, so it never
//      meets a loan.
//   H1 BSReadWriteLock's takes (AE 68233, 68234): the stepping thread's own take of the lent world lock waits, inside the
//      listener lock, for the loan to end (checked apart: a difference leaves them as they are with one warning).
//   C2 while the byte AE 381120 is 0 (the game runs queued destruction inline, a load-time window), M runs the single-thread
//      step (AE 61410) instead, so a destruction never runs on a worker mid-step (checked apart, as H1).
//   W the contact listener add functions (AE 60844 entity, 61383 world): their first 6 bytes jump to NoteAdd, which logs a
//      listener from a DLL once (a troubleshooting line only; nothing shows in game). It never refuses the install.
//   P1 the iSimType:HAVOK setting's value (AE 370080) = 4, as a Skyrim.ini key would set it. The game's init maps it to
//      simulation type 3 (AE 389099), which every world copies when built; a Skyrim.ini key read later wins. Written
//      to 389099 at kDataLoaded instead, the exterior battle stayed type 2: its world is built before (likely).
//   SB the solver buffer size (AE 389101, 0x400000) = SolverBufferMB MB, read by Havok's memory init (AE 77856) in the
//      game's start-up.
//   BS BackgroundProcessThread's task queue slots (AE 13051 +0x2B4, built by InitTESThread after plugin load): each thread
//      that queues a background task takes a slot per priority for good; there are 10 (VR 16), and the 11th thread to
//      queue (a Havok worker spawning a contact spark, with Workers 2 or more) got none and crashed. Raised to 128; C1 the
//      second queue's (attach-distant-3D tasks, AE 13051 +0x1DC, mov edx,10 on every game, VR 16) too.
//   TM bhkMemorySystem::threadInit (AE 79352 +0x2A): mov r8d,8, every Havok thread's hkThreadMemory free-list cap, = ThreadMemoryCap
//      (8 = stock; not on VR).
// At kDataLoaded (the iNumThreads setting exists from the game's Havok init on):
//   P2 the iNumThreads holder (pointer at AE 409554) +0x10: the worker count the pool is built with at its first step.
// With DriverSplit=1, the driver split's own sites (V, L, B1, B2, P, C1, C2, T, N) are a second check; when one differs
// the split stays off with one log line and the rest installs as without it. ActionsInJobs=1 (A and its two readers)
// is checked the same way.
#define NOMINMAX
#include "SKSE/SKSE.h"
#include "RE/M/Misc.h"

#include <spdlog/sinks/basic_file_sink.h>
#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <immintrin.h>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

extern "C" IMAGE_DOS_HEADER __ImageBase;  // this DLL's own module

namespace {

using namespace std::literals;
using Addr = std::uintptr_t;
constexpr auto kHelp = "the Multithreaded Physics NG page on Nexus Mods";  // where the conflict message box sends users
std::string g_offBox;  // the conflict that switched the mod off, shown in a message box at kDataLoaded

Addr Read(Addr at) { return *reinterpret_cast<const Addr*>(at); }
bool Bytes(Addr at, std::string_view bytes) { return std::memcmp(reinterpret_cast<const void*>(at), bytes.data(), bytes.size()) == 0; }
template <SKSE::stl::nttp::string S>
bool Match(Addr at) { return REL::make_pattern<S>().match(at); }  // hex bytes, ?? any
Addr RipTarget(Addr at, std::size_t length) {  // an instruction of length bytes ending in a rip-relative rel32
    std::int32_t rel;
    std::memcpy(&rel, reinterpret_cast<const void*>(at + length - 4), 4);
    return at + length + rel;
}
bool CallTo(Addr at, Addr target) { return *reinterpret_cast<const std::uint8_t*>(at) == 0xE8 && RipTarget(at, 5) == target; }

// ---- Sites: every game place this mod reads, calls or patches, with its AE Address Library ID plus an offset into
// it, and its offsets from the image base in SE 1.5.97.0 and VR 1.4.15.0. Used only on a game in kGames.
struct Site {
    REL::ID ae;
    std::size_t add, se, vr;
};
Addr At(const Site& s) {
    if (REL::Module::IsVR()) return REL::Offset(s.vr).address();
    return REL::Module::IsSE() ? REL::Offset(s.se).address() : s.ae.address() + s.add;
}
// The games the sites are proven on.
constexpr REL::Version kGames[] = {{1, 4, 15, 0}, {1, 5, 97, 0}, {1, 6, 640, 0}, {1, 6, 1170, 0}, {1, 7, 104, 0}};
constexpr Site kDecodeA{REL::ID(80699), 0x109, 0xE3ABB9, 0xE96E09};     // G6: add r15,r9; call [TlsGetValue]
constexpr Site kDecodeALea{REL::ID(80699), 0x130, 0xE3ABE0, 0xE96E30};  // G6: lea rax,[scratch]; shufps; lea rcx,[rcx+rcx*2]; shl rcx,7
constexpr Site kDecodeB{REL::ID(80720), 0x2B, 0xE3BCFB, 0xE97F4B};      // G6: dec ebx; call [TlsGetValue]; movsxd; lea rax,[scratch] ..
constexpr Site kQueueCall{REL::ID(79368), 0xF9, 0xDF99E4, 0xE4E9E4};    // Q1: call hkJobQueue constructor
constexpr Site kQueueCtor{REL::ID(64220), 0, 0xB19760, 0xB54540};
constexpr Site kRouterCall{REL::ID(80691), 0x61, 0xE3A471, 0xE966C1};  // G1: the worker's call of the memory router init
constexpr Site kRouterInit{REL::ID(57052), 0, 0x9C7970, 0xA024C0};
constexpr Site kThreadMemory{REL::ID(80594), 0, 0xE36610, 0xE92860};  // hkThreadMemory constructor
constexpr Site kLifo{REL::ID(240613), 0, 0x17A6910, 0x1831860};         // S: bhkLifoAllocator vtable
constexpr Site kLifoAlloc{REL::ID(79331), 0, 0xDF96A0, 0xE4E6A0}, kLifoFree{REL::ID(79332), 0, 0xDF96F0, 0xE4E6F0};
constexpr Site kSimType{REL::ID(370080), 0, 0x1DD7C90, 0x1E94F90};     // P1: the iSimType:HAVOK Setting's value
constexpr Site kSimTypeOut{REL::ID(389099), 0, 0x1E08304, 0x1EC829C};  // the Havok simulation type the init chose
constexpr Site kThreads{REL::ID(409554), 0, 0x2F65E78, 0x30BDF58};     // P2: iNumThreads holder pointer
constexpr Site kMemoryManager{REL::ID(400188), 0, 0x1EBD280, 0x1F81900}, kScrapOf{REL::ID(68088), 0, 0xC01800, 0xC3C680};
// The driver split's sites; the offsets inside them are kSplitAe's and kSplitSe's.
constexpr Site kPostStepSlot{REL::ID(232816), 0x10, 0x1741BE8, 0x17CA038};  // V: GraphPhysicsStepListener vtable slot 2
constexpr Site kPostStep{REL::ID(63552), 0, 0xAFAE40, 0xB35C20};            // L; B1, B2: its calls of the driver update
constexpr Site kDriverUpdate{REL::ID(63563), 0, 0xAEBBF0, 0xB26750};        // P; C2: its bone write
constexpr Site kLockedPose{REL::ID(63581), 0, 0xAED1B0, 0xB27D10};          // the update's path for a driver with +0x238 null
constexpr Site kRootDelta{REL::ID(63569), 0, 0xAEC6E0, 0xB27240};           // C1: its root move event
constexpr Site kSendEvent{REL::ID(63783), 0, 0xAFB4F0, 0xB362D0}, kSetBones{REL::ID(63856), 0, 0xB01480, 0xB3C260};
constexpr Site kThreadSink{REL::ID(79336), 0, 0xDF8BF0, 0xE4DBF0};          // T: Havok thread memory init (HavokThreadMemorySink)
constexpr Site kThreadName{REL::ID(411641), 0, 0x302E250, 0x31883B0};       // N: the BSFixedString thread name it is given
// ActionsInJobs: A at the multithreaded step's call of its begin, and the two readers of the
// world's single-thread-actions byte: the stepping thread's actions pass and the integrate job.
constexpr Site kMtStep{REL::ID(61417), 0, 0xA7C990, 0xAB7390}, kStepBegin{REL::ID(61418), 0, 0xA7CA00, 0xAB7400};  // A +0x1B; VR: M's target
constexpr Site kActionsSt{REL::ID(80478), 0, 0xE2FA20, 0xE84A20}, kActionsMt{REL::ID(81096), 0, 0xE5DA30, 0xEB9C80};
constexpr Site kSolverBuffer{REL::ID(389101), 0, 0x1E08578, 0x1EC82A4};  // SB: the size Havok's memory init (AE 77856 +0x45) reads
constexpr Site kMemCap{REL::ID(79352), 0x2A, 0xDF93D7, 0};  // TM: bhkMemorySystem::threadInit's mov r8d,8 = hkThreadMemory's free-list cap (no VR site)
// BS: AE lea r8d,[rdx+4] (rdx = 6 priorities) is the slot count; on 1.5.97 and VR the thread's constructor gets it in mov edx,10 (VR 16).
// kBackground holds the thread at +0xB0, whose priority queue (+0x70, VR +0x78) has its queues at +8 and their count at +0x10.
constexpr Site kSlots{REL::ID(13051), 0x2B4, 0x14751E, 0x157F4F}, kBackground{REL::ID(400332), 0, 0x1EBEB48, 0x1F83228};
constexpr Site kSlots2{REL::ID(13051), 0x1DC, 0x1474C5, 0x157EF5};  // C1: the second queue's mov edx,10 (VR 16) on every game
// M: the spin lock the physics update holds (1.6.1170 020F7628), checked by the lea rcx,[it] of its lock helper (MoveTo, InitHavok, DetachHavok).
constexpr Site kSpinLock{REL::ID(400406), 0, 0x1EBF748, 0x1F83E28}, kSpinTaker{REL::ID(13293), 0xA, 0x153060, 0x163AB0};
// H1: BSReadWriteLock's LockForRead and LockForWrite, the takes of every such lock (the world lock's too).
constexpr Site kLockRead{REL::ID(68233), 0, 0xC072D0, 0xC42150}, kLockWrite{REL::ID(68234), 0, 0xC07350, 0xC421D0};
constexpr Site kSpinEntry{REL::ID(13293), 0, 0x153000, 0x163A50};  // H2: the spin lock helper (take or release)
constexpr Site kExtStep{REL::ID(18870), 0x18, 0x25F128, 0x2705D8};  // H3: the exterior step job's call [rax+190h] (world update)
// CL: the js of each listener fire function's compaction (1.5.97: SE IDs 60844 to 60849).
constexpr Site kCompactions[] = {{REL::ID(61706), 0xED, 0xA8A15D, 0xAC4B5D}, {REL::ID(61707), 0xED, 0xA8A2CD, 0xAC4CCD},
                                 {REL::ID(61708), 0xEC, 0xA8A43C, 0xAC4E3C}, {REL::ID(61709), 0xFC, 0xA8A5BC, 0xAC4FBC},
                                 {REL::ID(61710), 0xFC, 0xA8A73C, 0xAC513C}, {REL::ID(61711), 0xFC, 0xA8A8BC, 0xAC52BC}};
// F the contact listener fire functions: the world's contactPoint, collisionAdded, collisionRemoved, then the entity's
// three. M the world update's multithreaded step call. VR beside HIGGS (VR only, no AE or 1.5.97 site): H the world
// update's single-thread step call (HIGGS's pre-step hook replaces it), D the single-thread step (C2 calls it on every game).
constexpr Site kFire[] = {{REL::ID(61771), 0, 0xA8CAB0, 0xAC74B0}, {REL::ID(61772), 0, 0xA8CC10, 0xAC7610}, {REL::ID(61773), 0, 0xA8CD70, 0xAC7770},
                          {REL::ID(61708), 0, 0xA8A350, 0xAC4D50}, {REL::ID(61706), 0, 0xA8A070, 0xAC4A70}, {REL::ID(61707), 0, 0xA8A1E0, 0xAC4BE0}};
// C3: the entity's deprecated contact fires (u16 count at +0x298, as F's), then the world's constraint-listener fires (u32
// count at +0x1E0), which the solver reaches on workers. The constraint-violation fire (61768) runs on S only.
constexpr Site kOtherFire[] = {{REL::ID(61709), 0, 0xA8A4C0, 0xAC4EC0}, {REL::ID(61710), 0, 0xA8A640, 0xAC5040}, {REL::ID(61711), 0, 0xA8A7C0, 0xAC51C0},
                               {REL::ID(61769), 0, 0xA8C7D0, 0xAC71D0}, {REL::ID(61770), 0, 0xA8C940, 0xAC7340}};
constexpr Site kHiggsCall{REL::ID(0), 0, 0, 0xDFB722}, kMtCall{REL::ID(77851), 0x487, 0xDA6807, 0xDFB787}, kStepDelta{REL::ID(61410), 0, 0xA7C7F0, 0xAB71F0};
// C2: the byte QueueUpdateDestructibleObject reads: 0 (a load-time window) runs the queued destruction inline; 1 in every image.
constexpr Site kTasksQueued{REL::ID(381120), 0, 0x1DEF8A0, 0x1EACB28};
constexpr Site kRemoveListener{REL::ID(60845), 0, 0xA6C680, 0xAA7080};  // CL: hkpEntity::RemoveContactListener (SE ID 60095)
// HS: the solver (SE ID 61420), the single-thread step's call of it (HSCF pads there) and the integrate job's call of it.
constexpr Site kSolve{REL::ID(62314), 0, 0xAAA3D0, 0xAE4DD0}, kStepSolve{REL::ID(61809), 0x489, 0xA90049, 0xACAA49}, kJobSolve{REL::ID(81096), 0x76A, 0xE5E19A, 0xEBA3EA};

// ---- Conflicts. The module the code at `at` leads to through at most 3 hops (E9 or E8 rel32, FF 25 or FF 15
// [rip+disp32], mov rax,imm64 then jmp rax or push rax; ret), else 0. owner(at): the module holding at, 0 for the game
// and outside every module (a trampoline: decoded on); read(at, out, n): false unless the memory is committed and readable.
template <class ReadFn, class OwnerFn>
Addr Follow(Addr at, ReadFn read, OwnerFn owner) {
    for (int hop = 0;; ++hop) {
        if (const Addr m = owner(at)) return m;
        std::uint8_t b[12];
        std::int32_t rel;
        if (hop == 3 || !read(at, b, sizeof(b))) return 0;
        std::memcpy(&rel, b + (b[0] == 0xFF ? 2 : 1), 4);
        if (b[0] == 0xE9 || b[0] == 0xE8) at = at + 5 + rel;
        else if (b[0] == 0xFF && (b[1] == 0x25 || b[1] == 0x15)) {
            if (!read(at + 6 + rel, &at, sizeof(at))) return 0;
        } else if (b[0] == 0x48 && b[1] == 0xB8 && ((b[10] == 0xFF && b[11] == 0xE0) || (b[10] == 0x50 && b[11] == 0xC3)))
            std::memcpy(&at, b + 2, sizeof(at));
        else return 0;
    }
}
bool ReadMemory(Addr at, void* out, std::size_t n) {
    constexpr DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    MEMORY_BASIC_INFORMATION m{};
    if (!VirtualQuery(reinterpret_cast<const void*>(at), &m, sizeof(m)) || m.State != MEM_COMMIT || !(m.Protect & readable) ||
        (m.Protect & PAGE_GUARD) || at + n > reinterpret_cast<Addr>(m.BaseAddress) + m.RegionSize)
        return false;
    std::memcpy(out, reinterpret_cast<const void*>(at), n);
    return true;
}
Addr ModuleOf(Addr at) {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(at), &m);
    return m == GetModuleHandleW(nullptr) ? 0 : reinterpret_cast<Addr>(m);
}
std::string ModuleName(Addr at) {  // the file name of the DLL the code at `at` leads to, else ""
    wchar_t path[MAX_PATH]{};
    char name[MAX_PATH]{};
    if (const Addr m = Follow(at, ReadMemory, ModuleOf); m && GetModuleFileNameW(reinterpret_cast<HMODULE>(m), path, MAX_PATH)) {
        const wchar_t* file = std::wcsrchr(path, L'\\');
        WideCharToMultiByte(CP_UTF8, 0, file ? file + 1 : path, -1, name, MAX_PATH - 1, nullptr, nullptr);
    }
    return name;
}
// "AE <id>+0x<off>", "1.5.97 offset 0x<off>" or "1.4.15 offset 0x<off>": where a site is on this game.
std::string Where(const Site& s, std::ptrdiff_t off = 0) {
    return REL::Module::IsVR()   ? std::format("1.4.15 offset 0x{:X}", s.vr + off)
           : REL::Module::IsSE() ? std::format("1.5.97 offset 0x{:X}", s.se + off)
                                 : std::format("AE {}+0x{:X}", s.ae.id(), s.add + off);
}
// A run of checks' first difference: its part, its site + off, and whether a pointer is kept there (else code).
struct Diff {
    const char* part = nullptr;
    const Site* site = nullptr;
    std::ptrdiff_t off = 0;
    bool pointer = false;
    void Check(bool same, const char* name, const Site& s, std::ptrdiff_t o = 0, bool p = false) {
        if (!part && !same) part = name, site = &s, off = o, pointer = p;
    }
    std::string Blame() const {  // the file name of the DLL the code or pointer there now leads to, else ""
        Addr to = At(*site) + off;
        return pointer && !ReadMemory(to, &to, sizeof(to)) ? "" : ModuleName(to);
    }
    std::string Said() const {  // "<part> (AE <id>+0x<off>). Changed by: <Name.dll>", or unknown code and the bytes there
        auto by = Blame();
        if (std::uint8_t now[8]{}; by.empty() && ReadMemory(At(*site) + off, now, sizeof(now))) {
            by = "unknown code (bytes now:";
            for (const auto b : now) by += std::format(" {:02X}", b);
            by += ')';
        }
        return std::format("{} ({}). Changed by: {}", part, Where(*site, off), by);
    }
};

// Thunks and the scratch table live within 2 GB of the game's code; SKSE's shared trampoline is not used.
SKSE::Trampoline g_code{"MultithreadedPhysicsNG"};

// ---- G6: one triangle scratch slot per OS thread. C4: a thread claims the first free slot and gives it back when it
// exits; only past 127 live threads do they share the last slot, as all game threads share slot 0 in the game.
constexpr int kScratchSlots = 128;
constexpr std::size_t kScratchSlot = 0x180;
std::atomic<bool> g_slotUsed[kScratchSlots];
struct ScratchGuard {
    int i = -1;
    ~ScratchGuard() {
        if (i >= 0) g_slotUsed[i].store(false, std::memory_order_release);
    }
};
thread_local ScratchGuard t_scratch;

void* ScratchSlot(DWORD) {  // replaces TlsGetValue(hkThreadNumber)
    if (t_scratch.i < 0) {
        t_scratch.i = kScratchSlots - 1;  // all taken: shared, as before
        for (int i = 0; i < kScratchSlots - 1; ++i)
            if (bool f = false; g_slotUsed[i].compare_exchange_strong(f, true)) {
                t_scratch.i = i;
                break;
            }
    }
    return reinterpret_cast<void*>(static_cast<std::intptr_t>(t_scratch.i));
}

// ---- Q1: the queue's cinfo leaves noSpu (+4) 0, which shifts every queue index by 20 past the queue's room. Set
// noSpu 1 and numCpuThreads (+0xC) 12: the stepping thread and up to 11 workers.
using QueueFn = void* (*)(std::uint8_t*, std::uint8_t*);
QueueFn g_queue = nullptr;

void* Queue(std::uint8_t* queue, std::uint8_t* cinfo) {
    cinfo[4] = 1;
    *reinterpret_cast<std::int32_t*>(cinfo + 0xC) = 12;
    return g_queue(queue, cinfo);
}

// ---- G1: the router init leaves router+0x70, the thread's block cache, as stack garbage. The worker gets its own
// hkThreadMemory (built by AE 80594, 0x1B8 bytes) as the game builds one for its own threads; the worker's thread init
// then sets its source and limit, and its exit flushes it. Static storage outlives that flush. The pool is built once,
// with at most 11 workers, so the 32 slots never run out; past them +0x70 would stay 0, the state that breaks Havok's
// free lists (unreachable).
using RouterFn = Addr (*)(Addr);
RouterFn g_router = nullptr;
struct alignas(16) CacheSlot {
    std::uint8_t bytes[0x1B8];
};
CacheSlot g_caches[32];
std::atomic<int> g_cachesUsed{0};

Addr Router(Addr router) {
    const auto result = g_router(router);
    auto& cache = *reinterpret_cast<Addr*>(router + 0x70);
    cache = 0;
    if (const int n = g_cachesUsed.fetch_add(1); n < static_cast<int>(std::size(g_caches))) {
        reinterpret_cast<void* (*)(void*)>(At(kThreadMemory))(g_caches[n].bytes);
        cache = reinterpret_cast<Addr>(g_caches[n].bytes);
    }
    return result;
}

// ---- S: bhkLifoAllocator, Havok's temp allocator, allocates from and frees to the calling thread's ScrapHeap, whose
// free drops a pointer outside its own heap: a buffer one job allocates and a job on another thread frees leaks until
// the 64 MB heap is full. A foreign free is pushed on its owner's stack (the link in the block's first 8 bytes, every
// block being at least 0x10); the owner frees its stack through the stock free at its next allocation. Owners are
// registered on their first call (range heap+0x48..+0x50, fixed after the heap's constructor) and found by the range's
// start, so a new thread whose heap reuses a dead thread's range takes its old slot back with an empty stack.
using LifoAllocFn = void* (*)(void*, int);
using LifoFreeFn = void (*)(void*, void*, int);
using ScrapOfFn = Addr (*)(Addr, const void*);
LifoAllocFn g_lifoAlloc = nullptr;
LifoFreeFn g_lifoFree = nullptr;
ScrapOfFn g_scrapOf = nullptr;  // MemoryManager::GetThreadScrapHeap (AE 68088)
Addr g_mm = 0;                  // MemoryManager (AE 400188)
struct Owner {
    std::atomic<Addr> head{0}, lo{0}, hi{0};  // lo != 0: registered
};
constexpr int kOwners = 256;
Owner g_owners[kOwners];
std::atomic<int> g_registered{0};
thread_local Owner* t_owner = nullptr;
thread_local Owner t_unlisted;  // a thread past the table: its own frees still recognised, never pushed to

bool Within(const Owner& o, Addr p) {  // as ScrapHeap's free: base <= p <= end
    return p >= o.lo.load(std::memory_order_relaxed) && p <= o.hi.load(std::memory_order_relaxed);
}
int Registered() { return std::min(g_registered.load(std::memory_order_acquire), kOwners); }

Owner* Mine() {
    if (auto* o = t_owner) return o;
    const auto heap = g_scrapOf(g_mm, nullptr);
    const auto lo = Read(heap + 0x48);
    Owner* o = nullptr;
    for (int i = 0, n = Registered(); i < n && !o; ++i)
        if (g_owners[i].lo.load(std::memory_order_acquire) == lo) o = &g_owners[i];
    if (o) o->head.store(0, std::memory_order_relaxed);
    else if (const int i = g_registered.fetch_add(1); i < kOwners) o = &g_owners[i];
    else o = &t_unlisted;
    o->hi.store(Read(heap + 0x50), std::memory_order_relaxed);
    o->lo.store(lo, std::memory_order_release);
    return t_owner = o;
}

void LifoFree(void* self, void* ptr, int size) {
    const auto p = reinterpret_cast<Addr>(ptr);
    if (!p || Within(*Mine(), p)) return g_lifoFree(self, ptr, size);
    Owner* owner = nullptr;
    for (int i = 0, n = Registered(); i < n && !owner; ++i)
        if (g_owners[i].lo.load(std::memory_order_acquire) && Within(g_owners[i], p)) owner = &g_owners[i];
    if (!owner) return g_lifoFree(self, ptr, size);  // no registered heap holds it: the stock drop
    auto head = owner->head.load(std::memory_order_relaxed);
    do *static_cast<Addr*>(ptr) = head;
    while (!owner->head.compare_exchange_weak(head, p, std::memory_order_release, std::memory_order_relaxed));
}

void* LifoAlloc(void* self, int size) {
    if (auto* me = Mine(); me->head.load(std::memory_order_relaxed))
        for (auto p = me->head.exchange(0, std::memory_order_acquire); p;) {
            const auto next = Read(p);
            g_lifoFree(self, reinterpret_cast<void*>(p), 0);
            p = next;
        }
    return g_lifoAlloc(self, size);
}

// ---- P3 and G3: listener callbacks run on Havok workers change unlocked shared state: the contact listener's array,
// the acoustic listener's hash map, the trap listener's list. One reentrant lock, held only around the original call
// (as the M4d build's CallbackLock=1, which ran live). Every slot takes integer arguments only.
using ListenerFn = Addr (*)(Addr, Addr, Addr, Addr);
CRITICAL_SECTION g_listenerLock;
ListenerFn g_listener[16];  // 0-4 the slots below; 5-10 the fire functions F; 11-15 C3's
struct WorldLock { volatile LONG owner, count; };  // BSReadWriteLock (bhkWorld + 0xC598 is the world lock) and BSSpinLock
std::atomic<WorldLock*> g_lent{};  // the world lock the stepping thread holds while M runs, else null
WorldLock* g_spin = nullptr;       // kSpinLock, once checked
std::atomic<LONG> g_spinHolder{};  // H2: the stepping thread's own hold while M runs; H3: the exterior step job's holder; else 0
#define MT_NAME "Multithreaded Physics NG 1.1.4"  // the name and version every log line starts with (adjacent literals join)
// The ini's three log switches, read once at load: the install, OFF and setting lines; the callback detector's lines (0 = its hooks are
// not installed); the lock's cost line (0 = the counters below are not kept).
bool g_logStartup = true, g_logCallbacks = true, g_logLock = false;
// The lock's cost, under the lock: calls, calls that waited and their wait, logged as one line per 10 s with calls.
std::uint64_t g_calls, g_waits;
std::chrono::steady_clock::duration g_waited{};
std::chrono::steady_clock::time_point g_window = std::chrono::steady_clock::now();

void EnterCounted() {  // LogLockWait=1
    using clock = std::chrono::steady_clock;
    if (!TryEnterCriticalSection(&g_listenerLock)) {
        const auto t = clock::now();
        EnterCriticalSection(&g_listenerLock);
        g_waited += clock::now() - t, ++g_waits;
    }
    ++g_calls;
    if (const auto now = clock::now(); now - g_window >= std::chrono::seconds(10)) {
        SKSE::log::info("listener lock: {} calls, {} waited, {:.2f} ms waiting in {:.1f} s", g_calls, g_waits,
                        std::chrono::duration<double, std::milli>(g_waited).count(), std::chrono::duration<double>(now - g_window).count());
        g_calls = g_waits = 0, g_waited = {}, g_window = now;
    }
}

template <int I>
Addr Locked(Addr a, Addr b, Addr c, Addr d) {
    if (g_logLock) EnterCounted();
    else EnterCriticalSection(&g_listenerLock);
    const auto lock = g_lent.load();
    const auto tid = static_cast<LONG>(GetCurrentThreadId());
    const LONG was = lock && lock->owner != tid ? InterlockedExchange(&lock->owner, tid) : 0;
    const LONG holder = g_spinHolder.load();
    const LONG spinWas = holder && holder != tid && g_spin->owner == holder ? InterlockedExchange(&g_spin->owner, tid) : 0;
    const auto result = g_listener[I](a, b, c, d);
    if (spinWas) InterlockedExchange(&g_spin->owner, spinWas);
    if (was) InterlockedExchange(&lock->owner, was);
    LeaveCriticalSection(&g_listenerLock);
    return result;
}

struct ListenerSlot {
    Site table;
    std::size_t offset;
    Site fn;
    ListenerFn wrapper;
};
const ListenerSlot kListeners[] = {
    {{REL::ID(196248), 0, 0x15A7908, 0x161EAA8}, 0x00, {REL::ID(25816), 0, 0x39C690, 0x3ABF10}, &Locked<0>},  // P3 FOCollisionListener contactPointCallback
    {{REL::ID(196126), 0, 0x15A50D0, 0x161C270}, 0x38, {REL::ID(25677), 0, 0x396B00, 0x3A6380}, &Locked<1>},  // G3 acoustic listener slot 7
    {{REL::ID(196126), 0, 0x15A50D0, 0x161C270}, 0x40, {REL::ID(25678), 0, 0x396C40, 0x3A64C0}, &Locked<2>},  //    slot 8
    {{REL::ID(196406), 0, 0x15A9270, 0x1620460}, 0x38, {REL::ID(26067), 0, 0x3A82B0, 0x3B7E20}, &Locked<3>},  // G3 trap listener slot 7
    {{REL::ID(196406), 0, 0x15A9270, 0x1620460}, 0x40, {REL::ID(26068), 0, 0x3A8390, 0x3B7F00}, &Locked<4>},  //    slot 8
};

// ---- H1: while a worker holds the world lock on loan, its owner is the worker, so the stepping thread's own take of it
// would wait on its own write hold for ever. That take runs inside the listener lock, where no loan is out and the
// stepping thread is the owner again: a re-entrant take. Only the stepping thread does so: another thread would wait on
// the write bit holding the listener lock, and the step with it. Releases need nothing (no owner check).
using TakeFn = void (*)(WorldLock*);
Addr g_take[2];                 // 0 LockForRead, 1 LockForWrite (originals)
std::atomic<LONG> g_stepper{};  // the thread running M, else 0
template <int I>
void LentTake(WorldLock* lock) {
    if (lock != g_lent.load(std::memory_order_relaxed) || g_stepper.load(std::memory_order_relaxed) != static_cast<LONG>(GetCurrentThreadId()))
        return reinterpret_cast<TakeFn>(g_take[I])(lock);
    EnterCriticalSection(&g_listenerLock);
    reinterpret_cast<TakeFn>(g_take[I])(lock);
    LeaveCriticalSection(&g_listenerLock);
}
// ---- H2: the same for the spin lock: the holder's own take or release in the helper during a loan would spin on its own
// hold, or skip the release (owner not this thread) and leak the count. It runs inside the listener lock, as the owner.
// The lock is held for the call only: across a nested section, a worker waiting for it to fire would deadlock.
using SpinFn = Addr (*)(Addr, char);  // helper 13293: (unused, take)
Addr g_spinTake;
Addr SpinTake(Addr x, char take) {
    if (g_spinHolder.load(std::memory_order_relaxed) != static_cast<LONG>(GetCurrentThreadId())) return reinterpret_cast<SpinFn>(g_spinTake)(x, take);
    EnterCriticalSection(&g_listenerLock);
    const auto r = reinterpret_cast<SpinFn>(g_spinTake)(x, take);
    LeaveCriticalSection(&g_listenerLock);
    return r;
}

// ---- TM: the memory lever. TM raises the free-list cap of every Havok thread's hkThreadMemory (+0x10; stock 8), so
// fewer blocks pass through the one critical section of the shared bhkThreadMemorySource (hkThreadMemory +8, its lock at
// +0x10). A worker's thread init sets its cap and source after the router
// init (G1) returns, so it is read on the stepping thread's step calls, never in Router.
int g_memCap = 8, g_capNow = 8;  // the ini, 8 to 64; g_capNow what threadInit now holds (8 = stock)
int g_levSteps = 0;              // multithreaded steps so far, up to the proof line

void MemoryLevers() {
    if (g_levSteps > 300) return;
    const auto used = std::min<int>(g_cachesUsed.load(), static_cast<int>(std::size(g_caches)));
    if (++g_levSteps != 300 || !g_logStartup) return;  // the proof: the cap on the pool workers and on this thread
    int have = 0;
    for (int i = 0; i < used; ++i) have += *reinterpret_cast<const std::uint32_t*>(g_caches[i].bytes + 0x10) == static_cast<std::uint32_t>(g_capNow);
    std::string stepping = "unread";  // AE only: the router's thread cache
    if (REL::Module::IsAE())
        if (const auto router = reinterpret_cast<Addr>(TlsGetValue(*reinterpret_cast<const DWORD*>(REL::ID(407383).address()))); router)
            if (const auto cache = Read(router + 0x70)) stepping = std::to_string(*reinterpret_cast<const std::uint32_t*>(cache + 0x10));
    SKSE::log::info(MT_NAME ": thread memory cap {}: {} of {} pool workers, stepping thread {}", g_capNow, have, used, stepping);
}

// ---- VR beside HIGGS. Type 3 skips H, where HIGGS runs its pre-step and post-step work (and PLANCK's pre-step
// callbacks) around the single-thread step D. MtStep, at M, calls whatever H leads to now; the call that reaches D from
// there runs the game's multithreaded step with the queue, pool and dt the game loaded, so the order is the
// single-threaded one. F take g_listenerLock, HIGGS's and PLANCK's listeners too, and lend the world lock: while M runs
// (RunMt, every game), the listener runs as its owner, as in the single-threaded step (Precision's character controller
// callback read-locks it on 1.5.97).
using StepFn = int (*)(Addr world, float dt);
using MtStepFn = int (*)(Addr world, Addr queue, Addr pool, float dt);
struct MtArgs {
    Addr world, queue, pool;
};
thread_local MtArgs tl_mt{};
StepFn g_stepOriginal;
MtStepFn g_mtStep;
// C2: while the game runs queued destruction inline, a destruction caused on a worker (re-entrant under the lent world
// lock) would change the world while the other workers step. M runs the single-thread step then: every listener on S.
StepFn g_stepSt;                              // D (on VR its detour's stub)
const std::uint8_t* g_tasksQueued = nullptr;  // kTasksQueued, once checked

int RunMt(Addr world, Addr queue, Addr pool, float dt) {  // world: the hkpWorld; +0x430 its bhkWorld
    if (g_tasksQueued && !*g_tasksQueued) return g_stepSt(world, dt);  // C2
    MemoryLevers();
    const auto tid = static_cast<LONG>(GetCurrentThreadId());
    const auto bhk = *reinterpret_cast<Addr*>(world + 0x430);
    const auto lock = bhk ? reinterpret_cast<WorldLock*>(bhk + 0xC598) : nullptr;
    g_lent = lock && lock->owner == tid ? lock : nullptr;
    g_stepper = tid;
    const LONG spinWas = g_spinHolder;  // H3: the exterior step job's holder, else 0
    if (g_spin && g_spin->owner == tid) g_spinHolder = tid;  // H2: the stepping thread's own hold
    const auto result = g_mtStep(world, queue, pool, dt);
    g_spinHolder = spinWas, g_lent = nullptr, g_stepper = 0;
    return result;
}
// H3: the exterior step job (AE 18870) runs only while the job thread that queued it holds kSpinLock (taken before the
// queue, released after JobList::Finish, which waits for this job), so F lend it for the whole world update.
Addr ExtStep(Addr world, Addr arg) {
    g_spinHolder = g_spin->owner;
    const auto r = reinterpret_cast<Addr (*)(Addr, Addr)>((*reinterpret_cast<Addr**>(world))[0x190 / 8])(world, arg);
    EnterCriticalSection(&g_listenerLock);  // H3/P3: a loan still out (a listener fired off this job) returns before the job ends
    g_spinHolder = 0;
    LeaveCriticalSection(&g_listenerLock);
    return r;
}
int MtStep(Addr world, Addr queue, Addr pool, float dt) {
    const auto pre = RipTarget(At(kHiggsCall), 5);
    tl_mt = {world, queue, pool};
    const auto result = reinterpret_cast<StepFn>(pre)(world, dt);
    tl_mt = {};  // a hook that did not call D leaves its own step run, as under type 1
    return result;
}
int StepDeltaTime(Addr world, float dt) {
    if (tl_mt.world != world) return g_stepOriginal(world, dt);
    const auto a = std::exchange(tl_mt, {});
    return RunMt(world, a.queue, a.pool, dt);
}
template <int I, std::size_t Off, class N>
Addr LockedIf(Addr a, Addr b, Addr c, Addr d) {  // a listener list (count N at a + Off) grows only outside the step
    return *reinterpret_cast<const N*>(a + Off) ? Locked<I>(a, b, c, d) : g_listener[I](a, b, c, d);
}
// fn's first 6 bytes (whole instructions, none rip-relative) become a jump to `to`; returns a stub running them, then fn + 6.
// `out`, when given, gets the stub before the jump is written (fn may run on other threads meanwhile).
Addr Detour(Addr fn, Addr to, Addr* out = nullptr) {
    std::uint8_t stub[20] = {};
    std::memcpy(stub, reinterpret_cast<const void*>(fn), 6);
    stub[6] = 0xFF, stub[7] = 0x25;  // jmp [rip]
    const Addr next = fn + 6;
    std::memcpy(stub + 12, &next, sizeof(next));
    const auto at = reinterpret_cast<Addr>(std::memcpy(g_code.allocate(sizeof(stub)), stub, sizeof(stub)));
    if (out) *out = at;
    g_code.write_branch<6>(fn, to);
    return at;
}

int g_workers = 2, g_simWas = 0;

// ---- The driver split. The ragdoll post-step (V, AE 63552) runs each ragdoll driver's update (AE 63563) in turn
// under the listener's lock; an update computes the pose, sends the root's move (C1, AE 63783) and writes the bones
// (C2, AE 63856). With DriverSplit=1 the first update call of a post-step (B1 or B2) computes every driver's pose at
// once, on the pool and the stepping thread, with the event and bones recorded; then each update call, in the game's
// order, sends its driver's recorded event and bones and returns to the game, which releases the driver. A driver
// whose update takes the locked path (+0x238 null, AE 63581: it read-locks the world this thread write-locks) runs
// there serially. A pool thread gets the game's Havok thread memory (T, AE 79336, named N) and its own 32 KB scratch,
// and runs a batch's jobs with the stepping thread's MXCSR.
using DriverFn = void (*)(Addr, void*);
using EventFn = Addr (*)(Addr, const void*);
using BonesFn = void (*)(Addr, Addr, std::uint32_t);
using SinkFn = void* (*)(void*, Addr, std::uint32_t, char, std::uint32_t);
ListenerFn g_postStep = nullptr;
DriverFn g_update = nullptr;
EventFn g_event = nullptr;
BonesFn g_bones = nullptr;
bool g_driverSplit = false;        // the ini; cleared when a split site differs
std::atomic<bool> g_split{false};  // the pool runs (from kDataLoaded)

struct Out {  // what one update sends to the game, recorded instead
    bool ran, hasEvent, hasBones;
    Addr source, dst, src;
    std::uint32_t count;
    std::byte event[0x34];
};
struct Job {
    Addr driver;
    Out out;
};

alignas(16) std::byte g_sinks[11][0x260];
alignas(16) std::byte g_scratch[12][0x8000];  // [0]: the stepping thread's
HANDLE g_wake = nullptr;
std::atomic<std::uint64_t> g_ticket{0};  // generation << 32 | next job index
std::atomic<std::uint32_t> g_n{0}, g_done{0}, g_csr{0};
std::vector<Job> g_jobs;
std::uint32_t g_gen = 0;
std::size_t g_cursor = 0;
std::atomic_flag g_busy;
enum class State { Off, Pending, Tail };
thread_local State tl_state = State::Off;
thread_local Addr tl_listener = 0;
thread_local Out* tl_record = nullptr;

// One driver's update on any thread, its event and bones recorded; a driver on the locked path is left (ran false).
void Pose(Job& job, void* scratch) {
    job.out = {};
    const auto d = job.driver;
    if (!Read(d + 0x238)) return;
    tl_record = &job.out;
    g_update(d, scratch);
    tl_record = nullptr;
    job.out.ran = true;
}

Addr EventCall(Addr source, const void* event) {  // C1
    auto* o = tl_record;
    if (!o) return g_event(source, event);
    o->source = source, o->hasEvent = true;
    std::memcpy(o->event, event, sizeof(o->event));
    return 0;  // unused by the caller
}
void BonesCall(Addr dst, Addr src, std::uint32_t count) {  // C2
    auto* o = tl_record;
    if (!o) return g_bones(dst, src, count);
    o->dst = dst, o->src = src, o->count = count, o->hasBones = true;
}
// Sends the event and writes the bones.
void Replay(const Out& o) {
    if (o.hasEvent) g_event(o.source, o.event);
    if (o.hasBones) g_bones(o.dst, o.src, o.count);
}

// Claims and runs jobs of generation gen until none is left.
void Claim(std::uint32_t gen, std::size_t slot) {
    for (auto t = g_ticket.load(std::memory_order_acquire);
         t >> 32 == gen && static_cast<std::uint32_t>(t) < g_n.load(std::memory_order_acquire);)
        if (g_ticket.compare_exchange_weak(t, t + 1, std::memory_order_acquire)) {
            Pose(g_jobs[static_cast<std::uint32_t>(t)], g_scratch[slot]);
            g_done.fetch_add(1, std::memory_order_release);
            t = g_ticket.load(std::memory_order_acquire);
        }
}

DWORD WINAPI PoolThread(void* param) {
    const auto slot = reinterpret_cast<std::size_t>(param);
    reinterpret_cast<SinkFn>(At(kThreadSink))(g_sinks[slot - 1], At(kThreadName), 0x5000, 0, 3);
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        const auto gen = static_cast<std::uint32_t>(g_ticket.load(std::memory_order_acquire) >> 32);
        const auto own = _mm_getcsr();
        _mm_setcsr(g_csr.load(std::memory_order_relaxed));
        Claim(gen, slot);
        _mm_setcsr(own);
    }
}

// Every job of the next generation once, on the pool and this thread. The ticket is closed at the end, so a late pool
// thread cannot claim from the next batch while it is being built.
void Batch() {
    ++g_gen;
    const auto n = static_cast<std::uint32_t>(g_jobs.size());
    g_n.store(n, std::memory_order_release);  // a thread that reads n then fails its claim on the closed ticket
    g_done.store(0, std::memory_order_relaxed);
    g_csr.store(_mm_getcsr(), std::memory_order_relaxed);
    g_ticket.store(std::uint64_t{g_gen} << 32, std::memory_order_release);
    if (const auto w = std::min<std::uint32_t>(g_workers, n - 1)) ReleaseSemaphore(g_wake, w, nullptr);
    Claim(g_gen, 0);
    for (int spin = 0; g_done.load(std::memory_order_acquire) != n; ++spin)
        if (spin < 64) _mm_pause();
        else SwitchToThread();
    g_ticket.store(std::uint64_t{g_gen} << 32 | 0xFFFFFFFF, std::memory_order_relaxed);
}

// B1, B2: the post-step's call of the driver update.
void DriverCall(Addr driver, void* scratch) {
    if (tl_state == State::Pending) {  // the first: every driver's pose, under the post-step's lock
        const auto l = tl_listener;
        g_jobs.clear();
        for (std::uint32_t i = 0, n = *reinterpret_cast<const std::uint32_t*>(l + 0x10); i < n; ++i) g_jobs.push_back({Read(l + 0x18 + 8 * i)});
        for (std::uint32_t j = 0, n = *reinterpret_cast<const std::uint32_t*>(l + 0x118); j < n; ++j)
            g_jobs.push_back({Read(Read(l + 0x108) + 8 * j)});
        Batch();
        g_cursor = 0;
        tl_state = State::Tail;
    }
    if (tl_state == State::Tail && g_cursor < g_jobs.size() && g_jobs[g_cursor].driver == driver) {
        auto& job = g_jobs[g_cursor++];
        if (job.out.ran) return Replay(job.out);
    }
    g_update(driver, scratch);  // the locked path, a driver added since the batch, or the split not running here
}

// V: the post-step. Stock runs unchanged; its update calls go through DriverCall.
Addr PostStep(Addr listener, Addr a2, Addr a3, Addr a4) {
    if (!g_split.load(std::memory_order_relaxed) || g_busy.test_and_set(std::memory_order_acquire)) return g_postStep(listener, a2, a3, a4);
    tl_listener = listener, tl_state = State::Pending;
    const auto result = g_postStep(listener, a2, a3, a4);
    tl_listener = 0, tl_state = State::Off;
    g_busy.clear(std::memory_order_release);
    return result;
}

// The split's code inside its sites: AE's build, and 1.5.97's, which VR shares (other registers and instruction order,
// the same meaning). A block that ends with E8 is a call's; the call is at its last byte.
struct Code {
    std::ptrdiff_t at;
    std::string_view bytes;
    std::ptrdiff_t call() const { return at + static_cast<std::ptrdiff_t>(bytes.size()) - 1; }
};
struct SplitCode {
    Code count, count2, loop1, loop2;  // L: the two driver counts, B1 and B2
    Code test;                         // P: the +0x238 test
    std::ptrdiff_t locked;             // P: its call of the locked path
    Code bones, event, sink;           // C2 in P, C1 in AE 63569, T's first bytes
    std::ptrdiff_t memory, router;     // T: its calls of the hkThreadMemory ctor and the router init
};
// cmp [rdi+10h],0 .. mov eax,[rdi+118h] .. mov eax,ebx; lea rsi,[rdi+rax*8]; mov rdx,rbp; mov rcx,[rsi+18h]; call
// .. mov rax,[rdi+108h]; mov rdx,rbp; mov rcx,[rbx+rax]; call | cmp [rsi+238h],rbx .. movzx r8d,bp; lea rdx,[rsi+160h];
// mov rcx,rax; call | movss [rbp+3Ch],xmm14; movss [rbp+40h],xmm15; movups [rbp+18h],xmm11; mov [rbp+38h],eax;
// movups [rbp+28h],xmm12; call | mov [rsp+8],rcx; push rbp; push rsi; push rdi
constexpr SplitCode kSplitAe{{0x43, "\x83\x7F\x10\x00"sv}, {0x9F, "\x8B\x87\x18\x01\x00\x00"sv},
                             {0x60, "\x8B\xC3\x48\x8D\x34\xC7\x48\x8B\xD5\x48\x8B\x4E\x18\xE8"sv},
                             {0xB0, "\x48\x8B\x87\x08\x01\x00\x00\x48\x8B\xD5\x48\x8B\x0C\x03\xE8"sv},
                             {0x6E, "\x48\x39\x9E\x38\x02\x00\x00"sv}, 0x25E,
                             {0x277, "\x44\x0F\xB7\xC5\x48\x8D\x96\x60\x01\x00\x00\x48\x8B\xC8\xE8"sv},
                             {0x6A0, "\xF3\x44\x0F\x11\x75\x3C\xF3\x44\x0F\x11\x7D\x40\x44\x0F\x11\x5D\x18\x89\x45\x38\x44\x0F\x11\x65\x28\xE8"sv},
                             {0, "\x48\x89\x4C\x24\x08\x55\x56\x57"sv}, 0x3C, 0x49};
// mov eax,[rsi+10h]; test eax,eax .. mov eax,[rsi+118h] .. mov eax,edi; lea rbx,[rsi+rax*8]; mov rdx,r14; mov rcx,[rbx+18h];
// call .. mov rax,[rsi+108h]; mov rdx,r14; mov rcx,[rdi+rax]; call | as AE | mov [rbp-30h],ecx; lea rdx,[rbp-50h];
// lea rcx,[rdi+10h]; movss [rbp-2Ch],xmm6; movss [rbp-28h],xmm7; movss [rbp-24h],xmm8; movss [rbp-20h],xmm1;
// movups [rbp-50h],xmm2; movups [rbp-40h],xmm0; call | mov [rsp+8],rcx; push r14; sub rsp,30h
constexpr SplitCode kSplitSe{{0x4C, "\x8B\x46\x10\x85\xC0"sv}, {0xB5, "\x8B\x86\x18\x01\x00\x00"sv},
                             {0x70, "\x8B\xC7\x48\x8D\x1C\xC6\x49\x8B\xD6\x48\x8B\x4B\x18\xE8"sv},
                             {0xD0, "\x48\x8B\x86\x08\x01\x00\x00\x49\x8B\xD6\x48\x8B\x0C\x07\xE8"sv},
                             {0x6D, "\x48\x39\x9E\x38\x02\x00\x00"sv}, 0x263,
                             {0x279, "\x44\x0F\xB7\xC5\x48\x8D\x96\x60\x01\x00\x00\x48\x8B\xC8\xE8"sv},
                             {0x218, "\x89\x4D\xD0\x48\x8D\x55\xB0\x48\x8D\x4F\x10\xF3\x0F\x11\x75\xD4\xF3\x0F\x11\x7D\xD8\xF3\x44\x0F\x11\x45\xDC\xF3\x0F\x11\x4D\xE0\x0F\x11\x55\xB0\x0F\x11\x45\xC0\xE8"sv},
                             {0, "\x48\x89\x4C\x24\x08\x41\x56\x48\x83\xEC\x30"sv}, 0x3A, 0x47};

// This game's split code. C1 on 1.7.104: its build of AE 63569 zeroes two more locals before it, so it sits 0x12 later.
SplitCode Split() {
    if (!REL::Module::IsAE()) return kSplitSe;
    auto c = kSplitAe;
    if (REL::Module::get().version() == REL::Version{1, 7, 104, 0}) c.event.at += 0x12;
    return c;
}

// The split's sites; their first difference.
Diff SplitDiffers() {
    const auto c = Split();
    const auto post = At(kPostStep), update = At(kDriverUpdate), delta = At(kRootDelta), sink = At(kThreadSink);
    Diff d;
    d.Check(Read(At(kPostStepSlot)) == post, "the post-step listener vtable", kPostStepSlot, 0, true);
    for (const auto& b : {c.count, c.count2}) d.Check(Bytes(post + b.at, b.bytes), "the ragdoll post-step", kPostStep, b.at);
    for (const auto& b : {c.loop1, c.loop2}) {
        d.Check(Bytes(post + b.at, b.bytes), "the ragdoll post-step", kPostStep, b.at);
        d.Check(CallTo(post + b.call(), update), "the ragdoll post-step", kPostStep, b.call());
    }
    d.Check(Bytes(update + c.test.at, c.test.bytes), "the ragdoll driver update", kDriverUpdate, c.test.at);
    d.Check(CallTo(update + c.locked, At(kLockedPose)), "the ragdoll driver update", kDriverUpdate, c.locked);
    d.Check(Bytes(update + c.bones.at, c.bones.bytes), "the ragdoll driver update", kDriverUpdate, c.bones.at);
    d.Check(CallTo(update + c.bones.call(), At(kSetBones)), "the ragdoll driver update", kDriverUpdate, c.bones.call());
    d.Check(Bytes(delta + c.event.at, c.event.bytes), "the ragdoll root event", kRootDelta, c.event.at);
    d.Check(CallTo(delta + c.event.call(), At(kSendEvent)), "the ragdoll root event", kRootDelta, c.event.call());
    d.Check(Bytes(sink, c.sink.bytes), "the Havok thread memory init", kThreadSink);
    d.Check(CallTo(sink + c.memory, At(kThreadMemory)), "the Havok thread memory init", kThreadSink, c.memory);
    d.Check(CallTo(sink + c.router, At(kRouterInit)), "the Havok thread memory init", kThreadSink, c.router);
    return d;
}

// ---- Actions in the integrate jobs. With hkpWorld+0x120 (processActionsInSingleThread) set, the stepping thread
// applies every active island's actions before the jobs (AE 80478); with it 0, each integrate job applies its own
// island's actions, in the same order, before integrating it (AE 81096). A: 0 at each multithreaded step's begin.
using StepBeginFn = std::uint32_t (*)(Addr, Addr, float);
StepBeginFn g_stepBegin = nullptr;
bool g_actionsInJobs = false;  // the ini; cleared when a site differs
std::uint32_t StepBegin(Addr world, Addr a2, float dt) {
    *reinterpret_cast<std::uint8_t*>(world + 0x120) = 0;
    return g_stepBegin(world, a2, dt);
}

// ---- Solver buffer. An island whose solver estimate passes the buffer stops the game: the stock step retries for
// ever, the multithreaded step's Havok assert ends the process. SB: SolverBufferMB, when the size reads 0x400000.
int g_solverMB = 4;    // the ini, 4 to 128; 4 writes nothing
std::string g_solver;  // the install line's part

// ---- CL: RemoveContactListener's ret jumps here with the entity in rcx and returns to Remove's caller.
void TrimContactListeners(Addr e) {
    std::atomic_thread_fence(std::memory_order_seq_cst);  // Remove's null store before our loads
    auto* size = reinterpret_cast<volatile short*>(e + 0x298);
    for (;;) {
        const auto s = static_cast<std::uint16_t>(*size);
        if (!s || (*reinterpret_cast<void* volatile* volatile*>(e + 0x290))[s - 1]) return;
        _InterlockedCompareExchange16(size, short(s - 1), short(s));
    }
}

// HSCF's listener protection: its jump at +0 of the remove, the rest the game's
bool Hscf(Addr at, std::uint8_t op = 0xE9) { return *reinterpret_cast<const std::uint8_t*>(at) == op && !_stricmp(ModuleName(at).c_str(), "HavokSolverCrashFix.dll"); }
bool Amf(Addr fn) { return !_stricmp(ModuleName(fn).c_str(), "AnimationMotionFix.dll"); }  // its contact point hook, which calls the game's
using RemoveFn = void (*)(Addr, Addr);
RemoveFn g_hscfRemove = nullptr;
void RemoveThenTrim(Addr e, Addr l) { g_hscfRemove(e, l); TrimContactListeners(e); }  // CL beside HSCF

// ---- W: the callback detector, a troubleshooting log only. Each contact listener whose vtable is outside the game image
// is named once per run: its DLL, how it got in, whether F's lock covers it and whether it is on kKnown (tested). At the
// first save load or new game, a slot of the five wrapped ones that another mod replaced after this mod's load is named too.
constexpr auto kEntityAddHead = "\x48\x89\x5C\x24\x08\x57\x48\x83\xEC\x20\x48\x8D\x99\x90\x02\x00\x00"sv,
               kWorldAddHead = "\x48\x89\x5C\x24\x08\x57\x48\x83\xEC\x20\x48\x8D\x99\x58\x02\x00\x00"sv;
constexpr Site kEntityAdd{REL::ID(60844), 0, 0xA6C5E0, 0xAA6FE0}, kWorldAdd{REL::ID(61383), 0, 0xA7AB80, 0xAB5580};  // hkpEntity / hkpWorld::AddContactListener
const std::string kKnown[] = {"Precision.dll", "po3_GrabAndThrow.dll", "ObjectImpactFramework.dll", "GtsPlugin.dll", "ALYSLC.dll", "AnimationMotionFix.dll"};
using AddFn = void (*)(Addr, Addr);
AddFn g_add[2];
std::atomic<bool> g_mt{false};  // simulation type 3 is on: nothing is logged while multithreading is off
Addr g_exe, g_exeSize;          // the game image
std::mutex g_seenLock;
Addr g_seen[16];  // vtables named so far
std::size_t g_seenCount = 0;

void Report(Addr vtable, const char* how, bool covered) {
    if (vtable - g_exe < g_exeSize) return;  // the game's own
    {
        std::lock_guard lock(g_seenLock);
        if (g_seenCount == std::size(g_seen) || std::find(g_seen, g_seen + g_seenCount, vtable) != g_seen + g_seenCount) return;
        g_seen[g_seenCount++] = vtable;
    }
    const auto name = ModuleName(vtable);
    const bool known = std::ranges::any_of(kKnown, [&](const std::string& k) { return !_stricmp(k.c_str(), name.c_str()); });
    SKSE::log::info(MT_NAME ": Havok contact listener from {} ({}): {} the listener lock, {}", name.empty() ? "no DLL"s : name, how,
                    covered ? "under" : "outside", known ? "known" : "unknown");
}
template <int K>
void NoteAdd(Addr owner, Addr listener) {
    if (g_mt && listener) Report(Read(listener), K ? "world add" : "entity add", true);
    g_add[K](owner, listener);
}
void Watch(const Site& site, std::string_view head, int k) {  // a site another mod changed is left alone: this never refuses the install
    if (Bytes(At(site), head)) {
        g_add[k] = reinterpret_cast<AddFn>(Detour(At(site), reinterpret_cast<Addr>(k ? &NoteAdd<1> : &NoteAdd<0>)));
        return;
    }
    Diff d;
    d.Check(false, k ? "the world's contact listener add" : "the entity's contact listener add", site);
    SKSE::log::info(MT_NAME ": callback detector: {}: not watched", d.Said());
}

// ---- Install

// Every site but P2; false (and one log line) when any differs, with nothing written.
bool Install() {
    const auto decodeA = At(kDecodeA), decodeB = At(kDecodeB), queueAt = At(kQueueCall), routerAt = At(kRouterCall);
    const auto lifo = At(kLifo), lifoAlloc = At(kLifoAlloc), simType = At(kSimType);  // a Setting: name at value + 8
    const auto* simName = reinterpret_cast<const char*>(Read(simType + 8));
    Diff d;  // each code check names the instruction a hook would replace
    // add r15,r9; call [TlsGetValue]   ...   lea rax,[scratch]; shufps; lea rcx,[rcx+rcx*2]; shl rcx,7
    d.Check(Match<"4D 03 F9 FF 15 ?? ?? ?? ??">(decodeA), "triangle decoder", kDecodeA, 3);
    d.Check(Match<"48 8D 05 ?? ?? ?? ?? 45 0F C6 C0 00 48 8D 0C 49 48 C1 E1 07">(At(kDecodeALea)), "triangle decoder", kDecodeALea);
    // dec ebx; call [TlsGetValue]   ...   movsxd r8,eax; lea rax,[scratch]; lea rdi,[r8+r8*2]; shl rdi,7
    d.Check(Match<"FF CB FF 15 ?? ?? ?? ??">(decodeB), "triangle decoder", kDecodeB, 2);
    d.Check(Match<"4C 63 C0 48 8D 05 ?? ?? ?? ?? 4B 8D 3C 40 48 C1 E7 07">(decodeB + 8), "triangle decoder", kDecodeB, 0xB);
    // the displacements differ per game; both decoders still use the same import and the same scratch
    d.Check(RipTarget(decodeA + 3, 6) == RipTarget(decodeB + 2, 6), "triangle decoder", kDecodeA, 3);
    d.Check(RipTarget(At(kDecodeALea), 7) == RipTarget(decodeB + 0xB, 7), "triangle decoder", kDecodeALea);
    d.Check(Bytes(queueAt - 8, "\x48\x8D\x54\x24\x28\x48\x8B\xC8"sv), "job queue call", kQueueCall, -8);
    d.Check(CallTo(queueAt, At(kQueueCtor)), "job queue call", kQueueCall);
    d.Check(Bytes(routerAt - 5, "\x48\x8D\x4C\x24\x20"sv), "worker router call", kRouterCall, -5);
    d.Check(CallTo(routerAt, At(kRouterInit)), "worker router call", kRouterCall);
    for (const auto& s : kListeners) {  // P3 also takes Animation Motion Fix's hook (it loaded first)
        const auto now = Read(At(s.table) + s.offset);
        d.Check(now == At(s.fn) || (&s == &kListeners[0] && Amf(now)), "a listener vtable", s.table, s.offset, true);
    }
    d.Check(Read(lifo + 8) == At(kLifoAlloc), "the Havok temp allocator vtable", kLifo, 8, true);
    d.Check(Read(lifo + 0x10) == At(kLifoFree), "the Havok temp allocator vtable", kLifo, 0x10, true);
    // lea rcx,[MemoryManager]; call GetThreadScrapHeap
    d.Check(Bytes(lifoAlloc + 0x27, "\x48\x8D\x0D"sv) && RipTarget(lifoAlloc + 0x27, 7) == At(kMemoryManager), "the Havok temp allocator", kLifoAlloc, 0x27);
    d.Check(CallTo(lifoAlloc + 0x2E, At(kScrapOf)), "the Havok temp allocator", kLifoAlloc, 0x2E);
    d.Check(Bytes(At(kThreadMemory), "\x40\x53\x48\x83\xEC\x20\x48\x8D\x05"sv), "the hkThreadMemory constructor", kThreadMemory);
    d.Check(simName && !std::strcmp(simName, "iSimType:HAVOK"), "the iSimType:HAVOK setting", kSimType, 8, true);
    for (const auto& s : kCompactions) {  // mov rsi,[rsp+38h]; js to add rsp,20h; pop rbx; ret
        const auto at = At(s);
        d.Check(Bytes(at - 5, "\x48\x8B\x74\x24\x38\x78"sv) && Bytes(at + 2 + *reinterpret_cast<const std::int8_t*>(at + 1), "\x48\x83\xC4\x20\x5B\xC3"sv),
                "a contact listener list", s, -5);
    }
    // the whole function (r11 = this to its ret at +0x4A) and the 4 bytes of padding the jump covers
    constexpr auto kRemoveBytes = "\x4C\x8B\xD9\x45\x33\xC9\x0F\xB7\x89\x98\x02\x00\x00\x85\xC9\x7E\x23\x49\x8B\x83\x90\x02\x00\x00\x45\x33\xC0\x0F"
                                      "\x1F\x44\x00\x00\x48\x39\x10\x74\x13\x41\xFF\xC1\x49\xFF\xC0\x48\x83\xC0\x08\x4C\x3B\xC1\x7C\xEC\x41\x83\xC9\xFF"
                                      "\x49\x8B\x83\x90\x02\x00\x00\x49\x63\xC9\x48\xC7\x04\xC8\x00\x00\x00\x00\xC3\xCC\xCC\xCC\xCC"sv;
    const auto remove = At(kRemoveListener);
    const std::size_t skip = Hscf(remove) ? 5 : 0;
    d.Check(Bytes(remove + skip, kRemoveBytes.substr(skip)), "the contact listener remove", kRemoveListener, skip);
    d.Check(CallTo(At(kJobSolve), At(kSolve)), "the integrate job's call of the solver", kJobSolve);
    for (int i = 0; i < 6; ++i)  // F: push rbx; sub rsp,20h; then the world's or the entity's listener count
        d.Check(Bytes(At(kFire[i]), i < 3 ? "\x40\x53\x48\x83\xEC\x20\x8B\x81\x60\x02\x00\x00"sv : "\x40\x53\x48\x83\xEC\x20\x0F\xB7\x81\x98\x02\x00\x00"sv),
                "a contact listener fire function", kFire[i]);
    d.Check(CallTo(At(kMtCall), At(kMtStep)), "the world update's multithreaded step call", kMtCall);
    if (REL::Module::IsVR()) {  // H: any call (HIGGS's pre-step hook may have written it)
        d.Check(*reinterpret_cast<const std::uint8_t*>(At(kHiggsCall)) == 0xE8, "the world update's single-thread step call", kHiggsCall);
        d.Check(Bytes(At(kStepDelta), "\x48\x89\x5C\x24\x08\x57"sv), "the single-thread step", kStepDelta);
    }
    if (d.part) {
        const auto dll = d.Blame();
        if (g_logStartup) {
            SKSE::log::warn(MT_NAME " is OFF: another mod changed a game function this mod needs.");
            SKSE::log::warn("  Function: {}", d.Said());
            SKSE::log::warn("  The game runs with its normal single-threaded physics. To use this mod, disable {} or its setting that changes physics.",
                            dll.empty() ? "that mod"s : dll);
            SKSE::log::warn("  Known conflicts and help: {}.", kHelp);
        }
        g_offBox = std::format("Multithreaded Physics NG is OFF.\n{} changed a game function this mod needs ({}).\n"
                               "The game runs with its normal single-threaded physics. To use this mod, disable {} or its setting that changes physics.\n"
                               "Known conflicts and help: {}.\nTo stop this message without removing either mod, set Enabled=0 in MultithreadedPhysicsNG.ini.",
                               dll.empty() ? "Another mod"s : dll, d.part, dll.empty() ? "that mod"s : dll, kHelp);
        return false;
    }
    g_code.create(kScratchSlots * kScratchSlot + 1024);
    auto table = reinterpret_cast<Addr>(g_code.allocate(kScratchSlots * kScratchSlot + 16));
    table = (table + 15) & ~Addr{15};  // movaps
    const Addr leas[] = {At(kDecodeALea), decodeB + 0xB};
    std::int32_t disp[2];
    for (int i = 0; i < 2; ++i) {
        const auto d = static_cast<std::int64_t>(table) - static_cast<std::int64_t>(leas[i] + 7);
        if (d != static_cast<std::int32_t>(d)) {
            if (g_logStartup) SKSE::log::warn(MT_NAME ": no memory within 2 GB of the game's code: nothing installed");
            return false;
        }
        disp[i] = static_cast<std::int32_t>(d);
    }
    // Leas first: until the calls change, the game's numbers 0..11 index the larger table.
    for (int i = 0; i < 2; ++i) REL::safe_write(leas[i] + 3, &disp[i], sizeof(disp[i]));
    g_code.write_call<6>(decodeA + 3, &ScratchSlot);
    g_code.write_call<6>(decodeB + 2, &ScratchSlot);
    g_queue = reinterpret_cast<QueueFn>(g_code.write_call<5>(queueAt, &Queue));
    g_router = reinterpret_cast<RouterFn>(g_code.write_call<5>(routerAt, &Router));
    g_mm = At(kMemoryManager);
    g_scrapOf = reinterpret_cast<ScrapOfFn>(At(kScrapOf));
    REL::Relocation<Addr> lifoTable{lifo};  // S
    g_lifoAlloc = reinterpret_cast<LifoAllocFn>(lifoTable.write_vfunc(1, &LifoAlloc));
    g_lifoFree = reinterpret_cast<LifoFreeFn>(lifoTable.write_vfunc(2, &LifoFree));
    InitializeCriticalSection(&g_listenerLock);
    for (std::size_t i = 0; i < std::size(kListeners); ++i)  // P3, G3
        g_listener[i] = reinterpret_cast<ListenerFn>(REL::Relocation<Addr>(At(kListeners[i].table)).write_vfunc(kListeners[i].offset / 8, kListeners[i].wrapper));
    if (g_logCallbacks && Amf(reinterpret_cast<Addr>(g_listener[0]))) SKSE::log::info(MT_NAME ": the contact point listener runs AnimationMotionFix.dll's hook under the listener lock");
    for (const auto& s : kCompactions) {  // CL: js -> jmp
        const std::uint8_t jmp = 0xEB;
        REL::safe_write(At(s), &jmp, 1);
    }
    std::uint8_t stub[17] = {0x4C, 0x89, 0xD9, 0xFF, 0x25};  // mov rcx,r11; jmp [rip]: TrimContactListeners
    const auto trim = reinterpret_cast<Addr>(&TrimContactListeners), ret = At(kRemoveListener) + 0x4A;
    std::memcpy(stub + 9, &trim, sizeof(trim));
    const auto at = reinterpret_cast<Addr>(std::memcpy(g_code.allocate(sizeof(stub)), stub, sizeof(stub)));
    const auto rel = static_cast<std::int32_t>(at - (ret + 5));  // g_code is within 2 GB of the game's code
    std::uint8_t jump[5] = {0xE9};
    std::memcpy(jump + 1, &rel, sizeof(rel));
    REL::safe_write(ret, jump, sizeof(jump));  // CL: the ret becomes jmp to the stub
    using Entity = std::uint16_t;
    const ListenerFn fire[] = {&Locked<5>, &Locked<6>, &Locked<7>, &LockedIf<8, 0x298, Entity>, &LockedIf<9, 0x298, Entity>, &LockedIf<10, 0x298, Entity>};
    for (int i = 0; i < 6; ++i) g_listener[5 + i] = reinterpret_cast<ListenerFn>(Detour(At(kFire[i]), reinterpret_cast<Addr>(fire[i])));  // F
    const ListenerFn other[] = {&LockedIf<11, 0x298, Entity>, &LockedIf<12, 0x298, Entity>, &LockedIf<13, 0x298, Entity>,
                                &LockedIf<14, 0x1E0, std::uint32_t>, &LockedIf<15, 0x1E0, std::uint32_t>};
    for (int i = 0; i < 5; ++i)  // C3: push rbx; sub rsp,20h; mov [rsp+38h],rsi / push rbx; sub rsp,30h; mov eax,[rcx+1E0h]
        if (const auto f = At(kOtherFire[i]); Bytes(f, i < 3 ? "\x40\x53\x48\x83\xEC\x20\x48\x89\x74\x24\x38"sv : "\x40\x53\x48\x83\xEC\x30\x8B\x81\xE0\x01\x00\x00"sv))
            g_listener[11 + i] = reinterpret_cast<ListenerFn>(Detour(f, reinterpret_cast<Addr>(other[i])));
        else if (g_logStartup)
            SKSE::log::warn(MT_NAME ": a listener fire function is left unlocked (the rest is on): another mod changed {}", Where(kOtherFire[i]));
    const auto read = At(kLockRead), write = At(kLockWrite);  // H1: push rdi; sub rsp,20h / mov [rsp+18h],rsi; push rdi on every game
    if (const bool r = Bytes(read, "\x40\x57\x48\x83\xEC\x20"sv); r && Bytes(write, "\x48\x89\x74\x24\x18\x57"sv)) {
        Detour(read, reinterpret_cast<Addr>(&LentTake<0>), &g_take[0]);
        Detour(write, reinterpret_cast<Addr>(&LentTake<1>), &g_take[1]);
    } else if (g_logStartup)
        SKSE::log::warn(MT_NAME ": the world lock's own take is not guarded (the rest is on): another mod changed {}", Where(r ? kLockWrite : kLockRead));
    g_exe = reinterpret_cast<Addr>(GetModuleHandleW(nullptr));
    g_exeSize = reinterpret_cast<const IMAGE_NT_HEADERS64*>(g_exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(g_exe)->e_lfanew)->OptionalHeader.SizeOfImage;
    if (g_logCallbacks) {  // W
        Watch(kEntityAdd, kEntityAddHead, 0);
        Watch(kWorldAdd, kWorldAddHead, 1);
    }
    if (REL::Module::IsVR())  // D
        g_stepOriginal = reinterpret_cast<StepFn>(Detour(At(kStepDelta), reinterpret_cast<Addr>(&StepDeltaTime)));
    const auto queued = At(kTasksQueued);  // C2: the byte 1; D mov [rsp+8],rbx; push rdi (VR: checked above, then detoured)
    if (const bool q = *reinterpret_cast<const std::uint8_t*>(queued) == 1; q && (REL::Module::IsVR() || Bytes(At(kStepDelta), "\x48\x89\x5C\x24\x08\x57"sv))) {
        g_stepSt = REL::Module::IsVR() ? g_stepOriginal : reinterpret_cast<StepFn>(At(kStepDelta));
        g_tasksQueued = reinterpret_cast<const std::uint8_t*>(queued);
    } else if (g_logStartup)
        SKSE::log::warn(MT_NAME ": load-time destruction is not kept on the stepping thread (the rest is on): another mod changed {}", Where(q ? kStepDelta : kTasksQueued));
    g_mtStep =reinterpret_cast<MtStepFn>(g_code.write_call<5>(At(kMtCall), REL::Module::IsVR() ? &MtStep : &RunMt));  // M
    g_simWas = *reinterpret_cast<std::int32_t*>(simType);
    *reinterpret_cast<std::int32_t*>(simType) = 4;  // P1
    if (const auto split = g_driverSplit ? SplitDiffers() : Diff{}; split.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": the driver split is OFF (the rest is on): another mod changed {}", split.Said());
        g_driverSplit = false;
    } else if (g_driverSplit) {  // B1, B2, C1, C2, V; unused until the pool runs
        const auto c = Split();
        const auto post = At(kPostStep), update = At(kDriverUpdate);
        g_update = reinterpret_cast<DriverFn>(update);
        g_code.write_call<5>(post + c.loop1.call(), &DriverCall);
        g_code.write_call<5>(post + c.loop2.call(), &DriverCall);
        g_event = reinterpret_cast<EventFn>(g_code.write_call<5>(At(kRootDelta) + c.event.call(), &EventCall));
        g_bones = reinterpret_cast<BonesFn>(g_code.write_call<5>(update + c.bones.call(), &BonesCall));
        g_postStep = reinterpret_cast<ListenerFn>(REL::Relocation<Addr>(At(kPostStepSlot)).write_vfunc(0, &PostStep));
    }
    const auto step = At(kMtStep);
    Diff jobs;
    if (g_actionsInJobs) {  // mov rsi,rcx; call the step begin .. cmp [rax+120h],r15b .. cmp byte [rax+120h],0
        jobs.Check(Bytes(step + 0x18, "\x48\x8B\xF1"sv), "the multithreaded step", kMtStep, 0x18);
        jobs.Check(CallTo(step + 0x1B, At(kStepBegin)), "the multithreaded step", kMtStep, 0x1B);
        jobs.Check(Bytes(At(kActionsSt) + 0x40C, "\x44\x38\xB8\x20\x01\x00\x00"sv), "the single-thread actions pass", kActionsSt, 0x40C);
        jobs.Check(Bytes(At(kActionsMt) + 0x177, "\x80\xB8\x20\x01\x00\x00\x00"sv), "the integrate job", kActionsMt, 0x177);
    }
    if (jobs.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": actions in jobs are OFF (the rest is on): another mod changed {}", jobs.Said());
        g_actionsInJobs = false;
    } else if (g_actionsInJobs)
        g_stepBegin = reinterpret_cast<StepBeginFn>(g_code.write_call<5>(step + 0x1B, &StepBegin));
    auto* solver = reinterpret_cast<std::int32_t*>(At(kSolverBuffer));
    if (*solver != 0x400000) {
        if (g_logStartup)  // a value: no code to follow to a DLL
            SKSE::log::warn(MT_NAME ": SolverBufferMB is OFF (the rest is on): another mod set the solver buffer size "
                            "({}) to {} bytes. Changed by: unknown", Where(kSolverBuffer), *solver);
        g_solver = "; solver buffer left as it is";
    } else {
        if (g_solverMB != 4) *solver = g_solverMB * 1048576;  // SB
        g_solver = "; solver buffer " + std::to_string(g_solverMB) + " MB";
    }
    if (g_memCap != 8) {  // TM: write the cap into the imm32 of mov r8d,8
        const auto cap = At(kMemCap);
        if (REL::Module::IsVR()) {
            if (g_logStartup) SKSE::log::warn(MT_NAME ": ThreadMemoryCap={} is not applied on VR (no checked site): the cap stays 8", g_memCap);
        } else if (Bytes(cap, "\x41\xB8\x08\x00\x00\x00"sv)) {
            const auto value = static_cast<std::uint32_t>(g_memCap);
            REL::safe_write(cap + 2, &value, 4);
            g_capNow = g_memCap;
        } else if (g_logStartup)
            SKSE::log::warn(MT_NAME ": thread memory cap is OFF (the rest is on): another mod changed {}", Where(kMemCap));
    }
    const auto slots = At(kSlots);  // BS: the count becomes 6 + 0x7A, or the mov's imm32 0x80
    const bool ae = REL::Module::IsAE();
    if (ae ? Bytes(slots, "\x44\x8D\x42\x04"sv) : Bytes(slots, REL::Module::IsVR() ? "\xBA\x10\x00\x00\x00\x48\x8B\xC8\xE8"sv : "\xBA\x0A\x00\x00\x00\x48\x8B\xC8\xE8"sv)) {
        const std::uint8_t count = ae ? 0x7A : 0x80;
        REL::safe_write(slots + (ae ? 3 : 1), &count, 1);
    } else if (g_logStartup)
        SKSE::log::warn(MT_NAME ": background task slots left as they are (the rest is on): another mod changed {}", Where(kSlots));
    if (const auto slots2 = At(kSlots2); Bytes(slots2, REL::Module::IsVR() ? "\xBA\x10\x00\x00\x00"sv : "\xBA\x0A\x00\x00\x00"sv)) {  // C1
        const std::uint8_t count = 0x80;
        REL::safe_write(slots2 + 1, &count, 1);
    } else if (g_logStartup)
        SKSE::log::warn(MT_NAME ": background task slots left as they are (the rest is on): another mod changed {}", Where(kSlots2));
    const auto taker = At(kSpinTaker), entry = At(kSpinEntry);  // H2: sub rsp,28h; test dl,dl (1.5.97, VR: mov [rsp+8],rbx; push rdi)
    if (const bool t = Bytes(taker, "\x48\x8D\x0D"sv) && RipTarget(taker, 7) == At(kSpinLock);
        t && Bytes(entry, REL::Module::IsAE() ? "\x48\x83\xEC\x28\x84\xD2"sv : "\x48\x89\x5C\x24\x08\x57"sv)) {
        Detour(entry, reinterpret_cast<Addr>(&SpinTake), &g_spinTake);
        g_spin = reinterpret_cast<WorldLock*>(At(kSpinLock));
        if (const auto ext = At(kExtStep); Bytes(ext, "\xFF\x90\x90\x01\x00\x00"sv))  // H3
            g_code.write_call<6>(ext, &ExtStep);  // its return reads a [rip] that is not there: unused
        else if (g_logStartup)
            SKSE::log::warn(MT_NAME ": the physics update's spin lock is not lent outdoors (the rest is on): another mod changed {}", Where(kExtStep));
    } else if (g_logStartup)
        SKSE::log::warn(MT_NAME ": the physics update's spin lock is not lent (the rest is on): another mod changed {}", Where(t ? kSpinEntry : kSpinTaker));
    return true;
}

// At kDataLoaded: the worker count, then the one install line with the type the game's init chose.
void SwitchOn() {
    if (g_logStartup) {  // BS read back: each priority queue's slot table, slots then slots taken so far
        const Addr thread = Read(At(kBackground)) ? Read(Read(At(kBackground)) + 0xB0) : 0, queue = thread ? Read(thread + (REL::Module::IsVR() ? 0x78 : 0x70)) : 0;
        std::string line;
        for (std::uint32_t i = 0; queue && i < *reinterpret_cast<const std::uint32_t*>(queue + 0x10); ++i)
            if (const auto q = Read(Read(queue + 8) + i * 8), table = q ? Read(q + 0x28) : 0; table)
                line += std::format(" {}/{}", *reinterpret_cast<const std::uint32_t*>(table), *reinterpret_cast<const std::uint32_t*>(table + 0x10));
        SKSE::log::info(MT_NAME ": background task slots per priority (slots/taken):{}", line.empty() ? " not built"s : line);
    }
    auto* holder = reinterpret_cast<std::uint8_t*>(Read(At(kThreads)));
    if (const auto remove = At(kRemoveListener); Hscf(remove)) {  // whichever loaded first, HSCF wrote at its load
        g_hscfRemove = reinterpret_cast<RemoveFn>(remove + 5 + *reinterpret_cast<const std::int32_t*>(remove + 1));
        g_code.write_branch<5>(remove, &RemoveThenTrim);
        if (g_logCallbacks) SKSE::log::info(MT_NAME ": the contact listener remove runs HavokSolverCrashFix.dll's, then the trim");
    }
    const auto type = *reinterpret_cast<const std::int32_t*>(At(kSimTypeOut));
    // Its one reader (AE 25860) has run: put the setting back, so SaveIniFiles cannot write 4 into the user's Skyrim.ini.
    if (auto& sim = *reinterpret_cast<std::int32_t*>(At(kSimType)); sim == 4) sim = g_simWas;
    const auto rest = (g_actionsInJobs ? "; actions in jobs"s : "; actions in jobs off"s) + g_solver;
    if (type != 3) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": at plugin load iSimType {0} -> 4 and the repairs; at kDataLoaded iSimType back to {0}, "
                        "Havok simulation type {1} (a Skyrim.ini iSimType key, or the setting read before plugin load): multithreading "
                        "off, the repairs unused except the listener-list one{2}",
                        g_simWas, type, "; driver split off" + rest);
        return;
    }
    g_mt = true;
    // HS: HSCF pads the solver's counts at the single-thread step's call only (written at its load); the job's call gets the same
    // target with its own arguments: a buffer sized before the padding takes the solver's stock overflow path (temp allocator).
    if (const auto step = At(kStepSolve); Hscf(step, 0xE8)) {
        g_code.write_call<5>(At(kJobSolve), step + 5 + *reinterpret_cast<const std::int32_t*>(step + 1));
        if (g_logCallbacks) SKSE::log::info(MT_NAME ": the integrate job's solver call runs HavokSolverCrashFix.dll's");
    }
    auto split = "; driver split off"s;
    // PLANCK on VR wraps the driver update's post-physics call (VR 0xB268DC) with one global current driver: poses
    // computed at once would share it.
    if (g_driverSplit && REL::Module::IsVR() && GetModuleHandleW(L"activeragdoll.dll")) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": the driver split is off on VR with PLANCK (activeragdoll.dll), which keeps one current ragdoll driver");
        g_driverSplit = false;
    }
    if (g_driverSplit && (g_wake = CreateSemaphoreW(nullptr, 0, LONG_MAX, nullptr))) {  // the pool: g_workers threads
        for (std::intptr_t i = 1; i <= g_workers; ++i) CloseHandle(CreateThread(nullptr, 0, &PoolThread, reinterpret_cast<void*>(i), 0, nullptr));
        g_split = true;
        split = "; driver split on with " + std::to_string(g_workers) + " threads";
    }
    split += rest;
    const bool workers = holder && !*reinterpret_cast<const std::uint32_t*>(holder + 0x20) && !Read(Addr(holder) + 0x30);
    if (workers) *reinterpret_cast<std::int32_t*>(holder + 0x10) = g_workers;  // P2
    if (g_logStartup) SKSE::log::info(MT_NAME ": installed: at plugin load iSimType {0} -> 4 and the repairs (job queue, worker "
                    "caches, temp-allocator free routing, listener lock, per-thread triangle scratch, listener lists trimmed at removal, not compacted); at kDataLoaded "
                    "iSimType back to {0}, Havok simulation type 3 with {1}{2}", g_simWas,
                    workers ? std::to_string(g_workers) + " workers" : "Skyrim.ini's iNumThreads (holder AE 409554 not as expected)"s, split);
}

void OnMessage(SKSE::MessagingInterface::Message* message) {
    static bool scanned = false;
    if (message->type == SKSE::MessagingInterface::kPostLoadGame || message->type == SKSE::MessagingInterface::kNewGame) {
        if (g_logCallbacks && g_mt && !std::exchange(scanned, true))  // W: after every plugin's load
            for (const auto& s : kListeners)
                if (const auto now = Read(At(s.table) + s.offset); now != reinterpret_cast<Addr>(s.wrapper)) Report(now, "replaced a slot after this mod", &s == &kListeners[0]);  // F fires slot 0
        return;
    }
    if (message->type != SKSE::MessagingInterface::kDataLoaded) return;
    if (g_offBox.empty()) SwitchOn();
    // The box resolves IDs through CommonLib's database, which ends the game when its file is missing: on 1.5.97 and VR
    // the plugin needs none, so it asks for the box on 1.5.97 only when the file CommonLib loads is there, and not on VR.
    else if (REL::Module::IsAE() || (REL::Module::IsSE() && std::filesystem::exists("Data/SKSE/Plugins/version-1-5-97-0.bin"))) RE::DebugMessageBox(g_offBox.c_str());
}

// Documents\My Games\Skyrim Special Edition (Skyrim VR on VR)\SKSE\MultithreadedPhysicsNG.log as SKSE finds it (SHGetFolderPathA), else beside the
// DLL; neither means no log.
std::shared_ptr<spdlog::sinks::sink> LogSink() {
    char documents[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, documents))) {
        try {
            const char* game = GetModuleHandleW(L"SkyrimVR.exe") ? "Skyrim VR" : "Skyrim Special Edition";  // before SKSE::Init: no REL
            return std::make_shared<spdlog::sinks::basic_file_sink_mt>(
                std::string(documents) + "\\My Games\\" + game + "\\SKSE\\MultithreadedPhysicsNG.log", true);
        } catch (...) {}
    }
    wchar_t dll[MAX_PATH]{};
    if (GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), dll, MAX_PATH)) {
        try {
            return std::make_shared<spdlog::sinks::basic_file_sink_mt>(
                std::filesystem::path(dll).replace_filename(L"MultithreadedPhysicsNG.log").string(), true);
        } catch (...) {}
    }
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

}  // namespace

SKSEPluginInfo(
    .Version = { 1, 1, 4, 0 },
    .Name = "MultithreadedPhysicsNG",
    .Author = "CreationKitMcp",
    .StructCompatibility = SKSE::StructCompatibility::Independent);

SKSEPluginLoad(const SKSE::LoadInterface* skse) {
    OpenLog();
    SKSE::Init(skse, {.log = false});
    wchar_t dll[MAX_PATH]{};
    GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), dll, MAX_PATH);
    const auto ini = std::filesystem::path(dll).replace_filename(L"MultithreadedPhysicsNG.ini").string();
    g_logStartup = GetPrivateProfileIntA("General", "LogStartup", 1, ini.c_str());
    g_logCallbacks = GetPrivateProfileIntA("General", "LogCallbackMods", 1, ini.c_str());
    g_logLock = GetPrivateProfileIntA("General", "LogLockWait", 0, ini.c_str());
    const auto version = REL::Module::get().version();
    if (std::ranges::find(kGames, version) == std::end(kGames)) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": game {} is not 1.4.15.0 (VR), 1.5.97.0, 1.6.640.0, 1.6.1170.0 or 1.7.104.0: nothing installed",
                        version.string());
        return true;
    }
    if (!GetPrivateProfileIntA("General", "Enabled", 1, ini.c_str())) {
        if (g_logStartup) SKSE::log::info(MT_NAME ": Enabled=0 in MultithreadedPhysicsNG.ini: nothing installed");
        return true;
    }
    g_workers = std::clamp(static_cast<int>(GetPrivateProfileIntA("General", "Workers", 2, ini.c_str())), 1, 11);
    g_driverSplit = GetPrivateProfileIntA("General", "DriverSplit", 0, ini.c_str());
    g_actionsInJobs = GetPrivateProfileIntA("General", "ActionsInJobs", 0, ini.c_str());
    g_solverMB = static_cast<int>(GetPrivateProfileIntA("General", "SolverBufferMB", 8, ini.c_str()));
    if (g_solverMB < 4 || g_solverMB > 128) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": SolverBufferMB={} is not 4 to 128: 8 used", g_solverMB);
        g_solverMB = 8;
    }
    g_memCap = static_cast<int>(GetPrivateProfileIntA("General", "ThreadMemoryCap", 64, ini.c_str()));
    if (g_memCap < 8 || g_memCap > 64) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": ThreadMemoryCap={} is not 8 to 64: 8 used", g_memCap);
        g_memCap = 8;
    }
    if (g_logStartup) SKSE::log::info(MT_NAME " on game {}: Enabled=1 Workers={} DriverSplit={} ActionsInJobs={} SolverBufferMB={}",
                    version.string("."), g_workers, g_driverSplit ? 1 : 0, g_actionsInJobs ? 1 : 0, g_solverMB);
    if (Install() || !g_offBox.empty()) SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
    return true;
}
