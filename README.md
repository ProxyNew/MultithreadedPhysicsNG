# Multithreaded Physics NG

An SKSE plugin that switches on Skyrim's own multithreaded Havok physics step, which the game contains but never uses,
and repairs what breaks when it runs. The physics step then runs on the stepping thread and a pool of Havok worker
threads.

It helps when many bodies move at once (ragdolls after a battle, piles of loose objects); in a normal view, where drawing
limits the frame rate, it gains nothing. Measured on 1.6.1170, 2,160 loose objects falling: 37-39 fps without, 111-122
with.

## Requirements

- Skyrim Special Edition 1.5.97, 1.6.640, 1.6.1170 or 1.7.104 (Steam) or 1.6.1179 (GOG), or Skyrim VR 1.4.15. Any other
  version logs one line and installs nothing.
- SKSE for your game version; Address Library for SKSE Plugins on 1.6.640, 1.6.1170, 1.6.1179 and 1.7.104.

## Install

Download from Nexus Mods (Multithreaded Physics NG) and install with a mod manager, or copy `MultithreadedPhysicsNG.dll`
and `MultithreadedPhysicsNG.ini` into `Data/SKSE/Plugins`. The settings are described in the ini. The plugin stores
nothing in saves.

## In-game switch

With SKSE Menu Framework (optional) installed, its menu has a "Multithreaded Physics NG" page with one checkbox that
turns multithreaded physics on or off while you play, so you can compare both in your own game. The choice is saved
and kept at the next start; the plugin's fixes stay installed either way.

## Build

Visual Studio with the C++ x64 tools and its "C++ CMake tools" component (CMake and Ninja), and vcpkg. Copy
`local-env-TEMPLATE.cmake` to `local-env.cmake` and fill in the paths of vcpkg and of a CommonLibSSE-NG checkout
(alandtse/CommonLibVR, branch `ng`, with its submodules; 1.2.3 was built on tag v20.1.0).
Then:

```
pwsh -NoProfile -File build.ps1
```

writes `build/release/MultithreadedPhysicsNG.dll`. `-Test` also builds and runs the offline tests in `test/`; `-Measure`
builds the measuring instruments of `src/measure.cpp` in, into `build/measure` (never released).

[docs/sites.md](docs/sites.md) is the specification: every place the plugin changes in the game and why, how it lives
with other plugins, and the known limits.

## License

GPL-3.0-or-later (LICENSE.txt). The licenses of the libraries inside the DLL are in THIRD-PARTY-NOTICES.txt, which
every package that holds the DLL must include.
