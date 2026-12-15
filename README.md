# TsunamiHook — GTA VI Tsunami Mod (ViceHook `.asi`)

Open-source full-city tsunami and rising-ocean mod for **GTA VI Xbox Series build `1.0.2.1`** (PE timestamp `1794606036`), built as a native C++ [ViceHook](https://github.com/0x000NULL/vicehook) `.asi` plugin for offline story mode (tested on VODKA 0.7.3 + ViceHook 0.9.1).

## Credits & Acknowledgments

- **[GTA6FLOODMOD (Rising Ocean)](https://github.com/FabulousHotdog/GTA6FLOODMOD)** by **FabulousHotdog** — Original full-world flooding mod for GTA VI `1.0.2.1`. This open-source ViceHook `.asi` reimplementation is directly inspired by Rising Ocean's `WaterMgr` 4080-cell full-world grid mapping, water culling/bounds hooks, and ocean wave-mask UV lock.
- **[ViceHook](https://github.com/0x000NULL/vicehook)** by **0x000NULL** — Script hook, `.asi` loader, overlay drawing, input blocking, and native SDK used by this plugin.

## Features

- **Full World Flooding (No Shoreline Wall)**: Snapshots `WaterMgr`, expands the main ocean quad bounds to `[-20480, +20480]`, and remaps all 4080 spatial water-grid cells to the ocean quad, cleanly restoring the original grid and quad bounds on Normal mode or unload.
- **9 Verified Culling & Bounds Hooks**: Hooks `WaterQuadCull`, `WaterCullCtxInit` (Tiles / Draw / Underwater), `WaterTileVis` (512m / Quad), `WaterGpuBounds`, `OceanTex2Bounds`, and `OceanTex3Bounds` after verifying PE timestamp and each `E8` call site's target RVA.
- **Uniform 3D Ocean Waves Over Land**: Captures and locks the ocean wave-mask UV to a deep-ocean sample so flooded city/land tiles get full ocean surface normals and 3D waves instead of flat blocky squares.
- **Tsunami Controls & Presets**: Smooth Rising, Lowering, or Surge (Up/Down) motion, instant presets (`Start Tsunami!`, `Quick Flood +30 m`, `Mega Tsunami +80 m`, `Drain / Reset`), Beaufort wave scale (`Auto`–`12`), wave height multiplier, storm weather + lightning, unlimited underwater breath, and **`Protect Companion`** (prevents Lucia/Jason companions and nearby mission peds from drowning).
- **INI Persistence**: Loads and saves settings via `TsunamiMod.ini` beside `TsunamiMod.asi`.

## Download & Install

Download the latest prebuilt `.zip` from the **[Releases](https://github.com/naufalardh/tsunamihook/releases/latest)** page (or [build from source](#building) below):

1. Install [ViceHook 0.9.1+](https://github.com/0x000NULL/vicehook/releases/latest) into your VODKA `mods\` folder.
2. Extract `TsunamiMod.asi` and `TsunamiMod.ini` from the latest release zip into that same `mods\` folder next to `ViceHook.dll`.
3. Launch GTA VI story mode.

## Controls

- **F6** (or **LB + D-Pad Down**): Open / close the Tsunami Mod menu.
- **F5** or **Page Up**: Quick-toggle rising tsunami.
- **Arrow Keys / D-Pad + Enter**: Navigate and adjust settings.
- **Backspace / Esc / B**: Close menu.

## Building

### Windows (MSVC + CMake)
```powershell
cmake -B build -A x64
cmake --build build --config Release
```

### Linux Cross-Compile (MinGW-w64)
```bash
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Wno-class-memaccess -Wno-cast-function-type -shared \
  -ISDK/inc -Isrc src/hooks.cpp src/water_engine.cpp src/plugin.cpp SDK/lib/ViceHook.lib \
  -static-libgcc -static-libstdc++ -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic \
  -o TsunamiMod.asi
x86_64-w64-mingw32-strip -s TsunamiMod.asi
```
