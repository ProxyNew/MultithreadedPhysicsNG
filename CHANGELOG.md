# Changelog

## 1.2.3

### Fixed
- A rare crash during start-up, with the loading screen up (an access violation executing address 0, reported on 1.7.104). The plugin pointed a game call at its hook a moment before it had stored where the hook calls on to; the loading screen's animation, running on another thread, could use the hook in between. Every hook now knows where it calls on to before it goes live. On every supported game version.

### New
- The GOG version of the game, 1.6.1179. Every game function the plugin hooks, patches or relies on is the same, instruction by instruction, as on Steam's 1.6.1170; not run in game.

### Changed
- The log line "slot guard: ... outgrew its slot" no longer appears for disabled joints, which are harmless.
- The repository builds with CMake presets and a `local-env.cmake` instead of a shared CommonLib cache, and holds the full specification (`docs/sites.md`).

## 1.2.2

### Changed
- Less waiting in the physics step when many callbacks fire (fights with Precision, many actors). A callback that fires on a Havok worker thread is still run on the stepping thread, but the two jobs that fire whole runs of callbacks (post-collide and setup-callback) now run on the stepping thread themselves, and a worker's run of contact commands is handed over as one piece instead of one callback at a time. In a 300-actor battle the hand-over cost of a step fell to about a third; the step was as fast as or faster than 1.2.1 in every test launch, with no added cost in quiet interiors.
- On every supported game version: run on 1.6.1170 and 1.5.97, checked against the executable's code on 1.6.640, 1.7.104 and VR 1.4.15. Where one of its eight call sites differs, the log says so and callbacks are handed over one at a time as in 1.2.1.

## 1.2.1

### Fixed
- Stutter, and on some systems a freeze of the game and the whole PC (reported entering Windhelm's Candlehearth Hall). In 1.2.0 a thread waiting for another during the physics step kept its processor core busy for as long as it waited; on processors with few cores, or with the game at High priority, those waits took the cores the game and Windows needed. A wait now gives up its core after about 50 microseconds.

### Known limits
- Windows 7 is not supported (the DLL does not load there and the game runs without it).

## 1.2.0

### Changed
- A physics callback that fires on a Havok worker thread (the game's or a mod's) is handed to the stepping thread and runs there, as in the unmodded game.
- When another plugin hooks one of the same places after this one, this plugin now chains onto that hook instead of turning multithreading off. It turns itself off only for a change it cannot follow, with a message box and a log line saying why.
- Impulse-limit callbacks (breakable constraints) run in the multithreaded step, handed to the stepping thread, instead of forcing the single-threaded step.
- In fights with Precision, world contact callbacks whose listeners do nothing are no longer handed over; such fights run about as fast as with 1.1.6.
- New in-game switch: with SKSE Menu Framework, a "Multithreaded Physics NG" page turns multithreaded physics on or off while playing. The choice is saved.
- `Workers` is capped at 4 (it was 11); 6 and 8 measured no faster than 4.
- `Enabled=0` now installs nothing, including the game fixes.

### Removed
- Settings `WindFix`, `SolverBufferMB`, `ThreadMemoryCap`, `ColourPrefetch`, `DriverSplit` and `ActionsInJobs`. A line with one of them in an old ini does nothing.
- The wind fix: a game bug that multithreading neither causes nor worsens.
- The colour prefetch, after reports of worse performance with it in some cases.
- The plugin's own solver buffer; the solver uses the game's buffer again.
- The NaN path search limit: the freeze it stopped was seen only in our own stress test, never in a player report.

## 1.1.6

### Fixed
- Endless loading screen or freeze after a cell change with `bUseSPUGenerate=1`: animation updates now always take the game's own single-threaded route. Tested on 1.6.1170 and 1.5.97.
- Crash at SkyrimSE.exe+BFFEEB, a freeze with busy physics threads, and most likely the crash at +C0C1D4: a mod's contact callback (e.g. AnimationMotionFix) could grow a contact's solver data past its slot. Every contact now reserves that room; a guard covers the rest.
- AI crash at SkyrimSE.exe+7AF954 (ID 42710 +0x124) or in memmove from it: a game bug where a detection listener adds another to the list being walked. Fixed, also with Enabled=0.
- Freeze, often on a cell change with fights nearby: an NPC path search could loop for ever on a NaN cost (a game bug). The search now stops after at least 16,384 steps as "no path", also with Enabled=0.
- Freeze when the physics solver briefly ran short of memory (a Havok bug in the multithreaded step).
- TimeChangeFix could turn itself off after a long cell load (e.g. with SSE Display Tweaks).
- Memory corruption with two bodies in one waterfall, and placeable water losing count of its contents.
- Bodies with soft contacts could swap velocities across threads (a jump or slide).
- An animation could skip one update the first time Havok ran its behaviour code on two threads.
- Hardening: constraint add, remove and break callbacks, and two rare end-of-step timing gaps.

### Compatibility
- `bUseWorldLock=0` under `[HAVOK]` now means single-threaded physics for the session, with a warning.
- DriverSplit (off by default) also checks the ragdoll root update for other plugins' hooks.
- Every new fix checks the game's bytes first and stays off, naming the change, if another mod got there first. All new hooks are on call sites or vtable slots.

### Changed
- The log names the obstacle and the actor once per session when an NPC path cost turns NaN. It changes nothing in game; please send that line if you see it.
- LogLockWait and its diagnostics are removed.

### Known limits
- The cause of the NaN path cost is not found yet; the step limit stops the freeze.
- In very large fights, solver memory use is higher; an island that does not fit SolverBufferMB (8) gets its own block, with no crash. SolverBufferMB=16 avoids it.
- DriverSplit and ActionsInJobs (off by default) are not fully checked; leave them off.
- VR, 1.6.640 and 1.7.104 are checked by the game's bytes only, not run in game.

## 1.1.5

### Fixed
- A crash at SkyrimSE.exe+F41B4E, or a long stall, right after the game's time speed changes at once while many bodies move (console `sgtm`, a script, bow zoom, VATS). For that one frame the game retuned physics as if the step had grown with the change: after a 1 -> 0.2 change, 5x the solver passes and stiffness. On a big pile under multithreading the number of jobs for one island then passed what Havok can count, and the game crashed (seen with Engine Fixes). The physics step now uses the time speed it was planned with (new setting TimeChangeFix, 1.6.x and 1.7.x; 1.5.97 and VR do not have this bug), and an island with more than 8,192 jobs runs that one step single-threaded. Tested in game on 1.6.1170 and 1.5.97.
- With Engine Fixes' Havok memory option (bOverrideHavokMemorySystem = true), crashes in the physics solver: Engine Fixes hands out the solver's buffers from the ordinary heap, next to every other allocation. The solver gets a region of its own again, as in the unmodded game (twice SolverBufferMB), and a buffer the game frees twice can never be handed out while it is still in use.
- The game ending itself when one group of touching bodies (about 300 ragdolls in one heap) needed more than the whole solver buffer; without multithreading the game retried that step for ever instead. Such a group now gets a block of memory of its own.
- A struck body could stay frozen, or the game could crash, when a contact callback (the game's or a mod's) woke a body or put one to sleep on a worker thread.
- A body could jump or slide once, or a ray hit or contact be skipped, the first time Havok ran some of its code on two threads at once. Those first-use checks now run once at load, before any physics thread.
- Resting corpses and clutter in one big group with a moving body stayed awake beside it, costing physics time, instead of falling asleep again.
- A contact listener a mod adds while a physics step runs could run on a worker thread without the lock; it never does now.
- The world and island post-integrate listeners did not fire under the multithreaded step; they fire as in the single-threaded step (no vanilla or known mod's listener uses them).
- Two physics steps that overlap now run single-threaded. The barrier projectile callbacks and the contact-impulse-limit callback (reached only through mods) run under the lock.
- Wind: a storm pushed bodies twice as hard below 60 fps, 3x below 30 and 4x below 20, pinning light corpses to railings. A game bug, not from multithreading. New setting WindFix (default 1): the same push per second at any frame rate.

### Compatibility
- Every function this plugin hooks at its start now gets a 5-byte jump, so other plugins can chain through it.
- No Grass In Objects NG 2.1.0 and later work with multithreading on (tested on 1.6.1170 with a test plugin that hooks as 2.1.0 does). 2.0.0 to 2.0.3 replace this plugin's world-lock hook: the log says so and the game runs the single-threaded physics step for that session. Update NGIO-NG to 2.1.0 or later.
- If another plugin bypasses a hook this plugin needs, it notices at load, logs the DLL's name and runs the single-threaded step for the session instead of risking a freeze.
- Tested in game on 1.6.640 (SKSE 2.2.3): starts, runs multithreaded, loads interiors and exteriors.

### Changed
- New settings: TimeChangeFix=1, WindFix=1 and ColourPrefetch=1 (memory for Havok's constraint colouring is fetched before it runs: in the pile test that call went from 0.68 to 0.56 ms, never slower).
- Enabled=0 turns off multithreading and the time-change fix; the wind fix follows WindFix.
- LogCallbackMods is gone; LogStartup's lines name the plugins that chain with this one.

## 1.1.4

### Fixed
- A freeze that 1.1.3 brought in, on every game version and with ActionsInJobs on or off. 1.1.3 lent the physics world's lock to its worker threads during the step; the stepping thread could then wait for the lock it had lent out, and the game froze for good. It now waits for the loan to come back first.
- A crash after long play when a physics mod spawns effects from contacts, for example Precision with Parrying RPG (sparks on a weapon clash). The game keeps a fixed number of places, 10, for threads that queue background work such as a spark; each thread keeps its place for good. Multithreaded Physics NG's worker threads also run those contact callbacks, so one more thread asked for a place, found none and the game crashed. The number of places is now 128. Checked against the game's code on 1.5.97, 1.6.640, 1.6.1170, 1.7.104 and VR; the log shows the new number once the data has loaded.
- A freeze (the game stops responding) when a mod moves, attaches or detaches an object from inside a physics contact, as PLANCK's physics damage or Grab And Throw could. The game holds a lock while it updates physics; Multithreaded Physics NG runs those contacts on its worker threads, which waited for that lock forever. A contact now borrows the lock while it runs, as it already borrowed the physics world's lock. This fix covers indoors and outdoors: outdoors the unmodded game already ran contacts on other threads and froze the same way, and that is now fixed too. Tested in game on 1.6.1170 indoors and outdoors; checked against the game's code on 1.5.97, 1.6.640, 1.6.1170, 1.7.104 and VR.
- A possible crash when a physics object is destroyed on a worker thread while a cell loads: that short load window now runs the game's single-threaded step.
- Some contact and constraint callbacks could run on the worker threads without the lock that guards them; they now take it.
- A thread beyond the 128th shared the last scratch slot for triangle data with another; a thread now gives its slot back when it ends.

### Changed
- SolverBufferMB default 4 -> 8: twice the game's own contact solver buffer, 4 MB more memory. Big heaps of touching bodies can need more; up to 128 is allowed.
- New setting ThreadMemoryCap (default 64, not on VR): each Havok thread keeps more free memory blocks for itself instead of going through one shared lock. Adding and removing bodies took about 0.65 ms per step and now takes 0.52 (0.38 -> 0.26 ms in the hall test), for up to about 1.1 MB of memory a thread. 8 is the game's own value.

Changed: `src/havok_threads.cpp`; the ini (SolverBufferMB=8, new ThreadMemoryCap=64, version line).

## 1.1.3

### Fixed
- A freeze with Precision (and any mod whose contact callback takes the physics world's lock): during a melee fight the game could hang with no crash log. The physics step holds the world lock while its worker threads run, and Precision's callback on a worker waited for that lock forever. Contact callbacks on the worker threads now run as the lock's owner, as they do in the game's single-threaded step. VR already worked this way; now every supported game version does. Tested on 1.6.1170 with a test listener that takes the lock as Precision does (1.1.2 froze, 1.1.3 ran, also with DriverSplit and ActionsInJobs on); 1.5.97, 1.6.640, 1.7.104 and VR checked against the game's code.

Changed: `src/havok_threads.cpp`; the ini changed only its version line.

## 1.1.2

### New
- DriverSplit, ActionsInJobs and SolverBufferMB now also work on Skyrim SE 1.5.97 and VR 1.4.15 (checked against the game's code; not tested in game).
- On VR, DriverSplit stays off while PLANCK is installed (PLANCK tracks one ragdoll at a time in the code the split spreads over threads); the log says so.

Changed: `src/havok_threads.cpp`; the ini changed only its version line.

Earlier versions: see the Nexus Mods page.
