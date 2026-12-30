// Game code that Havok's jobs call on worker threads: the listener rows handed over to the stepping thread (with c's
// lock), the dirty-island list (DL), the deactivation queue (DQ) and the behaviour update's route (AR).
#include "mpng.h"

namespace mpng
{
	namespace
	{

		// ---- The listener rows: each game callback a pool worker can reach in a multithreaded step, hooked so that it runs
		// through ServedIf<I> (I its index here) on the stepping thread (HO); docs/sites.md's G3, c, WP, F, C3 and WD rows say why each.
		struct Count
		{
			std::uint16_t at = 0;         // the listener count at a + at; 0: always served
			bool          wide = false;   // a u32 count, else u16
			std::int8_t   fired = -1;     // C3's entries store a at b + fired when nothing is called
			bool          clear = false;  // WD: the fire stores 0 there instead (the world's fires clear the event's callbackFiredFrom first)
			std::uint8_t  slot = 0;       // QF: the listener vtable slot the fire calls (its array before the count); 0: not checked
		};
		constexpr Count kAlways{}, kEntity{ off::kEntityContactListenerCount }, kConstraint{ off::kConstraintListenerCount, true },
			kImpulse{ off::kImpulseLimitCount, true };
		constexpr Count EntityFired(std::int8_t fired) { return { off::kEntityContactListenerCount, false, fired }; }                         // C3
		constexpr Count WorldFired(std::int8_t fired, std::uint8_t slot) { return { off::kContactListenerCount, true, fired, true, slot }; }  // WD
		struct Row
		{
			enum Kind : std::uint8_t
			{
				kSlot,
				kEntry,
				kCall
			} kind;
			Site             site, fn;
			std::uint16_t    slot;
			std::string_view entry;
			Count            count;
			const char*      name;
		};
		constexpr Row SlotRow(Site table, std::uint16_t slot, Site fn, const char* name) { return { Row::kSlot, table, fn, slot, {}, kAlways, name }; }
		constexpr Row EntryRow(Site fn, std::string_view entry, Count count, const char* name) { return { Row::kEntry, fn, {}, 0, entry, count, name }; }
		constexpr Row CallRow(Site at, Site fire, Count count, const char* name) { return { Row::kCall, at, fire, 0, {}, count, name }; }
		// The entry rows' first bytes
		constexpr auto kWorldPointEntry =
			"\x40\x53"                     // push rbx
			"\x48\x83\xEC\x20"             // sub rsp,20h
			"\x8B\x81\x60\x02\x00\x00"sv;  // mov eax,[rcx+260h]
		constexpr auto kEntityPointEntry =
			"\x40\x53"                         // push rbx
			"\x48\x83\xEC\x20"                 // sub rsp,20h
			"\x0F\xB7\x81\x98\x02\x00\x00"sv;  // movzx eax,word [rcx+298h]
		constexpr auto kC3Entry =
			"\x40\x53"                 // push rbx
			"\x48\x83\xEC\x20"         // sub rsp,20h
			"\x48\x89\x74\x24\x38"sv;  // mov [rsp+38h],rsi

		constexpr Site kAcousticTable{ REL::ID(196126), 0, 0x15A50D0, 0x161C270 };        // the acoustic listener's vtable
		constexpr Site kBarrierTable{ REL::ID(209899), 0, 0x1676B78, 0x16F9C10 };         // BarrierPhantomCallbackShape's
		constexpr Site kWaterfallTable{ REL::ID(190253), 0, 0x15699B8, 0x15E1730 };       // bhkWaterfall's
		constexpr Site kPlaceableWaterTable{ REL::ID(190249), 0, 0x1569900, 0x15E1678 };  // bhkPlaceableWater's
		constexpr Site kAutoWaterTable{ REL::ID(204837), 0, 0x1626120, 0x169CFA0 };       // bshkAutoWater's
		constexpr Site kWorldFire61767{ REL::ID(61767), 0, 0xA8C510, 0xAC6F10 };
		constexpr Site kImpulseFire{ REL::ID(61784), 0, 0xA8E0C0, 0xAC8AC0 };  // the world's impulse-limit-breached fire
		constexpr Row  kRows[] = {
            // G3: the acoustic listener's slots 7 and 8
            SlotRow(kAcousticTable, 0x38, { REL::ID(25677), 0, 0x396B00, 0x3A6380 }, "acoustic 7"),
            SlotRow(kAcousticTable, 0x40, { REL::ID(25678), 0, 0x396C40, 0x3A64C0 }, "acoustic 8"),
            // entry hooks: 4 callers each, 2 of them contact-manager vfuncs, so no call site serves
            EntryRow({ REL::ID(61771), 0, 0xA8CAB0, 0xAC74B0 }, kWorldPointEntry, kAlways, "world contact point"),
            EntryRow({ REL::ID(61708), 0, 0xA8A350, 0xAC4D50 }, kEntityPointEntry, kEntity, "entity contact point"),
            CallRow({ REL::ID(61963), 0xA6, 0xA97B76, 0xAD2576 }, { REL::ID(61769), 0, 0xA8C7D0, 0xAC71D0 }, kConstraint, "world constraint 61769"),
            CallRow({ REL::ID(61502), 0x1B, 0xA8032B, 0xABAD2B }, { REL::ID(61766), 0, 0xA8C3B0, 0xAC6DB0 }, kConstraint, "world 61766 a"),
            CallRow({ REL::ID(61503), 0x12, 0xA80362, 0xABAD62 }, kWorldFire61767, kConstraint, "world 61767 a"),
            CallRow({ REL::ID(61505), 0x33, 0xA80453, 0xABAE53 }, kWorldFire61767, kConstraint, "world 61767 b"),
            CallRow({ REL::ID(61963), 0x99, 0xA97B69, 0xAD2569 }, { REL::ID(62247), 0, 0xAA3F60, 0xADE960 }, kAlways, "constraint broken"),
            // C3 entry hooks: 5, 4 and 2 callers
            EntryRow({ REL::ID(61709), 0, 0xA8A4C0, 0xAC4EC0 }, kC3Entry, EntityFired(0x18), "entity contact 61709"),
            EntryRow({ REL::ID(61710), 0, 0xA8A640, 0xAC5040 }, kC3Entry, EntityFired(0x20), "entity contact 61710"),
            EntryRow({ REL::ID(61711), 0, 0xA8A7C0, 0xAC51C0 }, kC3Entry, EntityFired(0x10), "entity contact 61711"),
            // WD entry hooks: 5, 4 and 2 callers, the same contact-manager vfuncs as C3's (the world's u32 count, its array before it)
            EntryRow({ REL::ID(61785), 0, 0xA8E240, 0xAC8C40 }, kC3Entry, WorldFired(0x18, 0x20), "world contact 61785"),
            EntryRow({ REL::ID(61786), 0, 0xA8E3B0, 0xAC8DB0 }, kC3Entry, WorldFired(0x20, 0x28), "world contact 61786"),
            EntryRow({ REL::ID(61787), 0, 0xA8E520, 0xAC8F20 }, kC3Entry, WorldFired(0x10, 0x30), "world contact 61787"),
            // c: BarrierPhantomCallbackShape slots 11 (enter) and 12 (leave)
            SlotRow(kBarrierTable, 0x58, { REL::ID(43716), 0, 0x7327B0, 0x75D210 }, "barrier enter"),
            SlotRow(kBarrierTable, 0x60, { REL::ID(43717), 0, 0x7327F0, 0x75D250 }, "barrier leave"),
            // WP: bhkWaterfall and bhkPlaceableWater slots 11 and 12, bshkAutoWater slots 8 and 10
            SlotRow(kWaterfallTable, 0x58, { REL::ID(32105), 0, 0x4C1EF0, 0x4D2050 }, "waterfall enter"),
            SlotRow(kWaterfallTable, 0x60, { REL::ID(32106), 0, 0x4C1F10, 0x4D2070 }, "waterfall leave"),
            SlotRow(kPlaceableWaterTable, 0x58, { REL::ID(32097), 0, 0x4C1C20, 0x4D1D80 }, "placeable water enter"),
            SlotRow(kPlaceableWaterTable, 0x60, { REL::ID(32098), 0, 0x4C1C30, 0x4D1D90 }, "placeable water leave"),
            SlotRow(kAutoWaterTable, 0x40, { REL::ID(32124), 0, 0x4C2E80, 0x4D2FE0 }, "auto water enter"),
            SlotRow(kAutoWaterTable, 0x50, { REL::ID(32125), 0, 0x4C2EC0, 0x4D3020 }, "auto water leave"),
            // F: the world's impulse-limit-breached fire 61784 at its four calls: the island solve, the jacobian-setup callback, the
            // island's first broadphase piece (the first to decrement its count; its later pieces wait in SolverWait), the TOI confirm
            CallRow({ REL::ID(62314), 0x8E1, 0xAAACB1, 0xAE56B1 }, kImpulseFire, kImpulse, "impulse limit a"),
            CallRow({ REL::ID(62372), 0x353, 0xAAF073, 0xAE9A73 }, kImpulseFire, kImpulse, "impulse limit b"),
            CallRow({ REL::ID(81098), 0x326, 0xE5F4D6, 0xEBB726 }, kImpulseFire, kImpulse, "impulse limit c"),
            CallRow({ REL::ID(61815), 0x11D, 0xA90E1D, 0xACB81D }, kImpulseFire, kImpulse, "impulse limit d"),
		};
		static_assert(std::size(kRows) == kRowCount);
		constexpr int kBarrierEnter = 15;  // c: the barrier enter's row (a mod-added Barrier-type PROJ, DATA type 0x20; none in vanilla)
		static_assert(kRows[kBarrierEnter].name == "barrier enter"sv);

		ListenerFn    g_listener[kRowCount];    // what each row's hook replaced: the game's slot, fire or another DLL's hook
		bool          g_plain[kRowCount];       // LG: g_listener[I] is the game's own fire (a stub of it, or the old E8 led to it), no other DLL's hook
		bool          g_quiet[kRowCount];       // QF: at this step's start every listener row I's fire calls was a bare ret (NoteQuiet)
		std::uint32_t g_quietCount[kRowCount];  // QF: and their count then

		// QF, quiet fires: the world's deprecated contact fires (WD) walk the world's contact listener array (count at world +
		// at, array before it), call each listener's slot, then compact the nulls a removed listener left (SkyrimSE 1.6.1170
		// B4FE10, B4FF80, B500F0). NoteQuiet checks every listener once a step, on the stepping thread before it hands out the
		// step's first job (no worker runs then), and holds only when each slot's first byte is a bare ret (C3) or ret imm16
		// (C2) and no entry is null. Then such a fire during the step calls nothing that does anything, so ServedIf does its
		// one store (as LG) where it fires and calls neither the game's fire nor a listener: (a) it cannot compact, as it walks
		// nothing; (b) a worker never reads the arrays, so a listener a served callback or a game thread adds or removes
		// mid-step (a grow frees the old array; a removal leaves a null) is never read half-done or freed; the null is
		// compacted by the next fire that walks on the stepping thread (61771 shares the contact array), or the next step's
		// check finds it and hands the fire over; (c) concurrent quiet fires share no write (only the event's own
		// callbackFiredFrom), so they need no lock. A listener added mid-step appends, so the count differs from the step
		// start's and the fire is handed over, as is any fire that is not quiet.
		bool AllRet(Addr world, std::uint16_t at, std::uint8_t slot)
		{
			const auto* list = *reinterpret_cast<const Addr* const*>(world + at - 8);
			for (std::uint32_t i = 0, count = *reinterpret_cast<const std::uint32_t*>(world + at); i < count; ++i) {
				if (!list[i])
					return false;
				const auto op = **reinterpret_cast<const std::uint8_t* const*>(Read(list[i]) + slot);
				if (op != 0xC3 && op != 0xC2)
					return false;
			}
			return true;
		}

		// G3: the acoustic listener's slots, served one at a time on the stepping thread; integer arguments only.
		// WP: the water phantoms' enter and leave run in collide jobs on several workers at once with no lock: handed over, as G3.

		// c: a Barrier-type projectile's phantom (a mod's PROJ, DATA type 0x20; none in vanilla, DLC or CC) appends to and removes
		// from the projectile's handle array and calls its hit code on enter and leave: handed over, as G3. The enter's overlap
		// query also reads the broadphase sweep, which a broadphase job re-sorts under the broadphase's lock (null under type 2).
		// That lock is otherwise held only around the sweep update (80437, 80436), which fires no listener and takes no lock but
		// the allocator's, and by a phantom's move (61827), which runs only with critical operations unlocked: while M runs, on
		// the stepping thread with no job out. So the served enter takes it on the stepping thread, and no worker waits for a
		// callback while holding it (a critical section is re-entrant). A barrier in another world takes nothing: only the
		// stepping world's lock is known free of that cycle.
		Addr BarrierEnter(Addr a, Addr b, Addr c, Addr d)
		{
			// b is the phantom's collidable: its owner (the hkpPhantom) at b + its owner offset
			const Addr world = g_world.load(), phantom = world ? b + *reinterpret_cast<const std::int8_t*>(b + off::kOwnerOffset) : 0;
			const Addr broadphase = phantom && Read(phantom + off::kObjectWorld) == world ? Read(world + off::kBroadPhase) : 0;
			const auto bp = broadphase ? *reinterpret_cast<CRITICAL_SECTION**>(broadphase + off::kBroadPhaseSection) : nullptr;
			if (bp)
				EnterCriticalSection(bp);
			const auto result = g_listener[kBarrierEnter](a, b, c, d);
			if (bp)
				LeaveCriticalSection(bp);
			return result;
		}

		// HO: a callback a pool worker fires while M runs goes to the stepping thread (handover.cpp); any other thread, and
		// every thread outside M, runs it here, as the single-thread step does.
		template <int I>
		Addr Served(Addr a, Addr b, Addr c, Addr d)
		{
			measure::Callback counted{ I };                                             // counts the call; a worker's time is its whole hand-over
			const ListenerFn  fn = I == kBarrierEnter ? &BarrierEnter : g_listener[I];  // c: the enter runs under the broadphase's lock
			return g_handing.load(std::memory_order_acquire) && tl_request >= 0 ? HandOver(fn, a, b, c, d) : fn(a, b, c, d);
		}
		// LG: row I's wrapper; a row with no count is always served. A game thread may add a listener mid-step (DCC, Object
		// Impact Framework), so the row's count at a + at is read once: on 0 the game's own fire, which reads it again, is not
		// called. Another DLL's hook there is still called and served (docs/sites.md's LG row).
		// QF: the same when the row's listeners were all quiet at the step's start and a is the stepping world (g_world is set
		// after NoteQuiet and 0 outside M).
		template <int I>
		Addr ServedIf(Addr a, Addr b, Addr c, Addr d)
		{
			constexpr Count n = kRows[I].count;
			if constexpr (n.at != 0) {
				using N = std::conditional_t<n.wide, std::uint32_t, std::uint16_t>;
				const auto count = *reinterpret_cast<const N*>(a + n.at);
				const bool none = !count, quiet = !none && a == g_world.load(std::memory_order_acquire) && g_quiet[I] && count == g_quietCount[I];
				if ((none || quiet) && g_plain[I] && *reinterpret_cast<const std::uint8_t*>(g_listener[I]) != 0xE9) {
					if (quiet)
						measure::Quiet(I);
					if constexpr (n.fired >= 0)
						*reinterpret_cast<Addr*>(b + n.fired) = n.clear ? 0 : a;
					return 0xFFFFFFFF;
				}
			}
			return Served<I>(a, b, c, d);
		}
		bool RowFits(const Row& r)
		{
			if (r.kind == Row::kSlot)
				return SlotOrChain(r.site, r.slot, At(r.fn));
			return r.kind == Row::kEntry ? EntryOrChain(r.site, r.entry) : CallOrChain(r.site, At(r.fn));
		}
		template <int... I>
		constexpr std::array<ListenerFn, sizeof...(I)> RowWrappers(std::integer_sequence<int, I...>)
		{
			return { &ServedIf<I>... };
		}

		// ---- DL: activate and deactivate append the island to the world's dirty-island list with no lock; the broadphase job's
		// append (61524) holds the world's dirty-list section: their calls hold it too. 61524 clears the island's flag bits
		// (+0x32) before it enters: its call holds the section too, so an activate's flag set in between is not lost.
		constexpr Hook kMarkCalls[] = { { { REL::ID(60849), 0x4B, 0xA6C77B, 0xAA717B }, { REL::ID(61525), 0, 0xA838B0, 0xABE2B0 }, 5 },
			{ { REL::ID(60850), 0xC6, 0xA6C8C6, 0xAA72C6 }, { REL::ID(61523), 0, 0xA837B0, 0xABE1B0 }, 5 },
			{ { REL::ID(81098), 0x95, 0xE5F245, 0xEBB495 }, { REL::ID(61524), 0, 0xA83820, 0xABE220 }, 5 } };
		using MarkFn = void (*)(Addr, Addr);
		MarkFn g_mark[3];
		template <int I>
		void LockedMark(Addr world, Addr island)
		{
			const auto cs = reinterpret_cast<LPCRITICAL_SECTION>(Read(world + off::kIslandDirtyListSection));  // null in a world built single-threaded
			if (cs)
				EnterCriticalSection(cs);
			g_mark[I](world, island);
			if (cs)
				LeaveCriticalSection(cs);
		}

		// ---- DQ: deactivate (60850) splits an island other workers iterate; while M runs the game's two calls run 60852, which queues it.
		constexpr Site kDeactivate{ REL::ID(60850), 0, 0xA6C800, 0xAA7200 };
		constexpr Hook kDeactivateCalls[] = { { { REL::ID(78088), 0x64, 0xDB36B4, 0xE08634 }, kDeactivate, 5 },
			{ { REL::ID(78680), 0x48, 0xDDCBC8, 0xE31088 }, kDeactivate, 5 } };
		constexpr Site kDeactivateQueued{ REL::ID(60852), 0, 0xA6C930, 0xAA7330 };
		ListenerFn     g_deactivate[3];  // what each of the two calls called before, then the game's 60852
		template <int I>
		Addr Deactivate(Addr entity, Addr b, Addr c, Addr d)
		{
			return g_deactivate[g_handing.load(std::memory_order_acquire) ? 2 : I](entity, b, c, d);
		}

		// ---- AR: the one call passes 0 (the update thread's own sampling): the pool route serves one master and hangs with two at once.
		constexpr Hook kAnimCalls[]{ { { REL::ID(63589), 0x7C, 0xAEFCDC, 0xB2AA6C }, { REL::ID(63568), 0, 0xAEC380, 0xB26EE0 }, 5 } };
		using AnimFn = void (*)(Addr, char);
		AnimFn g_anim = nullptr;
		void   AnimUpdate(Addr graph, char)
		{  // the pool the update asked for is never passed on
			g_anim(graph, 0);
		}
	}  // namespace

	const char* RowName(int row) { return kRows[row].name; }
	void        NoteQuiet(Addr world)
	{
		for (int i = 0; i < kRowCount; ++i)
			if ((g_quiet[i] = kRows[i].count.slot && AllRet(world, kRows[i].count.at, kRows[i].count.slot)))
				g_quietCount[i] = *reinterpret_cast<const std::uint32_t*>(world + kRows[i].count.at);
	}
	Diff CheckRows()
	{
		Diff d;
		for (const auto& r : kRows) d.Check(RowFits(r), r.site, r.slot, r.kind == Row::kSlot);
		return d;
	}
	void WriteRows()
	{
		static constexpr auto wrapper = RowWrappers(std::make_integer_sequence<int, kRowCount>{});
		for (int i = 0; i < kRowCount; ++i) {
			const auto&        r = kRows[i];
			const auto         at = At(r.site) + r.slot, to = reinterpret_cast<Addr>(wrapper[i]);
			const std::uint8_t n = r.kind == Row::kSlot ? 8 : 5;
			if (r.kind == Row::kEntry)
				g_plain[i] = *reinterpret_cast<const std::uint8_t*>(at) != 0xE9;  // a jump hook is always called
			if (r.kind == Row::kCall)
				g_plain[i] = CallTo(at, At(r.fn));
			auto& orig = reinterpret_cast<Addr&>(g_listener[i]);
			r.kind == Row::kEntry ? Detour(at, to, orig) : Wrap(at, n, to, orig);
			Note(r.site, r.slot, n, &orig, false, &g_plain[i]);
		}
	}
	Diff CheckMarks() { return Calls(kMarkCalls); }
	void WriteMarks()
	{
		Write(kMarkCalls[0], g_mark[0], &LockedMark<0>);
		Write(kMarkCalls[1], g_mark[1], &LockedMark<1>);
		Write(kMarkCalls[2], g_mark[2], &LockedMark<2>);
	}
	Diff CheckDeactivate() { return Calls(kDeactivateCalls); }
	void WriteDeactivate()
	{  // each call runs the game's 60852 while M runs, else what it called before (the game's 60850, or another DLL's hook)
		const ListenerFn thunk[] = { &Deactivate<0>, &Deactivate<1> };
		g_deactivate[2] = reinterpret_cast<ListenerFn>(At(kDeactivateQueued));
		for (int i = 0; i < 2; ++i) Write(kDeactivateCalls[i], g_deactivate[i], thunk[i]);
	}
	Diff CheckAnim() { return Calls(kAnimCalls); }
	void WriteAnim() { Write(kAnimCalls[0], g_anim, &AnimUpdate); }

}  // namespace mpng
