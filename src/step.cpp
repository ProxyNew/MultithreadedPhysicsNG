// The physics step: which step runs (multithreaded, or the game's single-thread one), the hand-over's start and end
// around it, the switch to single-thread for the session (Off), and the step's byte patches (IP, IS, PS, RR).
#include "mpng.h"

namespace mpng
{

	std::atomic<LONG> g_stepper{};
	std::atomic<Addr> g_world{};
	std::atomic<bool> g_sessionOff{ false };
	// The in-game switch (menu.cpp): read once per step, so a flip acts from the next one; saved in g_menuIni, not the shipped ini.
	std::atomic<bool>     g_userOff{ false };
	std::filesystem::path g_menuIni;  // MultithreadedPhysicsNG_Menu.ini beside the log (LogSink); empty: no log folder

	namespace
	{
		// M the world update's multithreaded step call (VR: kMtStep its target); H its single-thread step call, which type 3
		// skips (a mod's step hook may sit there: HIGGS's pre-step on VR); D the single-thread step H calls (1.5.97 ID 60562).
		constexpr Site kMtStep{ REL::ID(61417), 0, 0xA7C990, 0xAB7390 };
		constexpr Hook kMtCall{ { REL::ID(77851), 0x487, 0xDA6807, 0xDFB787 }, kMtStep, 5 };
		constexpr Site kStCall{ REL::ID(77851), 0x421, 0xDA67A2, 0xDFB722 }, kStepDelta{ REL::ID(61410), 0, 0xA7C7F0, 0xAB71F0 };
		// C2: the byte QueueUpdateDestructibleObject reads: 0 (a load-time window) runs the queued destruction inline; 1 in every image.
		constexpr Site kTasksQueued{ REL::ID(381120), 0, 0x1DEF8A0, 0x1EACB28 };
		// JC: the broadphase job's reads that size its collide jobs: lea [island+98h] (+0), lea [island+78h] (+0x11), then
		// mov ebx,[world+160h]; jmp; mov ebx,[world+164h]; mov edi,[track+10h]; mov r12,[track+8] (+0x2C).
		constexpr Site kCollideLayout{ REL::ID(81098), 0x6D2, 0xE5F882, 0xEBBAD2 };
		// PS: the world lock's take and release (the single-thread step's first and last calls) and the island split
		constexpr Site kLockWorld{ REL::ID(61335), 0, 0xA7A290, 0xAB4C90 }, kUnlockWorld{ REL::ID(61337), 0, 0xA7A2C0, 0xAB4CC0 },
			kSplit{ REL::ID(61512), 0, 0xA82280, 0xABCC80 };
		// VC: the constraint-violation fire the world update calls after H per queued violation (77851 +0x45F)
		constexpr Site kViolated{ REL::ID(61768), 0, 0xA8C670, 0xAC7070 };
		// IP: the hkpWorld constructor's type-3 store of the cinfo's minDesiredIslandSize, mov [rsi+124h],eax
		constexpr Site kIslandSize{ REL::ID(61302), 0x1178, 0xA75A78, 0xAB0478 };
		// IS: the colouring job's sete al after test r14d,r14d (r14d: no chain in the island), the whole-island flag task +0x84/+0x85
		constexpr Site kIslandSolve{ REL::ID(81097), 0x3BF, 0xE5E7DF, 0xEBAA2F };
		constexpr Site kIntegrateJob{ REL::ID(81096), 0, 0xE5DA30, 0xEB9C80 };  // the integrate job
		// Written at plugin load and noted for the late self-check.
		constexpr Patch kIslandPatches[] = {
			// IP: mov [rsi+124h],eax -> nop: a type-3 world keeps the 0 the constructor wrote to +0x124 before (+0x10D1), as a type-2 world: no packing
			{
				kIslandSize, 0,
				"\x89\x86\x24\x01\x00\x00"sv,  // mov [rsi+124h],eax
				0,
				[](Asm& code) { code.nop(6); } },
			// IS: test r14d,r14d; sete al; test al,al; mov [rcx+85h],al. sete al -> mov al,1; nop: task +0x84/+0x85 = 1 for every
			// island, so it is not coloured and one job solves it whole
			{
				kIslandSolve, -3,
				"\x45\x85\xF6"                 // test r14d,r14d
				"\x0F\x94\xC0"                 // sete al
				"\x84\xC0"                     // test al,al
				"\x88\x81\x85\x00\x00\x00"sv,  // mov [rcx+85h],al
				0,
				[](Asm& code) {
					code.mov(code.al, 1);
					code.nop();
				} }
		};
		// Written at kDataLoaded and not noted: a later change there is not detected.
		// PS: test r8b,3; je +67h -> jmp. RR: call [TlsGetValue]; mov ecx,[tls index]; mov r15d,1; then mov edx,r15d -> mov
		// edx,eax; nop: eax still holds the TlsGetValue result (+0x9C and +0xA2 write ecx and r15d only), so a retrying
		// integrate job polls its own queue row; r15d stays 1 for the no-wait flag. The rel32s between are not compared.
		constexpr Patch kIntegratePatches[] = {
			{
				kIntegrateJob, 0x3F9,
				"\x41\xF6\xC0\x03"  // test r8b,3
				"\x74\x67"sv,       // je +67h
				0x3FD,
				[](Asm& code) { code.db(0xEB); }  // je's opcode becomes jmp's; its distance stays
			},
			{ kIntegrateJob, 0x96, "\xFF\x15"sv, 0x96, {} },  // call [TlsGetValue]
			{ kIntegrateJob, 0x9C, "\x8B\x0D"sv, 0x9C, {} },  // mov ecx,[tls index]
			{
				kIntegrateJob, 0xA2,
				"\x41\xBF\x01\x00\x00\x00"  // mov r15d,1
				"\x41\x8B\xD7"              // mov edx,r15d
				"\x48\x8B\xF8"sv,           // mov rdi,rax
				0xA8,
				[](Asm& code) {
					code.mov(code.edx, code.eax);
					code.nop();
				} }
		};

		// ---- The door: MtStep, at M, calls whatever H leads to now (a mod's step hook there runs), and the call that reaches D
		// runs RunMt with the queue, pool and dt the game loaded, so the order is the single-threaded one.
		using StepFn = int (*)(Addr world, float dt);
		using MtStepFn = int (*)(Addr world, Addr queue, Addr pool, float dt);
		struct MtArgs
		{
			Addr world, queue, pool;
		};
		thread_local MtArgs tl_mt{};
		StepFn              g_stepOriginal;  // D's moved first bytes, then D + 6: the single-thread step past the door (the fallbacks)
		MtStepFn            g_mtStep;
		// C2: while queued destruction runs inline, a callback's destruction would change the world while the workers step.
		const std::uint8_t* g_tasksQueued = nullptr;  // kTasksQueued, set before M is written

		// JC: Havok keeps an island's collide job count in 16 bits (past 32767 the step crashes); above kJobCap (4x room, the
		// tracks grow inside the step) the step runs single-threaded. The layout is the broadphase job's (AE 81098).
		constexpr std::int64_t kJobCap = 8192;
		std::int64_t           MostIslandJobs(Addr world)
		{
			const auto mid = std::max(*reinterpret_cast<const std::int32_t*>(world + off::kMidphaseSectorsPerJob), 1),
					   narrow = std::max(*reinterpret_cast<const std::int32_t*>(world + off::kNarrowphaseSectorsPerJob), 1);
			const auto*  islands = reinterpret_cast<const Addr*>(Read(world + off::kActiveIslands));
			std::int64_t most = 0;
			for (auto i = *reinterpret_cast<const std::int32_t*>(world + off::kActiveIslandCount) - 1; i >= 0; --i) {
				const std::int64_t a = *reinterpret_cast<const std::int32_t*>(islands[i] + off::kMidphaseSectorCount),
								   b = *reinterpret_cast<const std::int32_t*>(islands[i] + off::kNarrowphaseSectorCount);
				const auto jobs = (std::max<std::int64_t>(a, 0) + mid - 1) / mid + (std::max<std::int64_t>(b, 0) + narrow - 1) / narrow;
				most = std::max({ most, jobs, std::max(a, b) / 2 });  // a track's sector count is a u16 too: 4x room below 65535 as well
			}
			return most;
		}
		// VC: M's branch neither zeroes nor fires the violated-constraint queue, so each fallback does both, as the world update
		// does around H: zero it, step, fire 61768 for at most 128 entries.
		int StepSingle(Addr world, float dt)
		{
			static const auto fire = reinterpret_cast<void (*)(Addr, Addr)>(At(kViolated));
			*reinterpret_cast<std::uint32_t*>(Read(world + off::kViolatedConstraints)) = 0;
			const auto result = g_stepOriginal(world, dt);
			for (std::uint32_t i = 0, n = std::min(*reinterpret_cast<const std::uint32_t*>(Read(world + off::kViolatedConstraints)), 128u); i < n; ++i)
				fire(world, Read(Read(world + off::kViolatedConstraints) + 8 + 8 * i));
			return result;
		}
		int RunMt(Addr world, Addr queue, Addr pool, float dt)
		{  // world: the hkpWorld
			const auto tid = static_cast<LONG>(GetCurrentThreadId());
			// STEP_OVERLAP: another world's step (or a nested one) already runs M: this one runs the single-thread step and touches no global
			if (LONG none = 0; !g_stepper.compare_exchange_strong(none, tid)) {
				WARN_ONCE(MT_NAME ": STEP_OVERLAP: a step began while another ran; it ran single-threaded");
				return StepSingle(world, dt);
			}
			measure::StepIn(world);
			// C2, the in-game switch, JC and the post-step listener route run the single-thread step owning g_stepper, so a
			// step beside them takes the STEP_OVERLAP route
			int route = -1;  // the single-thread route taken (its number in the measuring build), else -1
			if (!*g_tasksQueued || g_sessionOff.load(std::memory_order_relaxed))
				route = 0;  // C2, or a safety switch-off
			else if (g_userOff.load(std::memory_order_relaxed))
				route = 1;                                                       // the in-game switch
			else if (const auto jobs = MostIslandJobs(world); jobs > kJobCap) {  // JC
				WARN_ONCE(MT_NAME ": island job cap: an island needs {} collide jobs (cap {}, Havok's limit 32767); such steps run single-threaded (first this session)", jobs, kJobCap);
				route = 2;
			} else if (const auto count = [world](int at) { return *reinterpret_cast<const std::uint32_t*>(world + at); };
				count(off::kWorldPostIntegrateCount) || count(off::kIslandPostIntegrateCount) || count(off::kIslandPostCollideCount)) {
				// Post-step listeners (docs/sites.md, known limits): a world or island post-integrate or island post-collide listener,
				// which only the single-thread step fires
				// (none from the game; impulse-limit ones are handed over, the F row); a removed one compacts at its next fire
				WARN_ONCE(MT_NAME ": a mod added a post-integrate or post-collide listener, which only the single-thread step fires, to the physics world; steps of a world with one run single-threaded (first this session)");
				route = 3;
			}
			if (route >= 0) {
				const auto result = StepSingle(world, dt);
				measure::StepOut(route);
				g_stepper = 0;
				return result;
			}
			measure::StepStart();
			// PS: islands with a split request split now, under the world lock, as the single-thread step's maintenance does
			static const auto lock = reinterpret_cast<void (*)(Addr)>(At(kLockWorld)), unlock = reinterpret_cast<void (*)(Addr)>(At(kUnlockWorld)),
							  split = reinterpret_cast<void (*)(Addr)>(At(kSplit));
			lock(world), split(world), unlock(world);
			// Order: NoteQuiet before g_world (a served fire trusts the quiet note only for g_world's world); RouteLists before
			// the step's first job; g_handing set last and cleared first
			NoteQuiet(world);
			g_world = world;  // read by c (BarrierEnter) and QF
			RouteLists();
			g_handing = true, tl_serve = true;  // HO: this step's callbacks come to this thread (handover.cpp)
			const auto result = g_mtStep(world, queue, pool, dt);
			g_handing = false, tl_serve = false;
			g_world = 0;
			measure::StepOut(-1);
			measure::StepEnd();
			g_stepper = 0;
			return result;
		}
		int MtStep(Addr world, Addr queue, Addr pool, float dt)
		{
			static const Addr h = At(kStCall);
			// H not an E8 (changed after load; Recheck turns multithreading off): its target is not followed
			if (*reinterpret_cast<const std::uint8_t*>(h) != 0xE8)
				return RunMt(world, queue, pool, dt);
			tl_mt = { world, queue, pool };
			const auto result = reinterpret_cast<StepFn>(RipTarget(h, 5))(world, dt);
			tl_mt = {};  // a hook that did not call D leaves its own step run, as under type 1
			return result;
		}
		int StepDeltaTime(Addr world, float dt)
		{
			if (tl_mt.world != world)
				return g_stepOriginal(world, dt);
			const auto a = std::exchange(tl_mt, {});
			return RunMt(world, a.queue, a.pool, dt);
		}
	}  // namespace

	void SetUserOff(bool off, const char* by)
	{  // the in-game switch: always logged
		g_userOff.store(off, std::memory_order_relaxed);
		SKSE::log::info(MT_NAME ": multithreaded step {} ({}){}", off ? "off" : "on", by, off ? ": the single-thread step runs until it is switched on" : "");
		if (!g_menuIni.empty() && !WritePrivateProfileStringW(L"General", L"Multithreaded", off ? L"0" : L"1", g_menuIni.c_str()))
			SKSE::log::warn(MT_NAME ": in-game switch: the choice could not be saved (error {}); it holds for this session", GetLastError());
	}
	void Off(const std::string& why, std::string_view hint)
	{
		if (g_sessionOff.exchange(true))
			return;
		SKSE::log::warn(MT_NAME ": {}; multithreading off, the single-thread step runs this session and the in-game switch shows off{}", why, hint);
	}
	bool Unchanged(const Diff& d)
	{  // false, with Off naming the site and the DLL there, when d found a difference
		if (d.site)
			Off("another mod changed " + d.Said());
		return !d.site;
	}

	// H: the game's call of D, or a mod's step hook there (HIGGS's pre-step on VR). D: mov [rsp+8],rbx; push rdi, the game's
	// only: an earlier hook there would sit behind this mod's detour, skipped by every multithreaded step. C2: the byte 1.
	Diff CheckStep()
	{
		Diff d;
		d.Check(CallOrChain(kStCall, At(kStepDelta)), kStCall);
		constexpr auto kStepEntry =
			"\x48\x89\x5C\x24\x08"  // mov [rsp+8],rbx
			"\x57"sv;               // push rdi
		d.Check(Bytes(At(kStepDelta), kStepEntry), kStepDelta);
		d.Check(*reinterpret_cast<const std::uint8_t*>(At(kTasksQueued)) == 1, kTasksQueued);
		return d;
	}
	// D at the start (3 callers; H's call from MtStep is the door). MtStep follows H on every step: a later non-E8 there is
	// Off. A later hook at D is Off too: a multithreaded step never calls on from StepDeltaTime, so it would not run.
	void WriteStep()
	{
		g_tasksQueued = reinterpret_cast<const std::uint8_t*>(At(kTasksQueued));  // C2
		Detour(At(kStepDelta), reinterpret_cast<Addr>(&StepDeltaTime), reinterpret_cast<Addr&>(g_stepOriginal));
		Note(kStepDelta, 0, 5), Note(kStCall, 0, 5, nullptr, true);
	}
	Diff CheckMtCall()
	{
		Diff d;
		d.Check(kMtCall);
		return d;
	}
	void WriteMtCall() { Write(kMtCall, g_mtStep, &MtStep); }
	Diff CheckJobCap()
	{  // the layout MostIslandJobs reads, as the broadphase job reads it
		const auto     layout = At(kCollideLayout);
		Diff           d;
		constexpr auto kSectorReads =
			"\x41\x8B\x99\x60\x01\x00\x00"  // mov ebx,[r9+160h]
			"\xEB\x07"                      // jmp past the next mov
			"\x41\x8B\x99\x64\x01\x00\x00"  // mov ebx,[r9+164h]
			"\x8B\x79\x10"                  // mov edi,[rcx+10h]
			"\x4C\x8B\x61\x08"sv;           // mov r12,[rcx+8]

		d.Check(Bytes(layout, "\x48\x8D\x81\x98\x00\x00\x00"sv) &&  // lea rax,[rcx+98h]
					Bytes(layout + 0x11, "\x48\x8D\x41\x78"sv),     // lea rax,[rcx+78h]
			kCollideLayout);
		d.Check(Bytes(layout + 0x2C, kSectorReads), kCollideLayout, 0x2C);
		return d;
	}
	Diff CheckIslandPatches() { return CheckPatches(kIslandPatches); }
	void WriteIslandPatches() { WritePatches(kIslandPatches, true); }
	Diff CheckIntegratePatches() { return CheckPatches(kIntegratePatches); }
	void WriteIntegratePatches() { WritePatches(kIntegratePatches, false); }

}  // namespace mpng
