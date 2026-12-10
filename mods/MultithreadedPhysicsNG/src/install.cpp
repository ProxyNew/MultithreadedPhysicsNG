// What is checked and written, and when: the parts table, walked at plugin load (Install) and at kDataLoaded
// (SwitchOn), and the late re-check of every write (Recheck).
#include "mpng.h"

namespace mpng {

std::string g_offBox;  // the conflict that switched the mod off, shown in a message box at kDataLoaded
bool g_mt = false;      // Install() succeeded
int g_workers = 2;

namespace {
constexpr Site kSimType{REL::ID(370080), 0, 0x1DD7C90, 0x1E94F90};     // P1: the iSimType:HAVOK Setting's value (its name at +8)
constexpr Site kSimTypeOut{REL::ID(389099), 0, 0x1E08304, 0x1EC829C};  // the Havok simulation type the init chose
constexpr Site kWorldLock{REL::ID(389136), 0, 0x1E08520, 0x1EC8400};   // WL: the bUseWorldLock:HAVOK Setting's value (bool)
constexpr Site kThreads{REL::ID(409554), 0, 0x2F65E78, 0x30BDF58};     // P2: iNumThreads holder pointer
// SO: the hkMemorySystem instance; its vtable outside the exe: another memory system (Engine Fixes)
constexpr Site kMemorySystem{REL::ID(407507), 0, 0x2F51EA0, 0x30A9F30};
// HS: the solver (SE ID 61420), the single-thread step's call of it (HSCF pads there) and the integrate job's call of it
// (or another DLL's hook there, called on).
constexpr Site kSolve{REL::ID(62314), 0, 0xAAA3D0, 0xAE4DD0}, kStepSolve{REL::ID(61809), 0x489, 0xA90049, 0xACAA49};
constexpr Hook kJobSolve{{REL::ID(81096), 0x76A, 0xE5E19A, 0xEBA3EA}, kSolve, 5};
int g_simWas = 0;

Diff CheckSimType() {
    const auto* name = reinterpret_cast<const char*>(Read(At(kSimType) + 8));
    Diff d;
    d.Check(name && !std::strcmp(name, "iSimType:HAVOK"), kSimType, 8, true);
    return d;
}
void WriteSimType() {
    auto& sim = *reinterpret_cast<std::int32_t*>(At(kSimType));
    g_simWas = sim, sim = 4;
}
Diff CheckJobSolve() { Diff d; d.Check(kJobSolve); return d; }
// HS: the job's solver call gets the target HSCF gave the single-thread step's call; not this mod's hook, so a later
// change there is Off.
void WriteJobSolve() {
    if (const auto step = At(kStepSolve); Hscf(step) && CallTo(At(kJobSolve.site), At(kJobSolve.to))) {
        Wrap(At(kJobSolve.site), 5, step + 5 + *reinterpret_cast<const std::int32_t*>(step + 1)), Note(kJobSolve.site, 0, 5);
        if (g_logStartup) SKSE::log::info(MT_NAME ": the integrate job's solver call runs HavokSolverCrashFix.dll's");
    }
}

// Each part: its check (the first difference; none: nothing to check) and its write, at plugin load or, late, at
// kDataLoaded. Install runs every check and writes the load parts; SwitchOn checks each late part again right before
// its write, and a difference there is Off.
struct Part {
    Diff (*check)();
    void (*write)();
    bool late;
};
constexpr Part kParts[] = {
    {CheckScratch, WriteScratch, false},  // G6
    {CheckQueue, WriteQueue, false},      // Q1, G1
    {CheckRows, WriteRows, false},        // G3, c, WP, F, C3, WD
    {CheckLifo, WriteLifo, false},        // S
    {CheckSimType, WriteSimType, false},  // P1
    {CheckJobSolve, nullptr, false},      // HS's call
    {CheckAnim, WriteAnim, true},         // AR: checked at load too (no type 3, no pool, without it)
    {CheckStep, WriteStep, false},        // H, D, C2 (before M, so M never runs without them)
    {CheckMtCall, WriteMtCall, false},    // M
    {CheckJobCap, nullptr, false},        // JC
    {CheckHandOver, WriteHandOver, false},        // HO
    {nullptr, WriteJobRouting, false},            // JR: checks its own calls; a difference leaves HO as it is
    {CheckServePoints, WriteServePoints, false},  // SP
    {CheckSolverWait, WriteSolverWait, false},    // HO's spin
    {CheckAiWalk, WriteAiWalk, false},            // AW
    {CheckIslandPatches, WriteIslandPatches, false},  // IP, IS
    {nullptr, PrimeKeyFlags, false},                  // KF
    {CheckIntegratePatches, WriteIntegratePatches, true},  // PS, RR
    {CheckMarks, WriteMarks, true},                    // DL
    {CheckDeactivate, WriteDeactivate, true},          // DQ
    {CheckSlotGuard, WriteSlotGuard, true},            // SG
    {CheckModFlags, WriteModFlags, true},              // RM
    {nullptr, WriteJobSolve, true},                    // HS
};
}  // namespace

// Checks every part (P2 and SO are found and written at kDataLoaded by SwitchOn) and writes the load parts; false,
// with one log line and nothing written, when any site differs.
bool Install() {
    Diff d;
    for (const auto& p : kParts)
        if (p.check && !d.site) d = p.check();
    if (d.site) {
        const auto dll = d.Blame();
        g_offBox = std::format(MT_NAME " is OFF: another mod changed a game function it needs, {}. The game runs with its normal single-threaded "
                               "physics. To use this mod, disable {} or its setting that changes physics. Known conflicts and help: {}. To stop "
                               "this message without removing either mod, set Enabled=0 in MultithreadedPhysicsNG.ini.", d.Said(), dll.empty() ? "that mod"s : dll, kHelp);
        if (g_logStartup) SKSE::log::warn("{}", g_offBox);
        return false;
    }
    if (!ReserveScratch()) return false;
    for (const auto& p : kParts)
        if (!p.late && p.write) p.write();
    return true;
}

// At kDataLoaded: the worker count, then the one install line with the type the game's init chose.
void SwitchOn() {
    auto* holder = reinterpret_cast<std::uint8_t*>(Read(At(kThreads)));
    const auto type = *reinterpret_cast<const std::int32_t*>(At(kSimTypeOut));
    // Its one reader (AE 25860) has run: put the setting back, so SaveIniFiles cannot write 4 into the user's Skyrim.ini.
    if (auto& sim = *reinterpret_cast<std::int32_t*>(At(kSimType)); sim == 4) sim = g_simWas;
    // SO: another memory system (its vtable in a DLL: Engine Fixes') gets nothing; the vtables are found only now.
    if (const Addr system = Read(At(kMemorySystem)); system && !ModuleOf(Read(system)) && !InstallSolverOverflow(system))
        Off("another mod changed the memory system's solver check or the solver allocator's buffer alloc or free");
    if (type != 3) {
        SKSE::log::warn(MT_NAME ": Havok simulation type {} at kDataLoaded (a Skyrim.ini iSimType key, or the setting read "
                        "before plugin load): multithreading off, the repairs unused", type);
        g_sessionOff = true;  // the in-game page shows "off for this session"
        return;
    }
    // WL: a setting not found by its name reads as on (the stock default).
    if (const auto lock = At(kWorldLock); !*reinterpret_cast<const std::uint8_t*>(lock))
        if (const auto* name = reinterpret_cast<const char*>(Read(lock + 8)); name && !std::strcmp(name, "bUseWorldLock:HAVOK"))
            Off("bUseWorldLock:HAVOK is 0 (Skyrim.ini, SkyrimCustom.ini or a mod), so the game takes no world lock", "; set bUseWorldLock=1 under [HAVOK] or remove that line");
    for (const auto& p : kParts)
        if (p.late && (!p.check || Unchanged(p.check()))) p.write();
    const bool workers = holder && !*reinterpret_cast<const std::uint32_t*>(holder + off::kHolderStarted) && !Read(Addr(holder) + off::kHolderPool);
    if (workers) *reinterpret_cast<std::int32_t*>(holder + off::kHolderWorkers) = g_workers;  // P2
    if (g_logStartup) SKSE::log::info(MT_NAME ": installed: iSimType {} -> 4 at plugin load and back at kDataLoaded, Havok simulation type 3 with {}",
                                      g_simWas, workers ? std::to_string(g_workers) + " workers" : "Skyrim.ini's iNumThreads (holder AE 409554 not as expected)"s);
}

// The late self-check (kDataLoaded, first save load or new game): each mark that differs is reported once. Another DLL's
// hook at one of this mod's hooks (the same E8 or E9, or a slot pointer, leading into a DLL) is re-wrapped, as if it was
// there at load: this mod's Jump it calls on to now leads where this mod's hook called (so this mod's hook runs once), and
// this mod's hook goes back in front and calls it. Any other change is Off.
void Recheck() {
    for (auto& m : g_marks) {
        const auto at = At(*m.site) + m.off;
        std::uint64_t now = 0;
        std::memcpy(&now, reinterpret_cast<const void*>(at), m.n);
        if (now == m.bytes) continue;
        Diff d;
        d.Check(false, *m.site, m.off, m.n == 8);
        const auto dll = d.Blame();
        const bool hook = !dll.empty() && (m.n == 8 || (now & 0xFF) == (m.bytes & 0xFF));
        if (hook && m.orig) {
            const Addr mine = m.n == 8 ? m.bytes : at + 5 + static_cast<std::int32_t>(m.bytes >> 8), to = Read(mine + 8), old = *m.orig;
            if (m.plain) *m.plain = false;  // LG: a fire row's hook is called at every fire, its count 0 or not
            const Addr was = Wrap(at, m.n, to);  // this order passes every call through MPNG's hook exactly once (*m.orig first would recurse)
            InterlockedExchange64(reinterpret_cast<volatile LONG64*>(mine + 8), static_cast<LONG64>(old)), *m.orig = was;
            std::memcpy(&now, reinterpret_cast<const void*>(at), m.n);
            if (g_logStartup) SKSE::log::info(MT_NAME ": {} hooked {} after this mod's load; chained", dll, Where(*m.site, m.off));
        } else if (hook && m.chain) {
            if (g_logStartup) SKSE::log::info(MT_NAME ": {} chains through this mod's hook at {}", dll, Where(*m.site, m.off));
        } else
            Off("another mod changed " + d.Said() + " after this mod's load");
        m.bytes = now;
    }
}

}  // namespace mpng
