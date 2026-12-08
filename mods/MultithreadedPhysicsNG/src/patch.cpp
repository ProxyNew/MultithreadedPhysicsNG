// Reading and writing game code: where a site is on this game, what is there now and which DLL put it there,
// the jumps and byte patches this mod writes, and the record of every write for the late re-check.
#include "mpng.h"

namespace mpng {

Addr Read(Addr at) { return *reinterpret_cast<const Addr*>(at); }
bool Bytes(Addr at, std::string_view bytes) { return std::memcmp(reinterpret_cast<const void*>(at), bytes.data(), bytes.size()) == 0; }
Addr RipTarget(Addr at, std::size_t length) {  // an instruction of length bytes ending in a rip-relative rel32
    std::int32_t rel;
    std::memcpy(&rel, reinterpret_cast<const void*>(at + length - 4), 4);
    return at + length + rel;
}
bool CallTo(Addr at, Addr target) { return *reinterpret_cast<const std::uint8_t*>(at) == 0xE8 && RipTarget(at, 5) == target; }
Addr ModuleOf(Addr at) {  // the DLL holding `at`, 0 for the game
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(at), &m);
    return m == GetModuleHandleW(nullptr) ? 0 : reinterpret_cast<Addr>(m);
}

Addr At(const Site& s) {
    if (REL::Module::IsVR()) return REL::Offset(s.vr).address();
    return REL::Module::IsSE() ? REL::Offset(s.se).address() : s.ae.address() + s.add;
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
// "AE <id>+0x<off>" on every game (README gives each ID's 1.5.97 and VR offset).
std::string Where(const Site& s, std::ptrdiff_t off) { return std::format("AE {}+0x{:X}", s.ae.id(), s.add + off); }

// Thunks, the scratch table and TC's GTM copy live within 2 GB of the game's code; SKSE's shared trampoline is not used.
SKSE::Trampoline g_code{"MultithreadedPhysicsNG"};

// A jmp [rip+2] to `to` in g_code, its target 8-aligned at +8: each hook of this mod leads through its own, so a re-wrap
// (Recheck) can point it elsewhere in one store.
Addr Jump(Addr to) {
    const auto at = (reinterpret_cast<Addr>(g_code.allocate(23)) + 7) & ~Addr{7};
    constexpr std::uint8_t code[8] = {0xFF, 0x25, 2, 0, 0, 0, 0xCC, 0xCC};
    std::memcpy(reinterpret_cast<void*>(at), code, sizeof(code));
    std::memcpy(reinterpret_cast<void*>(at + 8), &to, sizeof(to));
    return at;
}
// One locked store of n (2, 4 or 8) bytes into code or a table that other threads may run or read meanwhile; n 3: bytes
// no thread runs meanwhile (behind a self-jump).
void Store(Addr at, LONG64 value, std::size_t n) {
    DWORD old;
    VirtualProtect(reinterpret_cast<void*>(at), n, PAGE_EXECUTE_READWRITE, &old);
    if (n == 8)
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(at), value);
    else if (n == 4)
        InterlockedExchange(reinterpret_cast<volatile LONG*>(at), static_cast<LONG>(value));
    else if (n == 2)
        InterlockedExchange16(reinterpret_cast<volatile SHORT*>(at), static_cast<SHORT>(value));
    else
        std::memcpy(reinterpret_cast<void*>(at), &value, n);
    VirtualProtect(reinterpret_cast<void*>(at), n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), n);
}
// A function start `at` gets an E9 to `to` (through a Jump), its bytes up to `len` nops, as one 8-byte store (a function
// start is 16-aligned; other threads may run it meanwhile). E9, so a later hooker that chains through an E9 calls this hook.
void Branch(Addr at, Addr to, std::size_t len) {
    std::uint8_t patch[8];
    std::memcpy(patch, reinterpret_cast<const void*>(at), sizeof(patch));
    const auto rel = static_cast<std::int32_t>(Jump(to) - (at + 5));
    patch[0] = 0xE9;
    std::memcpy(patch + 1, &rel, sizeof(rel));
    std::memset(patch + 5, 0x90, len - 5);
    LONG64 value;
    std::memcpy(&value, patch, sizeof(value));
    Store(at, value, 8);
}
// The E8 call (n 5; an E9 at a function start: Branch) or the slot pointer (n 8) at `at` now leads to `to` through a new
// Jump, in one store (an E8 whose rel32 spans two cache lines: in three, behind a self-jump); returns what it led to.
Addr Wrap(Addr at, std::uint8_t n, Addr to) {
    const Addr was = n == 8 ? Read(at) : RipTarget(at, 5);
    if (n == 8)
        Store(at, static_cast<LONG64>(Jump(to)), 8);
    else if (*reinterpret_cast<const std::uint8_t*>(at) == 0xE9)
        Branch(at, to);
    else if (const auto rel = static_cast<std::uint32_t>(Jump(to) - (at + 5)); (at + 1) % 64 <= 60)  // the E8's rel32 alone
        Store(at + 1, rel, 4);
    else {  // opcode and rel32's first byte share a line (at % 64 is 60-62): a thread there spins on EB FE meanwhile
        Store(at, 0xFEEB, 2);
        Store(at + 2, rel >> 8, 3);
        Store(at, 0xE8 | (rel & 0xFF) << 8, 2);
    }
    return was;
}
// fn's first 6 bytes (whole instructions, none rip-relative) become an E9 to `to` and a nop; returns a stub running them,
// then fn + 6. Another DLL's 5-byte E9 there (EntryOrChain accepted it) is replaced and its target returned: this mod's
// hook calls it, and it runs the bytes it moved. Bytes 5-7 are kept.
Addr Detour(Addr fn, Addr to) {
    if (*reinterpret_cast<const std::uint8_t*>(fn) == 0xE9) return Wrap(fn, 5, to);
    std::uint8_t stub[20] = {};
    std::memcpy(stub, reinterpret_cast<const void*>(fn), 6);
    stub[6] = 0xFF, stub[7] = 0x25;  // jmp [rip]
    const Addr next = fn + 6;
    std::memcpy(stub + 12, &next, sizeof(next));
    const auto at = reinterpret_cast<Addr>(std::memcpy(g_code.allocate(sizeof(stub)), stub, sizeof(stub)));
    Branch(fn, to, 6);
    return at;
}

std::vector<Mark> g_marks;
void Note(const Site& s, std::ptrdiff_t off, std::uint8_t n, Addr* orig, bool chain, bool* plain) {
    Mark m{&s, off, 0, n, chain, orig, plain};
    std::memcpy(&m.bytes, reinterpret_cast<const void*>(At(s) + off), n);
    g_marks.push_back(m);
}

Diff CheckPatches(std::span<const Patch> patches) {
    Diff d;
    for (const auto& p : patches) d.Check(Bytes(At(p.site) + p.off, p.game), p.site, p.to);
    return d;
}
void WritePatches(std::span<const Patch> patches, bool note) {
    for (const auto& p : patches)
        if (!p.write.empty()) {
            REL::safe_write(At(p.site) + p.to, p.write.data(), p.write.size());
            if (note) Note(p.site, p.to, static_cast<std::uint8_t>(p.write.size()));
        }
}

// HS: HSCF's call hook at the single-thread step's call of the solver
bool Hscf(Addr at) { return *reinterpret_cast<const std::uint8_t*>(at) == 0xE8 && !_stricmp(ModuleName(at).c_str(), "HavokSolverCrashFix.dll"); }
// A site holding another DLL's hook that leads into that DLL is chained: this mod calls that hook where it would call the game's.
bool ChainsOnto(const Site& site, std::ptrdiff_t off, Addr to) {
    const auto dll = ModuleName(to);
    if (!dll.empty() && g_logStartup) SKSE::log::info(MT_NAME ": {} chains onto {}'s hook", Where(site, off), dll);
    return !dll.empty();
}
bool CallOrChain(const Site& site, Addr target, std::ptrdiff_t off) {
    const auto at = At(site) + off;
    return CallTo(at, target) || (*reinterpret_cast<const std::uint8_t*>(at) == 0xE8 && ChainsOnto(site, off, RipTarget(at, 5)));
}
bool SlotOrChain(const Site& table, std::ptrdiff_t off, Addr game) {
    const auto now = Read(At(table) + off);
    return now == game || ChainsOnto(table, off, now);
}
// `bytes`: the function's first 6 bytes (whole instructions) and what follows; with an E9 there, only what follows.
bool EntryOrChain(const Site& fn, std::string_view bytes) {
    const auto at = At(fn);
    if (*reinterpret_cast<const std::uint8_t*>(at) != 0xE9) return Bytes(at, bytes);
    return Bytes(at + 6, bytes.substr(6)) && ChainsOnto(fn, 0, RipTarget(at, 5));
}
bool Fits(const Hook& h) {
    const auto to = At(h.to) + h.toOff;
    return h.n == 8 ? SlotOrChain(h.site, h.off, to) : CallOrChain(h.site, to, h.off);
}

}  // namespace mpng
