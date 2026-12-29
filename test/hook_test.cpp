// Installs hooks, without the game, while another thread keeps running the hooked place, as the loading screen's
// animation does at kDataLoaded: the hook must know what to call on to before it goes live.
#include "mpng.h"

#include <cstdio>
#include <deque>
#include <thread>

namespace mpng
{
	bool g_logStartup = false;
}

namespace
{
	using namespace mpng;
	using Fn = Addr (*)(Addr, Addr, Addr, Addr);

	constexpr int         kHooks = 400;
	constexpr std::size_t kStride = 0x41, kOriginal = 0x20000, kSlots = 0x21000;
	Fn                    g_orig[kHooks];

	template <int I>
	Addr Thunk(Addr a, Addr b, Addr c, Addr d)
	{
		return g_orig[I](a, b, c, d) + 1;
	}

	template <int... I>
	constexpr std::array<Fn, sizeof...(I)> Thunks(std::integer_sequence<int, I...>)
	{
		return { &Thunk<I>... };
	}

	std::atomic<int> g_early{ 0 };  // calls on before the hook knew where to: in the game a call of address 0
	Addr             Early(Addr, Addr, Addr, Addr) { return ++g_early; }
}

int main()
{
	// The "game": call sites, half through an E8 and half through a slot, and the function they lead to
	auto*      game = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x100000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
	const auto base = reinterpret_cast<Addr>(game);
	std::memcpy(game + kOriginal, "\xB8\x01\x00\x00\x00\xC3", 6);  // mov eax,1; ret
	static std::deque<Hook> hooks;                                 // kept by address
	for (int i = 0; i < kHooks; ++i) {
		const std::size_t at = i * kStride, call = at + 0x1C, slot = kSlots + 8 * i;  // some rel32s cross a cache line, as 63589 +0x7C's does
		std::memcpy(game + at, "\x48\x83\xEC\x28\xEB\x16", 6);                        // sub rsp,28h; jmp to the call
		if (i % 2) {
			const auto rel = static_cast<std::int32_t>(slot - (call + 6));
			std::memcpy(game + call, "\xFF\x15", 2), std::memcpy(game + call + 2, &rel, 4), std::memcpy(game + call + 6, "\x48\x83\xC4\x28\xC3", 5);
			const Addr original = base + kOriginal;
			std::memcpy(game + slot, &original, 8);
			hooks.push_back({ { REL::ID(0), 0, slot, 0 }, { REL::ID(0), 0, kOriginal, 0 }, 8 });
		} else {
			const auto rel = static_cast<std::int32_t>(kOriginal - (call + 5));
			game[call] = 0xE8, std::memcpy(game + call + 1, &rel, 4), std::memcpy(game + call + 5, "\x48\x83\xC4\x28\xC3", 5);
			hooks.push_back({ { REL::ID(0), 0, call, 0 }, { REL::ID(0), 0, kOriginal, 0 }, 5 });
		}
	}
	REL::Module::mock({ 1, 5, 97, 0 }, REL::Module::Runtime::SE, L"SkyrimSE.exe"sv, base);
	g_code.set_trampoline(game + 0x80000, 0x80000);

	std::atomic<int>      site{ -1 }, runs{ 0 };
	std::thread           loader([&] {
        for (int i; (i = site.load()) != kHooks;) {
            if (i < 0)
                continue;
            reinterpret_cast<Fn>(base + i * kStride)(0, 0, 0, 0);
            ++runs;
        }
    });
	static constexpr auto thunks = Thunks(std::make_integer_sequence<int, kHooks>{});
	int                   wrong = 0;
	for (int i = 0; i < kHooks; ++i) {
		g_orig[i] = &Early, runs = 0, site = i;
		while (runs < 100) _mm_pause();
		Write(hooks[i], g_orig[i], thunks[i]);
		if (reinterpret_cast<Fn>(base + i * kStride)(0, 0, 0, 0) != 2)
			++wrong;
	}
	site = kHooks;
	loader.join();
	std::printf("%d hooks: %d calls on before one was ready, %d hooks not in effect\n", kHooks, g_early.load(), wrong);
	return g_early || wrong;
}
