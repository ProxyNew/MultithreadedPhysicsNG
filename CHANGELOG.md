# Changelog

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
