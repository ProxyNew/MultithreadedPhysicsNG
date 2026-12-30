// The engine's tables and caps sized for one Havok thread: the triangle scratch, the job queue,
// each worker's memory cache, the temp allocator's frees, the key-check flags.
#include "mpng.h"

namespace mpng
{
	namespace
	{

		// ---- G6: one triangle scratch slot per OS thread, given back at its exit; past 127 live threads they share the last.
		// The two decoders' TlsGetValue(hkThreadNumber) calls become calls of ScratchSlot, and their lea of the 12-slot scratch
		// leads to a 128-slot table in g_code.
		constexpr Site        kDecodeA{ REL::ID(80699), 0x109, 0xE3ABB9, 0xE96E09 };     // add r15,r9; call [TlsGetValue]
		constexpr Site        kDecodeALea{ REL::ID(80699), 0x130, 0xE3ABE0, 0xE96E30 };  // lea rax,[scratch]; shufps; lea rcx,[rcx+rcx*2]; shl rcx,7
		constexpr Site        kDecodeB{ REL::ID(80720), 0x2B, 0xE3BCFB, 0xE97F4B };      // dec ebx; call [TlsGetValue]; movsxd; lea rax,[scratch] ..
		constexpr int         kScratchSlots = 128;
		constexpr std::size_t kScratchSlot = 0x180;
		Addr                  g_leas[2];  // both decoders' lea of the scratch
		std::int32_t          g_disp[2];  // their displacements to the table (ReserveScratch)
		std::atomic<bool>     g_slotUsed[kScratchSlots];
		struct ScratchGuard
		{
			int i = -1;
			~ScratchGuard()
			{
				if (i >= 0)
					g_slotUsed[i].store(false, std::memory_order_release);
			}
		};
		thread_local ScratchGuard t_scratch;

		void* ScratchSlot(DWORD)
		{  // replaces TlsGetValue(hkThreadNumber)
			if (t_scratch.i < 0) {
				t_scratch.i = kScratchSlots - 1;  // all taken: shared, as in the game
				for (int i = 0; i < kScratchSlots - 1; ++i)
					if (bool f = false; g_slotUsed[i].compare_exchange_strong(f, true)) {
						t_scratch.i = i;
						break;
					}
			}
			return reinterpret_cast<void*>(static_cast<std::intptr_t>(t_scratch.i));
		}

		// ---- Q1 the call of hkJobQueue's constructor; G1 the worker's call of the memory router init
		constexpr Hook kQueueCall{ { REL::ID(79368), 0xF9, 0xDF99E4, 0xE4E9E4 }, { REL::ID(64220), 0, 0xB19760, 0xB54540 }, 5 },
			kRouterCall{ { REL::ID(80691), 0x61, 0xE3A471, 0xE966C1 }, { REL::ID(57052), 0, 0x9C7970, 0xA024C0 }, 5 };
		constexpr Site kThreadMemory{ REL::ID(80594), 0, 0xE36610, 0xE92860 };  // hkThreadMemory constructor
		using QueueFn = void* (*)(std::uint8_t*, std::uint8_t*);
		using RouterFn = Addr (*)(Addr);

		// Q1: the queue's cinfo leaves noSpu (+4) 0, which shifts every queue index by 20 past the queue's room. Set
		// noSpu 1 and numCpuThreads (+0xC) 12, Havok's maximum (the stepping thread and 11 workers); Workers stays at most 4.
		QueueFn g_queue = nullptr;

		void* Queue(std::uint8_t* queue, std::uint8_t* cinfo)
		{
			cinfo[4] = 1;
			*reinterpret_cast<std::int32_t*>(cinfo + 0xC) = 12;
			return g_queue(queue, cinfo);
		}

		// ---- G1: the router init leaves router+0x70, the thread's block cache, as stack garbage: each worker gets its own
		// hkThreadMemory (AE 80594) in static storage, which outlives the worker's exit flush. 32 slots, one per pool worker the router ever starts (Workers allows 4).
		RouterFn g_router = nullptr;
		struct alignas(16) CacheSlot
		{
			std::uint8_t bytes[0x1B8];
		};
		CacheSlot        g_caches[kWorkerSlots];
		std::atomic<int> g_cachesUsed{ 0 };

		Addr Router(Addr router)
		{
			const auto result = g_router(router);
			auto&      cache = *reinterpret_cast<Addr*>(router + 0x70);
			cache = 0;
			if (const int n = g_cachesUsed.fetch_add(1); n < static_cast<int>(std::size(g_caches))) {
				reinterpret_cast<void* (*)(void*)>(At(kThreadMemory))(g_caches[n].bytes);
				cache = reinterpret_cast<Addr>(g_caches[n].bytes);
				tl_request = n;  // HO: this pool worker's request slot
			}
			return result;
		}

		// ---- S: bhkLifoAllocator's vtable slots 1 and 2 (alloc, free)
		constexpr Site kLifo{ REL::ID(240613), 0, 0x17A6910, 0x1831860 };  // bhkLifoAllocator vtable
		constexpr Site kLifoAlloc{ REL::ID(79331), 0, 0xDF96A0, 0xE4E6A0 };
		constexpr Hook kAllocSlot{ kLifo, kLifoAlloc, 8, 8 }, kFreeSlot{ kLifo, { REL::ID(79332), 0, 0xDF96F0, 0xE4E6F0 }, 8, 0x10 };
		constexpr Site kMemoryManager{ REL::ID(400188), 0, 0x1EBD280, 0x1F81900 }, kScrapOf{ REL::ID(68088), 0, 0xC01800, 0xC3C680 };
		using LifoAllocFn = void* (*)(void*, int);
		using LifoFreeFn = void (*)(void*, void*, int);
		using ScrapOfFn = Addr (*)(Addr, const void*);

		// S: bhkLifoAllocator frees to the calling thread's ScrapHeap, which drops a foreign pointer: a leak until the heap
		// is full. A foreign free is pushed on its owner's stack (link in the block's first 8 bytes) and freed at its next
		// allocation. Owners are found by their heap's range start, so a reused range takes its old slot back.
		LifoAllocFn g_lifoAlloc = nullptr;
		LifoFreeFn  g_lifoFree = nullptr;
		ScrapOfFn   g_scrapOf = nullptr;  // MemoryManager::GetThreadScrapHeap (AE 68088)
		Addr        g_mm = 0;             // MemoryManager (AE 400188)
		struct Owner
		{
			std::atomic<Addr> head{ 0 }, lo{ 0 }, hi{ 0 };  // lo != 0: registered
		};
		constexpr int       kOwners = 256;
		Owner               g_owners[kOwners];
		std::atomic<int>    g_registered{ 0 };
		thread_local Owner* t_owner = nullptr;
		thread_local Owner  t_unlisted;  // a thread past the table: its own frees still recognised, never pushed to

		bool Within(const Owner& o, Addr p)
		{  // as ScrapHeap's free: base <= p <= end
			return p >= o.lo.load(std::memory_order_relaxed) && p <= o.hi.load(std::memory_order_relaxed);
		}
		int Registered() { return std::min(g_registered.load(std::memory_order_acquire), kOwners); }

		Owner* Mine()
		{
			if (auto* o = t_owner)
				return o;
			const auto heap = g_scrapOf(g_mm, nullptr);
			const auto lo = Read(heap + 0x48);
			Owner*     o = nullptr;
			for (int i = 0, n = Registered(); i < n && !o; ++i)
				if (g_owners[i].lo.load(std::memory_order_acquire) == lo)
					o = &g_owners[i];
			if (o)
				o->head.store(0, std::memory_order_relaxed);
			else if (const int i = g_registered.fetch_add(1); i < kOwners)
				o = &g_owners[i];
			else
				o = &t_unlisted;
			o->hi.store(Read(heap + 0x50), std::memory_order_relaxed);
			o->lo.store(lo, std::memory_order_release);
			return t_owner = o;
		}

		void LifoFree(void* self, void* ptr, int size)
		{
			const auto p = reinterpret_cast<Addr>(ptr);
			if (!p || Within(*Mine(), p))
				return g_lifoFree(self, ptr, size);
			Owner* owner = nullptr;
			for (int i = 0, n = Registered(); i < n && !owner; ++i)
				if (g_owners[i].lo.load(std::memory_order_acquire) && Within(g_owners[i], p))
					owner = &g_owners[i];
			if (!owner)
				return g_lifoFree(self, ptr, size);  // no registered heap holds it: the stock drop
			auto head = owner->head.load(std::memory_order_relaxed);
			do *static_cast<Addr*>(ptr) = head;
			while (!owner->head.compare_exchange_weak(head, p, std::memory_order_release, std::memory_order_relaxed));
		}

		void* LifoAlloc(void* self, int size)
		{
			if (auto* me = Mine(); me->head.load(std::memory_order_relaxed))
				for (auto p = me->head.exchange(0, std::memory_order_acquire); p;) {
					const auto next = Read(p);
					g_lifoFree(self, reinterpret_cast<void*>(p), 0);
					p = next;
				}
			return g_lifoAlloc(self, size);
		}
	}  // namespace

	Diff CheckScratch()
	{
		const auto decodeA = At(kDecodeA), decodeB = At(kDecodeB);
		Diff       d;  // each code check names the instruction a hook would replace
		d.Check(Match<
					"4D 03 F9 "                     // add r15,r9
					"FF 15 ?? ?? ?? ??">(decodeA),  // call [TlsGetValue]
			kDecodeA, 3);
		d.Check(Match<
					"48 8D 05 ?? ?? ?? ?? "           // lea rax,[scratch]
					"45 0F C6 C0 00 "                 // shufps xmm8,xmm8,0
					"48 8D 0C 49 "                    // lea rcx,[rcx+rcx*2]
					"48 C1 E1 07">(At(kDecodeALea)),  // shl rcx,7
			kDecodeALea);
		d.Check(Match<
					"FF CB "                        // dec ebx
					"FF 15 ?? ?? ?? ??">(decodeB),  // call [TlsGetValue]
			kDecodeB, 2);
		d.Check(Match<
					"4C 63 C0 "                   // movsxd r8,eax
					"48 8D 05 ?? ?? ?? ?? "       // lea rax,[scratch]
					"4B 8D 3C 40 "                // lea rdi,[r8+r8*2]
					"48 C1 E7 07">(decodeB + 8),  // shl rdi,7
			kDecodeB, 0xB);
		// the displacements differ per game; both decoders still use the same import and the same scratch
		d.Check(RipTarget(decodeA + 3, 6) == RipTarget(decodeB + 2, 6), kDecodeA, 3);
		d.Check(RipTarget(At(kDecodeALea), 7) == RipTarget(decodeB + 0xB, 7), kDecodeALea);
		return d;
	}
	bool ReserveScratch()
	{
		g_code.create(kScratchSlots * kScratchSlot + 4096);  // the table, about 1.5 KB of hooks at load and every re-wrap's Jump
		auto table = reinterpret_cast<Addr>(g_code.allocate(kScratchSlots * kScratchSlot + 16));
		table = (table + 15) & ~Addr{ 15 };  // movaps
		g_leas[0] = At(kDecodeALea), g_leas[1] = At(kDecodeB) + 0xB;
		for (int i = 0; i < 2; ++i) {
			const auto d = static_cast<std::int64_t>(table) - static_cast<std::int64_t>(g_leas[i] + 7);
			if (d != static_cast<std::int32_t>(d)) {
				if (g_logStartup)
					SKSE::log::warn(MT_NAME ": no memory within 2 GB of the game's code: nothing installed");
				return false;
			}
			g_disp[i] = static_cast<std::int32_t>(d);
		}
		return true;
	}
	void WriteScratch()
	{
		// Leas first: until the calls change, the game's numbers 0..11 index the larger table.
		for (int i = 0; i < 2; ++i) REL::safe_write(g_leas[i] + 3, &g_disp[i], sizeof(g_disp[i]));
		g_code.write_call<6>(At(kDecodeA) + 3, &ScratchSlot);
		g_code.write_call<6>(At(kDecodeB) + 2, &ScratchSlot);
		Note(kDecodeA, 3, 6), Note(kDecodeB, 2, 6);
	}
	Diff CheckQueue()
	{
		Diff d;
		d.Check(kQueueCall), d.Check(kRouterCall);
		return d;
	}
	void WriteQueue()
	{
		Write(kQueueCall, g_queue, &Queue);
		Write(kRouterCall, g_router, &Router);
	}
	Diff CheckLifo()
	{
		const auto lifoAlloc = At(kLifoAlloc);
		Diff       d;
		d.Check(kAllocSlot), d.Check(kFreeSlot);
		// lea rcx,[MemoryManager]; call GetThreadScrapHeap
		d.Check(Bytes(lifoAlloc + 0x27, "\x48\x8D\x0D"sv) && RipTarget(lifoAlloc + 0x27, 7) == At(kMemoryManager), kLifoAlloc, 0x27);
		d.Check(CallTo(lifoAlloc + 0x2E, At(kScrapOf)), kLifoAlloc, 0x2E);
		constexpr auto kThreadMemoryEntry =  // G1's
			"\x40\x53"                       // push rbx
			"\x48\x83\xEC\x20"               // sub rsp,20h
			"\x48\x8D\x05"sv;                // lea rax,[..]
		d.Check(Bytes(At(kThreadMemory), kThreadMemoryEntry), kThreadMemory);
		return d;
	}
	void WriteLifo()
	{
		g_mm = At(kMemoryManager);
		g_scrapOf = reinterpret_cast<ScrapOfFn>(At(kScrapOf));
		Write(kAllocSlot, g_lifoAlloc, &LifoAlloc);
		Write(kFreeSlot, g_lifoFree, &LifoFree);
	}

	// ---- KF: each of Havok's key-check callers keeps a byte flag (0, 1 after the parse) and skips its work while it reads 0,
	// so a worker reading another thread's first 0 skipped a MOPP query or an agent once. One call per unset
	// flag at plugin load, before any Havok thread runs, sets each to 1 for good. No game byte changes.
	constexpr Site kKeyCheck{ REL::ID(64814), 0, 0xB4B7C0, 0xB865A0 };
	// each caller's cmp byte [flag],0 (80 3D rel32 00)
	constexpr Site kKeyFlags[] = { { REL::ID(62402), 0x19, 0xAB2C99, 0xAED699 }, { REL::ID(62405), 0x1C, 0xAB3E5C, 0xAEE85C },
		{ REL::ID(62407), 0x24, 0xAB4894, 0xAEF294 }, { REL::ID(62413), 0xF, 0xAB681F, 0xAF121F },
		{ REL::ID(62414), 0x17, 0xAB6F37, 0xAF1937 }, { REL::ID(62417), 0x18, 0xAB7978, 0xAF2378 },
		{ REL::ID(64742), 0x23, 0xB36393, 0xB71173 },
		{ REL::ID(64808), 0x17, 0xB4B247, 0xB86027 }, { REL::ID(67550), 0x17, 0xBE79F7, 0xC228A7 } };
	void           PrimeKeyFlags()
	{
		constexpr auto kKeyCheckEntry =
			"\x48\x89\x5C\x24\x08"  // mov [rsp+8],rbx
			"\x48\x89\x74\x24\x10"  // mov [rsp+10h],rsi
			"\x57"                  // push rdi
			"\x48\x83\xEC\x20"      // sub rsp,20h
			"\x41\x83\xC9\xFF"      // or r9d,-1
			"\xC6\x01\x00"sv;       // mov byte [rcx],0
		if (!EntryOrChain(kKeyCheck, kKeyCheckEntry))
			return;
		for (const auto& s : kKeyFlags)  // the rel32 at +2; the imm8 0 ends the instruction
			if (const auto at = At(s); Bytes(at, "\x80\x3D"sv) && !*reinterpret_cast<const std::uint8_t*>(at + 6))
				if (auto* flag = reinterpret_cast<std::uint8_t*>(RipTarget(at, 6) + 1); !*flag)
					reinterpret_cast<std::int64_t (*)(std::uint8_t*)>(At(kKeyCheck))(flag);
	}

}  // namespace mpng
