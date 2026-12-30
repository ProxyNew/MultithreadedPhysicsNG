// A constraint's schema slot: the reserve that keeps a callback's modifier inside it (RM), and the guard that skips a
// schema that outgrew it (SG).
#include "mpng.h"

namespace mpng
{
	namespace
	{

		// SG: both builder calls (64787, 64767) go through a stub that adds rdi, the segment end (task +0x20, loaded at +0xDD,
		// callee-saved); r9 is the cursor. A schema that would not leave the 0x10 bytes for the job's end marker is not built.
		constexpr Site kBuildJob{ REL::ID(81102), 0, 0xE5FFD0, 0xEBC220 };
		constexpr Hook kBuildCalls[] = { { { REL::ID(81102), 0x1A0, 0xE60170, 0xEBC3C0 }, kContactBuild, 5 },
			{ { REL::ID(81102), 0x1AC, 0xE6017C, 0xEBC3CC }, kGenericBuild, 5 } };
		constexpr Site kSchemaInfo{ REL::ID(61834), 0, 0xA91A90, 0xACC490 };  // (atoms, size, info): info[1] the schema size
		// RM: or dl,[rax+13Ah] -> or dl,7; nop at the three reads of a body's response modifier flags
		constexpr Site kModFlags[] = { { REL::ID(62249), 0x173, 0xAA4383, 0xADED83 }, { REL::ID(62252), 0x154, 0xAA4A74, 0xADF474 }, { REL::ID(62253), 0xD9, 0xAA4BD9, 0xADF5D9 } };
		constexpr auto kModFlagsGame =
			"\x0F\xB6\x91\x3A\x01\x00\x00"  // movzx edx,byte [rcx+13Ah]
			"\x0A\x90\x3A\x01\x00\x00"sv;   // or dl,[rax+13Ah]
		constexpr auto kModFlagsWrite =
			"\x80\xCA\x07"     // or dl,7
			"\x0F\x1F\x00"sv;  // nop
		constexpr Patch kModFlagPatches[] = { { kModFlags[0], -7, kModFlagsGame, 0, kModFlagsWrite },
			{ kModFlags[1], -7, kModFlagsGame, 0, kModFlagsWrite },
			{ kModFlags[2], -7, kModFlagsGame, 0, kModFlagsWrite } };

		using BuildFn = void (*)(Addr, Addr, Addr, Addr*);
		BuildFn       g_build[2];
		std::uint32_t SchemaNeed(Addr atom, std::uint32_t size)
		{  // the schema bytes the atoms build now
			std::uint32_t need = 0;
			for (std::uint16_t type; (type = *reinterpret_cast<const std::uint16_t*>(atom)) > 0x19;) {  // response modifiers
				if (type == 0x1E)
					return need + 0x10;  // ignore: a 0x20-byte header, then taken back (+0x10 here and the margin cover it)
				need += type == 0x1B || type == 0x1D ? 0x60 : type == 0x1F ? 0xE0 :
				                                                             0;
				size = *reinterpret_cast<const std::uint16_t*>(atom + 0x12), atom = Read(atom + 0x18);
			}
			alignas(16) std::int32_t info[8]{};
			if (*reinterpret_cast<const std::uint16_t*>(atom) == 1) {  // a bridge (breakable, malleable, chain): its data's getConstraintInfo
				const Addr data = Read(atom + 0x10);
				reinterpret_cast<void (*)(Addr, std::int32_t*)>(Read(Read(data) + 0x90))(data, info);
			} else
				reinterpret_cast<void (*)(Addr, std::uint32_t, std::int32_t*)>(At(kSchemaInfo))(atom, size, info);
			return need + info[1];
		}
		template <int I>  // 0: 64787 (atoms, info, flag, cursor); 1: 64767 (atoms, size, info, cursor)
		void GuardedBuild(Addr atoms, Addr a2, Addr a3, Addr* cursor, Addr end)
		{
			const auto need = SchemaNeed(atoms, I ? static_cast<std::uint32_t>(a2) : 0);
			if (*cursor + need + 0x10 <= end)
				return g_build[I](atoms, a2, a3, cursor);
			if (need > 0x10)  // 0x10: a disabled joint (the ignore modifier alone), which the game would not solve either
				WARN_ONCE(MT_NAME ": slot guard: a constraint's schema outgrew its slot; it was skipped for that step (first this session)");
		}
		Addr SlotStub(Addr guard)
		{  // sub rsp,38h; mov [rsp+20h],rdi; call [rip+9]; add rsp,38h; ret; guard at +24
			std::uint8_t stub[32] = {
				0x48, 0x83, 0xEC, 0x38,        // sub rsp,38h
				0x48, 0x89, 0x7C, 0x24, 0x20,  // mov [rsp+20h],rdi
				0xFF, 0x15, 0x09, 0, 0, 0,     // call [rip+9]: guard, at +24
				0x48, 0x83, 0xC4, 0x38,        // add rsp,38h
				0xC3                           // ret
			};
			std::memcpy(stub + 24, &guard, sizeof(guard));
			return reinterpret_cast<Addr>(std::memcpy(g_code.allocate(sizeof(stub)), stub, sizeof(stub)));
		}
	}  // namespace

	Diff CheckSlotGuard()
	{  // rdi the end and r9 the cursor at both calls, each call (or another DLL's E8 there, which the guard calls)
		Diff           d;
		const auto     job = At(kBuildJob);
		constexpr auto kPickBuild =
			"\x66\x83\x39\x19"         // cmp word [rcx],19h
			"\x75\x0F"                 // jne the generic build
			"\x41\xB0\x01"             // mov r8b,1
			"\x48\x8D\x54\x24\x20"sv;  // lea rdx,[rsp+20h]
		constexpr auto kGenericSetUp =
			"\xEB\x0A"                 // jmp past the generic build
			"\x4C\x8D\x44\x24\x20"sv;  // lea r8,[rsp+20h]

		d.Check(Bytes(job + 0xDD, "\x48\x8B\x79\x20"sv) &&                       // mov rdi,[rcx+20h]
					Bytes(job + 0x113, "\x4C\x8D\x8C\x24\xF0\x00\x00\x00"sv) &&  // lea r9,[rsp+0F0h]
					Bytes(job + 0x192, kPickBuild) && Bytes(job + 0x1A5, kGenericSetUp),
			kBuildJob, 0xDD);
		constexpr auto kInfoEntry =
			"\x33\xC0"             // xor eax,eax
			"\x49\x89\x48\x10"sv;  // mov [r8+10h],rcx
		d.Check(Bytes(At(kSchemaInfo), kInfoEntry), kSchemaInfo);
		for (const auto& c : kBuildCalls) d.Check(c);
		return d;
	}
	void WriteSlotGuard()
	{
		Write(kBuildCalls[0], g_build[0], SlotStub(reinterpret_cast<Addr>(&GuardedBuild<0>)));
		Write(kBuildCalls[1], g_build[1], SlotStub(reinterpret_cast<Addr>(&GuardedBuild<1>)));
	}
	Diff CheckModFlags() { return CheckPatches(kModFlagPatches); }
	void WriteModFlags() { WritePatches(kModFlagPatches, true); }

}  // namespace mpng
