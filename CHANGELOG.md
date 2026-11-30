# Changelog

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
