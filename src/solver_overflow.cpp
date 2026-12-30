// SO solver overflow route: an island whose solver estimate passes the whole solver buffer hangs the stock step and ends
// the multithreaded one; such an ask gets a block of its own from VirtualAlloc, released by OverflowFree.
#include "mpng.h"

namespace mpng
{
	namespace
	{

		using AllocFn = void* (*)(void*, std::int32_t&);
		using FreeFn = void (*)(void*, void*, std::int32_t);

		FreeFn  g_soFree;
		AllocFn g_soAlloc;

		bool  SolverFits(void*, std::int32_t) { return true; }  // a buffer past the solver buffer comes from OverflowAlloc
		void* OverflowAlloc(void* self, std::int32_t& n)
		{
			if (void* p = g_soAlloc(self, n))
				return p;
			const auto a = reinterpret_cast<Addr>(self);
			const auto size = static_cast<std::int64_t>(Read(a + 0x10) - Read(a + 8));
			if (n <= size)
				return nullptr;  // fits once other buffers are freed: the caller waits, as stock
			WARN_ONCE(MT_NAME
				": solver overflow: an island's solver estimate of {} KB passes the {} KB solver buffer, so its buffer "
				"(and any later such one) comes from its own memory, freed when its solve ends",
				n / 1024, size / 1024);
			return VirtualAlloc(nullptr, static_cast<SIZE_T>(n), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
		}
		void OverflowFree(void* self, void* p, std::int32_t n)
		{
			const auto a = reinterpret_cast<Addr>(self), at = reinterpret_cast<Addr>(p);
			if (!p || (at >= Read(a + 8) && at < Read(a + 0x10)))
				g_soFree(self, p, n);
			else
				VirtualFree(p, 0, MEM_RELEASE);
		}

	}  // namespace

	// At kDataLoaded, when the Havok memory system `system` is the game's (its vtable in the exe). False, with nothing
	// installed, when the memory system's check or the solver allocator's alloc is not the game's.
	bool InstallSolverOverflow(Addr system)
	{
		const Addr     vtable = Read(system), check = Read(vtable + 0x38), allocator = system + 0xE0, solverVtable = Read(allocator);
		const Addr     alloc = Read(solverVtable + 0x18), free = Read(solverVtable + 0x20);
		constexpr auto kSystemCheck =
			"\x48\x81\xC1\xE0\x00\x00\x00"  // add rcx,0E0h
			"\xE9"sv;                       // jmp to the solver allocator's check
		constexpr auto kAllocatorCheck =
			"\x44\x8B\x41\x10"  // mov r8d,[rcx+10h]
			"\x44\x2B\x41\x08"  // sub r8d,[rcx+8]
			"\x41\x3B\xD0"      // cmp edx,r8d
			"\x0F\x9E\xC0"      // setle al
			"\xC3"sv;           // ret
		constexpr auto kBufferAlloc =
			"\x45\x33\xC0"  // xor r8d,r8d
			"\xE9"sv;       // jmp
		// BufFree sits 16 bytes after BufAlloc on every image.
		if (ModuleOf(check) || ModuleOf(solverVtable) || ModuleOf(alloc) || free != alloc + 0x10 || !Bytes(check, kSystemCheck) ||
			!Bytes(check + 12 + *reinterpret_cast<const std::int32_t*>(check + 8), kAllocatorCheck) ||
			!Bytes(alloc, kBufferAlloc))
			return false;
		g_soAlloc = reinterpret_cast<AllocFn>(alloc), g_soFree = reinterpret_cast<FreeFn>(free);
		// The free first, the check last: a block of its own never reaches the stock free, and the check passes only with both.
		const void* hooks[] = { reinterpret_cast<const void*>(&OverflowFree), reinterpret_cast<const void*>(&OverflowAlloc),
			reinterpret_cast<const void*>(&SolverFits) };
		REL::safe_write(solverVtable + 0x20, &hooks[0], sizeof(void*));
		REL::safe_write(solverVtable + 0x18, &hooks[1], sizeof(void*));
		REL::safe_write(vtable + 0x38, &hooks[2], sizeof(void*));
		return true;
	}

}  // namespace mpng
