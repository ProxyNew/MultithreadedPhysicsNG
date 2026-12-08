// Measuring instruments (MPNG_MEASURE, defined only when build.ps1 runs with -Measure). measure.cpp holds them; a release
// build gets the empty inline stubs below, so the call sites need no #ifdef and do no work.
#pragma once
#include <cstdint>

namespace measure {
#ifdef MPNG_MEASURE
void Load(const wchar_t* ini);  // plugin load: the ini's CallbackCount, StepWindow and RouteFlip
void StepStart();               // before M's step
void StepEnd();                 // after it
// Step time by route: RunMt calls StepIn once it owns the step (g_stepper taken) and StepOut right before it lets go, on
// every route: -1 the multithreaded step, else the single-thread route: 0 C2 (queued destruction inline), 1 the in-game
// switch, 2 the island job cap, 3 the post-step listener route.
void StepIn(std::uintptr_t world);
void StepOut(int route);
void Served();  // the stepping thread served one hand-over
void Quiet(int slot);  // QF: row slot's fire was done where it fired (the cb line's fourth count)
// SolverWait's span: the hand-overs the stepping thread served inside it (the cb line's "spin served").
class Spin {
public:
    Spin();
    ~Spin();
    Spin(const Spin&) = delete;
    Spin& operator=(const Spin&) = delete;

private:
    std::uint32_t was_;
};
// HandOver's watchdog: a wait over 50 ms is logged once a call, 20 lines a session.
class SlowWait {
public:
    void Tick() {
        if (++spins_ % 0x10000 == 0) Check();
    }

private:
    void Check();
    std::uint64_t since_ = 0;
    std::uint32_t spins_ = 0;
};
// Callback counter (ini CallbackCount=1): every game callback run through Served<>: where it ran, and a worker's time from its
// fire to its answer.
class Callback {
public:
    explicit Callback(int slot);  // at the call
    ~Callback();                  // at the return
    Callback(const Callback&) = delete;
    Callback& operator=(const Callback&) = delete;

private:
    int slot_, where_;
    bool outer_;
    std::int64_t start_ = 0;
};
#else
inline void Load(const wchar_t*) {}
inline void StepStart() {}
inline void StepEnd() {}
inline void StepIn(std::uintptr_t) {}
inline void StepOut(int) {}
inline void Served() {}
inline void Quiet(int) {}
struct Spin {
    Spin() {}
};
struct SlowWait {
    void Tick() {}
};
struct Callback {
    explicit Callback(int) {}
};
#endif
}  // namespace measure
