// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 CreationKitMcp. This program is free software: you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
// later version. It comes with no warranty; see LICENSE.txt.
// Built on CommonLibSSE-NG (github.com/KatAfterDark/CommonLibSSE-NG, GPL-3.0-or-later with its EXCEPTIONS.md) at commit
// 896f6d02e465576b6d044b36fd441835aa9c8bf6. Build: pwsh -File build.ps1 -Project mods/MultithreadedPhysicsNG -CommonLibRoot <a checkout
// of that commit> -CacheRoot <an empty folder>, with Visual Studio 2022 (x64 C++ tools) and vcpkg (VCPKG_ROOT set).
//
// Multithreaded Physics NG 1.1.6: the own multithreaded Havok step of Skyrim SE 1.5.97, 1.6.640, 1.6.1170, 1.7.104 and VR 1.4.15 (simulation type 3,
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
//   WP the water phantom shapes' vtables, bhkWaterfall (AE 190253) and bhkPlaceableWater (AE 190249) slots 11 and 12,
//      bshkAutoWater (AE 204837) slots 8 and 10: their enter and leave run under the listener lock.
//   CL six Havok functions (AE 61706 to 61711) fire a body's contact listeners, then remove the null slots from its
//      listener list in place (u16 count at hkpEntity +0x298). Two job threads doing that on one body wrapped the
//      count to 0xFFFF and shifted 512 KB of physics heap 8 bytes down (a crash in about 4% of mass kills). Each
//      compaction's entry jump (js, at +0xED, +0xED, +0xEC, +0xFC, +0xFC, +0xFC) becomes jmp to the epilogue already
//      there: the fire functions only read the list, a removed listener's slot stays null and the next add reuses it.
//      The only ret of RemoveContactListener (AE 60845 +0x4A) jumps to TrimContactListeners instead, which drops
//      trailing null slots (CAS on the count, no entry moved), so the count is 0 exactly when no listener is left.
//   F  the contact listener fire functions, the world's (AE 61771 to 61773) and the entity's (AE 61706 to 61708) run
//      through Locked (LockedIf skips the lock for a body with no listener), so every listener runs one at a time, as in
//      the single-threaded step: 61771 and 61708 from an E9 at their start, the other four from their one caller's calls
//      (AE 62242 and 62243, +0x86, +0x9B, +0xB0 each). The world's compact its listener array in place too. C3 the same
//      for the entity's deprecated contact fires (AE 61709 to 61711, at their start) and the world's constraint-listener
//      fires (AE 61769, 61770, at their caller AE 61963 +0xA6, +0xCE; a constraint instance's own broken fire AE 62247 at
//      +0x99) and its impulse-limit-breached fire (AE 61784, at
//      its callers AE 62314 +0x8E1, 81098 +0x326, 62372 +0x353, 61815 +0x11D), each checked apart: a difference runs the
//      single-thread step for the session (Off), as an unlocked listener on a worker could hang or corrupt.
//   M  the world update's call of the multithreaded step (AE 77851 +0x487 -> 61417): while it runs, F lend the world lock,
//      and the global BSSpinLock (AE 400406, checked by its taker AE 13293 +0xA), which MoveTo, InitHavok and DetachHavok
//      take, when the stepping thread holds it (indoors). H3: outdoors the job thread that queued the exterior step job
//      (AE 18870) holds it until that job ends; the job's world update call (+0x18) records that holder, so F lend it for
//      the whole job. H2: the helper (AE 13293) runs the holder's own take or release inside the listener lock, so it never
//      meets a loan. A changed helper or job call runs the single-thread step for the session (an unlent hold hangs).
//   H1 BSReadWriteLock's takes (AE 68233, 68234): the stepping thread's own take of the lent world lock waits, inside the
//      listener lock, for the loan to end (checked apart: a difference leaves them as they are with one warning). Every entry
//      jump is an E9 (Branch), so a later hooker chaining through an E9 calls it; CheckTakes probes both at kDataLoaded.
//   C2 while the byte AE 381120 is 0 (the game runs queued destruction inline, a load-time window), M runs the single-thread
//      step (AE 61410) instead, so a destruction never runs on a worker mid-step (checked apart; a difference runs that
//      step for the session).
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
//   KF the Havok product key check (AE 64814) called once per unset flag of its ten callers (cmp checked), no code written: a worker
//      no longer reads another thread's first check's 0 and skips a solver batch, a MOPP query or an agent. KF2 the same
//      for hkb's key check (AE 60080) and its one caller's flag (AE 60079 +0x11F), a behaviour graph generate pass.
//   CP the constraint colouring's one call (AE 81096 +0x92D to 81097; its reads checked): first prefetches the island's
//      entities and their constraint entries, then makes the call (ColourPrefetch).
//   JC at M, before each multithreaded step, the largest active island's collide job count (always on; the layout
//      checked where the broadphase job AE 81098 +0x6D2 reads it): above 8192 the step runs single-threaded (61410).
//   TC (wind_fix.cpp, TimeChangeFix, AE only) UpdateTimeManager's call of 77850 (AE 36577 +0xA6) and the world update's
//      GTM load (77851 +0x1F5): the solver retune reads the GTM the step was sized with. Only with multithreading
//      installed: at M, 600 steps without the call's TimeStep give the load back its GTM read (a later non-chaining hooker).
//   AW (every simulation type, Enabled=0 too) the AI listener walk's two listener calls, AE 42710 +0xAD and +0xD2: the
//      walk keeps an offset, not a pointer, into the listener array across each call (InstallAiWalkFix).
//   PC (every simulation type, Enabled=0 too) the path smoother search's step call, AE 92993 +0x3A4 (1.5.97 and VR: the
//      loop function's call, 1.5.97 11210D0 / VR 117DFA0 +0x352, and the search class's vtable slot 2): a search ends as
//      "no path" after its step cap, so a NaN cost can no longer spin it for ever (InstallPathCap).
//   PN (every simulation type, Enabled=0 too) the path search edge function's node update call, AE 93007 +0x4C2 (1.7.104
//      +0x4B9; 1.5.97 11243A0 / VR 1181270 +0x549): log only, the first edge cost that is not finite (InstallPathNanLog).
//      Read only, for its log: the edge function's tangent call (found by its bytes); for its log and the cap's, the
//      avoidance manager's global, from its constructor (AE 41661 +0x2A; 1.5.97 6EB740 / VR 712630 +0x2A).
// At kDataLoaded (the iNumThreads setting exists from the game's Havok init on):
//   P2 the iNumThreads holder (pointer at AE 409554) +0x10: the worker count the pool is built with at its first step.
//   DL under type 3: hkpEntity::activate's and deactivate's calls of the dirty-island append (AE 60849 +0x4B, 60850 +0xC6)
//      and the broadphase job's call of its own (81098 +0x95) hold the world's critical section that append takes
//      after its flag write (checked apart: a difference leaves them).
//   DQ under type 3: bhkRigidBody::setActivated's and AE 78680's calls of hkpEntity::deactivate (78088 +0x64, 78680
//      +0x48) call deactivateAsCriticalOperation (60852) instead (checked apart: a difference leaves them).
//   RM under type 3: the three reads of hkpEntity+0x13A, the response modifier flags (62249 +0x173, 62252 +0x154, 62253
//      +0xD9): `or dl,7` in place of the flags, so every contact reserves the schema space of all three modifiers at its
//      creation and a callback's modifier add nets 0 (checked together: a difference leaves all three).
//   SG under type 3: the build job's two schema builder calls (81102 +0x1A0, +0x1AC) skip a constraint whose schema
//      outgrew its slot (checked apart: a difference leaves them). A backstop under RM, for a callback's added point.
//   SA with multithreading under another Havok memory system (its vtable in a DLL: Engine Fixes'), the solver arena
//      (solver_arena.cpp): the solver's buffers come from a region of twice SolverBufferMB MB again, reset after each step.
//   SO under the game's own memory system, the solver overflow route (solver_arena.cpp): the memory system's solver check
//      (vtable +0x38) passes and the solver allocator (memory system +0xE0, vtable +0x18, +0x20) gives a buffer past the
//      solver buffer a block of its own, so an island past SolverBufferMB no longer stops the game.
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
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <immintrin.h>
#include <intrin.h>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

extern "C" IMAGE_DOS_HEADER __ImageBase;  // this DLL's own module
void InstallWindFix(const char* log);  // wind_fix.cpp
void InstallTimeChangeFix(bool on, const char* log);
std::uintptr_t TimeChangeWatch();
void InstallSparseSplitFix(std::uintptr_t integrateJob, const char* log);
void InstallRetryRowFix(std::uintptr_t integrateJob, const char* log);
std::string InstallSolverArena(std::uintptr_t integrateJob, std::uintptr_t solve, std::uintptr_t systemVtable, int mb, const char* log);  // solver_arena.cpp
void ResetSolverArena();
std::string InstallSolverOverflow(std::uintptr_t system, const char* log);

// Shared with solver_arena.cpp.
std::uintptr_t Read(std::uintptr_t at) { return *reinterpret_cast<const std::uintptr_t*>(at); }
bool Bytes(std::uintptr_t at, std::string_view bytes) { return std::memcmp(reinterpret_cast<const void*>(at), bytes.data(), bytes.size()) == 0; }
std::uintptr_t RipTarget(std::uintptr_t at, std::size_t length) {  // an instruction of length bytes ending in a rip-relative rel32
    std::int32_t rel;
    std::memcpy(&rel, reinterpret_cast<const void*>(at + length - 4), 4);
    return at + length + rel;
}
bool CallTo(std::uintptr_t at, std::uintptr_t target) { return *reinterpret_cast<const std::uint8_t*>(at) == 0xE8 && RipTarget(at, 5) == target; }
std::uintptr_t ModuleOf(std::uintptr_t at) {  // the DLL holding `at`, 0 for the game
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(at), &m);
    return m == GetModuleHandleW(nullptr) ? 0 : reinterpret_cast<std::uintptr_t>(m);
}

namespace {

using namespace std::literals;
using Addr = std::uintptr_t;
constexpr auto kHelp = "the Multithreaded Physics NG page on Nexus Mods";  // where the conflict message box sends users
std::string g_offBox;  // the conflict that switched the mod off, shown in a message box at kDataLoaded
bool g_windFix = true;  // the ini (wind_fix.cpp)
bool g_mt = false;      // Install() succeeded
bool g_jobCap = true;   // JC's layout check passed

template <SKSE::stl::nttp::string S>
bool Match(Addr at) { return REL::make_pattern<S>().match(at); }  // hex bytes, ?? any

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
constexpr Site kWorldLock{REL::ID(389136), 0, 0x1E08520, 0x1EC8400};  // WL: the bUseWorldLock:HAVOK Setting's value (bool)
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
constexpr Site kFinish{REL::ID(61419), 0, 0xA7CA60, 0xAB7460}, kIslandFire{REL::ID(61779), 0, 0xA8D9A0, 0xAC83A0},
    kWorldFire{REL::ID(61775), 0, 0xA8D060, 0xAC7A60};
constexpr Site kSolverBuffer{REL::ID(389101), 0, 0x1E08578, 0x1EC82A4};  // SB: the size Havok's memory init (AE 77856 +0x45) reads
constexpr Site kMemorySystem{REL::ID(407507), 0, 0x2F51EA0, 0x30A9F30};  // the hkMemorySystem instance; its vtable outside the exe: another memory system (Engine Fixes)
constexpr Site kMemCap{REL::ID(79352), 0x2A, 0xDF93D7, 0};  // TM: bhkMemorySystem::threadInit's mov r8d,8 = hkThreadMemory's free-list cap (no VR site)
// BS: AE lea r8d,[rdx+4] (rdx = 6 priorities) is the slot count; on 1.5.97 and VR the thread's constructor gets it in mov edx,10 (VR 16).
constexpr Site kSlots{REL::ID(13051), 0x2B4, 0x14751E, 0x157F4F};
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
// F the contact listener fire functions with several callers, hooked at their start: the world's contactPoint, then
// the entity's. M the world update's multithreaded step call. VR beside HIGGS (VR only, no AE or 1.5.97 site): H the world
// update's single-thread step call (HIGGS's pre-step hook replaces it), D the single-thread step (C2 calls it on every game).
constexpr Site kFire[] = {{REL::ID(61771), 0, 0xA8CAB0, 0xAC74B0}, {REL::ID(61708), 0, 0xA8A350, 0xAC4D50}};
// C3: the entity's deprecated contact fires (u16 count at +0x298, as F's), hooked at their start. The constraint-violation
// fire (61768) runs on S only.
constexpr Site kOtherFire[] = {{REL::ID(61709), 0, 0xA8A4C0, 0xAC4EC0}, {REL::ID(61710), 0, 0xA8A640, 0xAC5040}, {REL::ID(61711), 0, 0xA8A7C0, 0xAC51C0}};
// The fires with one caller, hooked at its calls (the only E8s to them on the five games; no E9 or pointer): F the world's
// and the entity's collisionAdded (AE 62242), the same for collisionRemoved (AE 62243); then C3 the world's two
// constraint-listener fires (u32 count at +0x1E0, AE 61963), which the solver reaches on workers, and its
// contact-impulse-limit-breached fire (u32 count at +0x270, AE 61784) at its four callers (the solve, the coloured
// job, the modifier callbacks, AE 61815); vanilla adds no such listener, a mod might. Last C3 the same array's added and
// removed fires (61766 at AE 61502 and 61504; 61767 at AE 61503 and twice in 61505): the world ops reach them on workers
// under world+0x128 (the job's command queue, an agent's contact constraint removal), which then takes this lock, as G3.
// Then C3 a constraint instance's own broken fire (AE 62247 at its setBroken, AE 61963 +0x99, which skips the call at
// count 0): a breakable breaks in a solve job on a worker, holding no Havok lock.
struct FireCall {
    Site at, fire;
};
constexpr FireCall kFireCalls[] = {{{REL::ID(62242), 0x86, 0xAA39F6, 0xADE3F6}, {REL::ID(61772), 0, 0xA8CC10, 0xAC7610}},
                                   {{REL::ID(62242), 0x9B, 0xAA3A0B, 0xADE40B}, {REL::ID(61706), 0, 0xA8A070, 0xAC4A70}},
                                   {{REL::ID(62242), 0xB0, 0xAA3A20, 0xADE420}, {REL::ID(61706), 0, 0xA8A070, 0xAC4A70}},
                                   {{REL::ID(62243), 0x86, 0xAA3AF6, 0xADE4F6}, {REL::ID(61773), 0, 0xA8CD70, 0xAC7770}},
                                   {{REL::ID(62243), 0x9B, 0xAA3B0B, 0xADE50B}, {REL::ID(61707), 0, 0xA8A1E0, 0xAC4BE0}},
                                   {{REL::ID(62243), 0xB0, 0xAA3B20, 0xADE520}, {REL::ID(61707), 0, 0xA8A1E0, 0xAC4BE0}},
                                   {{REL::ID(61963), 0xA6, 0xA97B76, 0xAD2576}, {REL::ID(61769), 0, 0xA8C7D0, 0xAC71D0}},
                                   {{REL::ID(61963), 0xCE, 0xA97B9E, 0xAD259E}, {REL::ID(61770), 0, 0xA8C940, 0xAC7340}},
                                   {{REL::ID(62314), 0x8E1, 0xAAACB1, 0xAE56B1}, {REL::ID(61784), 0, 0xA8E0C0, 0xAC8AC0}},
                                   {{REL::ID(81098), 0x326, 0xE5F4D6, 0xEBB726}, {REL::ID(61784), 0, 0xA8E0C0, 0xAC8AC0}},
                                   {{REL::ID(62372), 0x353, 0xAAF073, 0xAE9A73}, {REL::ID(61784), 0, 0xA8E0C0, 0xAC8AC0}},
                                   {{REL::ID(61815), 0x11D, 0xA90E1D, 0xACB81D}, {REL::ID(61784), 0, 0xA8E0C0, 0xAC8AC0}},
                                   {{REL::ID(61502), 0x1B, 0xA8032B, 0xABAD2B}, {REL::ID(61766), 0, 0xA8C3B0, 0xAC6DB0}},
                                   {{REL::ID(61504), 0x2D, 0xA803BD, 0xABADBD}, {REL::ID(61766), 0, 0xA8C3B0, 0xAC6DB0}},
                                   {{REL::ID(61503), 0x12, 0xA80362, 0xABAD62}, {REL::ID(61767), 0, 0xA8C510, 0xAC6F10}},
                                   {{REL::ID(61505), 0x33, 0xA80453, 0xABAE53}, {REL::ID(61767), 0, 0xA8C510, 0xAC6F10}},
                                   {{REL::ID(61505), 0x6A, 0xA8048A, 0xABAE8A}, {REL::ID(61767), 0, 0xA8C510, 0xAC6F10}},
                                   {{REL::ID(61963), 0x99, 0xA97B69, 0xAD2569}, {REL::ID(62247), 0, 0xAA3F60, 0xADE960}}};
constexpr Site kHiggsCall{REL::ID(0), 0, 0, 0xDFB722}, kMtCall{REL::ID(77851), 0x487, 0xDA6807, 0xDFB787}, kStepDelta{REL::ID(61410), 0, 0xA7C7F0, 0xAB71F0};
// JC: the broadphase job's reads that size its collide jobs: lea [island+98h] (+0), lea [island+78h] (+0x11), then
// mov ebx,[world+160h]; jmp; mov ebx,[world+164h]; mov edi,[track+10h] (+0x2C).
constexpr Site kCollideLayout{REL::ID(81098), 0x6D2, 0xE5F882, 0xEBBAD2};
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
    __try {  // a stray decode's target can be freed between the query and the copy (loader threads, kDataLoaded and first load)
        std::memcpy(out, reinterpret_cast<const void*>(at), n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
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
ListenerFn g_listener[36];  // 0-4 the slots below; 5-6 F's entries; 7-24 kFireCalls (F, then C3); 25-27 C3's entries; 28-29 c's barrier rows; 30-35 WP
bool g_plain[36];           // LG: g_listener[I] is the game's own fire (a stub of it, or the old E8 led to it), no other DLL's hook
struct WorldLock { volatile LONG owner, count; };  // BSReadWriteLock (bhkWorld + 0xC598 is the world lock) and BSSpinLock
std::atomic<WorldLock*> g_lent{};  // the world lock the stepping thread holds while M runs, else null
// c: the stepping hkpWorld while M runs, else 0. Its broadphase's (+0x88) lock (the CRITICAL_SECTION* at +0x28,
// null under type 2) is otherwise held only around the sweep update (AE 80437 the broadphase job, 80436), which fires no
// listener and takes no lock but the allocator's, and by a phantom's move (AE 61827), whose pair dispatch fires listeners
// but which runs only with critical operations unlocked: while M runs, on the stepping thread with no job out
// (stepBeginSt, 80478, locks them before it adds the first job; finishMtStep, 80479, unlocks them after the last). So the
// order listener lock, then this one, never meets the reverse while M runs. A barrier in another world (its enter on a
// thread that may hold that world's locks) takes nothing: only the stepping world's section is known free of that cycle.
std::atomic<Addr> g_world{};
constexpr int kBarrierEnter = 28;  // c: the barrier enter's Locked slot (a mod-added Barrier-type PROJ, DATA type 0x20; none in vanilla)
WorldLock* g_spin = nullptr;       // kSpinLock, once checked
std::atomic<LONG> g_spinHolder{};  // H2: the stepping thread's own hold while M runs; H3: the exterior step job's holder; else 0
thread_local bool tl_alone = false;  // B: this thread runs the single-thread step beside another's M: its listeners run unwrapped
#define MT_NAME "Multithreaded Physics NG 1.1.6"  // the name and version every log line starts with (adjacent literals join)
// The ini's log switch, read once at load: the install, OFF, setting and chain lines.
bool g_logStartup = true;

template <int I>
Addr Locked(Addr a, Addr b, Addr c, Addr d) {
    if (tl_alone) return g_listener[I](a, b, c, d);  // as two worlds stepping at once without MPNG: it may hold the spin
    EnterCriticalSection(&g_listenerLock);
    // c: the barrier enter's overlap query reads the broadphase another island's job may re-sort under this lock. b is the
    // phantom's collidable: its owner (the hkpPhantom) at b + the int8 owner offset at +0x20, the owner's world at +0x10.
    const Addr world = I == kBarrierEnter ? g_world.load() : 0;
    const Addr phantom = world ? b + *reinterpret_cast<const std::int8_t*>(b + 0x20) : 0;
    const Addr broadphase = phantom && Read(phantom + 0x10) == world ? Read(world + 0x88) : 0;
    const auto bp = broadphase ? *reinterpret_cast<CRITICAL_SECTION**>(broadphase + 0x28) : nullptr;
    if (bp) EnterCriticalSection(bp);
    const auto lock = g_lent.load();
    const auto tid = static_cast<LONG>(GetCurrentThreadId());
    const LONG was = lock && lock->owner != tid ? InterlockedExchange(&lock->owner, tid) : 0;
    const LONG holder = g_spinHolder.load();
    const LONG spinWas = holder && holder != tid && g_spin->owner == holder ? InterlockedExchange(&g_spin->owner, tid) : 0;
    const auto result = g_listener[I](a, b, c, d);
    if (spinWas) InterlockedExchange(&g_spin->owner, spinWas);
    if (was) InterlockedExchange(&lock->owner, was);
    if (bp) LeaveCriticalSection(bp);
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
    {{REL::ID(209899), 0, 0x1676B78, 0x16F9C10}, 0x58, {REL::ID(43716), 0, 0x7327B0, 0x75D210}, &Locked<kBarrierEnter>},  // c BarrierPhantomCallbackShape slot 11 (enter)
    {{REL::ID(209899), 0, 0x1676B78, 0x16F9C10}, 0x60, {REL::ID(43717), 0, 0x7327F0, 0x75D250}, &Locked<kBarrierEnter + 1>},  //   slot 12 (leave)
    // WP: the water phantom shapes' enter and leave. The waterfall's and the placeable water's run in collide jobs (an
    // hkpBvShape child, AE 32105/32106 to the tracker add and remove, AE 32097/32098 a plain inc/dec), on several workers
    // at once with no lock; AutoWater's (AE 32124/32125, the same tracker code) under world+0x128, which then takes this
    // lock, as G3. Their bodies take only leaf locks (handles, memory, audio, change flags) and queue a task through the
    // lent world lock; none waits for a job.
    {{REL::ID(190253), 0, 0x15699B8, 0x15E1730}, 0x58, {REL::ID(32105), 0, 0x4C1EF0, 0x4D2050}, &Locked<30>},  // WP bhkWaterfall slot 11 (enter)
    {{REL::ID(190253), 0, 0x15699B8, 0x15E1730}, 0x60, {REL::ID(32106), 0, 0x4C1F10, 0x4D2070}, &Locked<31>},  //    slot 12 (leave)
    {{REL::ID(190249), 0, 0x1569900, 0x15E1678}, 0x58, {REL::ID(32097), 0, 0x4C1C20, 0x4D1D80}, &Locked<32>},  // WP bhkPlaceableWater slot 11
    {{REL::ID(190249), 0, 0x1569900, 0x15E1678}, 0x60, {REL::ID(32098), 0, 0x4C1C30, 0x4D1D90}, &Locked<33>},  //    slot 12
    {{REL::ID(204837), 0, 0x1626120, 0x169CFA0}, 0x40, {REL::ID(32124), 0, 0x4C2E80, 0x4D2FE0}, &Locked<34>},  // WP bshkAutoWater slot 8
    {{REL::ID(204837), 0, 0x1626120, 0x169CFA0}, 0x50, {REL::ID(32125), 0, 0x4C2EC0, 0x4D3020}, &Locked<35>},  //    slot 10
};

// ---- H1: while a worker holds the world lock on loan, its owner is the worker, so the stepping thread's own take of it
// would wait on its own write hold for ever. That take runs inside the listener lock, where no loan is out and the
// stepping thread is the owner again: a re-entrant take. Only the stepping thread does so: another thread would wait on
// the write bit holding the listener lock, and the step with it. Releases need nothing (no owner check).
using TakeFn = void (*)(WorldLock*);
Addr g_take[2];                 // 0 LockForRead, 1 LockForWrite (originals)
std::atomic<LONG> g_stepper{};  // the thread running M, else 0
std::uint32_t g_lentTakes;      // LentTake's lent path, counted under g_listenerLock (the kDataLoaded probe)
template <int I>
void LentTake(WorldLock* lock) {
    if (lock != g_lent.load(std::memory_order_relaxed) || g_stepper.load(std::memory_order_relaxed) != static_cast<LONG>(GetCurrentThreadId()))
        return reinterpret_cast<TakeFn>(g_take[I])(lock);
    EnterCriticalSection(&g_listenerLock);
    ++g_lentTakes;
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
// +0x10).
int g_memCap = 8;  // the ini, 8 to 64 (8 = stock)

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
constexpr std::uint8_t kInline = 0;           // C2's byte as in its window: RunMt runs the single-thread step (CheckTakes)

struct StepEnd {
    ~StepEnd() { ResetSolverArena(); }  // SA: after either step returned, every job of it done
};
// JC: the broadphase job (AE 81098) counts an island's collide jobs as ceil(sectors / world+0x160) over its track at
// +0x78 plus ceil(sectors / world+0x164) over its track at +0x98 (sector count at track +0x10), and Havok keeps that count
// and each job's first index in 16 bits: past 32767 the job header's size wraps and the step crashes (efdose, 51848 jobs).
// Type 2 has no such count. Before each multithreaded step the largest active island's count (world +0x40/+0x48, the
// islands the step's begin queues one job each for: a few, as type 3 packs small ones) is taken; above kJobCap the step
// runs single-threaded. The tracks grow inside the step, so the cap leaves 4x room; a one-step blow-up past it is not caught.
constexpr std::int64_t kJobCap = 8192;
std::int64_t MostIslandJobs(Addr world) {
    const auto mid = std::max(*reinterpret_cast<const std::int32_t*>(world + 0x160), 1), narrow = std::max(*reinterpret_cast<const std::int32_t*>(world + 0x164), 1);
    const auto* islands = reinterpret_cast<const Addr*>(Read(world + 0x40));
    std::int64_t most = 0;
    for (auto i = *reinterpret_cast<const std::int32_t*>(world + 0x48) - 1; i >= 0; --i) {
        const std::int64_t a = *reinterpret_cast<const std::int32_t*>(islands[i] + 0x88), b = *reinterpret_cast<const std::int32_t*>(islands[i] + 0xA8);
        const auto jobs = (std::max<std::int64_t>(a, 0) + mid - 1) / mid + (std::max<std::int64_t>(b, 0) + narrow - 1) / narrow;
        most = std::max({most, jobs, b / 2});  // a track's sector count is a u16 too (+0x98's at most 4 a job): 4x room below 65535 as well
    }
    return most;
}
int RunMt(Addr world, Addr queue, Addr pool, float dt) {  // world: the hkpWorld; +0x430 its bhkWorld
    if (const auto to = TimeChangeWatch(); to && g_logStartup) {  // TC, before every route below
        const auto by = ModuleName(to);
        SKSE::log::warn(MT_NAME ": time-change fix: off, the time step call no longer reaches it ({})", by.empty() ? std::format("code at {:X}", to) : by);
    }
    const StepEnd end;
    const auto tid = static_cast<LONG>(GetCurrentThreadId());
    // B: another world's step (or a nested one) already runs M: this one runs the single-thread step and touches no global
    if (LONG none = 0; !g_stepper.compare_exchange_strong(none, tid)) {
        static std::atomic_flag warned;
        if (!warned.test_and_set() && g_logStartup) SKSE::log::warn(MT_NAME ": STEP_OVERLAP: a step began while another ran; it ran single-threaded");
        tl_alone = none != tid;  // another thread runs M; a nested step on this thread keeps the (recursive) lock
        const auto result = g_stepSt(world, dt);
        tl_alone = false;
        return result;
    }
    // C2 and JC run the single-thread step owning g_stepper (g_lent stays null), so a step beside them takes B
    if (g_tasksQueued && !*g_tasksQueued) {  // C2
        const auto result = g_stepSt(world, dt);
        g_stepper = 0;
        return result;
    }
    if (const auto jobs = g_jobCap ? MostIslandJobs(world) : 0; jobs > kJobCap) {  // JC (the layout check passed)
        static std::atomic_flag said;
        if (!said.test_and_set() && g_logStartup)
            SKSE::log::warn(MT_NAME ": island job cap: an island needs {} collide jobs (cap {}, Havok's limit 32767); such steps run single-threaded (first this session)", jobs, kJobCap);
        const auto result = g_stepSt(world, dt);
        g_stepper = 0;
        return result;
    }
    const auto bhk = *reinterpret_cast<Addr*>(world + 0x430);
    const auto lock = bhk ? reinterpret_cast<WorldLock*>(bhk + 0xC598) : nullptr;
    g_lent = lock && lock->owner == tid ? lock : nullptr;
    g_world = world;
    const bool own = g_spin && g_spin->owner == tid;
    if (own) g_spinHolder = tid;  // H2: the stepping thread's own hold; else H3's holder stays (ExtStep owns it)
    const auto result = g_mtStep(world, queue, pool, dt);
    EnterCriticalSection(&g_listenerLock);  // P3: a loan still out (Locked<> on any thread) returns before the clear, as in ExtStep
    if (own) g_spinHolder = 0;
    g_lent = nullptr, g_world = 0;
    LeaveCriticalSection(&g_listenerLock);
    g_stepper = 0;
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
// LG: a game thread may add a listener mid-step (DCC, Object Impact Framework), so the count N at a + Off is read once:
// on 0 the game's own fire, which reads it again, is not called; it would call nothing but stores a at b + Fired (C3's
// entries) and returns count - 1 in eax. Another DLL's hook there is still called: a call hook (g_plain false) or a jump
// hook put at the fire's start after ours (its first byte E9, read on each call).
template <int I, std::size_t Off, class N, int Fired = -1>
Addr LockedIf(Addr a, Addr b, Addr c, Addr d) {
    if (*reinterpret_cast<const N*>(a + Off)) return Locked<I>(a, b, c, d);
    if (!g_plain[I] || *reinterpret_cast<const std::uint8_t*>(g_listener[I]) == 0xE9) return g_listener[I](a, b, c, d);
    if constexpr (Fired >= 0) *reinterpret_cast<Addr*>(b + Fired) = a;
    return 0xFFFFFFFF;
}
// A function start `at` gets an E9 to `to` (through a jump in g_code), its bytes up to `len` nops, as one 8-byte store
// (a function start is 16-aligned; other threads may run it meanwhile). E9, so a later hooker that chains through an E9
// (No Grass In Objects NG from 12 Nov 2026) calls this hook.
void Branch(Addr at, Addr to, std::size_t len = 5) {
    std::uint8_t jump[14] = {0xFF, 0x25};  // jmp [rip]
    std::memcpy(jump + 6, &to, sizeof(to));
    const auto thunk = reinterpret_cast<Addr>(std::memcpy(g_code.allocate(sizeof(jump)), jump, sizeof(jump)));
    std::uint8_t patch[8];
    std::memcpy(patch, reinterpret_cast<const void*>(at), sizeof(patch));
    const auto rel = static_cast<std::int32_t>(thunk - (at + 5));
    patch[0] = 0xE9;
    std::memcpy(patch + 1, &rel, sizeof(rel));
    std::memset(patch + 5, 0x90, len - 5);
    LONG64 value;
    std::memcpy(&value, patch, sizeof(value));
    DWORD old;
    VirtualProtect(reinterpret_cast<void*>(at), sizeof(patch), PAGE_EXECUTE_READWRITE, &old);
    InterlockedExchange64(reinterpret_cast<volatile LONG64*>(at), value);
    VirtualProtect(reinterpret_cast<void*>(at), sizeof(patch), old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), sizeof(patch));
}
// fn's first 6 bytes (whole instructions, none rip-relative) become an E9 to `to` and a nop; returns a stub running them,
// then fn + 6. `out`, when given, gets the stub before the jump is written (fn may run on other threads meanwhile).
Addr Detour(Addr fn, Addr to, Addr* out = nullptr) {
    std::uint8_t stub[20] = {};
    std::memcpy(stub, reinterpret_cast<const void*>(fn), 6);
    stub[6] = 0xFF, stub[7] = 0x25;  // jmp [rip]
    const Addr next = fn + 6;
    std::memcpy(stub + 12, &next, sizeof(next));
    const auto at = reinterpret_cast<Addr>(std::memcpy(g_code.allocate(sizeof(stub)), stub, sizeof(stub)));
    if (out) *out = at;
    Branch(fn, to, 6);
    return at;
}

// ---- The late self-check: each code write of this mod (n bytes at its site + off, 8 = a pointer) and what a later
// difference means: kStep the single-thread step for the session, kTakes as kStep unless CheckTakes' probe passed,
// kSplit the driver split off, kWarn one warning (A and CP: bypassed, the game's own code runs, no lock involved; M: see its Note);
// chain: another DLL's E8 there calls on to this mod's hook.
enum Group : std::uint8_t { kStep, kTakes, kSplit, kWarn };
struct Mark {
    const char* part;
    const Site* site;
    std::ptrdiff_t off;
    std::uint64_t bytes;
    std::uint8_t n;
    Group group;
    bool chain;
};
std::vector<Mark> g_marks;
void Note(const char* part, const Site& s, std::ptrdiff_t off, std::uint8_t n, Group group, bool chain = false) {
    Mark m{part, &s, off, 0, n, group, chain};
    std::memcpy(&m.bytes, reinterpret_cast<const void*>(At(s) + off), n);
    g_marks.push_back(m);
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

// Precision: a pool thread keeps its Havok thread memory for the session (it never exits; Precision frees ease actions
// on it) and runs jobs only inside Batch, in the post-step.
DWORD WINAPI PoolThread(void* param) {
    const auto slot = reinterpret_cast<std::size_t>(param);
    SetThreadDescription(GetCurrentThread(), std::format(L"MPNG pool {}", slot).c_str());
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
        for (auto j = g_jobs.begin(); j != g_jobs.end(); ++j)  // Precision: each driver once per batch; a repeat runs serially
            if (std::ranges::find(j + 1, g_jobs.end(), j->driver, &Job::driver) != g_jobs.end()) {
                tl_state = State::Off;
                return g_update(driver, scratch);
            }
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

// V: the post-step. Stock runs unchanged; its update calls go through DriverCall. Precision: the split hooks the post-step
// only, never the pre-step (slot 1), where Precision's DriveToPose keeps unlocked function-static vectors.
static_assert(kPostStepSlot.add == 0x10, "the post-step's slot (2), not the pre-step's");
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

// ---- PI: post-integrate listeners (world +0x218/+0x220, island +0x238/+0x240), fired only by the single-thread integrate
// (61809). The MT finish call (61417 +0x50): islands before it (still locked), the world after it (unlocked), as there.
using FinishFn = int (*)(Addr world, Addr queue, Addr pool);
FinishFn g_finish = nullptr;
void (*g_islandFire)(Addr, Addr, Addr) = nullptr;
void (*g_worldFire)(Addr, Addr) = nullptr;
int Finish(Addr world, Addr queue, Addr pool) {
    if (*reinterpret_cast<std::int32_t*>(world + 0x240))
        for (auto i = *reinterpret_cast<std::int32_t*>(world + 0x48) - 1; i >= 0; --i)
            g_islandFire(world, reinterpret_cast<Addr*>(Read(world + 0x40))[i], world + 0x2B0);
    const auto result = g_finish(world, queue, pool);
    if (*reinterpret_cast<std::int32_t*>(world + 0x220)) g_worldFire(world, world + 0x2B0);
    return result;
}

// ---- CP: the constraint colouring (AE 81097), called once at AE 81096 +0x92D with the island in p1, reads first each
// entity's +0xF8..+0x109 (entities at p1+0x60, count at p1+0x68), then its 0x40-byte entries (array +0x100, u16 count
// +0x108). ColourPf prefetches those lines, entries 16 entities behind the entities, then makes the stock call. It loads
// only what the stock loop loads right after on this thread and stores nothing; a prefetch never faults.
constexpr Site kColourCall{REL::ID(81096), 0x92D, 0xE5E35D, 0xEBA5AD}, kColour{REL::ID(81097), 0, 0xE5E420, 0xEBA670};
using ColourFn = void (*)(Addr, char, Addr, Addr*, Addr*);
ColourFn g_colour;
bool g_colourPf = true;  // the ini; cleared when a site differs
void ColourAhead(Addr island) {
    const auto* ents = reinterpret_cast<const Addr*>(Read(island + 0x60));
    const int n = *reinterpret_cast<const int*>(island + 0x68);
    if (n <= 0) return;
    for (int i = 0; i < n + 16; ++i) {
        if (i < n) {
            _mm_prefetch(reinterpret_cast<const char*>(ents[i] + 0xF8), _MM_HINT_T0);
            _mm_prefetch(reinterpret_cast<const char*>(ents[i] + 0x109), _MM_HINT_T0);
        }
        if (i < 16) continue;
        const Addr e = ents[i - 16], base = Read(e + 0x100);
        const Addr end = base + *reinterpret_cast<const std::uint16_t*>(e + 0x108) * Addr{0x40};
        for (Addr line = base & ~Addr{63}; line < end; line += 64) _mm_prefetch(reinterpret_cast<const char*>(line), _MM_HINT_T0);
    }
}
void ColourPf(Addr p1, char p2, Addr p3, Addr* p4, Addr* p5) {
    ColourAhead(p1);
    g_colour(p1, p2, p3, p4, p5);
}

// ---- DL: hkpEntity::activate (AE 60849) and deactivate (60850) append the island to the world's dirty-island list
// (index at island +0x2E, array world +0x60/+0x68, grown by a realloc) through 61525 and 61523 with no lock; the
// broadphase job's append (61524) holds the world's critical section (+0x138) around the same code. Under type 3 a
// listener on a worker that wakes or sleeps a body races that job on another worker: a lost wake or sleep, or a corrupt
// heap. Their calls hold the section too. Inside it only the allocator's own lock is taken, as in 61524 (no cycle with
// the world lock, the listener lock or +0x128); a Windows critical section is re-entrant. 61524 clears the island's
// flag bits (+0x32) before it enters: its call holds the section too, so an activate's flag set in between is not lost.
constexpr FireCall kMarkCalls[] = {{{REL::ID(60849), 0x4B, 0xA6C77B, 0xAA717B}, {REL::ID(61525), 0, 0xA838B0, 0xABE2B0}},
                                   {{REL::ID(60850), 0xC6, 0xA6C8C6, 0xAA72C6}, {REL::ID(61523), 0, 0xA837B0, 0xABE1B0}},
                                   {{REL::ID(81098), 0x95, 0xE5F245, 0xEBB495}, {REL::ID(61524), 0, 0xA83820, 0xABE220}}};
using MarkFn = void (*)(Addr, Addr);
MarkFn g_mark[3];
template <int I>
void LockedMark(Addr world, Addr island) {
    const auto cs = reinterpret_cast<LPCRITICAL_SECTION>(Read(world + 0x138));  // null in a world built single-threaded
    if (cs) EnterCriticalSection(cs);
    g_mark[I](world, island);
    if (cs) LeaveCriticalSection(cs);
}
// DQ: deactivate (60850) splits a sparse island (+0x78), rebuilding the island arrays other workers iterate; a listener's
// setActivated(false) ran it on a worker. 60852 queues it as op 0x23 while the world's critical operations are locked
// (+0xF8, from stepBegin to the step's finish, where the stepping thread runs the queue), else calls 60850 at once.
constexpr FireCall kDeactivateCalls[] = {{{REL::ID(78088), 0x64, 0xDB36B4, 0xE08634}, {REL::ID(60850), 0, 0xA6C800, 0xAA7200}},
                                         {{REL::ID(78680), 0x48, 0xDDCBC8, 0xE31088}, {REL::ID(60850), 0, 0xA6C800, 0xAA7200}}};
constexpr Site kDeactivateQueued{REL::ID(60852), 0, 0xA6C930, 0xAA7330};
// SC: a soft-contact modifier (0x1a) keeps the solver's two velocity blocks in process globals between the contact
// constraint's slot 19 (62368, saved by 61839) and slot 20 (62369, blended back by 61840); islands step at once on several
// workers, so one island read another's. Both calls run on one thread in turn: these thunks do what 61839 and 61840 do,
// with a per-thread copy. Havok's adder has no caller in the game; only a mod that adds the modifier reaches them.
constexpr FireCall kSoftCalls[] = {{{REL::ID(62368), 0xD4, 0xAAEA04, 0xAE9404}, {REL::ID(61839), 0, 0xA91ED0, 0xACC8D0}},
                                   {{REL::ID(62369), 0x175, 0xAAEBB5, 0xAE95B5}, {REL::ID(61840), 0, 0xA91F10, 0xACC910}}};
thread_local float tl_soft[16];
void SoftSave(Addr, Addr, Addr, const float* a, Addr, const float* b) { std::memcpy(tl_soft, a, 32), std::memcpy(tl_soft + 8, b, 32); }
void SoftBlend(Addr atom, Addr, Addr, Addr, float* a, Addr, float* b) {  // v = (1 - f) * saved + v * f, f the atom's +0x30
    const auto f = _mm_set1_ps(*reinterpret_cast<const float*>(atom + 0x30)), g = _mm_sub_ps(_mm_set1_ps(1.0f), f);
    for (int i = 0; i < 4; ++i) {
        float* v = (i < 2 ? a : b) + (i & 1) * 4;
        _mm_storeu_ps(v, _mm_add_ps(_mm_mul_ps(g, _mm_loadu_ps(tl_soft + i * 4)), _mm_mul_ps(_mm_loadu_ps(v), f)));
    }
}
// AR: the behaviour update (63568) samples a graph's pose on the physics step's own job pool (built only under type 3)
// when its byte argument is set (the update data's +0x2D: Actor::ModifyAnimationUpdateData sets it from
// bUseSPUGenerate:Animation, default 0, for an actor not in ragdoll); that pool serves one master (one queue, one flag,
// start semaphores of max count 1), so two animation job threads at once, or one beside a step, lose a start release and
// wait for ever (a player's 1.5.97 dump: six animation threads; reproduced on 1.1.5 in havokmt/dump-player1/REPRO-1118.md). Its one call (63589 +0x7C) passes 0, the update thread's own sampling (58343),
// as the game without this mod; the byte picks only the route.
constexpr FireCall kAnimCall{{REL::ID(63589), 0x7C, 0xAEFCDC, 0xB2AA6C}, {REL::ID(63568), 0, 0xAEC380, 0xB26EE0}};
using AnimFn = void (*)(Addr, char);
AnimFn g_anim = nullptr;
void AnimUpdate(Addr graph, char pool) {  // pool: what the update asked for, never passed on
    g_anim(graph, 0);
}
// SG: the colouring (81097) sizes each constraint's schema slot in a task segment before the job-3 contact callbacks run; a
// callback that adds a response modifier, a contact point or rolling friction grows the schema after that, and the build
// job (81102) writes on into the next segment, built by another worker: a corrupt schema, the solver's endless loop.
// Both builder calls (64787 a contact, 64767 the rest) go through a stub that adds rdi, the segment end (task +0x20,
// loaded at +0xDD, callee-saved); r9 is the cursor. A schema that would not leave the 0x10 bytes for the job's goto or
// end marker is not built this step: no bytes, cursor unchanged, as the game's own ignore modifier (64767's case 0x1E).
// The constraint keeps last step's solver results. Not caught: a callback that reallocates the atoms (the task keeps the
// old pointer).
constexpr Site kBuildJob{REL::ID(81102), 0, 0xE5FFD0, 0xEBC220};
constexpr FireCall kBuildCalls[] = {{{REL::ID(81102), 0x1A0, 0xE60170, 0xEBC3C0}, {REL::ID(64787), 0, 0xB47910, 0xB826F0}},
                                    {{REL::ID(81102), 0x1AC, 0xE6017C, 0xEBC3CC}, {REL::ID(64767), 0, 0xB425C0, 0xB7D3A0}}};
constexpr Site kSchemaInfo{REL::ID(61834), 0, 0xA91A90, 0xACC490};  // (atoms, size, info): info[1] the schema size
// RM: the three reads of hkpEntity+0x13A (contact create, addModifier, removeModifier); 7 reserves 0x1A0 per contact, so a
// callback's modifier add nets 0 and its schema keeps its slot (havokmt/truefix/PLAN.md).
constexpr Site kModFlags[] = {{REL::ID(62249), 0x173, 0xAA4383, 0xADED83}, {REL::ID(62252), 0x154, 0xAA4A74, 0xADF474}, {REL::ID(62253), 0xD9, 0xAA4BD9, 0xADF5D9}};
using BuildFn = void (*)(Addr, Addr, Addr, Addr*);
BuildFn g_build[2];
std::atomic_flag g_slotSaid;
std::uint32_t SchemaNeed(Addr atom, std::uint32_t size) {  // the schema bytes the atoms build now
    std::uint32_t need = 0;
    for (std::uint16_t type; (type = *reinterpret_cast<const std::uint16_t*>(atom)) > 0x19;) {  // response modifiers
        if (type == 0x1E) return need + 0x10;  // ignore: a 0x20-byte header, then taken back (+0x10 here and the margin cover it)
        need += type == 0x1B || type == 0x1D ? 0x60 : type == 0x1F ? 0xE0 : 0;
        size = *reinterpret_cast<const std::uint16_t*>(atom + 0x12), atom = Read(atom + 0x18);
    }
    alignas(16) std::int32_t info[8]{};
    if (*reinterpret_cast<const std::uint16_t*>(atom) == 1) {  // a bridge (breakable, malleable, chain): its data's getConstraintInfo
        const Addr data = Read(atom + 0x10);
        reinterpret_cast<void (*)(Addr, std::int32_t*)>(Read(Read(data) + 0x90))(data, info);
    } else
        reinterpret_cast<void (*)(Addr, std::uint32_t, std::int32_t*)>(At(kSchemaInfo))(atom, size, info);
    return need + info[1];
}
template <int I>  // 0: 64787 (atoms, info, flag, cursor); 1: 64767 (atoms, size, info, cursor)
void GuardedBuild(Addr atoms, Addr a2, Addr a3, Addr* cursor, Addr end) {
    if (*cursor + SchemaNeed(atoms, I ? static_cast<std::uint32_t>(a2) : 0) + 0x10 <= end) return g_build[I](atoms, a2, a3, cursor);
    if (!g_slotSaid.test_and_set() && g_logStartup)
        SKSE::log::warn(MT_NAME ": slot guard: a constraint's schema outgrew its slot (a contact callback grew it); "
                        "it was skipped for that step (first this session)");
}
Addr SlotStub(Addr guard) {  // sub rsp,38h; mov [rsp+20h],rdi; call [rip+9]; add rsp,38h; ret; guard at +24
    std::uint8_t stub[32] = {0x48, 0x83, 0xEC, 0x38, 0x48, 0x89, 0x7C, 0x24, 0x20, 0xFF, 0x15, 0x09, 0, 0, 0, 0x48, 0x83, 0xC4, 0x38, 0xC3};
    std::memcpy(stub + 24, &guard, sizeof(guard));
    return reinterpret_cast<Addr>(std::memcpy(g_code.allocate(sizeof(stub)), stub, sizeof(stub)));
}

// ---- Solver buffer. An island whose solver estimate passes the buffer stopped the game (the stock step retries for
// ever, the multithreaded step's Havok assert ends the process) until SO. SB: SolverBufferMB, when the size reads 0x400000.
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
// A call site of M, A, F or C3: the game's call of `target`, or another DLL's call hook there (an E8 into that DLL), which
// this mod's thunk then calls on the same thread as the game would; one line names the DLL. Q1, G1, HS and the split's
// calls stay exact: their thunks must reach the game's own function.
bool CallOrChain(const Site& site, Addr target, std::ptrdiff_t off = 0) {
    const auto at = At(site) + off;
    if (CallTo(at, target)) return true;
    const auto dll = *reinterpret_cast<const std::uint8_t*>(at) == 0xE8 ? ModuleName(RipTarget(at, 5)) : ""s;
    if (!dll.empty() && g_logStartup) SKSE::log::info(MT_NAME ": {} chains onto {}'s hook", Where(site, off), dll);
    return !dll.empty();
}
using RemoveFn = void (*)(Addr, Addr);
RemoveFn g_hscfRemove = nullptr;
void RemoveThenTrim(Addr e, Addr l) { g_hscfRemove(e, l); TrimContactListeners(e); }  // CL beside HSCF

// A step-critical hook bypassed: RunMt runs the single-thread step (as C2's window) from the next step on, for the
// session; the driver split stops with it. One warning.
void Off(const std::string& why, std::string_view hint = {}) {
    if (std::exchange(g_tasksQueued, &kInline) == &kInline) return;
    g_driverSplit = false, g_split = false;
    if (g_logStartup) SKSE::log::warn(MT_NAME ": {}; multithreading off, the single-thread step runs this session{}", why, hint);
}
void OffAt(const char* part, const Site& s, std::ptrdiff_t off = 0) {  // Off, naming the site and the DLL there
    Diff d;
    d.Check(false, part, s, off);
    Off("another mod changed " + d.Said());
}

// ---- KF: Havok's product key check (64814) keeps a byte flag per caller: 0 at its entry, 1 after its parse. Each of the
// ten callers tests its flag, calls the check while it is 0 and returns at once if it still reads 0, so a worker reading
// the 0 another thread's first check just wrote skipped a solver batch, a MOPP query or an agent once. The check only
// parses the key string in the exe and writes the flag, and nothing else writes the flags: one call per unset flag at
// plugin load, before any Havok thread runs, sets each to 1 for good. No game byte changes.
constexpr Site kKeyCheck{REL::ID(64814), 0, 0xB4B7C0, 0xB865A0};
// each caller's cmp byte [flag],0 (80 3D rel32 00); 64742 and 64744 share one flag
constexpr Site kKeyFlags[] = {{REL::ID(62402), 0x19, 0xAB2C99, 0xAED699}, {REL::ID(62405), 0x1C, 0xAB3E5C, 0xAEE85C},
                              {REL::ID(62407), 0x24, 0xAB4894, 0xAEF294}, {REL::ID(62413), 0xF, 0xAB681F, 0xAF121F},
                              {REL::ID(62414), 0x17, 0xAB6F37, 0xAF1937}, {REL::ID(62417), 0x18, 0xAB7978, 0xAF2378},
                              {REL::ID(64742), 0x23, 0xB36393, 0xB71173}, {REL::ID(64744), 0x15, 0xB3A855, 0xB75635},
                              {REL::ID(64808), 0x17, 0xB4B247, 0xB86027}, {REL::ID(67550), 0x17, 0xBE79F7, 0xC228A7}};
// KF2: hkb's own key check 60080, the same head, and its one caller 60079's cmp [flag],sil (40 38 35 rel32; sil is 0),
// which skips a behaviour graph generate pass when it reads 0. Behaviour jobs (type 7) run on the Havok workers too.
constexpr Site kKeyCheck2{REL::ID(60080), 0, 0xA4E460, 0xA88E10};
constexpr Site kKeyFlag2{REL::ID(60079), 0x11F, 0xA4E0BF, 0xA88A6F};
std::string g_keyFlags;  // the install line's part
void PrimeKeyFlags() {  // mov [rsp+8],rbx; mov [rsp+10h],rsi; push rdi; sub rsp,20h; or r9d,-1; mov byte [rcx],0
    constexpr auto head = "\x48\x89\x5C\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xEC\x20\x41\x83\xC9\xFF\xC6\x01\x00"sv;
    std::string differ;
    int primed = 0;
    const auto name = [&](const Site& s) { differ += (differ.empty() ? "" : ", ") + Where(s); };
    const auto prime = [&](const Site& check, Addr flagAt) {
        auto* flag = reinterpret_cast<std::uint8_t*>(flagAt);
        if (!*flag) reinterpret_cast<std::int64_t (*)(std::uint8_t*)>(At(check))(flag);
        primed += *flag != 0;
    };
    const bool same = Bytes(At(kKeyCheck), head);
    if (!same) name(kKeyCheck);
    for (const auto& s : kKeyFlags) {
        if (const auto at = At(s); same && Bytes(at, "\x80\x3D"sv) && !*reinterpret_cast<const std::uint8_t*>(at + 6))
            prime(kKeyCheck, RipTarget(at, 6) + 1);  // the rel32 at +2; the imm8 0 ends the instruction
        else if (same)
            name(s);
    }
    if (!Bytes(At(kKeyCheck2), head))
        name(kKeyCheck2);
    else if (Bytes(At(kKeyFlag2), "\x40\x38\x35"sv))
        prime(kKeyCheck2, RipTarget(At(kKeyFlag2), 7));
    else
        name(kKeyFlag2);
    g_keyFlags = std::format("; key flags primed {}/{}{}", primed, std::size(kKeyFlags) + 1, differ.empty() ? "" : " (sites differing: " + differ + ")");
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
    for (int i = 0; i < 2; ++i)  // F: push rbx; sub rsp,20h; then the world's or the entity's listener count
        d.Check(Bytes(At(kFire[i]), i < 1 ? "\x40\x53\x48\x83\xEC\x20\x8B\x81\x60\x02\x00\x00"sv : "\x40\x53\x48\x83\xEC\x20\x0F\xB7\x81\x98\x02\x00\x00"sv),
                "a contact listener fire function", kFire[i]);
    for (int i = 0; i < 6; ++i) d.Check(CallOrChain(kFireCalls[i].at, At(kFireCalls[i].fire)), "a contact listener fire call", kFireCalls[i].at);
    d.Check(CallOrChain(kMtCall, At(kMtStep)), "the world update's multithreaded step call", kMtCall);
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
    g_code.create(kScratchSlots * kScratchSlot + 2048);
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
    Note("triangle decoder", kDecodeA, 3, 6, kStep), Note("triangle decoder", kDecodeB, 2, 6, kStep);
    g_queue = reinterpret_cast<QueueFn>(g_code.write_call<5>(queueAt, &Queue));
    g_router = reinterpret_cast<RouterFn>(g_code.write_call<5>(routerAt, &Router));
    Note("job queue call", kQueueCall, 0, 5, kStep), Note("worker router call", kRouterCall, 0, 5, kStep);
    g_mm = At(kMemoryManager);
    g_scrapOf = reinterpret_cast<ScrapOfFn>(At(kScrapOf));
    REL::Relocation<Addr> lifoTable{lifo};  // S
    g_lifoAlloc = reinterpret_cast<LifoAllocFn>(lifoTable.write_vfunc(1, &LifoAlloc));
    g_lifoFree = reinterpret_cast<LifoFreeFn>(lifoTable.write_vfunc(2, &LifoFree));
    Note("the Havok temp allocator vtable", kLifo, 8, 8, kStep), Note("the Havok temp allocator vtable", kLifo, 0x10, 8, kStep);
    InitializeCriticalSection(&g_listenerLock);
    for (std::size_t i = 0; i < std::size(kListeners); ++i) {  // P3, G3, c, WP
        g_listener[i < 5 ? i : i + 23] = reinterpret_cast<ListenerFn>(REL::Relocation<Addr>(At(kListeners[i].table)).write_vfunc(kListeners[i].offset / 8, kListeners[i].wrapper));
        Note("a listener vtable", kListeners[i].table, kListeners[i].offset, 8, kStep);
    }
    if (g_logStartup && Amf(reinterpret_cast<Addr>(g_listener[0]))) SKSE::log::info(MT_NAME ": the contact point listener runs AnimationMotionFix.dll's hook under the listener lock");
    for (const auto& s : kCompactions) {  // CL: js -> jmp
        const std::uint8_t jmp = 0xEB;
        REL::safe_write(At(s), &jmp, 1);
        Note("a contact listener list", s, 0, 1, kStep);
    }
    std::uint8_t stub[17] = {0x4C, 0x89, 0xD9, 0xFF, 0x25};  // mov rcx,r11; jmp [rip]: TrimContactListeners
    const auto trim = reinterpret_cast<Addr>(&TrimContactListeners), ret = At(kRemoveListener) + 0x4A;
    std::memcpy(stub + 9, &trim, sizeof(trim));
    const auto at = reinterpret_cast<Addr>(std::memcpy(g_code.allocate(sizeof(stub)), stub, sizeof(stub)));
    const auto rel = static_cast<std::int32_t>(at - (ret + 5));  // g_code is within 2 GB of the game's code
    std::uint8_t jump[5] = {0xE9};
    std::memcpy(jump + 1, &rel, sizeof(rel));
    REL::safe_write(ret, jump, sizeof(jump));  // CL: the ret becomes jmp to the stub
    Note("the contact listener remove", kRemoveListener, 0x4A, 5, kStep);
    using Entity = std::uint16_t;
    const ListenerFn fire[] = {&Locked<5>, &LockedIf<6, 0x298, Entity>};
    for (int i = 0; i < 2; ++i) {  // F at the start: 4 callers each, 2 of them contact-manager vfuncs
        g_listener[5 + i] = reinterpret_cast<ListenerFn>(Detour(At(kFire[i]), reinterpret_cast<Addr>(fire[i])));
        g_plain[5 + i] = true;
        Note("a contact listener fire function", kFire[i], 0, 5, kStep);
    }
    if (REL::Module::IsVR()) {  // D at the start: 3 callers, and HIGGS owns the call site H
        g_stepOriginal = reinterpret_cast<StepFn>(Detour(At(kStepDelta), reinterpret_cast<Addr>(&StepDeltaTime)));
        Note("the single-thread step", kStepDelta, 0, 5, kStep);
    }
    g_stepSt = REL::Module::IsVR() ? g_stepOriginal : reinterpret_cast<StepFn>(At(kStepDelta));
    const auto queued = At(kTasksQueued);  // C2: the byte 1; D mov [rsp+8],rbx; push rdi (VR: checked above, then detoured)
    if (const bool q = *reinterpret_cast<const std::uint8_t*>(queued) == 1; q && (REL::Module::IsVR() || Bytes(At(kStepDelta), "\x48\x89\x5C\x24\x08\x57"sv)))
        g_tasksQueued = reinterpret_cast<const std::uint8_t*>(queued);
    else  // a destruction on a worker mid-step: the single-thread step (set after C2, which it overrides)
        OffAt("load-time destruction kept on the stepping thread", q ? kStepDelta : kTasksQueued);
    const ListenerFn call[] = {&Locked<7>, &LockedIf<8, 0x298, Entity>, &LockedIf<9, 0x298, Entity>, &Locked<10>, &LockedIf<11, 0x298, Entity>,
                               &LockedIf<12, 0x298, Entity>, &LockedIf<13, 0x1E0, std::uint32_t>, &LockedIf<14, 0x1E0, std::uint32_t>,
                               &LockedIf<15, 0x270, std::uint32_t>, &LockedIf<16, 0x270, std::uint32_t>, &LockedIf<17, 0x270, std::uint32_t>,
                               &LockedIf<18, 0x270, std::uint32_t>, &LockedIf<19, 0x1E0, std::uint32_t>, &LockedIf<20, 0x1E0, std::uint32_t>,
                               &LockedIf<21, 0x1E0, std::uint32_t>, &LockedIf<22, 0x1E0, std::uint32_t>, &LockedIf<23, 0x1E0, std::uint32_t>,
                               &Locked<24>};
    for (int i = 0; i < 18; ++i)  // F's checked above; C3's apart: unlocked on a worker, a listener could hang or corrupt
        if (i < 6 || CallOrChain(kFireCalls[i].at, At(kFireCalls[i].fire))) {
            g_listener[7 + i] = reinterpret_cast<ListenerFn>(g_code.write_call<5>(At(kFireCalls[i].at), call[i]));
            g_plain[7 + i] = reinterpret_cast<Addr>(g_listener[7 + i]) == At(kFireCalls[i].fire);
            Note("a contact listener fire call", kFireCalls[i].at, 0, 5, kStep);  // a late E8 is not proven to reach Locked: Off
        } else
            OffAt("a contact listener fire call", kFireCalls[i].at);
    const ListenerFn other[] = {&LockedIf<25, 0x298, Entity, 0x18>, &LockedIf<26, 0x298, Entity, 0x20>, &LockedIf<27, 0x298, Entity, 0x10>};
    for (int i = 0; i < 3; ++i)  // C3 at the start (5, 4 and 2 callers): push rbx; sub rsp,20h; mov [rsp+38h],rsi
        if (const auto f = At(kOtherFire[i]); Bytes(f, "\x40\x53\x48\x83\xEC\x20\x48\x89\x74\x24\x38"sv)) {
            g_listener[25 + i] = reinterpret_cast<ListenerFn>(Detour(f, reinterpret_cast<Addr>(other[i])));
            g_plain[25 + i] = true;
            Note("a contact listener fire function", kOtherFire[i], 0, 5, kStep);
        } else
            OffAt("a contact listener fire function", kOtherFire[i]);
    // H1 at the start: every BSReadWriteLock take, hundreds of callers.
    const auto read = At(kLockRead), write = At(kLockWrite);  // H1: push rdi; sub rsp,20h / mov [rsp+18h],rsi; push rdi on every game
    if (const bool r = Bytes(read, "\x40\x57\x48\x83\xEC\x20"sv); r && Bytes(write, "\x48\x89\x74\x24\x18\x57"sv)) {
        Detour(read, reinterpret_cast<Addr>(&LentTake<0>), &g_take[0]);
        Detour(write, reinterpret_cast<Addr>(&LentTake<1>), &g_take[1]);
        Note("the world lock's take", kLockRead, 0, 5, kTakes), Note("the world lock's take", kLockWrite, 0, 5, kTakes);
    }  // else CheckTakes falls back
    g_mtStep = reinterpret_cast<MtStepFn>(g_code.write_call<5>(At(kMtCall), REL::Module::IsVR() ? &MtStep : &RunMt));  // M
    // a step past M is not caught (the maintainer, 1 Dec: no known mod; as 1.1.4)
    Note("the world update's multithreaded step call", kMtCall, 0, 5, kWarn, true);
    {  // JC: the layout MostIslandJobs reads, as the broadphase job reads it
        const auto at = At(kCollideLayout);
        Diff jc;
        jc.Check(Bytes(at, "\x48\x8D\x81\x98\x00\x00\x00"sv) && Bytes(at + 0x11, "\x48\x8D\x41\x78"sv), "the broadphase job's collide tracks", kCollideLayout);
        jc.Check(Bytes(at + 0x2C, "\x41\x8B\x99\x60\x01\x00\x00\xEB\x07\x41\x8B\x99\x64\x01\x00\x00\x8B\x79\x10"sv), "the broadphase job's collide tracks",
                 kCollideLayout, 0x2C);
        g_jobCap = !jc.part;
        if (g_logStartup && jc.part) SKSE::log::warn(MT_NAME ": island job cap is OFF (the rest is on): another mod changed {}", jc.Said());
        else if (g_logStartup) SKSE::log::info(MT_NAME ": island job cap: on ({} collide jobs an island; layout {}, at the step call {})", kJobCap, Where(kCollideLayout), Where(kMtCall));
    }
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
        Note("the ragdoll post-step", kPostStep, c.loop1.call(), 5, kSplit), Note("the ragdoll post-step", kPostStep, c.loop2.call(), 5, kSplit);
        Note("the ragdoll root event", kRootDelta, c.event.call(), 5, kSplit), Note("the ragdoll driver update", kDriverUpdate, c.bones.call(), 5, kSplit);
        Note("the post-step listener vtable", kPostStepSlot, 0, 8, kSplit);
    }
    const auto step = At(kMtStep);
    Diff jobs;
    if (g_actionsInJobs) {  // mov rsi,rcx; call the step begin .. cmp [rax+120h],r15b .. cmp byte [rax+120h],0
        jobs.Check(Bytes(step + 0x18, "\x48\x8B\xF1"sv), "the multithreaded step", kMtStep, 0x18);
        jobs.Check(CallOrChain(kMtStep, At(kStepBegin), 0x1B), "the multithreaded step", kMtStep, 0x1B);
        jobs.Check(Bytes(At(kActionsSt) + 0x40C, "\x44\x38\xB8\x20\x01\x00\x00"sv), "the single-thread actions pass", kActionsSt, 0x40C);
        jobs.Check(Bytes(At(kActionsMt) + 0x177, "\x80\xB8\x20\x01\x00\x00\x00"sv), "the integrate job", kActionsMt, 0x177);
    }
    if (jobs.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": actions in jobs are OFF (the rest is on): another mod changed {}", jobs.Said());
        g_actionsInJobs = false;
    } else if (g_actionsInJobs) {
        g_stepBegin = reinterpret_cast<StepBeginFn>(g_code.write_call<5>(step + 0x1B, &StepBegin));
        Note("the multithreaded step", kMtStep, 0x1B, 5, kWarn, true);  // bypassed: the world keeps its own flag, either is Havok's own path
    }
    Diff pi;  // PI: the finish call (or another DLL's E8 there); the two fire functions read their counts first
    pi.Check(CallOrChain(kMtStep, At(kFinish), 0x50), "the multithreaded step", kMtStep, 0x50);
    pi.Check(Bytes(At(kIslandFire), "\x40\x53\x48\x83\xEC\x30\x8B\x81\x40\x02\x00\x00"sv), "the island post-integrate fire", kIslandFire);
    pi.Check(Bytes(At(kWorldFire), "\x40\x53\x48\x83\xEC\x20\x8B\x81\x20\x02\x00\x00"sv), "the world post-integrate fire", kWorldFire);
    if (pi.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": post-integrate listeners are OFF (the rest is on): another mod changed {}", pi.Said());
    } else {
        g_islandFire = reinterpret_cast<decltype(g_islandFire)>(At(kIslandFire)), g_worldFire = reinterpret_cast<decltype(g_worldFire)>(At(kWorldFire));
        g_finish = reinterpret_cast<FinishFn>(g_code.write_call<5>(step + 0x50, &Finish));
        Note("the multithreaded step", kMtStep, 0x50, 5, kWarn, true);
    }
    if (g_colourPf) {  // CP: the call (or another DLL's E8 there); count and entities; the per-entity reads; the entry stride
        const auto colour = At(kColour);
        Diff cp;
        cp.Check(CallOrChain(kColourCall, colour), "the constraint colouring call", kColourCall);
        cp.Check(Bytes(colour + 0x65, "\x4C\x63\x66\x68\x33\xDB\x4C\x8B\x7E\x60"sv), "the constraint colouring", kColour, 0x65);
        cp.Check(Bytes(colour + 0x1F0, "\x49\x8B\x1F\x44\x3B\xAB\xF8\x00\x00\x00\x74\x07\x44\x89\xAB\xF8\x00\x00\x00\x0F\xB7\xB3\x08\x01"
                                       "\x00\x00\x41\x83\xED\x80\x48\xC1\xE6\x06\x48\x03\xB3\x00\x01\x00\x00\x48\x8B\x9B\x00\x01\x00\x00"sv),
                 "the constraint colouring", kColour, 0x1F0);
        cp.Check(Bytes(colour + 0x2B8, "\x48\x83\xC3\x40"sv), "the constraint colouring", kColour, 0x2B8);
        if (cp.part) {
            if (g_logStartup) SKSE::log::warn(MT_NAME ": colour prefetch is OFF (the rest is on): another mod changed {}", cp.Said());
            g_colourPf = false;
        } else {
            g_colour = reinterpret_cast<ColourFn>(g_code.write_call<5>(At(kColourCall), &ColourPf));
            Note("the constraint colouring call", kColourCall, 0, 5, kWarn, true);  // bypassed: the stock call, no prefetch
        }
    }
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
        Detour(entry, reinterpret_cast<Addr>(&SpinTake), &g_spinTake);  // at the start: take and release, 6 calls in 3 functions
        Note("the physics update's spin lock helper", kSpinEntry, 0, 5, kStep);
        g_spin = reinterpret_cast<WorldLock*>(At(kSpinLock));
        if (const auto ext = At(kExtStep); Bytes(ext, "\xFF\x90\x90\x01\x00\x00"sv)) {  // H3
            g_code.write_call<6>(ext, &ExtStep);  // its return reads a [rip] that is not there: unused
            Note("the exterior step job", kExtStep, 0, 6, kStep);
        } else  // an unlent hold: a listener on a worker taking it waits for ever
            OffAt("the exterior step job", kExtStep);
    } else
        OffAt("the physics update's spin lock helper", t ? kSpinEntry : kSpinTaker);
    PrimeKeyFlags();  // KF
    return true;
}

// At kDataLoaded: the worker count, then the one install line with the type the game's init chose.
void SwitchOn() {
    auto* holder = reinterpret_cast<std::uint8_t*>(Read(At(kThreads)));
    if (const auto remove = At(kRemoveListener); Hscf(remove)) {  // whichever loaded first, HSCF wrote at its load
        g_hscfRemove = reinterpret_cast<RemoveFn>(remove + 5 + *reinterpret_cast<const std::int32_t*>(remove + 1));
        Branch(remove, reinterpret_cast<Addr>(&RemoveThenTrim));  // at the start, chaining through HSCF's own E9 there
        Note("the contact listener remove", kRemoveListener, 0, 5, kStep);
        if (g_logStartup) SKSE::log::info(MT_NAME ": the contact listener remove runs HavokSolverCrashFix.dll's, then the trim");
    }
    const auto type = *reinterpret_cast<const std::int32_t*>(At(kSimTypeOut));
    // Its one reader (AE 25860) has run: put the setting back, so SaveIniFiles cannot write 4 into the user's Skyrim.ini.
    if (auto& sim = *reinterpret_cast<std::int32_t*>(At(kSimType)); sim == 4) sim = g_simWas;
    if (const Addr system = Read(At(kMemorySystem)); system && ModuleOf(Read(system)))  // SB and S never reached; SA with multithreading
        g_solver = type == 3 ? InstallSolverArena(At(kActionsMt), At(kSolve), Read(system), g_solverMB, g_logStartup ? MT_NAME : nullptr)
                             : "; SolverBufferMB and the stack fix do not apply under another memory system"s;
    else if (system)  // SO
        g_solver += InstallSolverOverflow(system, g_logStartup ? MT_NAME : nullptr);
    const auto rest = (g_actionsInJobs ? "; actions in jobs"s : "; actions in jobs off"s) + g_solver + (g_colourPf ? "; colour prefetch" : "") + g_keyFlags;
    if (type != 3) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": at plugin load iSimType {0} -> 4 and the repairs; at kDataLoaded iSimType back to {0}, "
                        "Havok simulation type {1} (a Skyrim.ini iSimType key, or the setting read before plugin load): multithreading "
                        "off, the repairs unused except the listener-list one{2}",
                        g_simWas, type, "; driver split off" + rest);
        return;
    }
    // WL: with bUseWorldLock:HAVOK off the game never takes the world lock, so F's loans guard nothing and game threads would
    // change the world mid-step. A setting not found by its name reads as on (the stock default).
    if (const auto lock = At(kWorldLock); !*reinterpret_cast<const std::uint8_t*>(lock))
        if (const auto* name = reinterpret_cast<const char*>(Read(lock + 8)); name && !std::strcmp(name, "bUseWorldLock:HAVOK"))
            Off("bUseWorldLock:HAVOK is 0 (Skyrim.ini, SkyrimCustom.ini or a mod), so the game takes no world lock", "; set bUseWorldLock=1 under [HAVOK] or remove that line");
    InstallSparseSplitFix(At(kActionsMt), g_logStartup ? MT_NAME : nullptr);  // type 3 only: the integrate job runs in no other
    InstallRetryRowFix(At(kActionsMt), g_logStartup ? MT_NAME : nullptr);
    Diff dl;  // DL: each call (or another DLL's E8 there, which the thunk then calls)
    for (const auto& c : kMarkCalls) dl.Check(CallOrChain(c.at, At(c.fire)), "a dirty-island call", c.at);
    if (dl.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": dirty-island lock is OFF (the rest is on): another mod changed {}", dl.Said());
    } else {
        g_mark[0] = reinterpret_cast<MarkFn>(g_code.write_call<5>(At(kMarkCalls[0].at), &LockedMark<0>));
        g_mark[1] = reinterpret_cast<MarkFn>(g_code.write_call<5>(At(kMarkCalls[1].at), &LockedMark<1>));
        g_mark[2] = reinterpret_cast<MarkFn>(g_code.write_call<5>(At(kMarkCalls[2].at), &LockedMark<2>));
        for (const auto& c : kMarkCalls) Note("a dirty-island call", c.at, 0, 5, kWarn, true);  // bypassed: the stock unlocked call
        if (g_logStartup) SKSE::log::info(MT_NAME ": dirty-island lock: on");
    }
    Diff dq;  // DQ: the game's own calls only; each becomes a call of the game's 60852
    for (const auto& c : kDeactivateCalls) dq.Check(CallTo(At(c.at), At(c.fire)), "a body's deactivate call", c.at);
    if (dq.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": deactivate queue is OFF (the rest is on): another mod changed {}", dq.Said());
    } else {
        for (const auto& c : kDeactivateCalls) {
            const auto rel = static_cast<std::int32_t>(At(kDeactivateQueued) - At(c.at) - 5);
            REL::safe_write(At(c.at) + 1, &rel, sizeof(rel));
            Note("a body's deactivate call", c.at, 0, 5, kWarn);  // bypassed: the stock immediate deactivate
        }
        if (g_logStartup) SKSE::log::info(MT_NAME ": deactivate queue: on");
    }
    Diff sg;  // SG: rdi the end and r9 the cursor at both calls, each call (or another DLL's E8 there, which the guard calls)
    const auto job = At(kBuildJob);
    sg.Check(Bytes(job + 0xDD, "\x48\x8B\x79\x20"sv) && Bytes(job + 0x113, "\x4C\x8D\x8C\x24\xF0\x00\x00\x00"sv) &&
                 Bytes(job + 0x192, "\x66\x83\x39\x19\x75\x0F\x41\xB0\x01\x48\x8D\x54\x24\x20"sv) && Bytes(job + 0x1A5, "\xEB\x0A\x4C\x8D\x44\x24\x20"sv),
             "the build job", kBuildJob, 0xDD);
    sg.Check(Bytes(At(kSchemaInfo), "\x33\xC0\x49\x89\x48\x10"sv), "the schema size function", kSchemaInfo);
    for (const auto& c : kBuildCalls) sg.Check(CallOrChain(c.at, At(c.fire)), "a schema build call", c.at);
    if (sg.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": slot guard is OFF (the rest is on): another mod changed {}", sg.Said());
    } else {
        g_build[0] = reinterpret_cast<BuildFn>(g_code.write_call<5>(At(kBuildCalls[0].at), SlotStub(reinterpret_cast<Addr>(&GuardedBuild<0>))));
        g_build[1] = reinterpret_cast<BuildFn>(g_code.write_call<5>(At(kBuildCalls[1].at), SlotStub(reinterpret_cast<Addr>(&GuardedBuild<1>))));
        for (const auto& c : kBuildCalls) Note("a schema build call", c.at, 0, 5, kWarn, true);  // bypassed: the stock unguarded call
        if (g_logStartup) SKSE::log::info(MT_NAME ": slot guard: on");
    }
    Diff rm;  // RM: all three or none
    for (const auto& s : kModFlags) rm.Check(Bytes(At(s) - 7, "\x0F\xB6\x91\x3A\x01\x00\x00\x0A\x90\x3A\x01\x00\x00"sv), "a modifier reserve read", s);
    if (rm.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": modifier reserve is OFF (the rest is on): another mod changed {}", rm.Said());
    } else {
        for (const auto& s : kModFlags) REL::safe_write(At(s), "\x80\xCA\x07\x0F\x1F\x00", 6), Note("a modifier reserve read", s, 0, 6, kWarn);
        if (g_logStartup) SKSE::log::info(MT_NAME ": modifier reserve: on");
    }
    Diff sc;  // SC: the game's own calls only (a thunk in place of the call cannot chain); the two functions as 1.6.1170's
    for (const auto& c : kSoftCalls) sc.Check(CallTo(At(c.at), At(c.fire)), "a soft-contact velocity call", c.at);
    sc.Check(Bytes(At(kSoftCalls[0].fire), "\x41\x0F\x28\x01\x48\x8B\x44\x24\x30"sv), "the soft-contact save", kSoftCalls[0].fire);
    sc.Check(Bytes(At(kSoftCalls[1].fire), "\xF3\x0F\x10\x59\x30"sv), "the soft-contact blend", kSoftCalls[1].fire);
    if (sc.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": soft-contact velocities per thread is OFF (the rest is on): another mod changed {}", sc.Said());
    } else {
        g_code.write_call<5>(At(kSoftCalls[0].at), &SoftSave);
        g_code.write_call<5>(At(kSoftCalls[1].at), &SoftBlend);
        for (const auto& c : kSoftCalls) Note("a soft-contact velocity call", c.at, 0, 5, kWarn);  // bypassed: the stock shared globals
        if (g_logStartup) SKSE::log::info(MT_NAME ": soft-contact velocities per thread: on");
    }
    Diff ar;  // AR: the game's call, or another DLL's E8 there, which AnimUpdate calls
    ar.Check(CallOrChain(kAnimCall.at, At(kAnimCall.fire)), "the behaviour update's call", kAnimCall.at);
    if (ar.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": anim route is OFF (the rest is on): another mod changed {}", ar.Said());
    } else {
        g_anim = reinterpret_cast<AnimFn>(g_code.write_call<5>(At(kAnimCall.at), &AnimUpdate));
        Note("the behaviour update's call", kAnimCall.at, 0, 5, kWarn, true);  // bypassed: the stock call, pool route possible
        if (g_logStartup) SKSE::log::info(MT_NAME ": anim route: on");
    }
    // HS: HSCF pads the solver's counts at the single-thread step's call only (written at its load); the job's call gets the same
    // target with its own arguments: a buffer sized before the padding takes the solver's stock overflow path (temp allocator).
    if (const auto step = At(kStepSolve); Hscf(step, 0xE8)) {
        g_code.write_call<5>(At(kJobSolve), step + 5 + *reinterpret_cast<const std::int32_t*>(step + 1));
        Note("the integrate job's call of the solver", kJobSolve, 0, 5, kStep);
        if (g_logStartup) SKSE::log::info(MT_NAME ": the integrate job's solver call runs HavokSolverCrashFix.dll's");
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
    if (g_tasksQueued == &kInline) split += "; multithreading off: the single-thread step runs this session";
    const bool workers = holder && !*reinterpret_cast<const std::uint32_t*>(holder + 0x20) && !Read(Addr(holder) + 0x30);
    if (workers) *reinterpret_cast<std::int32_t*>(holder + 0x10) = g_workers;  // P2
    if (g_logStartup) SKSE::log::info(MT_NAME ": installed: at plugin load iSimType {0} -> 4 and the repairs (job queue, worker "
                    "caches, temp-allocator free routing, listener lock, per-thread triangle scratch, listener lists trimmed at removal, not compacted); at kDataLoaded "
                    "iSimType back to {0}, Havok simulation type 3 with {1}{2}", g_simWas,
                    workers ? std::to_string(g_workers) + " workers" : "Skyrim.ini's iNumThreads (holder AE 409554 not as expected)"s, split);
}

// H1 at kDataLoaded: a plugin that hooked a take after this mod's load without calling through H1 (NGIO-NG 2.x before
// 12 Nov 2026 replaces LockForWrite at kInputLoaded) leaves the stepping thread's own take in a loan unguarded, a hang:
// then Off, and the warning asks for an NGIO-NG update (no re-hook: those builds stay incompatible, the maintainer,
// 1 Dec 2026). No world steps yet, and the probe lock is private. True when both takes reach H1.
bool CheckTakes() {
    static WorldLock probe;
    for (const Site* site : {&kLockRead, &kLockWrite}) {
        const auto before = g_lentTakes;
        probe = {}, g_lent = &probe, g_stepper = static_cast<LONG>(GetCurrentThreadId());
        reinterpret_cast<TakeFn>(At(*site))(&probe);
        g_lent = nullptr, g_stepper = 0;
        if (g_lentTakes != before) continue;
        const auto dll = ModuleName(At(*site));
        Off(std::format("the world lock's own take is not guarded: {} changed {}", dll.empty() ? "another mod"s : dll, Where(*site)),
            "; for No Grass In Objects NG: update NGIO-NG (builds from 12 Nov 2026 chain through MPNG)");
        return false;
    }
    return true;
}

// The driver split runs the ragdoll driver update (AE 63563) off the stepping thread, and with it any hook another DLL
// put inside it. The DLLs verified thread-safe there: Precision (its hook at +0x18B, 1 Dec 2026), while the split keeps
// the three conditions marked "Precision:" (the pre-step never split, each driver once per batch, pool threads that keep
// their Havok thread memory and run only inside the post-step).
constexpr std::array<const char*, 1> kSplitSafe{"Precision.dll"};
// The first DLL but this one with a hook inside the driver update (not on kSplitSafe) or its root delta (AE 63569, also
// run on the pool; any DLL, as kSplitSafe was verified only in the driver update; this DLL's own C1 call there is skipped), else "": an E8 or E9 whose
// target, or an FF 15 or FF 25 whose pointer, lies outside the game's image, followed into a DLL. Stock code decodes so
// mid-instruction, toward no DLL: in 63563 once (+0xE2 on 1.5.97 and VR, +0xE6 on AE), in 63569 four to seven times.
std::string DriverHooker() {
    const auto exe = reinterpret_cast<Addr>(GetModuleHandleW(nullptr)), self = reinterpret_cast<Addr>(&__ImageBase);
    const auto size = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew)->OptionalHeader.SizeOfImage;
    for (const Site* site : {&kDriverUpdate, &kRootDelta}) {
        const Addr start = At(*site);
        Addr end = start;  // through the chained entries that follow (AE 63569: five, to +0x705)
        DWORD64 base = 0;
        for (const RUNTIME_FUNCTION* fn; (fn = RtlLookupFunctionEntry(end, &base, nullptr)) && base + fn->BeginAddress == end &&
                                         (end == start || *reinterpret_cast<const std::uint8_t*>(base + fn->UnwindData) >> 3 & UNW_FLAG_CHAININFO);)
            end = base + fn->EndAddress;
        for (Addr k = start; k + 6 <= end; ++k) {
            const auto* b = reinterpret_cast<const std::uint8_t*>(k);
            const bool rel = b[0] == 0xE8 || b[0] == 0xE9;
            if ((!rel && !(b[0] == 0xFF && (b[1] == 0x15 || b[1] == 0x25))) || RipTarget(k, rel ? 5 : 6) - exe < size) continue;
            if (const Addr m = Follow(k, ReadMemory, ModuleOf); m && m != self)
                if (auto name = ModuleName(k); site != &kDriverUpdate || !std::ranges::any_of(kSplitSafe, [&](const char* safe) { return !_stricmp(safe, name.c_str()); }))
                    return name;
        }
    }
    return {};
}

// ---- AW AI listener walk fix, a game bug in every simulation type, installed at plugin load whatever Enabled says. Each AI
// update (36592 -> 42703) walks every pending ActorKnowledge's listeners (AE 42710; 1.5.97 718B50, VR 7434F0) with a raw
// pointer rbx into the listener array (knowledge +0x28 data, +0x38 size; the knowledge is rsi on AE, r14 on 1.5.97 and
// VR) held across the listener's calls +0x10 and, for a listener it then drops, +0x20. A call that adds a listener to that
// knowledge (AddListener 7AF100 -> push_back 7AFCF0) can move the array, and the walk reads the freed one: the crash at
// 42710 +0x124 (1117c), or the wrong listener dropped. Each call now goes through two thunks: before it rbx becomes an
// offset into the array, after it a pointer into the array as it is then, so a moved array keeps the listener's index and
// an unmoved one changes nothing (a removal, RemoveListener 7AF2B0 or the walk's own, never moves the array and shifts as in
// the game). After +0x20 the walk wants the index: AE's `sub rbx,rcx` is dropped (rbx is the offset already); 1.5.97 and VR
// store the pointer for their erase, which the second thunk does. Call sites inside the walk only, no entry hook.
constexpr Site kAiWalk{REL::ID(42710), 0xAD, 0x718C00, 0x7435A0}, kAiWalk2{REL::ID(42710), 0xD2, 0x718C28, 0x7435C8};
SKSE::Trampoline g_aiCode{"MultithreadedPhysicsNG AI walk"};
void InstallAiWalkFix() {
    const bool ae = REL::Module::IsAE();
    const auto stock = ae ? "\x48\x8B\x07\x48\x8B\xD6\x48\x8B\xCF\xFF\x50\x10\x85\xC0\x74\x15\x45\x84\xED\x75\x10\x41\x3B\xC6\x44\x0F\x4F\xF0\x48\x83\xC3\x08"
                            "\xE9\xAC\x00\x00\x00\x48\x8B\x07\x48\x8B\xD6\x48\x8B\xCF\xFF\x50\x20\x48\x8B\x4E\x28\x48\x2B\xD9"sv
                          : "\x48\x8B\x07\x49\x8B\xD6\x48\x8B\xCF\xFF\x50\x10\x85\xC0\x74\x18\x45\x84\xE4\x75\x13\x3B\xC6\x0F\x4F\xF0\x48\x83\xC3\x08"
                            "\x48\x89\x9C\x24\xB0\x00\x00\x00\xEB\x35\x48\x8B\x07\x49\x8B\xD6\x48\x8B\xCF\xFF\x50\x20\x48\x89\x9C\x24\xB8\x00\x00\x00"sv;
    const Addr at = At(kAiWalk), at2 = At(kAiWalk2);  // the block: the first call's set-up to past the second call
    if (!Bytes(at, stock)) {
        Diff d;
        d.Check(false, "the AI listener walk", kAiWalk);
        if (g_logStartup) SKSE::log::warn(MT_NAME ": AI listener walk fix is OFF: another mod changed {}", d.Said());
        return;
    }
    const std::uint8_t r = ae ? 0x48 : 0x49;  // REX.W, + B for r14
    // pre: mov rax,[rdi]; mov rdx,<knowledge>; mov rcx,rdi; sub rbx,[<knowledge>+28h]; ret. post: add rbx,[<knowledge>+28h];
    // test eax,eax; ret. post2 (1.5.97, VR): add rbx,[r14+28h]; mov [rsp+0C0h],rbx (the walk's [rsp+0B8h]); ret.
    const std::uint8_t pre[] = {0x48, 0x8B, 0x07, r, 0x8B, 0xD6, 0x48, 0x8B, 0xCF, r, 0x2B, 0x5E, 0x28, 0xC3}, post[] = {r, 0x03, 0x5E, 0x28, 0x85, 0xC0, 0xC3},
                       post2[] = {0x49, 0x03, 0x5E, 0x28, 0x48, 0x89, 0x9C, 0x24, 0xC0, 0x00, 0x00, 0x00, 0xC3};
    g_aiCode.create(64);
    const auto put = [](const std::uint8_t* code, std::size_t n) { return reinterpret_cast<Addr>(std::memcpy(g_aiCode.allocate(n), code, n)); };
    const auto call = [](std::uint8_t* p, Addr from, Addr to) {
        const auto rel = static_cast<std::int32_t>(to - (from + 5));
        p[0] = 0xE8, std::memcpy(p + 1, &rel, 4);
    };
    // call pre; call [rax+10h]; call post; nop. Then call pre; call [rax+20h]; AE: mov rcx,[rsi+28h], 1.5.97 and VR: call
    // post2; a 7-byte nop.
    std::uint8_t one[14] = {0, 0, 0, 0, 0, 0xFF, 0x50, 0x10, 0, 0, 0, 0, 0, 0x90}, two[20] = {0, 0, 0, 0, 0, 0xFF, 0x50, 0x20, 0x48, 0x8B, 0x4E, 0x28};
    const Addr toPre = put(pre, sizeof(pre));
    call(one, at, toPre), call(one + 8, at + 8, put(post, sizeof(post))), call(two, at2, toPre);
    if (!ae) call(two + 8, at2 + 8, put(post2, sizeof(post2)));
    std::memcpy(two + (ae ? 12 : 13), "\x0F\x1F\x80\x00\x00\x00\x00", 7);
    REL::safe_write(at, one, sizeof(one)), REL::safe_write(at2, two, ae ? 19 : 20);
    Note("the AI listener walk", kAiWalk, 0, 5, kWarn), Note("the AI listener walk", kAiWalk2, 0, 5, kWarn);
    // The other half of each pre/post pair (call post; AE's second: mov rcx,[rsi+28h], 1.5.97 and VR: call post2).
    Note("the AI listener walk", kAiWalk, 8, 5, kWarn), Note("the AI listener walk", kAiWalk2, 8, 5, kWarn);
    if (g_logStartup) SKSE::log::info(MT_NAME ": AI listener walk fix: on");
}

// ---- PC path search cap, a game bug in every simulation type, installed at plugin load whatever Enabled says. The path
// smoother's A* search (BSPathSmootherPOVSearch, a stack local of the smoothing driver, AE 1.6.1170 11A2BB0) runs
// `do done = step(S); while (!done)` (AE 92993 +0x3A4, the step's only call on this path) until the goal is popped or
// its open list (20 buckets, S+0x78..0x110) is empty. The step's node update (1.6.1170 121FECF, `comiss; jb`) takes a
// NaN cost as an improvement, so a node on a cycle of 3 or more is queued again each time it is generated: with the goal
// out of reach the search never ends, the thread spins and a coc waits behind it for good (hang-path, 2 Dec). After
// cap = 32 x (2 x candidates + 4) steps of one search, at least 16384 (a node per candidate side; the candidates: the six
// lists S+0x220..0x2C0, count +0x18), the hook nulls the current (S+0x120) and best (S+0x118) node and ends the loop: the
// game's own exit for a search that never had a node, "no smoothed path", with no parent walk (NaN re-parenting can
// leave a cycle there). Every caller takes it as a failed smoothing without retrying the search (11A27E0, 11A2940,
// 11A2A80 return it; their callers fail the path builder, and 11E9F10's pass loop is bounded), and the search's teardown
// frees its node pool (S+8, every node, AE 1220900) and lists whatever the open list holds. 1.5.97 and VR inline the step
// in a loop function (1.5.97 1126B60, VR 1183A30): there its call (1.5.97 11210D0 +0x352, VR 117DFA0 +0x352) marks the
// search, and the class's vtable slot 2, the goal test the loop calls once per step, counts it and at the cap nulls
// S+0x120 and answers "goal", so the loop returns that null node: the same exit. A call site and a vtable slot, no entry
// hook. The first cap of a session logs the search's state, the evidence for the NaN's source.
constexpr Site kPathSearch{REL::ID(92993), 0, 0x11210D0, 0x117DFA0};   // AE: the loop calling the step; 1.5.97, VR: the loop function's caller
constexpr Site kPathLoop{REL::ID(92993), 0, 0x1126B60, 0x1183A30};     // 1.5.97, VR: the loop function
constexpr Site kPathGoal{REL::ID(246841), 0x10, 0x1801990, 0x18B1FA8};  // 1.5.97, VR: BSPathSmootherPOVSearch vtable slot 2
constexpr Site kPathGoalFn{REL::ID(92995), 0, 0x11216B0, 0x117E580};   // the goal test there
SKSE::Trampoline g_pathCode{"MultithreadedPhysicsNG path cap"};
bool (*g_pathStep)(std::byte*) = nullptr;
std::byte* (*g_pathLoop)(std::byte*) = nullptr;
bool (*g_pathGoal)(std::byte*, std::byte*) = nullptr;
thread_local std::uint32_t tl_pathSteps = 0;      // the running search's steps
thread_local std::byte* tl_pathSearch = nullptr;  // 1.5.97, VR: the search the marked loop runs

// The one match of S inside the function starting at fn (its .pdata entry), else 0 (none, or two or more).
template <SKSE::stl::nttp::string S>
Addr FindOnce(Addr fn) {
    DWORD64 base = 0;
    const auto* e = RtlLookupFunctionEntry(fn, &base, nullptr);
    if (!e || base + e->BeginAddress != fn) return 0;
    Addr hit = 0;
    for (Addr a = fn; a < base + e->EndAddress; ++a)
        if (Match<S>(a) && std::exchange(hit, a)) return 0;
    return hit;
}

std::uint64_t PathCap(const std::byte* s) {
    std::uint64_t n = 0;
    for (std::ptrdiff_t list = 0x238; list <= 0x2D8; list += 0x20) n += *reinterpret_cast<const std::uint32_t*>(s + list);
    return std::max<std::uint64_t>(16384, 32 * (2 * n + 4));
}

struct PathEvidence {  // what the cap's log line shows, read under __try
    struct Obstacle {
        std::int32_t type;
        float x, y, z, r;
    };
    bool whole = false;  // every read passed
    float g = 0, h = 0, minG = INFINITY, maxG = -INFINITY, start[3]{}, goal[3]{}, radius = 0;
    std::uint32_t buckets[20]{}, nanG = 0, infG = 0, nanH = 0, infH = 0, lists[6]{}, obstacles = 0, bad = 0, shown = 0;
    Obstacle first[16]{};
};
float F(const std::byte* p, std::ptrdiff_t off) { return *reinterpret_cast<const float*>(p + off); }
const std::byte* P(const std::byte* p, std::ptrdiff_t off) { return *reinterpret_cast<const std::byte* const*>(p + off); }
void ReadPathEvidence(const std::byte* s, const std::byte* node, PathEvidence& e) {
    __try {
        if (node) e.g = F(node, 0), e.h = F(node, 4);
        for (int b = 0; b < 20; ++b)  // a bucket's nodes: next +0x90; 4096 at most (a cycle)
            for (const std::byte* n = P(s, 0x78 + 8 * b); n && e.buckets[b] < 4096; n = P(n, 0x90), ++e.buckets[b]) {
                const float g = F(n, 0), h = F(n, 4);
                e.nanG += g != g, e.infG += std::isinf(g), e.nanH += h != h, e.infH += std::isinf(h);
                if (std::isfinite(g)) e.minG = std::min(e.minG, g), e.maxG = std::max(e.maxG, g);
            }
        for (int i = 0; i < 3; ++i) e.start[i] = F(s, 0x1C0 + 4 * i), e.goal[i] = F(s, 0x1E0 + 4 * i);
        for (int i = 0; i < 6; ++i) e.lists[i] = *reinterpret_cast<const std::uint32_t*>(s + 0x238 + 0x20 * i);
        if (const auto* request = P(s, 0x1A8)) e.radius = F(request, 0xC0);
        e.obstacles = e.lists[2];  // the list at S+0x260 (data +0x268): the obstacles a crossing is costed against
        for (std::uint32_t i = 0; i < e.obstacles && i < 4096; ++i) {
            const std::byte* o = P(P(s, 0x268), 8 * i);
            if (!o) continue;
            const PathEvidence::Obstacle v{*reinterpret_cast<const std::int32_t*>(o), F(o, 4), F(o, 8), F(o, 0xC), F(o, 0x10)};
            e.bad += !(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.r));
            if (e.shown < 16) e.first[e.shown++] = v;
        }
        e.whole = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// The avoidance manager, read only by both logs. The MovementAvoidanceManager's constructor (1.6.1170 780670): its
// mov [rip+X],rax at +0x2A stores the manager (1.6.1170 DAT_1431A5DC8): an array at +0x18 (count u32 at +0x28) of 0x2C-byte entries, position +0, formID +0x20
// (ActorState vfunc 1), radius +0x24, copied from each high actor's data.location (1.6.1170 7817F0).
constexpr Site kAvoidance{REL::ID(41661), 0, 0x6EB740, 0x712630};
const std::byte* const* g_avoidance = nullptr;  // the manager's global (InstallPathCap), null when its bytes differ
struct Listed {  // a non-finite request+0x98 entry (type +0x20, radius +0x18), inside-circle point or avoidance manager actor
    std::uint32_t index;
    PathEvidence::Obstacle o, parent;  // a manager actor: o.type is its formID
};
struct MoverScan {
    bool read = false;
    std::uint32_t movers = 0, bad = 0, shown = 0;
    Listed mover[8];
};
// The manager's actors whose position or radius is not finite, read without its lock (a stale buffer reads as garbage or
// faults, and only the log sees it).
void ReadMovers(MoverScan& m) {
    __try {
        const auto* a = *g_avoidance;
        m.movers = a ? *reinterpret_cast<const std::uint32_t*>(a + 0x28) : 0;
        for (std::uint32_t i = 0; i < m.movers && i < 4096; ++i) {
            const auto* p = P(a, 0x18) + 0x2C * i;
            const PathEvidence::Obstacle v{*reinterpret_cast<const std::int32_t*>(p + 0x20), F(p, 0), F(p, 4), F(p, 8), F(p, 0x24)};
            if (!(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.r)) && ++m.bad <= 8) m.mover[m.shown++] = {i, v, {}};
        }
        m.read = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
// One warn line after the cap's or the NaN log's first line: the manager's actors whose position or radius is not
// finite (at most 8), each with the formID the manager holds.
void LogMovers(const char* what) {
    MoverScan m;
    if (g_avoidance) ReadMovers(m);
    auto text = !g_avoidance ? "not found on this game"s
                             : std::format("{} actors, {} with a position or radius not finite{}", m.movers, m.bad, m.read ? "" : " (a read failed: the rest is unread)");
    for (std::uint32_t i = 0; i < m.shown; ++i) {
        const auto& o = m.mover[i].o;
        text += std::format("{} {:08X} ({:g}, {:g}, {:g}) r {:g}", i ? ";" : ":", static_cast<std::uint32_t>(o.type), o.x, o.y, o.z, o.r);
    }
    SKSE::log::warn(MT_NAME ": {}: avoidance manager: {}", what, text);
}

void PathEnd() {
    tl_pathSteps = 0;
}

// After a step that did not end the search: true when this search reached its cap, after nulling its current and best
// node (the stock no-node exit) and, the first time in the session, logging its state and the avoidance manager's
// actors that are not finite.
bool PathCapped(std::byte* s, const std::byte* node) {
    const auto cap = PathCap(s);
    if (++tl_pathSteps < cap) return false;
    if (static std::atomic<bool> logged{false}; !logged.exchange(true)) {
        PathEvidence e;
        ReadPathEvidence(s, node, e);
        std::string buckets, first;
        for (int b = 0; b < 20; ++b)
            if (e.buckets[b]) buckets += std::format(" {}:{}", b, e.buckets[b]);
        for (std::uint32_t i = 0; i < e.shown; ++i)
            first += std::format(" [{} ({:g}, {:g}, {:g}) r {:g}]", e.first[i].type, e.first[i].x, e.first[i].y, e.first[i].z, e.first[i].r);
        SKSE::log::warn(MT_NAME ": path search cap: a path search ended as \"no path\" after {} steps (cap {}){}. Current node g {:g} h {:g}; open list "
                        "nodes by bucket{}; g NaN {} Inf {}, h NaN {} Inf {}, finite g {:g} to {:g}; start ({:g}, {:g}, {:g}), goal ({:g}, {:g}, {:g}), "
                        "agent radius {:g}; candidates per list {} {} {} {} {} {}; obstacles {}, {} not finite, the first:{}",
                        tl_pathSteps, cap, e.whole ? "" : " (a read failed: the rest is unread)", e.g, e.h, buckets.empty() ? " none" : buckets, e.nanG,
                        e.infG, e.nanH, e.infH, e.minG, e.maxG, e.start[0], e.start[1], e.start[2], e.goal[0], e.goal[1], e.goal[2], e.radius, e.lists[0],
                        e.lists[1], e.lists[2], e.lists[3], e.lists[4], e.lists[5], e.obstacles, e.bad, first.empty() ? " none" : first);
        LogMovers("path search cap");
    }
    tl_pathSteps = 0;
    *reinterpret_cast<void**>(s + 0x120) = nullptr, *reinterpret_cast<void**>(s + 0x118) = nullptr;
    return true;
}
bool PathStep(std::byte* s) {  // AE: the loop's step call
    if (g_pathStep(s)) return PathEnd(), true;
    return PathCapped(s, *reinterpret_cast<std::byte**>(s + 0x120));
}
std::byte* PathLoop(std::byte* s) {  // 1.5.97, VR: the loop function's call
    tl_pathSearch = s, tl_pathSteps = 0;
    const auto node = g_pathLoop(s);
    tl_pathSearch = nullptr;
    PathEnd();
    return node;
}
bool PathGoal(std::byte* s, std::byte* node) {  // 1.5.97, VR: the goal test, vtable slot 2 (every search of the class)
    return g_pathGoal(s, node) || (s == tl_pathSearch && PathCapped(s, node));
}

void InstallPathCap() {
    // The avoidance manager's global for both logs, read only. Its constructor: mov rdi,rcx; lea rax,[rcx+8]; xor ecx,ecx;
    // test rax,rax; je; add rax,-8; mov [manager],rax.
    if (const Addr c = At(kAvoidance) + 0x18; Match<"48 8B F9 48 8D 41 08 33 C9 48 85 C0 74 0D 48 83 C0 F8 48 89 05">(c))
        g_avoidance = reinterpret_cast<const std::byte* const*>(RipTarget(c + 0x12, 7));
    const bool ae = REL::Module::IsAE();
    const Addr fn = At(kPathSearch);
    Diff d;
    Addr call = 0;
    if (ae) {  // mov [r14+120h],r8; mov [r14+118h],r8; mov ebx,r15d; mov rcx,r14; call step; movzx edi,al; cmp [r14+1A0h],0; je; inc ebx; cmp ebx,32h
        if (const Addr at = FindOnce<"4D 89 86 20 01 00 00 4D 89 86 18 01 00 00 41 8B DF 49 8B CE E8 ?? ?? ?? ?? 0F B6 F8 41 80 BE A0 01 00 00 00 74 ?? FF C3 83 FB 32">(fn))
            call = at + 0x14;
        d.Check(call && !ModuleOf(RipTarget(call, 5)), "the path search's step call", kPathSearch, call ? call - fn : 0x3A4);
    } else {  // mov rcx,rdi; call loop; test rax,rax; je; mov bl,1; jmp; xor bl,bl; mov rax,[rdi+118h]
        if (const Addr at = FindOnce<"48 8B CF E8 ?? ?? ?? ?? 48 85 C0 74 04 B3 01 EB 09 32 DB 48 8B 87 18 01 00 00">(fn)) call = at + 3;
        d.Check(call && RipTarget(call, 5) == At(kPathLoop), "the path search's loop call", kPathSearch, call ? call - fn : 0x352);
        // The loop: mov [rbx+120h],rax; mov [rbx+118h],rax; nop; mov rax,[rbx]; mov rcx,rbx; mov rdx,[rbx+120h]; call [rax+10h];
        // test al,al; je; mov rax,[rbx+120h]; mov [rbx+118h],rax; mov dil,1; cmp [rbx+1A0h],r14b
        d.Check(FindOnce<"48 89 83 20 01 00 00 48 89 83 18 01 00 00 66 0F 1F 44 00 00 48 8B 03 48 8B CB 48 8B 93 20 01 00 00 FF 50 10 84 C0 74 ?? 48 8B 83 20 01 00 00 "
                         "48 89 83 18 01 00 00 40 B7 01 44 38 B3 A0 01 00 00">(At(kPathLoop)) != 0,
                "the path search loop", kPathLoop, 0x3C);
        d.Check(Read(At(kPathGoal)) == At(kPathGoalFn), "the path search's goal test", kPathGoal, 0, true);
        d.Check(Bytes(At(kPathGoalFn), "\x48\x8B\x4A\x08\x83\x39\x03"sv), "the path search's goal test", kPathGoalFn);  // mov rcx,[rdx+8]; cmp dword [rcx],3
    }
    if (d.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": path search cap is OFF: another mod changed {}", d.Said());
        return;
    }
    g_pathCode.create(64);
    if (ae) {
        g_pathStep = reinterpret_cast<decltype(g_pathStep)>(g_pathCode.write_call<5>(call, &PathStep));
    } else {
        g_pathLoop = reinterpret_cast<decltype(g_pathLoop)>(g_pathCode.write_call<5>(call, &PathLoop));
        g_pathGoal = reinterpret_cast<decltype(g_pathGoal)>(At(kPathGoalFn));
        const auto goal = reinterpret_cast<Addr>(&PathGoal);
        REL::safe_write(At(kPathGoal), &goal, sizeof(goal));
        Note("the path search's goal test", kPathGoal, 0, 8, kWarn);
    }
    Note("the path search's call", kPathSearch, call - fn, 5, kWarn);
    if (g_logStartup) SKSE::log::info(MT_NAME ": path search cap: on");
}

// ---- PN path NaN log, beside the cap and like it installed at plugin load whatever Enabled says. Log only: the NaN's
// source is not known, so nothing is changed (the maintainer, 2 Dec: no guard or fix to the NaN in the release, just the
// log; the cap is the freeze fix). The search's edge function (AE 93007, 1.6.1170 121E500) costs a candidate edge,
// g = turn * parent obstacle weight + parent g + (crossing + ray) * child obstacle weight, and passes it to the node
// update (1.6.1170 121FE10), its only call there, whose test `comiss; jb` takes a NaN as lower, which is what spins the
// search. The hook on that call passes every g on to the update unchanged and returns its answer. The first g of a
// session that is not finite logs the edge's parts, where both obstacles came from, the search's ends, the request's
// obstacle entries and inside-circle points that are not finite, and the avoidance manager's actors whose position or
// radius is not finite (nan-source/RESULT.md ranks those first as the NaN's source); later ones are counted.
constexpr Site kPathEdge{REL::ID(93007), 0, 0x11243A0, 0x1181270};  // the edge function
SKSE::Trampoline g_pathNanCode{"MultithreadedPhysicsNG path NaN log"};
int (*g_pathUpdate)(std::byte*, const std::byte*, float, void* const*, std::byte**) = nullptr;
Addr g_pathUpdateCall = 0;
std::ptrdiff_t g_edgeParent = 0, g_edgeFrame = 0;  // from the update's context: the parent node's slot, the edge function's rbp
std::uint8_t g_edgeCross = 0, g_edgeRay = 0;       // the crossing and ray costs, from the edge function's rsp at the call
std::int8_t g_edgeExit = 0, g_edgeArrival = 0;     // the tangent call's two output points (1.6.1170 121EC20), from its rbp
bool g_edgeTangents = false;                       // that call's bytes were found

struct NodeOrigin {  // the candidate list S+0x220+0x20*list holding an obstacle (-1: none) and its index there
    std::int32_t list = -1, index = -1, entry = -1, entryType = -1;  // S+0x260: the request+0x98 entry at the same position
    PathEvidence::Obstacle parent{-1, NAN, NAN, NAN, NAN};           // S+0x2C0: the obstacle the inside-circle point is in (+0x40)
};
struct EdgeEvidence {  // what the first non-finite g's log lines show, read under __try
    bool whole = false, frame = false;  // every read passed; called from the game's call, so the frame is the edge function's
    bool listsRead = false;
    float parentG = NAN, cross = NAN, ray = NAN, point[3]{NAN, NAN, NAN}, exit[3]{NAN, NAN, NAN}, arrival[3]{NAN, NAN, NAN}, start[3]{}, goal[3]{}, radius = 0;
    PathEvidence::Obstacle from{-1, NAN, NAN, NAN, NAN}, to{-1, NAN, NAN, NAN, NAN};
    NodeOrigin fromOrigin, toOrigin;
    float fromWeight = NAN, toWeight = NAN;
    std::int32_t side = -1;
    std::uint32_t entries = 0, badEntries = 0, inside = 0, badInside = 0, shownEntries = 0, shownInside = 0;
    Listed entry[8], insidePoint[8];
};
std::uint32_t U(const std::byte* p, std::ptrdiff_t off) { return *reinterpret_cast<const std::uint32_t*>(p + off); }
bool Finite(const PathEvidence::Obstacle& o) { return std::isfinite(o.x) && std::isfinite(o.y) && std::isfinite(o.z) && std::isfinite(o.r); }
PathEvidence::Obstacle ObstacleAt(const std::byte* o) {
    return o ? PathEvidence::Obstacle{*reinterpret_cast<const std::int32_t*>(o), F(o, 4), F(o, 8), F(o, 0xC), F(o, 0x10)} : PathEvidence::Obstacle{-1, NAN, NAN, NAN, NAN};
}
// Which list holds obstacle o (no __try of its own: called under ReadEdgeEvidence's): S+0x260 (data +0x268, count +0x278)
// the request's obstacles and the static ones, S+0x280 and S+0x2A0 the navmesh's, S+0x2C0 the inside-circle points.
void FindOrigin(const std::byte* s, const std::byte* o, NodeOrigin& r) {
    for (int list = 2; list < 6 && r.list < 0; ++list)
        for (std::uint32_t i = 0, n = U(s, 0x238 + 0x20 * list); i < n && i < 4096; ++i)
            if (P(P(s, 0x228 + 0x20 * list), 8 * i) == o) {
                r.list = list, r.index = static_cast<std::int32_t>(i);
                break;
            }
    const auto* request = P(s, 0x1A8);  // request+0x98: data +0, count +0x10, 0x24-byte entries
    if (const auto* a = r.list == 2 && request ? P(request, 0x98) : nullptr)
        for (std::uint32_t i = 0, n = U(a, 0x10); i < n && i < 4096; ++i)
            if (const auto* e = P(a, 0) + 0x24 * i; !std::memcmp(e, o + 4, 12)) {
                r.entry = static_cast<std::int32_t>(i), r.entryType = *reinterpret_cast<const std::int32_t*>(e + 0x20);
                break;
            }
    if (r.list == 5) r.parent = ObstacleAt(P(o, 0x40));
}
void ReadEdgeEvidence(const std::byte* s, void* const* ctx, const Addr* ret, EdgeEvidence& e) {
    __try {
        const auto* to = static_cast<const std::byte*>(ctx[1]);  // {child obstacle, side}
        e.to = ObstacleAt(P(to, 0)), e.toWeight = F(P(to, 0), 0x30), e.side = *reinterpret_cast<const std::int32_t*>(to + 8);
        for (int i = 0; i < 3; ++i) e.start[i] = F(s, 0x1C0 + 4 * i), e.goal[i] = F(s, 0x1E0 + 4 * i);
        if (const auto* request = P(s, 0x1A8)) e.radius = F(request, 0xC0);
        if ((e.frame = *ret == g_pathUpdateCall + 5)) {  // else another DLL's hook called on: its frame, not the edge function's
            const auto* rsp = reinterpret_cast<const std::byte*>(ret + 1);
            e.cross = F(rsp, g_edgeCross), e.ray = F(rsp, g_edgeRay);
            const auto* parent = P(reinterpret_cast<const std::byte*>(ctx), g_edgeParent);
            e.parentG = F(parent, 0);
            for (int i = 0; i < 3; ++i) e.point[i] = F(parent, 0x68 + 4 * i);
            e.from = ObstacleAt(P(parent, 8)), e.fromWeight = F(P(parent, 8), 0x30);
            if (const auto* rbp = reinterpret_cast<const std::byte*>(ctx) - g_edgeFrame; g_edgeTangents)
                for (int i = 0; i < 3; ++i) e.exit[i] = F(rbp, g_edgeExit + 4 * i), e.arrival[i] = F(rbp, g_edgeArrival + 4 * i);
            FindOrigin(s, P(parent, 8), e.fromOrigin);
        }
        FindOrigin(s, P(to, 0), e.toOrigin);
        e.whole = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
// The request+0x98 entries and the inside-circle points (S+0x2C8, count S+0x2D8) whose position or radius is not finite.
void ReadEdgeLists(const std::byte* s, EdgeEvidence& e) {
    __try {
        if (const auto* request = P(s, 0x1A8); const auto* a = request ? P(request, 0x98) : nullptr) {
            e.entries = U(a, 0x10);
            for (std::uint32_t i = 0; i < e.entries && i < 4096; ++i) {
                const auto* p = P(a, 0) + 0x24 * i;
                const PathEvidence::Obstacle v{*reinterpret_cast<const std::int32_t*>(p + 0x20), F(p, 0), F(p, 4), F(p, 8), F(p, 0x18)};
                if (!Finite(v) && ++e.badEntries <= 8) e.entry[e.shownEntries++] = {i, v, {}};
            }
        }
        e.inside = U(s, 0x2D8);
        for (std::uint32_t i = 0; i < e.inside && i < 4096; ++i)
            if (const auto* o = P(P(s, 0x2C8), 8 * i); o && !Finite(ObstacleAt(o)) && ++e.badInside <= 8)
                e.insidePoint[e.shownInside++] = {i, ObstacleAt(o), ObstacleAt(P(o, 0x40))};
        e.listsRead = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
std::string ObstacleText(const PathEvidence::Obstacle& o) { return std::format("[{} ({:g}, {:g}, {:g}) r {:g}]", o.type, o.x, o.y, o.z, o.r); }
std::string OriginText(const PathEvidence::Obstacle& o, const NodeOrigin& r) {
    if (o.type == 2 || o.type == 3) return o.type == 2 ? "the start" : "the goal";
    switch (r.list) {
    case 2:
        return r.entry < 0 ? std::format("S+0x260 #{}, no request+0x98 entry at its position: static", r.index)
                           : std::format("S+0x260 #{}, request+0x98 #{} type {}", r.index, r.entry, r.entryType);
    case 3:
    case 4: return std::format("navmesh, S+0x{:X} #{}", 0x220 + 0x20 * r.list, r.index);
    case 5: return std::format("inside-circle list S+0x2C0 #{}, in {}", r.index, ObstacleText(r.parent));
    default: return "in no candidate list";
    }
}
std::string PointText(const float* p) { return std::format("({:g}, {:g}, {:g})", p[0], p[1], p[2]); }

int PathUpdate(std::byte* s, const std::byte* key, float g, void* const* ctx, std::byte** node) {
    if (std::isfinite(g)) return g_pathUpdate(s, key, g, ctx, node);
    static std::atomic<std::uint32_t> seen{0};
    static std::atomic<std::uint64_t> said{0};  // when the count was last logged
    const auto n = seen.fetch_add(1, std::memory_order_relaxed) + 1;
    const auto now = GetTickCount64();
    if (n == 1) {
        said = now;
        auto e = std::make_unique<EdgeEvidence>();
        ReadEdgeEvidence(s, ctx, static_cast<const Addr*>(_AddressOfReturnAddress()), *e);
        ReadEdgeLists(s, *e);
        // The turn term is what is left of g: when g's other parts are finite, the turn made it so.
        SKSE::log::warn(MT_NAME ": path NaN seen: a path edge cost g that is not finite ({:g}; the stock update runs; later ones are counted){}{}. Parent g "
                        "{:g}, turn term {:g} (parent obstacle weight {:g}), crossing cost {:g}, ray cost {:g}, child obstacle weight {:g}; parent obstacle {} "
                        "({}), its tangent point {}; child obstacle {} ({}) side {}; tangent exit point {}, arrival point {}{}; start {}, goal {}, agent radius {:g}",
                        g, e->whole ? "" : " (a read failed: the rest is unread)", e->frame ? "" : " (called through another DLL's hook: the edge's parts are unread)",
                        e->parentG, g - e->parentG - (e->cross + e->ray) * e->toWeight, e->fromWeight, e->cross, e->ray, e->toWeight, ObstacleText(e->from),
                        OriginText(e->from, e->fromOrigin), PointText(e->point), ObstacleText(e->to), OriginText(e->to, e->toOrigin), e->side,
                        PointText(e->exit), PointText(e->arrival), g_edgeTangents ? "" : " (not found on this game)", PointText(e->start), PointText(e->goal),
                        e->radius);
        std::string lists = std::format("request+0x98 has {} entries, {} not finite", e->entries, e->badEntries);
        for (std::uint32_t i = 0; i < e->shownEntries; ++i) lists += std::format("{} #{} {}", i ? ";" : ":", e->entry[i].index, ObstacleText(e->entry[i].o));
        lists += std::format("; inside-circle list S+0x2C8 has {} points, {} not finite", e->inside, e->badInside);
        for (std::uint32_t i = 0; i < e->shownInside; ++i)
            lists += std::format("{} #{} {} in {}", i ? ";" : ":", e->insidePoint[i].index, ObstacleText(e->insidePoint[i].o), ObstacleText(e->insidePoint[i].parent));
        SKSE::log::warn(MT_NAME ": path NaN seen: {} (type, position, radius){}", lists, e->listsRead ? "" : " (a read failed: the rest is unread)");
        LogMovers("path NaN seen");  // each line reaches the file as written (OpenLog: flush_on info), before a freeze can follow
    } else if (auto was = said.load(std::memory_order_relaxed); now - was >= 60000 && said.compare_exchange_strong(was, now)) {
        SKSE::log::info(MT_NAME ": path NaN log: {} path edge costs not finite this session", n);
    }
    return g_pathUpdate(s, key, g, ctx, node);
}

void InstallPathNanLog() {
    // mov rax,[rbp+P] (parent node); addss xmm2,[rax]; movss xmm0,[rsp+C]; addss xmm0,[rsp+R]; mulss xmm0,[child+30h]; addss xmm2,xmm0;
    // mov [rbp+N],0; ...; lea rax,[rbp+N]; mov [rsp+20h],rax; lea r9,[rbp+K] (context); mov rcx,r14; call update; mov ecx,eax;
    // mov rbx,[rbp+N]; test eax,eax; je; sub ecx,1; je (else: the edge is skipped)
    const Addr fn = At(kPathEdge);
    const Addr at = FindOnce<"48 8B 85 ?? ?? ?? ?? F3 0F 58 10 F3 0F 10 44 24 ?? F3 0F 58 44 24 ?? F3 0F 59 ?? 30 F3 0F 58 D0 48 C7 85 ?? ?? ?? ?? 00 00 00 00 49 63 07 "
                             "48 89 ?? ?? 89 45 ?? 48 8D 14 ?? 49 8D 46 08 48 89 45 ?? 48 8D 45 ?? 48 89 45 ?? 48 8D 85 ?? ?? ?? ?? 48 89 44 24 20 4C 8D 4D ?? "
                             "49 8B CE E8 ?? ?? ?? ?? 8B C8 48 8B 9D ?? ?? ?? ?? 85 C0 74 ?? 83 E9 01 74">(fn);
    const Addr call = at ? at + 0x5C : 0;
    Diff d;
    d.Check(call && !ModuleOf(RipTarget(call, 5)), "the path search's node update call", kPathEdge, call ? call - fn : 0);
    if (d.part) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": path NaN log is OFF: another mod changed {}", d.Said());
        return;
    }
    g_edgeParent = *reinterpret_cast<const std::int32_t*>(at + 3) - *reinterpret_cast<const std::int8_t*>(at + 0x58);
    g_edgeCross = *reinterpret_cast<const std::uint8_t*>(at + 0x10), g_edgeRay = *reinterpret_cast<const std::uint8_t*>(at + 0x16);
    g_edgeFrame = *reinterpret_cast<const std::int8_t*>(at + 0x58);
    // Read only, for the log. The tangent call's arguments (one match on the five games): mov [rsp+28h],rax;
    // lea rax,[rbp+A] (arrival point); mov [rsp+20h],rax; lea r9,[rbp+X] (exit point); mov r8,..; mov rdx,[rbx]; mov rcx,r14; call.
    if (const Addr t = FindOnce<"48 89 44 24 28 48 8D 45 ?? 48 89 44 24 20 4C 8D 4D ?? 4C 8B ?? 48 8B 13 49 8B CE E8">(fn))
        g_edgeTangents = true, g_edgeArrival = *reinterpret_cast<const std::int8_t*>(t + 8), g_edgeExit = *reinterpret_cast<const std::int8_t*>(t + 0x11);
    g_pathUpdateCall = call;
    g_pathNanCode.create(16);
    g_pathUpdate = reinterpret_cast<decltype(g_pathUpdate)>(g_pathNanCode.write_call<5>(call, &PathUpdate));
    Note("the path NaN log's call", kPathEdge, call - fn, 5, kWarn);
    if (g_logStartup) SKSE::log::info(MT_NAME ": path NaN log: on");
}

// The late self-check, at kDataLoaded (`probed`: CheckTakes passed) and at the first save load or new game (plugins that
// hook in their own kDataLoaded after this mod's): each mark that differs is reported once, by its group; then the split's
// driver update is scanned. RunMt reads g_tasksQueued at each step's start, so a fallback lands between steps.
void Recheck(bool probed) {
    for (auto& m : g_marks) {
        const auto at = At(*m.site) + m.off;
        std::uint64_t now = 0;
        std::memcpy(&now, reinterpret_cast<const void*>(at), m.n);
        if (now == m.bytes) continue;
        m.bytes = now;
        Diff d;
        d.Check(false, m.part, *m.site, m.off, m.n == 8);
        const auto dll = d.Blame();
        if ((m.chain && *reinterpret_cast<const std::uint8_t*>(at) == 0xE8 && !dll.empty()) || (m.group == kTakes && probed) ||
            (m.site == &kListeners[0].table && Amf(Read(at)))) {  // AMF after this mod wraps P3's lock
            if (g_logStartup) SKSE::log::info(MT_NAME ": {} chains through this mod's hook at {}", dll.empty() ? "another mod"s : dll, Where(*m.site, m.off));
        } else if (m.group == kWarn) {
            if (g_logStartup) SKSE::log::warn(MT_NAME ": another mod changed {} after this mod's load; that part is bypassed (the rest is on)", d.Said());
        } else if (m.group == kSplit) {
            if (std::exchange(g_driverSplit, false) && g_logStartup) SKSE::log::warn(MT_NAME ": the driver split is OFF (the rest is on): another mod changed {}", d.Said());
            g_split = false;
        } else
            Off("another mod changed " + d.Said() + " after this mod's load");
    }
    if (const auto dll = g_driverSplit ? DriverHooker() : ""s; !dll.empty()) {
        g_driverSplit = false, g_split = false;
        if (g_logStartup) SKSE::log::warn(MT_NAME ": the driver split is OFF (the rest is on): {} hooks inside the ragdoll driver update or its root delta ({}, {}), which the "
                                          "split runs off the stepping thread", dll, Where(kDriverUpdate), Where(kRootDelta));
    }
}

void OnMessage(SKSE::MessagingInterface::Message* message) {
    static bool loaded = false;
    if (message->type == SKSE::MessagingInterface::kDataLoaded && g_windFix) InstallWindFix(g_logStartup ? MT_NAME : nullptr);
    if (!g_mt && g_offBox.empty()) return;  // Enabled=0 or nothing installed: the wind fix only
    if (message->type == SKSE::MessagingInterface::kPostLoadGame || message->type == SKSE::MessagingInterface::kNewGame) {
        if (g_offBox.empty() && !std::exchange(loaded, true)) Recheck(false);  // the second check, no probe
        return;
    }
    if (message->type != SKSE::MessagingInterface::kDataLoaded) return;
    if (g_offBox.empty()) {
        Recheck(CheckTakes());
        SwitchOn();
    }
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
    .Version = { 1, 1, 6, 0 },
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
        if (g_logStartup) SKSE::log::warn(MT_NAME ": game {} is not 1.4.15.0 (VR), 1.5.97.0, 1.6.640.0, 1.6.1170.0 or 1.7.104.0: nothing installed",
                        version.string());
        return true;
    }
    InstallAiWalkFix();  // game bugs, with or without multithreading
    InstallPathCap();
    InstallPathNanLog();
    g_windFix = GetPrivateProfileIntW(L"General", L"WindFix", 1, ini.c_str());  // the wind fix does not need multithreading
    if (!GetPrivateProfileIntW(L"General", L"Enabled", 1, ini.c_str())) {
        if (g_logStartup) SKSE::log::info(MT_NAME ": Enabled=0 in MultithreadedPhysicsNG.ini: no multithreading or time-change fix installed");
        if (g_windFix) SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
        return true;
    }
    g_workers = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"Workers", 2, ini.c_str())), 1, 11);
    g_driverSplit = GetPrivateProfileIntW(L"General", L"DriverSplit", 0, ini.c_str());
    g_actionsInJobs = GetPrivateProfileIntW(L"General", L"ActionsInJobs", 0, ini.c_str());
    g_solverMB = static_cast<int>(GetPrivateProfileIntW(L"General", L"SolverBufferMB", 8, ini.c_str()));
    if (g_solverMB < 4 || g_solverMB > 128) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": SolverBufferMB={} is not 4 to 128: 8 used", g_solverMB);
        g_solverMB = 8;
    }
    g_memCap = static_cast<int>(GetPrivateProfileIntW(L"General", L"ThreadMemoryCap", 64, ini.c_str()));
    if (g_memCap < 8 || g_memCap > 64) {
        if (g_logStartup) SKSE::log::warn(MT_NAME ": ThreadMemoryCap={} is not 8 to 64: 8 used", g_memCap);
        g_memCap = 8;
    }
    g_colourPf = GetPrivateProfileIntW(L"General", L"ColourPrefetch", 1, ini.c_str());
    const bool timeFix = GetPrivateProfileIntW(L"General", L"TimeChangeFix", 1, ini.c_str());
    if (g_logStartup) SKSE::log::info(MT_NAME " on game {}: Enabled=1 Workers={} DriverSplit={} ActionsInJobs={} SolverBufferMB={} ColourPrefetch={} WindFix={} TimeChangeFix={}",
                    version.string("."), g_workers, g_driverSplit ? 1 : 0, g_actionsInJobs ? 1 : 0, g_solverMB, g_colourPf ? 1 : 0, g_windFix ? 1 : 0, timeFix ? 1 : 0);
    g_mt = Install();
    if (g_mt) InstallTimeChangeFix(timeFix, g_logStartup ? MT_NAME : nullptr);  // its watch runs at M
    else if (timeFix && g_logStartup) SKSE::log::info(MT_NAME ": time-change fix: off (multithreading not installed)");
    if (g_mt || !g_offBox.empty() || g_windFix) SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
    return true;
}
