// Game-bug patches, each checked before it is written (docs/sites.md's TC and AW rows are the specification).
// TC: TimeStep keeps the GTM 77850 reads, and the world update's one GTM load (+0x1F5) reads that copy, so the solver
// retune matches the step it tunes. Call site and load are used by this path only (no entry hook).
// AW: around each listener call of the AI listener walk, rbx becomes an offset into the listener array and then a pointer
// into the array as it is then, so a call that moves the array keeps the walk's index. After +0x20 AE's `sub rbx,rcx` is
// dropped (rbx is the offset already); 1.5.97 and VR store the pointer for their erase, which the second thunk does.
#include "mpng.h"

#include <xbyak/xbyak.h>

namespace mpng
{
	namespace
	{

		// AW: the AI listener walk's two listener calls
		constexpr Site kAiWalk{ REL::ID(42710), 0xAD, 0x718C00, 0x7435A0 }, kAiWalk2{ REL::ID(42710), 0xD2, 0x718C28, 0x7435C8 };

		// AW at plugin load, checked with multithreading's sites: the walk's block from the first call's set-up (42710 +0xAD) to
		// past the second call (+0xD2), 56 bytes on AE, 60 on 1.5.97 and VR. One instruction a line; "second": kAiWalk2.
		constexpr auto kWalkAE =
			"\x48\x8B\x07"          // mov rax,[rdi]        the listener's vtable
			"\x48\x8B\xD6"          // mov rdx,rsi          the knowledge
			"\x48\x8B\xCF"          // mov rcx,rdi          the listener
			"\xFF\x50\x10"          // call [rax+10h]
			"\x85\xC0"              // test eax,eax
			"\x74\x15"              // je second
			"\x45\x84\xED"          // test r13b,r13b
			"\x75\x10"              // jne second
			"\x41\x3B\xC6"          // cmp eax,r14d
			"\x44\x0F\x4F\xF0"      // cmovg r14d,eax       keep the largest result
			"\x48\x83\xC3\x08"      // add rbx,8            the next listener
			"\xE9\xAC\x00\x00\x00"  // jmp                  on with the walk
			"\x48\x8B\x07"          // second: mov rax,[rdi]
			"\x48\x8B\xD6"          // mov rdx,rsi
			"\x48\x8B\xCF"          // mov rcx,rdi
			"\xFF\x50\x20"          // call [rax+20h]
			"\x48\x8B\x4E\x28"      // mov rcx,[rsi+28h]    the listener array
			"\x48\x2B\xD9"sv;       // sub rbx,rcx          the pointer as an offset into it
		constexpr auto kWalkSE =
			"\x48\x8B\x07"                         // mov rax,[rdi]
			"\x49\x8B\xD6"                         // mov rdx,r14
			"\x48\x8B\xCF"                         // mov rcx,rdi
			"\xFF\x50\x10"                         // call [rax+10h]
			"\x85\xC0"                             // test eax,eax
			"\x74\x18"                             // je second
			"\x45\x84\xE4"                         // test r12b,r12b
			"\x75\x13"                             // jne second
			"\x3B\xC6"                             // cmp eax,esi
			"\x0F\x4F\xF0"                         // cmovg esi,eax
			"\x48\x83\xC3\x08"                     // add rbx,8
			"\x48\x89\x9C\x24\xB0\x00\x00\x00"     // mov [rsp+0B0h],rbx
			"\xEB\x35"                             // jmp
			"\x48\x8B\x07"                         // second: mov rax,[rdi]
			"\x49\x8B\xD6"                         // mov rdx,r14
			"\x48\x8B\xCF"                         // mov rcx,rdi
			"\xFF\x50\x20"                         // call [rax+20h]
			"\x48\x89\x9C\x24\xB8\x00\x00\x00"sv;  // mov [rsp+0B8h],rbx
		static_assert(kWalkAE.size() == 56 && kWalkSE.size() == 60);
		bool AiWalkStock(Addr at) { return Bytes(at, REL::Module::IsAE() ? kWalkAE : kWalkSE); }

		// The fix's own code, by Xbyak: each constructor's lines are the instructions, in order. The knowledge is in rsi on AE,
		// r14 on 1.5.97 and VR; its +28h is the listener array. The three thunks are written into g_code.
		constexpr std::size_t kThunk = 16;  // room for one (Xbyak throws past it)
		struct BeforeCall : Xbyak::CodeGenerator
		{  // the set-up the thunk's call replaces, then the array pointer becomes an offset
			explicit BeforeCall(bool ae) :
				CodeGenerator(kThunk, g_code.allocate(kThunk))
			{
				const auto& knowledge = ae ? rsi : r14;
				mov(rax, ptr[rdi]);
				mov(rdx, knowledge);
				mov(rcx, rdi);
				sub(rbx, ptr[knowledge + 0x28]);
				ret();
			}
		};
		struct AfterFirst : Xbyak::CodeGenerator
		{  // the offset becomes a pointer into the array as it is now
			explicit AfterFirst(bool ae) :
				CodeGenerator(kThunk, g_code.allocate(kThunk))
			{
				add(rbx, ptr[(ae ? rsi : r14) + 0x28]);
				test(eax, eax);
				ret();
			}
		};
		struct AfterSecondSE : Xbyak::CodeGenerator
		{  // 1.5.97 and VR: the same, and the pointer stored for the walk's erase
			AfterSecondSE() :
				CodeGenerator(kThunk, g_code.allocate(kThunk))
			{
				add(rbx, ptr[r14 + 0x28]);
				mov(ptr[rsp + 0xC0], rbx);  // the walk's [rsp+0B8h]
				ret();
			}
		};
		// What replaces the N bytes at `at` in the game: built here, then written there in one go.
		template <std::size_t N>
		struct GameCode : Xbyak::CodeGenerator
		{
			Addr         at;
			std::uint8_t bytes[N];
			explicit GameCode(Addr a) :
				CodeGenerator(N, bytes), at(a) {}
			void CallThunk(const CodeGenerator& thunk) { call(thunk.getCode() + (reinterpret_cast<Addr>(bytes) - at)); }  // the distance as from `at`
			void Write()
			{
				nop(N - getSize());  // the bytes left over
				REL::safe_write(at, bytes, N);
			}
		};

		// After AiWalkStock(at): both calls (at, at2 = 42710 +0xD2) through the thunks.
		void InstallAiWalkFix(Addr at, Addr at2)
		{
			const bool       ae = REL::Module::IsAE();
			const BeforeCall before(ae);
			const AfterFirst afterFirst(ae);

			GameCode<14> first(at);
			first.CallThunk(before);
			first.call(first.ptr[first.rax + 0x10]);
			first.CallThunk(afterFirst);
			first.Write();

			if (ae) {
				GameCode<19> second(at2);
				second.CallThunk(before);
				second.call(second.ptr[second.rax + 0x20]);
				second.mov(second.rcx, second.ptr[second.rsi + 0x28]);
				second.Write();
			} else {
				GameCode<20> second(at2);
				second.CallThunk(before);
				second.call(second.ptr[second.rax + 0x20]);
				second.CallThunk(AfterSecondSE());
				second.Write();
			}
		}

		const float* g_gtm = nullptr;      // the game's global time multiplier
		float*       g_gtmUsed = nullptr;  // the GTM 77850 last read, in g_code: the load below reaches it
		void (*g_timeStep)(float, Addr, Addr) = nullptr;
		void TimeStep(float seconds, Addr mode, Addr vats)
		{  // rdx, r8 passed whole
			*g_gtmUsed = *g_gtm;
			g_timeStep(seconds, mode, vats);
		}
	}  // namespace

	Diff CheckAiWalk()
	{
		Diff d;
		d.Check(AiWalkStock(At(kAiWalk)), kAiWalk);
		return d;
	}
	void WriteAiWalk()
	{  // each pre/post call pair (the second's other half on AE: mov rcx,[rsi+28h]); a later change is Off, as any mark's
		InstallAiWalkFix(At(kAiWalk), At(kAiWalk2));
		for (const auto* s : { &kAiWalk, &kAiWalk2 }) Note(*s, 0, 5), Note(*s, 8, 5);
	}

	// At plugin load, after Install (nothing runs yet). `on`: the ini key.
	void InstallTimeChangeFix(bool on)
	{
		if (!on || !REL::Module::IsAE())
			return;  // 1.5.97 and VR retune from the step alone, no GTM read
		const auto             call = REL::ID(36577).address() + 0xA6, step = REL::ID(77850).address(), load = REL::ID(77851).address() + 0x1F5;
		constexpr std::uint8_t movss[] = { 0xF3, 0x0F, 0x10, 0x0D };       // movss xmm1,[rip+..]   the retune's GTM load
		constexpr std::uint8_t next[] = { 0x0F, 0x2E, 0xCF, 0x75, 0x05 };  // ucomiss xmm1,xmm7; jne +5
		constexpr std::uint8_t mulss[] = { 0xF3, 0x0F, 0x59, 0x0D };       // mulss xmm1,[rip+..]   77850's GTM read
		// the step call, or another DLL's call hook there (SSE Display Tweaks), which TimeStep calls on
		const auto dll = CallTo(call, step) || *reinterpret_cast<const std::uint8_t*>(call) != 0xE8 ? std::string() : ModuleName(RipTarget(call, 5));
		auto       same = (CallTo(call, step) || !dll.empty()) && !std::memcmp(reinterpret_cast<const void*>(load), movss, 4) &&
		            !std::memcmp(reinterpret_cast<const void*>(load + 8), next, 5) && !std::memcmp(reinterpret_cast<const void*>(step + 0x20), mulss, 4) &&
		            RipTarget(load, 8) == RipTarget(step + 0x20, 8);  // 77850's stepDt and the retune read the same GTM
		if (same) {
			g_gtm = reinterpret_cast<const float*>(RipTarget(load, 8));
			g_gtmUsed = reinterpret_cast<float*>((reinterpret_cast<Addr>(g_code.allocate(sizeof(float) + 3)) + 3) & ~Addr{ 3 });
			*g_gtmUsed = *g_gtm;
			const auto disp = reinterpret_cast<std::intptr_t>(g_gtmUsed) - static_cast<std::intptr_t>(load + 8);
			if ((same = disp == static_cast<std::int32_t>(disp))) {
				const auto rel = static_cast<std::int32_t>(disp);
				Wrap(call, 5, reinterpret_cast<Addr>(&TimeStep), reinterpret_cast<Addr&>(g_timeStep));
				REL::safe_write(load + 4, &rel, sizeof(rel));
			}
		}
		if (g_logStartup && !same)
			SKSE::log::info(MT_NAME ": time-change fix: skipped, bytes differ (AE 36577+0xA6 or 77851+0x1F5)");
	}

}  // namespace mpng
