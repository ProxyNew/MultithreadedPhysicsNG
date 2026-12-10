// HO, the hand-over: in a multithreaded step a callback a Havok job fires on a pool worker runs on the stepping thread,
// which serves at each job fetch, in place of its wait for a job, while it waits for the world section, while it
// waits for an island's impulse-limit fire and at the serve points inside its own long jobs (SP). Its wait for a
// job never blocks in another DLL's hook there (a wait it cannot leave to serve is a hang).
// No wait spins for long: each spins for kSpinTicks, then gives up its core (Patient), since spinning threads on a
// processor with few cores, or with the game at High priority, starve the game's other threads and the rest of the PC.
#include "mpng.h"

#pragma comment(lib, "synchronization.lib")  // WaitOnAddress, WakeByAddressSingle

namespace mpng {

std::atomic<bool> g_handing{false};
thread_local bool tl_serve = false;
thread_local int tl_request = -1;

namespace {
constexpr Site kJobFetch{REL::ID(64238), 0x7B, 0xB1AC2B, 0xB55A0B};  // call the queue's lock, before each fetch of a next job
constexpr Site kJobFind{REL::ID(64259), 0x36E, 0xB1BB0E, 0xB568EE};  // call the semaphore wait: no job is ready
constexpr Hook kFetchCall{kJobFetch, kJobFetch, 5, 0, 0x565}, kFindCall{kJobFind, kJobFind, 5, 0, 0x9372};
// The calls of the world's modify-constraint section's two takes (61338 and 61339: mov rcx,[rcx+128h]; test; je; jmp
// [EnterCriticalSection]). A worker holds the section at some fires while it waits for its callback, and the stepping
// thread's own jobs take it (one of them, 81111 +0x477, takes it), so the stepping thread serves while it waits for it.
constexpr Site kWorldTakeA{REL::ID(61338), 0, 0xA7A300, 0xAB4D00}, kWorldTakeB{REL::ID(61339), 0, 0xA7A320, 0xAB4D20};
constexpr Hook kWorldTakes[] = {{{REL::ID(80436), 0x503, 0xE2A3D3, 0xE7F3D3}, kWorldTakeA, 5},
                                {{REL::ID(81098), 0x4CA, 0xE5F67A, 0xEBB8CA}, kWorldTakeA, 5},
                                {{REL::ID(81111), 0x477, 0xE60EF7, 0xEBD147}, kWorldTakeA, 5},
                                {{REL::ID(81117), 0x7B, 0xE6150B, 0xEBD75B}, kWorldTakeA, 5},
                                {{REL::ID(61511), 0xF26, 0xA81D06, 0xABC706}, kWorldTakeB, 5}};
// SP, serve points: five per-item calls inside the stepping thread's long Havok jobs, where it already fires the game's
// own callbacks with the same locks held, so a hand-over served there sees the lock state the game's callbacks see: the
// accumulator build's call of 62271 (62262 +0x9A, once a body), the island solve's calls of the contact and generic
// constraint builds (62314 +0x5C8, +0x765; +0x5D6, +0x772, once a constraint; the narrowphase job's entries gave no
// measured gain). Each callee takes at most four integer arguments, none in xmm0-3 or on the stack (read in
// each prologue and body, 1.6.1170), so a C++ thunk passes them on.
constexpr Site kBodyLeaf{REL::ID(62271), 0, 0xAA8530, 0xAE2F30};
constexpr Hook kServeCalls[] = {{{REL::ID(62262), 0x9A, 0xAA6CAA, 0xAE16AA}, kBodyLeaf, 5},
                                {{REL::ID(62314), 0x5C8, 0xAAA998, 0xAE5398}, kContactBuild, 5},
                                {{REL::ID(62314), 0x5D6, 0xAAA9A6, 0xAE53A6}, kGenericBuild, 5},
                                {{REL::ID(62314), 0x765, 0xAAAB35, 0xAE5535}, kContactBuild, 5},
                                {{REL::ID(62314), 0x772, 0xAAAB42, 0xAE5542}, kGenericBuild, 5}};
// The broadphase job's TtWaitForSolverCallbacks spin (movzx eax,[rbx]; cmp al,2; jne; then mov ecx,[tls index]; call
// [TlsGetValue]): an island's later pieces wait there until its first piece (the first to decrement its count) has
// fired 61784 (the impulse limit c row).
constexpr Site kSolverWait{REL::ID(81098), 0x3D0, 0xE5F580, 0xEBB7D0};
ListenerFn g_queueLock = nullptr, g_worldTake[std::size(kWorldTakes)], g_serveCall[std::size(kServeCalls)];
void (*g_jobWait)(HANDLE*) = nullptr;

enum : int { kFree, kPosted, kTaken, kDone };
struct alignas(64) Request {  // one per pool worker: a worker waits for its answer before it asks again
    std::atomic<int> state{kFree};
    ListenerFn fn = nullptr;
    Addr a = 0, b = 0, c = 0, d = 0, result = 0;
};
Request g_requests[kWorkerSlots];
std::atomic<int> g_posted{0};  // requests not yet taken (counted before the post, so never below 0)
std::atomic<bool> g_asleep{false};  // the stepping thread blocks in JobWait; a post sets g_wake
HANDLE g_wake = nullptr;            // auto-reset; with the job semaphore, what JobWait blocks on

// A wait's spin: about 25-50 us of TSC ticks at the processors' 2-4 GHz, then it gives up its core.
constexpr std::uint64_t kSpinTicks = 100'000;
struct Patient {
    std::uint64_t start = __rdtsc();
    bool Spun() const { return __rdtsc() - start > kSpinTicks; }
    void Wait() const {  // one step of a wait that can only poll: a pause, past the spin a yield of the core
        if (Spun()) SwitchToThread();
        else _mm_pause();
    }
};

void ServePosted() {  // the stepping thread only: one server, so a posted request is taken without a CAS
    for (auto& r : g_requests) {
        if (r.state.load(std::memory_order_acquire) != kPosted) continue;
        g_posted.fetch_sub(1, std::memory_order_relaxed);
        r.state.store(kTaken, std::memory_order_relaxed);  // a serve from inside this callback (WorldEnter) must not run it again
        r.result = r.fn(r.a, r.b, r.c, r.d);
        r.state.store(kDone, std::memory_order_release);
        WakeByAddressSingle(&r.state);  // a worker past its spin sleeps on the state
        measure::Served();
    }
}
}  // namespace

// A pool worker while M runs (Served): the stepping thread runs the callback.
Addr HandOver(ListenerFn fn, Addr a, Addr b, Addr c, Addr d) {
    auto& r = g_requests[tl_request];
    r.fn = fn, r.a = a, r.b = b, r.c = c, r.d = d;
    g_posted.fetch_add(1, std::memory_order_seq_cst);
    r.state.store(kPosted, std::memory_order_release);
    if (g_asleep.load(std::memory_order_seq_cst)) SetEvent(g_wake);  // pairs with JobWait's store of g_asleep, then load of g_posted
    measure::SlowWait slow;
    const Patient patient;
    for (int s; (s = r.state.load(std::memory_order_acquire)) != kDone;) {
        if (patient.Spun()) {
            WaitOnAddress(&r.state, &s, sizeof(s), INFINITE);  // woken by the serve's kDone; a sleep is not counted by slow
        } else {
            _mm_pause();
            slow.Tick();
        }
    }
    r.state.store(kFree, std::memory_order_relaxed);
    return r.result;
}

namespace {
// The serve in every wait of the stepping thread and at each serve point (ServePoint, SP).
bool ServeIfPosted() {
    if (!tl_serve || !g_posted.load(std::memory_order_acquire)) return false;
    ServePosted();
    return true;
}

// Before a take of the world's critical section (WorldEnter): the stepping thread serves until it holds the section.
LPCRITICAL_SECTION ServeUntilEntered(Addr world) {
    const auto section = tl_serve ? reinterpret_cast<LPCRITICAL_SECTION>(Read(world + off::kModifyConstraintSection)) : nullptr;
    for (Patient patient; section && !TryEnterCriticalSection(section);)
        if (!ServeIfPosted()) patient.Wait();
    return section;
}
// The broadphase job's wait for an island's impulse-limit fire (kSolverWait): the piece that fires may be a worker
// handing it over, so the stepping thread serves while it waits.
void SolverWait(const volatile std::uint8_t* flag) {
    const measure::Spin spin;
    for (Patient patient; *flag != 2;)
        if (!ServeIfPosted()) patient.Wait();
}
Addr QueueLock(Addr queue, Addr b, Addr c, Addr d) {
    ServeIfPosted();
    return g_queueLock(queue, b, c, d);
}
void JobWait(HANDLE* semaphore) {
    if (!tl_serve) return g_jobWait(semaphore);
    for (Patient patient;;) {
        if (ServeIfPosted()) {
            patient = {};
            continue;
        }
        if (WaitForSingleObject(*semaphore, 0) == WAIT_OBJECT_0) return;
        if (!patient.Spun()) {
            _mm_pause();
            continue;
        }
        // Past the spin it blocks on the semaphore and the wake a post sets: as the game's wait, plus the serve
        g_asleep.store(true, std::memory_order_seq_cst);
        if (!g_posted.load(std::memory_order_seq_cst)) {
            const HANDLE both[] = {*semaphore, g_wake};
            if (WaitForMultipleObjects(2, both, FALSE, INFINITE) == WAIT_OBJECT_0) {
                g_asleep.store(false, std::memory_order_relaxed);
                return;
            }
        }
        g_asleep.store(false, std::memory_order_relaxed);
    }
}
}  // namespace
// The stepping thread: fn(world, ...) with the world section taken, serving while it waits for it (WorldEnter, JR's command runs).
Addr WithSection(ListenerFn fn, Addr world, Addr b, Addr c, Addr d) {
    const auto held = ServeUntilEntered(world);
    const auto result = fn(world, b, c, d);
    if (held) LeaveCriticalSection(held);
    return result;
}
namespace {
template <int I>
Addr WorldEnter(Addr world, Addr b, Addr c, Addr d) { return WithSection(g_worldTake[I], world, b, c, d); }
template <int I>
Addr ServePoint(Addr a, Addr b, Addr c, Addr d) {
    ServeIfPosted();
    return g_serveCall[I](a, b, c, d);
}
}  // namespace

Diff CheckHandOver() {  // call the queue's lock; call the semaphore wait; the five calls of the world section's takes
    Diff d;
    d.Check(kFetchCall), d.Check(kFindCall);
    for (const auto& c : kWorldTakes) d.Check(c);
    return d;
}
void WriteHandOver() {  // a later hook at one of its seven calls is chained again (Recheck), as at every Write
    if (!g_wake) g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const ListenerFn take[std::size(kWorldTakes)] = {&WorldEnter<0>, &WorldEnter<1>, &WorldEnter<2>, &WorldEnter<3>, &WorldEnter<4>};
    for (std::size_t i = 0; i < std::size(take); ++i) Write(kWorldTakes[i], g_worldTake[i], take[i]);
    Write(kFetchCall, g_queueLock, &QueueLock);
    Write(kFindCall, g_jobWait, &JobWait);
}
Diff CheckServePoints() { return Calls(kServeCalls); }
void WriteServePoints() {  // chained like HO's
    []<std::size_t... I>(std::index_sequence<I...>) { (Write(kServeCalls[I], g_serveCall[I], &ServePoint<I>), ...); }(std::make_index_sequence<std::size(kServeCalls)>{});
}
Diff CheckSolverWait() {  // the spin, then the TlsGetValue call
    Diff d;
    d.Check(Match<"0F B6 03 3C 02 75 F9 8B 0D ?? ?? ?? ?? FF 15">(At(kSolverWait)), kSolverWait);
    return d;
}
// The spin has no call in it nor a slot to hook: its 7 bytes (16-aligned) become an E9 to a frameless stub that pushes
// the address past them and jumps to SolverWait(rbx), so SolverWait returns into the game's function and a crash in a
// served listener unwinds through the game's own frame. The job's body keeps rsp 16-aligned (its call [TlsGetValue]
// right after runs at the same rsp), so after the push SolverWait sees a call's entry (rsp % 16 == 8) with the game's
// home area above; that call leaves no volatile register live. mov rcx,rbx; push [rip+7] (the 64-bit return address);
// jmp [rip+9]; pad; back; fn. A later change there is Off.
void WriteSolverWait() {
    std::uint8_t wait[32] = {0x48, 0x8B, 0xCB, 0xFF, 0x35, 0x07, 0, 0, 0, 0xFF, 0x25, 0x09, 0, 0, 0, 0xCC};
    const Addr back = At(kSolverWait) + 7, waitFn = reinterpret_cast<Addr>(&SolverWait);
    std::memcpy(wait + 16, &back, sizeof(back)), std::memcpy(wait + 24, &waitFn, sizeof(waitFn));
    Branch(At(kSolverWait), reinterpret_cast<Addr>(std::memcpy(g_code.allocate(sizeof(wait)), wait, sizeof(wait))), 7);
    Note(kSolverWait, 0, 7);
}

}  // namespace mpng
