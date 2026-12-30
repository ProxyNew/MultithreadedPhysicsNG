// Multithreaded Physics NG: the game's own multithreaded Havok step (simulation type 3), with the repairs it needs.
// docs/sites.md is the specification: every site and its two-letter name used here, and the known limits.
// This header holds what the files share: the shared sites, the offsets, the patch API and each part's check and write,
// which install.cpp's table walks. A differing site (another DLL's chainable hook is none) installs nothing at load.
// Later, another DLL's hook at one of this mod's hooks is re-wrapped (Recheck); any other change runs the single-thread
// step (Off).
#pragma once
#include "PCH.h"
#include "Version.h"
#include "measure.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;  // this DLL's own module

namespace mpng
{

	using namespace std::literals;
	using Addr = std::uintptr_t;
	inline constexpr auto kHelp = "the Multithreaded Physics NG page on Nexus Mods";  // where the conflict message box sends users
// plugin.cpp
#define MT_NAME "Multithreaded Physics NG " MT_VERSION  // every log line starts with it (adjacent literals join); MT_VERSION: Version.h, from CMakeLists.txt
	extern bool g_logStartup;
// A warning logged the first time its line runs this session (a template's line: per instance), under LogStartup.
#define WARN_ONCE(...)                                  \
	do {                                                \
		static std::atomic_flag said;                   \
		if (!said.test_and_set() && mpng::g_logStartup) \
			SKSE::log::warn(__VA_ARGS__);               \
	} while (0)

	template <SKSE::stl::nttp::string S>
	bool Match(Addr at)
	{
		return REL::make_pattern<S>().match(at);
	}  // hex bytes, ?? any

	// ---- Sites: every game place this mod reads, calls or patches, with its AE Address Library ID plus an offset into
	// it, and its offsets from the image base in SE 1.5.97.0 and VR 1.4.15.0. Used only on a game in kGames. Each file
	// holds the sites only it uses; the ones here are shared.
	struct Site
	{
		REL::ID     ae;
		std::size_t add, se, vr;
	};
	Addr At(const Site& s);  // patch.cpp
	// A hook at a call (n 5) or a vtable slot (n 8), site + off, described once for its check and its write (Fits, Write):
	// to + toOff the game's function the check expects there. Static storage only: its Site is kept by address.
	struct Hook
	{
		Site           site, to;
		std::uint8_t   n;
		std::ptrdiff_t off = 0, toOff = 0;
	};
	// The games the sites are proven on.
	inline constexpr REL::Version kGames[] = { { 1, 4, 15, 0 }, { 1, 5, 97, 0 }, { 1, 6, 640, 0 }, { 1, 6, 1170, 0 }, { 1, 6, 1179, 0 }, { 1, 7, 104, 0 } };
	// The contact and generic constraint builds: SG guards their calls in the build job, SP serves before their calls in
	// the island solve.
	inline constexpr Site kContactBuild{ REL::ID(64787), 0, 0xB47910, 0xB826F0 }, kGenericBuild{ REL::ID(64767), 0, 0xB425C0, 0xB7D3A0 };

	// ---- Offsets this mod reads in Havok's objects, by CommonLibSSE-NG's field names ("unnamed": CommonLib names none).
	namespace off
	{
		// hkpWorld
		inline constexpr int kActiveIslands = 0x40;              // activeSimulationIslands: the array's data
		inline constexpr int kActiveIslandCount = 0x48;          // activeSimulationIslands: its size
		inline constexpr int kBroadPhase = 0x88;                 // broadPhase
		inline constexpr int kModifyConstraintSection = 0x128;   // modifyConstraintCriticalSection: the one 61338 and 61339 take (HO)
		inline constexpr int kIslandDirtyListSection = 0x138;    // islandDirtyListCriticalSection: around the dirty-island list (DL)
		inline constexpr int kMidphaseSectorsPerJob = 0x160;     // maxSectorsPerMidphaseCollideTask
		inline constexpr int kNarrowphaseSectorsPerJob = 0x164;  // maxSectorsPerNarrowphaseCollideTask
		inline constexpr int kConstraintListenerCount = 0x1E0;   // constraintListeners: its size
		inline constexpr int kWorldPostIntegrateCount = 0x220;   // worldPostIntegrateListeners: its size
		inline constexpr int kIslandPostIntegrateCount = 0x240;  // islandPostIntegrateListeners: its size
		inline constexpr int kIslandPostCollideCount = 0x250;    // islandPostCollideListeners: its size
		inline constexpr int kContactListenerCount = 0x260;      // contactListeners: its size
		inline constexpr int kImpulseLimitCount = 0x270;         // contactImpulseLimitBreachedListeners: its size
		inline constexpr int kViolatedConstraints = 0x288;       // violatedConstraintArray: a pointer to the queue (its count, entries at +8)
		// hkpSimulationIsland: midphaseAgentTrack (+0x78) and narrowphaseAgentTrack (+0x98), each an hkpAgentNnTrack with its
		// sectors array at +8: the sector counts
		inline constexpr int kMidphaseSectorCount = 0x88, kNarrowphaseSectorCount = 0xA8;
		inline constexpr int kEntityContactListenerCount = 0x298;  // hkpEntity: contactListeners (an hkSmallArray): its u16 size
		inline constexpr int kOwnerOffset = 0x20;                  // hkpCollidable: ownerOffset (int8)
		inline constexpr int kObjectWorld = 0x10;                  // hkpWorldObject: world
		inline constexpr int kBroadPhaseSection = 0x28;            // hkpBroadPhase: criticalSection
		// hkJobQueue (JR; read in 64222 and 64224, 1.6.1170): the range of queue indexes that belong to one thread each; the
		// table of jobs bound to a thread (registerJobWithCpuThread): its entry count, and the first entry's queue index (int8,
		// an entry is kQueueBoundEntry bytes); each queue index's list of the queue indexes its thread reads (int8, -1 ends it)
		inline constexpr int kQueueThreadFirst = 0x44, kQueueThreadEnd = 0x4C, kQueueBoundIndex = 0x59, kQueueBoundEntry = 8, kQueueBoundJobs = 0x64;
		inline constexpr int kQueueLists = 0xCC, kQueueList = 0x1C;
		// The iNumThreads holder (P2), unnamed: the worker count at +0x10; +0x20 and +0x30 still 0 before the pool is made
		inline constexpr int kHolderWorkers = 0x10, kHolderStarted = 0x20, kHolderPool = 0x30;
	}  // namespace off

	// ---- Conflicts. The module the code at `at` leads to through at most 3 hops (E9 or E8 rel32, FF 25 or FF 15
	// [rip+disp32], mov rax,imm64 then jmp rax or push rax; ret), else 0. owner(at): the module holding at, 0 for the game
	// and outside every module (a trampoline: decoded on); read(at, out, n): false unless the memory is committed and readable.
	template <class ReadFn, class OwnerFn>
	Addr Follow(Addr at, ReadFn read, OwnerFn owner)
	{
		for (int hop = 0;; ++hop) {
			if (const Addr m = owner(at))
				return m;
			std::uint8_t b[12];
			std::int32_t rel;
			if (hop == 3 || !read(at, b, sizeof(b)))
				return 0;
			std::memcpy(&rel, b + (b[0] == 0xFF ? 2 : 1), 4);
			if (b[0] == 0xE9 || b[0] == 0xE8)
				at = at + 5 + rel;
			else if (b[0] == 0xFF && (b[1] == 0x25 || b[1] == 0x15)) {
				if (!read(at + 6 + rel, &at, sizeof(at)))
					return 0;
			} else if (b[0] == 0x48 && b[1] == 0xB8 && ((b[10] == 0xFF && b[11] == 0xE0) || (b[10] == 0x50 && b[11] == 0xC3)))
				std::memcpy(&at, b + 2, sizeof(at));
			else
				return 0;
		}
	}
	// ---- patch.cpp
	Addr        Read(Addr at);
	bool        Bytes(Addr at, std::string_view bytes);
	Addr        RipTarget(Addr at, std::size_t length);
	bool        CallTo(Addr at, Addr target);
	Addr        ModuleOf(Addr at);
	bool        ReadMemory(Addr at, void* out, std::size_t n);
	std::string ModuleName(Addr at);
	std::string Where(const Site& s, std::ptrdiff_t off = 0);
	bool        Fits(const Hook& h);  // the game's function at the hook's site, or another DLL's E8 or slot leading into a DLL
	// A run of checks' first difference: its site + off (null: none), and whether a pointer is kept there (else code).
	struct Diff
	{
		const Site*    site = nullptr;
		std::ptrdiff_t off = 0;
		bool           pointer = false;
		void           Check(bool same, const Site& s, std::ptrdiff_t o = 0, bool p = false)
		{
			if (!site && !same)
				site = &s, off = o, pointer = p;
		}
		void        Check(const Hook& h) { Check(Fits(h), h.site, h.off, h.n == 8); }
		std::string Blame() const
		{  // the file name of the DLL the code or pointer there now leads to, else ""
			Addr to = At(*site) + off;
			return pointer && !ReadMemory(to, &to, sizeof(to)) ? "" : ModuleName(to);
		}
		std::string Said() const
		{  // "AE <id>+0x<off> (<Name.dll>)", or "(unknown code)"
			const auto by = Blame();
			return std::format("{} ({})", Where(*site, off), by.empty() ? "unknown code"s : by);
		}
	};
	template <std::size_t N>
	Diff Calls(const Hook (&hooks)[N])
	{  // each call or slot (or another DLL's hook there, which this mod's hook calls)
		Diff d;
		for (const auto& h : hooks) d.Check(h);
		return d;
	}
	extern SKSE::Trampoline g_code;
	// Code this mod writes is Xbyak's: a line is an instruction. A Thunk goes straight into g_code (Xbyak throws past `room`).
	using Asm = Xbyak::CodeGenerator;
	struct Thunk : Asm
	{
		explicit Thunk(std::size_t room) :
			Asm(room, g_code.allocate(room)) {}
		Addr Start() const { return reinterpret_cast<Addr>(getCode()); }
	};
	void Branch(Addr at, Addr to, std::size_t len = 5);
	void Detour(Addr fn, Addr to, Addr& orig);
	Addr Jump(Addr to);
	void Wrap(Addr at, std::uint8_t n, Addr to, Addr& orig);
	// ---- The late self-check (Recheck): each code write of this mod (n bytes at its site + off, 8 = a pointer). orig: where
	// this mod's hook keeps what it calls on to; another DLL's hook there later is re-wrapped, any other difference runs the
	// single-thread step for the session (Off). chain (H only): another DLL's E8 there is followed as it is. plain (a fire
	// row's): cleared at a re-wrap, so the row's hook is then called at every fire (LG).
	struct Mark
	{
		const Site*    site;
		std::ptrdiff_t off;
		std::uint64_t  bytes;
		std::uint8_t   n;
		bool           chain;
		Addr*          orig;
		bool*          plain;
	};
	extern std::vector<Mark> g_marks;
	void                     Note(const Site& s, std::ptrdiff_t off, std::uint8_t n, Addr* orig = nullptr, bool chain = false, bool* plain = nullptr);
	template <class T, class F>
	void Write(const Hook& h, T& orig, F to)
	{  // the call or slot pointed at `to` and noted; orig gets what was there, to call on
		Wrap(At(h.site) + h.off, h.n, Addr(to), reinterpret_cast<Addr&>(orig));
		Note(h.site, h.off, h.n, reinterpret_cast<Addr*>(&orig));
	}
	bool Hscf(Addr at);
	bool CallOrChain(const Site& site, Addr target, std::ptrdiff_t off = 0);
	bool SlotOrChain(const Site& table, std::ptrdiff_t off, Addr game);
	bool EntryOrChain(const Site& fn, std::string_view bytes);
	// A byte patch: the game's bytes at site + off, and the instruction at site + to (named when a check fails), replaced
	// by the code `write` makes (as many bytes), unless it is null. A part's patches are checked and written all or none.
	struct Patch
	{
		Site             site;
		std::ptrdiff_t   off;
		std::string_view game;
		std::ptrdiff_t   to;
		void (*write)(Asm&);
	};
	Diff CheckPatches(std::span<const Patch> patches);
	void WritePatches(std::span<const Patch> patches, bool note);  // note: kept for the late self-check

	// ---- The parts, which install.cpp's table walks: each checks its sites (the first difference) and writes them.
	// thread_tables.cpp
	inline constexpr int kWorkerSlots = 32;  // G1's worker caches and HO's request slots: Router gives the n-th pool worker slot n
	inline constexpr int kMaxWorkers = 4;    // Workers cap (ini): 6 and 8 measured no faster than 4
	Diff                 CheckScratch();     // G6
	bool                 ReserveScratch();   // G6's table in g_code, within 2 GB of both decoders; false: nothing can be installed
	void                 WriteScratch();
	Diff                 CheckQueue();  // Q1, G1
	void                 WriteQueue();
	Diff                 CheckLifo();  // S
	void                 WriteLifo();
	void                 PrimeKeyFlags();  // KF
	// worker_callbacks.cpp
	Diff                 CheckRows();  // the listener rows: G3, c, WP, F, C3, WD
	void                 WriteRows();
	inline constexpr int kRowCount = 27;
	const char*          RowName(int row);       // the measuring build's counter names
	void                 NoteQuiet(Addr world);  // QF: at M, before the step's first job
	Diff                 CheckMarks();           // DL
	void                 WriteMarks();
	Diff                 CheckDeactivate();  // DQ
	void                 WriteDeactivate();
	Diff                 CheckAnim();  // AR
	void                 WriteAnim();
	// handover.cpp
	extern std::atomic<bool> g_handing;   // M runs (RunMt)
	extern thread_local bool tl_serve;    // this thread runs M (RunMt)
	extern thread_local int  tl_request;  // this pool worker's request slot (G1's Router), else -1
	using ListenerFn = Addr (*)(Addr, Addr, Addr, Addr);
	Addr HandOver(ListenerFn fn, Addr a, Addr b, Addr c, Addr d);
	Addr WithSection(ListenerFn fn, Addr world, Addr b, Addr c, Addr d);  // the stepping thread: fn with the world section taken
	Diff CheckHandOver();                                                 // HO
	void WriteHandOver();
	// job_routing.cpp
	void WriteJobRouting();  // JR: its own check; where it does not fit the hand-over runs as before
	void RouteLists();       // JR: before each multithreaded step
	// handover.cpp
	Diff CheckServePoints();  // SP
	void WriteServePoints();
	Diff CheckSolverWait();  // HO's spin
	void WriteSolverWait();
	// step.cpp
	extern std::atomic<LONG>     g_stepper;     // the thread running M, else 0
	extern std::atomic<Addr>     g_world;       // the stepping hkpWorld while M runs, else 0
	extern std::atomic<bool>     g_sessionOff;  // a safety switch-off (Off): RunMt runs the single-thread step this session
	extern std::atomic<bool>     g_userOff;
	extern std::filesystem::path g_menuIni;
	void                         SetUserOff(bool off, const char* by);
	void                         Off(const std::string& why, std::string_view hint = {});
	bool                         Unchanged(const Diff& d);  // false, after Off, when d found a difference
	Diff                         CheckStep();               // H, D, C2
	void                         WriteStep();
	Diff                         CheckMtCall();  // M
	void                         WriteMtCall();
	Diff                         CheckJobCap();         // JC
	Diff                         CheckIslandPatches();  // IP, IS
	void                         WriteIslandPatches();
	Diff                         CheckIntegratePatches();  // PS, RR
	void                         WriteIntegratePatches();
	// schema_slots.cpp
	Diff CheckSlotGuard();  // SG
	void WriteSlotGuard();
	Diff CheckModFlags();  // RM
	void WriteModFlags();
	// game_fixes.cpp
	Diff CheckAiWalk();  // AW
	void WriteAiWalk();
	void InstallTimeChangeFix(bool on);  // TC
	// solver_overflow.cpp
	bool InstallSolverOverflow(Addr system);  // SO; false: not installed
	// install.cpp
	extern std::string g_offBox;
	extern bool        g_mt;
	extern int         g_workers;
	bool               Install();
	void               SwitchOn();
	void               Recheck();
	// menu.cpp
	void AddMenuPage();

}  // namespace mpng
