// JR, job routing (where one of its eight calls differs, the hand-over runs one callback at a time as before; where the
// table has no room for our entry, only the command run below is handed over whole). Its
// eight calls and the functions it reads or relies on (64222 to 64224, 64235, 64237 to 64239, 64244, 80672, 81096,
// 81111, 81117, 81351) are the same instructions in 1.5.97, 1.6.640, 1.6.1170, 1.6.1179, 1.7.104 and VR 1.4.15 (compared
// whole, 10 Dec 2026, 1.6.1179 on 26 Dec); measured and run on 1.6.1170. Some pieces of a step fire runs of callbacks: the post-collide job
// (dynamics job 0x11) and, for an island whose collision fits one job, the narrowphase job run the island's contact-
// constraint commands (81351) under the world section, and the setup-callback job (dynamics job 3) fires an island's
// constraint callbacks. On a worker each callback was a hand-over, in the first two with the section held across every
// wait.
// - The post-collide job goes to a queue only the stepping thread reads, by Havok's own table of jobs bound to a
//   thread (registerJobWithCpuThread 64222: two entries; the game makes one, for the broadphase job and thread 1, at
//   80672 +0x95, and ours follows it). Every thread's list of queues ends with the bound queues (64224), so ours is
//   taken out of the other threads' lists (RouteLists). The table is full then, so the setup-callback job gets the
//   same queue at the five calls of the queue's job-to-queue lookup (64244). Measured in the 300-actor battle
//   (stay28p to stay31p): the hand-over cost of a step falls to about 35% with both jobs, 57% with the post-collide job
//   alone. Never the broadphase job: the integrate job turns itself into
//   it, queues it, fetches the next job and returns "got a job" whatever the fetch answered (81096 +0x828),
//   which holds only while the queuing thread can take the job back; from a queue it cannot read, a worker ran its
//   stale copy after the step's end (a hang).
// - A worker's command run (the narrowphase job's) is handed over whole: the worker leaves the section, the stepping
//   thread takes it, runs the commands and their callbacks, leaves it, and the worker takes it again.
#include "mpng.h"

namespace mpng
{
	namespace
	{
		// Dynamics jobs (type 0) by sub-type, and the stepping thread's Havok thread number
		constexpr Addr    kDynamicsJob = 0, kSetupCallbackJob = 3, kPostCollideJob = 0x11, kSteppingThread = 0;
		constexpr Site    kRegister{ REL::ID(64222), 0, 0xB19A60, 0xB54840 }, kCommands{ REL::ID(81351), 0, 0xE796C0, 0xED5910 };
		constexpr Hook    kRegisterCall{ { REL::ID(80672), 0x95, 0xE39C15, 0xE95E65 }, kRegister, 5 };
		constexpr Hook    kCommandCalls[] = { { { REL::ID(81111), 0x4B1, 0xE60F31, 0xEBD181 }, kCommands, 5 }, { { REL::ID(81117), 0x130, 0xE615C0, 0xEBD810 }, kCommands, 5 } };
		constexpr Site    kQueueIndex{ REL::ID(64244), 0, 0xB1B130, 0xB55F10 };
		constexpr Hook    kIndexCalls[] = { { { REL::ID(64223), 0xBF, 0xB19BFF, 0xB549DF }, kQueueIndex, 5 },
			   { { REL::ID(64235), 0x29, 0xB1A9C9, 0xB557A9 }, kQueueIndex, 5 },
			   { { REL::ID(64237), 0x92, 0xB1AAD2, 0xB558B2 }, kQueueIndex, 5 },
			   { { REL::ID(64238), 0xB1, 0xB1AC61, 0xB55A41 }, kQueueIndex, 5 },
			   { { REL::ID(64239), 0x93, 0xB1AE53, 0xB55C33 }, kQueueIndex, 5 } };
		ListenerFn        g_register = nullptr, g_commands[2], g_queueIndex[std::size(kIndexCalls)];
		std::atomic<Addr> g_routeQueue{ 0 };  // the job queue with our entry
		std::int8_t       g_routeIndex = 0;   // and the entry's queue index

		Addr Register(Addr queue, Addr type, Addr sub, Addr thread)
		{
			const auto result = g_register(queue, type, sub, thread);  // the game's entry
			const auto entries = reinterpret_cast<const std::int32_t*>(queue + off::kQueueBoundJobs);
			if (*entries != 1)
				return result;                                                                                   // another caller's entry, or ours already: no room; no job is routed (the command run is still handed over whole)
			reinterpret_cast<ListenerFn>(At(kRegister))(queue, kDynamicsJob, kPostCollideJob, kSteppingThread);  // ours is not the game's call: another DLL's hook of that call is not called for it
			if (*entries != 2)
				return result;
			g_routeIndex = *reinterpret_cast<const std::int8_t*>(queue + off::kQueueBoundIndex + off::kQueueBoundEntry);  // the second entry's
			g_routeQueue.store(queue, std::memory_order_release);                                                         // RunMt's RouteLists follows before the first job
			if (g_logStartup)
				SKSE::log::info(MT_NAME ": job routing on: the post-collide job runs on the stepping thread");
			return result;
		}
		template <int I>
		Addr QueueIndex(Addr queue, Addr job, Addr c, Addr d)
		{  // a job's first two bytes: its sub-type, its type; read as one u16
			if (*reinterpret_cast<const std::uint16_t*>(job) == (kSetupCallbackJob | kDynamicsJob << 8) && queue == g_routeQueue.load(std::memory_order_acquire))
				return static_cast<Addr>(g_routeIndex);
			return g_queueIndex[I](queue, job, c, d);
		}
		template <int I>
		Addr CommandsServed(Addr world, Addr list, Addr n, Addr d)
		{
			return WithSection(g_commands[I], world, list, n, d);
		}  // the stepping thread, for a worker
		template <int I>
		Addr Commands(Addr world, Addr list, Addr n, Addr d)
		{
			const auto section = reinterpret_cast<LPCRITICAL_SECTION>(Read(world + off::kModifyConstraintSection));
			// only a worker that holds the section exactly once can give it up for the run
			if (!g_handing.load(std::memory_order_acquire) || tl_request < 0 || !section || section->RecursionCount != 1 ||
				section->OwningThread != reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(GetCurrentThreadId())))
				return g_commands[I](world, list, n, d);
			LeaveCriticalSection(section);
			const auto result = HandOver(&CommandsServed<I>, world, list, n, d);
			EnterCriticalSection(section);
			return result;
		}
	}  // namespace

	// Before each multithreaded step (RunMt, on the stepping thread, no job queued yet and so no worker reading a list): our
	// queue is out of every list but the stepping thread's. The queue rebuilds its lists (64224) when it is made and at
	// each registration, which puts our queue back at each list's end; done every step, so another DLL's later
	// registration cannot leave it there, and a write happens only after such a rebuild.
	void RouteLists()
	{
		const auto queue = g_routeQueue.load(std::memory_order_relaxed);
		if (!queue)
			return;
		const auto from = *reinterpret_cast<const std::int32_t*>(queue + off::kQueueThreadFirst), to = *reinterpret_cast<const std::int32_t*>(queue + off::kQueueThreadEnd);
		for (int q = from; q < to; ++q) {
			if (q == g_routeIndex)
				continue;
			auto*      list = reinterpret_cast<std::int8_t*>(queue + off::kQueueLists + q * off::kQueueList);
			const auto end = std::find(list, list + off::kQueueList, std::int8_t{ -1 });
			if (end != list + off::kQueueList && std::find(list, end, g_routeIndex) != end)
				*std::remove(list, end, g_routeIndex) = -1;
		}
	}

	// Only where each of its eight calls is the game's call or another DLL's hook of it; a later hook at one of them is
	// chained again (Recheck), as at every Write.
	void WriteJobRouting()
	{
		Diff d;
		d.Check(kRegisterCall);
		for (const auto& h : kCommandCalls) d.Check(h);
		for (const auto& h : kIndexCalls) d.Check(h);
		if (d.site) {
			if (g_logStartup)
				SKSE::log::info(MT_NAME ": job routing: not used ({} differs); callbacks from pool workers are handed over one at a time", d.Said());
			return;
		}
		Write(kRegisterCall, g_register, &Register);
		Write(kCommandCalls[0], g_commands[0], &Commands<0>), Write(kCommandCalls[1], g_commands[1], &Commands<1>);
		[]<std::size_t... I>(std::index_sequence<I...>) { (Write(kIndexCalls[I], g_queueIndex[I], &QueueIndex<I>), ...); }(std::make_index_sequence<std::size(kIndexCalls)>{});
	}

}  // namespace mpng
