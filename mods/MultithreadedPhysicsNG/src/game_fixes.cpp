// Game-bug patches, each checked before it is written (README's TC and AW rows are the specification).
// TC: TimeStep keeps the GTM 77850 reads, and the world update's one GTM load (+0x1F5) reads that copy, so the solver
// retune matches the step it tunes. Call site and load are used by this path only (no entry hook).
// AW: around each listener call of the AI listener walk, rbx becomes an offset into the listener array and then a pointer
// into the array as it is then, so a call that moves the array keeps the walk's index. After +0x20 AE's `sub rbx,rcx` is
// dropped (rbx is the offset already); 1.5.97 and VR store the pointer for their erase, which the second thunk does.
#include "mpng.h"

namespace mpng {
namespace {

// AW: the AI listener walk's two listener calls
constexpr Site kAiWalk{REL::ID(42710), 0xAD, 0x718C00, 0x7435A0}, kAiWalk2{REL::ID(42710), 0xD2, 0x718C28, 0x7435C8};

// AW at plugin load, checked with multithreading's sites: the walk's block from the first call's set-up (42710 +0xAD) to
// past the second call (+0xD2), 56 bytes on AE, 60 on 1.5.97 and VR.
bool AiWalkStock(Addr at) {
    return Bytes(at, REL::Module::IsAE() ? "\x48\x8B\x07\x48\x8B\xD6\x48\x8B\xCF\xFF\x50\x10\x85\xC0\x74\x15\x45\x84\xED\x75\x10\x41\x3B\xC6\x44\x0F\x4F\xF0\x48\x83\xC3\x08"
                                           "\xE9\xAC\x00\x00\x00\x48\x8B\x07\x48\x8B\xD6\x48\x8B\xCF\xFF\x50\x20\x48\x8B\x4E\x28\x48\x2B\xD9"sv
                                         : "\x48\x8B\x07\x49\x8B\xD6\x48\x8B\xCF\xFF\x50\x10\x85\xC0\x74\x18\x45\x84\xE4\x75\x13\x3B\xC6\x0F\x4F\xF0\x48\x83\xC3\x08"
                                           "\x48\x89\x9C\x24\xB0\x00\x00\x00\xEB\x35\x48\x8B\x07\x49\x8B\xD6\x48\x8B\xCF\xFF\x50\x20\x48\x89\x9C\x24\xB8\x00\x00\x00"sv);
}

// After AiWalkStock(at): both calls (at, at2 = 42710 +0xD2) through thunks in g_code.
void InstallAiWalkFix(Addr at, Addr at2) {
    const bool ae = REL::Module::IsAE();
    const std::uint8_t r = ae ? 0x48 : 0x49;  // REX.W, + B for r14
    // pre: mov rax,[rdi]; mov rdx,<knowledge>; mov rcx,rdi; sub rbx,[<knowledge>+28h]; ret. post: add rbx,[<knowledge>+28h];
    // test eax,eax; ret. post2 (1.5.97, VR): add rbx,[r14+28h]; mov [rsp+0C0h],rbx (the walk's [rsp+0B8h]); ret.
    const std::uint8_t pre[] = {0x48, 0x8B, 0x07, r, 0x8B, 0xD6, 0x48, 0x8B, 0xCF, r, 0x2B, 0x5E, 0x28, 0xC3}, post[] = {r, 0x03, 0x5E, 0x28, 0x85, 0xC0, 0xC3},
                       post2[] = {0x49, 0x03, 0x5E, 0x28, 0x48, 0x89, 0x9C, 0x24, 0xC0, 0x00, 0x00, 0x00, 0xC3};
    const auto put = [](const std::uint8_t* p, std::size_t n) { return reinterpret_cast<Addr>(std::memcpy(g_code.allocate(n), p, n)); };
    const auto call = [](std::uint8_t* p, Addr from, Addr to) {
        const auto rel = static_cast<std::int32_t>(to - (from + 5));
        p[0] = 0xE8, std::memcpy(p + 1, &rel, 4);
    };
    // call pre; call [rax+10h]; call post; nop. Then call pre; call [rax+20h]; AE: mov rcx,[rsi+28h], 1.5.97 and VR: call
    // post2; a 7-byte nop.
    std::uint8_t one[14] = {0, 0, 0, 0, 0, 0xFF, 0x50, 0x10, 0, 0, 0, 0, 0, 0x90}, two[20] = {0, 0, 0, 0, 0, 0xFF, 0x50, 0x20, 0x48, 0x8B, 0x4E, 0x28};
    const auto toPre = put(pre, sizeof(pre));
    call(one, at, toPre), call(one + 8, at + 8, put(post, sizeof(post))), call(two, at2, toPre);
    if (!ae) call(two + 8, at2 + 8, put(post2, sizeof(post2)));
    std::memcpy(two + (ae ? 12 : 13), "\x0F\x1F\x80\x00\x00\x00\x00", 7);
    REL::safe_write(at, one, sizeof(one)), REL::safe_write(at2, two, ae ? 19 : 20);
}

const float* g_gtm = nullptr;  // the game's global time multiplier
float* g_gtmUsed = nullptr;    // the GTM 77850 last read, in g_code: the load below reaches it
void (*g_timeStep)(float, Addr, Addr) = nullptr;
void TimeStep(float seconds, Addr mode, Addr vats) {  // rdx, r8 passed whole
    *g_gtmUsed = *g_gtm;
    g_timeStep(seconds, mode, vats);
}
}  // namespace

Diff CheckAiWalk() {
    Diff d;
    d.Check(AiWalkStock(At(kAiWalk)), kAiWalk);
    return d;
}
void WriteAiWalk() {  // each pre/post call pair (the second's other half on AE: mov rcx,[rsi+28h]); a later change is Off, as any mark's
    InstallAiWalkFix(At(kAiWalk), At(kAiWalk2));
    for (const auto* s : {&kAiWalk, &kAiWalk2}) Note(*s, 0, 5), Note(*s, 8, 5);
}

// At plugin load, after Install (nothing runs yet). `on`: the ini key.
void InstallTimeChangeFix(bool on) {
    if (!on || !REL::Module::IsAE()) return;  // 1.5.97 and VR retune from the step alone, no GTM read
    const auto call = REL::ID(36577).address() + 0xA6, step = REL::ID(77850).address(), load = REL::ID(77851).address() + 0x1F5;
    constexpr std::uint8_t movss[] = {0xF3, 0x0F, 0x10, 0x0D}, next[] = {0x0F, 0x2E, 0xCF, 0x75, 0x05}, mulss[] = {0xF3, 0x0F, 0x59, 0x0D};
    // the step call, or another DLL's call hook there (SSE Display Tweaks), which TimeStep calls on
    const auto dll = CallTo(call, step) || *reinterpret_cast<const std::uint8_t*>(call) != 0xE8 ? std::string() : ModuleName(RipTarget(call, 5));
    auto same = (CallTo(call, step) || !dll.empty()) && !std::memcmp(reinterpret_cast<const void*>(load), movss, 4) &&
                !std::memcmp(reinterpret_cast<const void*>(load + 8), next, 5) && !std::memcmp(reinterpret_cast<const void*>(step + 0x20), mulss, 4) &&
                RipTarget(load, 8) == RipTarget(step + 0x20, 8);  // 77850's stepDt and the retune read the same GTM
    if (same) {
        g_gtm = reinterpret_cast<const float*>(RipTarget(load, 8));
        g_gtmUsed = reinterpret_cast<float*>((reinterpret_cast<Addr>(g_code.allocate(sizeof(float) + 3)) + 3) & ~Addr{3});
        *g_gtmUsed = *g_gtm;
        const auto disp = reinterpret_cast<std::intptr_t>(g_gtmUsed) - static_cast<std::intptr_t>(load + 8);
        if ((same = disp == static_cast<std::int32_t>(disp))) {
            const auto rel = static_cast<std::int32_t>(disp);
            g_timeStep = reinterpret_cast<decltype(g_timeStep)>(g_code.write_call<5>(call, &TimeStep));
            REL::safe_write(load + 4, &rel, sizeof(rel));
        }
    }
    if (g_logStartup && !same) SKSE::log::info(MT_NAME ": time-change fix: skipped, bytes differ (AE 36577+0xA6 or 77851+0x1F5)");
}

}  // namespace mpng
