// Measuring instruments (MPNG_MEASURE, measuring builds only; never in a release DLL).
//
// Callback counter (CallbackCount=1; no lever needed). Each call through Served<> is counted by its row (its
// index) and by where it ran: on the stepping thread, on another thread while a step runs (a worker), or outside a step.
// A call made inside another on the same thread (a fire function, then each listener it calls) is counted for its slot
// but is not an outermost call. For the outermost calls on workers: how many a multithreaded step, and their time from
// the fire to the answer (the hand-over, its run on the stepping thread included).
// Line, every 600 multithreaded steps: "cb <ms> steps <n> step ms <p50> <p95> <max> worker calls a step <p50> <p95>
// <max> sum <s> hand-over us <h>; stepper outermost <t> spin served <v>; <slot name> <stepper>/<worker>/<outside>/<quiet>; ...".
// <quiet>: the row's fires done where they fired, on any thread, because every listener was a bare ret (QF), not in the others.
//
// Step time by route (always on). Each step RunMt owns is timed with QPC from right after it takes g_stepper to right
// before it lets go: on the multithreaded route the route checks, the pre-step split under the world lock and the
// multithreaded step (61417's jobs, the workers' and the hand-over's time included); on a single-thread route the route
// checks and StepSingle (the violated-constraint queue's reset, the game's single-thread step, its fires). The post-step is
// in neither. Read at StepIn: the active islands (world +0x48, the count of the array at +0x40). Line, per route every
// StepWindow (ini, default 120, at most 1024) of its steps: "steptime <ms> <route> steps <n> ms mean <m> p50 <p> p95 <p>
// max <m> islands <mean>", route mt, st-c2, st-switch, st-jobcap or st-listener. RouteFlip=M (ini, default 0: never)
// flips the in-game switch's flag (not its saved ini) every M owned steps; the step after each flip is in no window but
// in its own line "steptime <ms> <route> first-after-flip ms <t> islands <n>".
#define NOMINMAX
#include "measure.h"
#include "mpng.h"  // the rows' names (RowName), g_userOff, g_stepper

#include "SKSE/SKSE.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace measure {
namespace {
#define ST_NAME "Multithreaded Physics NG steptime"
std::int64_t g_freq = 1;

std::int64_t Qpc() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}
std::int32_t Us(std::int64_t ticks) { return static_cast<std::int32_t>(ticks * 1000000 / g_freq); }
std::int64_t Ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
double Pct(std::span<std::int32_t> v, double q) {
    const auto k = std::min(v.size() - 1, static_cast<std::size_t>(q * v.size()));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k] / 1000.0;
}
std::string Stats(std::span<std::int32_t> v) {  // "ms mean <m> p50 <p> p95 <p> max <m>" of a window; reorders it
    std::int64_t sum = 0;
    for (const auto t : v) sum += t;
    const auto most = *std::ranges::max_element(v);  // a value: Pct reorders the window
    return std::format("ms mean {:.3f} p50 {:.3f} p95 {:.3f} max {:.3f}", sum / 1000.0 / v.size(), Pct(v, .5), Pct(v, .95), most / 1000.0);
}
std::int32_t Int(std::uintptr_t a) { return *reinterpret_cast<const std::int32_t*>(a); }
// ---- Callback counter
bool g_callbacks = false;
constexpr int kSlots = mpng::kRowCount, kCbWindow = 600;
enum { kStepper, kWorker, kOutside, kQuiet };
std::atomic<std::uint32_t> g_cbCalls[kSlots][4];  // every call of the window
std::atomic<std::uint32_t> g_cbStep{0};           // outermost worker calls of the running step
std::atomic<std::uint64_t> g_cbTime{0}, g_cbStepper{0};  // of the window
std::atomic<std::uint32_t> g_cbSpin{0};                   // hand-overs served inside SolverWait, of the window
std::vector<std::int32_t> g_cbPerStep, g_cbStepUs;        // the window's steps (the stepping thread only)
std::int64_t g_cbStart = 0;
thread_local int t_cbDepth = 0;
void CallbackStepStart() {
    if (!g_callbacks) return;
    g_cbStep.store(0, std::memory_order_relaxed);
    g_cbStart = Qpc();
}
void CallbackStepEnd() {
    if (!g_callbacks || !g_cbStart) return;
    g_cbStepUs.push_back(Us(Qpc() - g_cbStart));
    g_cbPerStep.push_back(static_cast<std::int32_t>(g_cbStep.exchange(0, std::memory_order_relaxed)));
    g_cbStart = 0;
    if (g_cbPerStep.size() < kCbWindow) return;
    std::int64_t sum = 0;
    for (const auto n : g_cbPerStep) sum += n;
    const auto most = *std::ranges::max_element(g_cbPerStep);  // a value: Pct reorders the vector
    // Pct gives ms from us; the calls a step are plain numbers, so x1000 back
    const auto steps = std::format(" steps {} step ms {:.3f} {:.3f} {:.3f} worker calls a step {:.0f} {:.0f} {} sum {} hand-over us {};",
                                   g_cbPerStep.size(), Pct(g_cbStepUs, .5), Pct(g_cbStepUs, .95), *std::ranges::max_element(g_cbStepUs) / 1000.0,
                                   Pct(g_cbPerStep, .5) * 1000, Pct(g_cbPerStep, .95) * 1000, most, sum, Us(static_cast<std::int64_t>(g_cbTime.exchange(0))));
    g_cbPerStep.clear(), g_cbStepUs.clear();
    std::string slots;
    for (int i = 0; i < kSlots; ++i) {
        const auto s = g_cbCalls[i][kStepper].exchange(0), w = g_cbCalls[i][kWorker].exchange(0), o = g_cbCalls[i][kOutside].exchange(0),
                   q = g_cbCalls[i][kQuiet].exchange(0);
        if (s || w || o || q) slots += std::format("; {} {}/{}/{}/{}", mpng::RowName(i), s, w, o, q);
    }
    SKSE::log::info("cb {}{} stepper outermost {} spin served {}{}", Ms(), steps, g_cbStepper.exchange(0), g_cbSpin.exchange(0), slots);
}

// ---- Step time by route
constexpr int kMaxWindow = 1024;
constexpr const char* kRouteName[] = {"mt", "st-c2", "st-switch", "st-jobcap", "st-listener"};  // StepOut's route + 1
struct Window {
    std::int32_t us[kMaxWindow];
    std::int64_t islands;
    int n;
};
Window g_window[std::size(kRouteName)];  // touched only by the thread that owns the step (g_stepper)
int g_windowSteps = 120, g_flipEvery = 0, g_owned = 0, g_islands = 0;
bool g_flipped = false;
std::int64_t g_in = 0;
thread_local std::uint32_t tl_served = 0;  // hand-overs this thread served (only the stepping thread serves)
}  // namespace

void Load(const wchar_t* ini) {
    g_callbacks = GetPrivateProfileIntW(L"General", L"CallbackCount", 0, ini) == 1;
    if (LARGE_INTEGER f; QueryPerformanceFrequency(&f)) g_freq = f.QuadPart;
    g_windowSteps = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"StepWindow", 120, ini)), 1, kMaxWindow);
    g_flipEvery = static_cast<int>(GetPrivateProfileIntW(L"General", L"RouteFlip", 0, ini));
    SKSE::log::info(ST_NAME ": measuring build (MPNG_MEASURE, not a release): CallbackCount={} StepWindow={} RouteFlip={}", g_callbacks ? 1 : 0,
                    g_windowSteps, g_flipEvery);
}
void StepStart() {
    CallbackStepStart();
}
void StepEnd() { CallbackStepEnd(); }
void Served() { ++tl_served; }
void Quiet(int slot) {
    if (g_callbacks) g_cbCalls[slot][kQuiet].fetch_add(1, std::memory_order_relaxed);
}
Spin::Spin() : was_(tl_served) {}
Spin::~Spin() {
    if (const auto n = tl_served - was_; g_callbacks && n) g_cbSpin.fetch_add(n, std::memory_order_relaxed);
}
void SlowWait::Check() {
    static std::atomic<std::uint32_t> slow{0};
    if (const auto now = GetTickCount64(); !since_) since_ = now;
    else if (since_ != ~0ull && now - since_ > 50) {
        since_ = ~0ull;
        if (slow.fetch_add(1) < 20)
            SKSE::log::warn(MT_NAME ": hand-over: thread {} waits over 50 ms for its callback (stepping thread {})", GetCurrentThreadId(),
                            mpng::g_stepper.load());
    }
}
Callback::Callback(int slot)
    : slot_(slot), outer_(g_callbacks && t_cbDepth++ == 0) {
    const auto stepper = static_cast<std::uint32_t>(mpng::g_stepper.load(std::memory_order_relaxed));
    where_ = !stepper ? kOutside : stepper == GetCurrentThreadId() ? kStepper : kWorker;
    if (!g_callbacks) return;
    g_cbCalls[slot_][where_].fetch_add(1, std::memory_order_relaxed);
    if (outer_ && where_ == kWorker) start_ = Qpc();
}
Callback::~Callback() {
    if (!g_callbacks) return;
    --t_cbDepth;
    if (outer_ && where_ == kStepper) g_cbStepper.fetch_add(1, std::memory_order_relaxed);
    if (!start_) return;
    g_cbStep.fetch_add(1, std::memory_order_relaxed);
    g_cbTime.fetch_add(static_cast<std::uint64_t>(Qpc() - start_), std::memory_order_relaxed);
}
void StepIn(std::uintptr_t world) {
    ++g_owned;
    if (g_flipEvery && g_owned % g_flipEvery == 0)
        mpng::g_userOff.store(!mpng::g_userOff.load(std::memory_order_relaxed), std::memory_order_relaxed), g_flipped = true;
    g_islands = Int(world + mpng::off::kActiveIslandCount);
    g_in = Qpc();
}
void StepOut(int route) {
    const auto us = Us(Qpc() - g_in);
    const auto* name = kRouteName[route + 1];
    if (std::exchange(g_flipped, false)) {
        SKSE::log::info("steptime {} {} first-after-flip ms {:.3f} islands {}", Ms(), name, us / 1000.0, g_islands);
        return;
    }
    auto& w = g_window[route + 1];
    w.us[w.n++] = us, w.islands += g_islands;
    if (w.n < g_windowSteps) return;
    SKSE::log::info("steptime {} {} steps {} {} islands {:.1f}", Ms(), name, w.n, Stats({w.us, static_cast<std::size_t>(w.n)}),
                    static_cast<double>(w.islands) / w.n);
    w.n = 0, w.islands = 0;
}
}  // namespace measure
