# Metal Arms - PC port (Windows and Linux)

A Windows and Linux x86_64 build of *Metal Arms: Glitch in the System* (Swingin' Ape, 2003),
rebuilt from the original 1.19.1 source drop (`App`, `Lib`, `Exp`, `Plug`,
`Ref`, `TidBits`) and finished with the fixes the port needed: modern input,
widescreen, portable saves, and a number of gameplay/parity repairs verified
against the retail Xbox build (`default.xbe`).

Current port round: **R167** (`App/ma/win/main_win.cpp`, `MA_PORT_ROUND`).

## What this is (and is not)

- **Single-player campaign, complete.** All levels, checkpoints, saves,
  vendors/EUK upgrades, movies and credits work end to end.
- **Multiplayer works.** The versus modes were sorted out early in the port
  and stay part of it - grab extra pads. Secret chips collected in the
  campaign unlock the locked multiplayer arenas, and beating a level's
  posted time earns its Speed Chip.
- **Retail Xbox data is not included.** This tree compiles to `ma_win.exe`,
  but at runtime it needs the game data from an original Xbox disc. You must
  supply your own copy; nothing retail (`default.xbe`, master file, movies,
  sounds, textures) ships with the repo or any release zip.
- **USA Xbox data is the tested source.** The port is developed and validated
  against the USA Xbox release. PAL/European discs may extract, but their data
  and localization layout differs; they are not supported yet.
- **The source drop is copyrighted.** The code in this repository belongs to
  the game's original authors and publisher. This port exists for personal and
  research use. Do not redistribute the tree or a build that includes the
  leaked source; keep any hosting private.

## Thanks

This port borrows heavily from work other people published. In particular:

- **[Cobblecorn](https://github.com/cobblecorn/metal-arms-pc-port)** - their
  *Metal Arms* PC port was the main cross-port reference. Much of the arena
  handling, checkpoint and collectible repair, retail door/damage property
  work, and HUD/weapon fixes came from their tree, as did the
  `MA_PORT_MOD_API_V1` runtime-profile format; individual commits are named in
  the git log.
- **[RangerXT](https://github.com/RangerXT/metal-arms-pc)** - their parallel
  port supplied the retail-mode/dev gating scheme, the Quit Game row, the
  draw-list pool fix, fog and shader work, retail table layouts, and several
  XBE vocabulary checks.
- **[unbikit](https://github.com/blennies/unbikit)** by **David Hart
  (blennies)** - the MIT/Apache-2.0 Bink 1 decoder that the in-tree movie
  decoder is ported from. Its license ships as `LICENSE-unbikit.txt`.
- **[DJ's Metal Arms Tools](https://github.com/dj0wns/DJs_MA_TOOLs)** by
  **dj0wns**, including the `mst_extract` tool based on original code by
  **Romet** - MST extraction and data inspection used throughout the port.
  **Exavolt**, also by dj0wns, was the reference for the community mod-loader
  and manifest work.
- **Swingin' Ape Studios** and **Vivendi Universal Games** - created and
  published the original game. All game code, data, names and trademarks
  remain theirs.

## Running the game

The exe is portable - it creates its data next to itself and never writes
outside its own folder:

```
MetalArmsPC/
  ma_win.exe          port build (in-tree Bink decoder)
  ma_win.ini          created on first run; settings only
  LICENSE-unbikit.txt  in-tree decoder license
  assets/             your own extracted Xbox disc contents
    mettlearms_xb.mst master file (auto-detected here)
    MOVIES/ ...
  saves/              profile files (created automatically: saves/profile-*)
  mods/               optional runtime profiles (add-on data, not in release)
    README.txt
    macmines/         runtime.ini + resources/ + optional media/
    bloodgulch/
  ma_win_log.txt      only when debug logging is enabled
```

First run:

1. Unzip the release (or drop in a locally built `ma_win.exe`). The release
   is self-contained; there are no additional runtime files to install.
2. Launch `ma_win.exe` and use **Extract from ISO...** in the launcher to read
   the game out of your own Xbox disc image (both game-only `.xiso` images and
   full-disc `.iso` images are supported; the extraction also sets the master
   file for you). Use the USA Xbox release - that is the data set the port is
   built and tested against; PAL/European discs are not supported yet. The
   extractor reads the image's `default.xbe` certificate before copying and
   warns if it is not the tested USA release, or if no `default.xbe` is
   present. Alternatively, place your already-extracted disc contents in
   `assets/` so that `mettlearms_xb.mst` sits at its top.
3. Press **Start**. Profiles live in `saves/profile-*`; an old flat `profile-*`
   next to the exe is migrated into `saves/` on first start.

The launch dialog is organised into six tabs: **Video**, **Files**,
**Gameplay**, **Audio**, **Input** and **Debug**. It covers the same settings
as `ma_win.ini` (resolution, colour depth, MSAA, fullscreen, display, frame cap
and movie scaling; master file, screenshot folder, mods folder and loading;
developer-mode level; audio mix; controller backend, mouse sensitivity and the
keyboard binding table; and the debug options, including view bounds, debug AI
and player death). **Start** starts retail mode; **Start Dev** starts
development mode with the debug log on. On the Debug tab, tick **Developer
mode** to enable the dev-only controls (debug log, player death, temp probes,
wire diagnostics, view bounds, debug AI and broken OP Scatter Blaster).
Developer mode is deliberately not stored: tick it for the current dialog or
launch with `-dev`, and debug settings are written to the ini only while it is
ticked. Retail always ignores the debug options, and always leaves player
death on.

### Mod profiles (`mods/`)

Mod loading is off by default to keep a clean retail launch. Tick **Enable mod
loading (scan mods/)** in the launcher before pressing Start to scan
`<exe>/mods/` for folders with a Cobblecorn-style `runtime.ini` (`[profile]
api=1`). Each profile can override resources (`.wld`, `.csv`, `.gt`, `.tga`) and
optionally movies/audio under `media/`, and can add multiplayer levels under
`[levels]`. Mac Mines uses the converted PAL/GameCube map and its lightmaps;
Blood Gulch uses the converted Halo BSP with three King-of-the-Hill volumes
(one at each base and one in the center). Mac Mines now carries its converted
GameCube AI graph; Blood Gulch has a generated walkable-floor AI graph. The game loads every valid profile in lexical folder order, merges
their `multi_lvl$.csv` menu rows, and appends the levels after the retail
multiplayer list. With the checkbox off, or with no profiles installed, the
launcher takes the same path as a vanilla launch.

For testing, `-mod <folder>`, `ModRoot=` under `[Paths]`, and the
`MA_PORT_MOD_ROOT` environment variable force a single profile and turn mod
loading on for that run. The checkbox remains the normal user-facing switch and
its value is stored as `[Mods] Enabled`.

`ma_win.ini` lookup order for the master file: `assets/mettlearms_xb.mst`
first, then the stored `[Paths] MasterFile`, then the old flat
`<exe>/mettlearms_xb.mst` for installs made before the portable layout.

### Launch modes (command line, case-insensitive, leading `-` or `/` optional)

| Token | Behavior |
|---|---|
| *(none)* | Retail-mode launch dialog (Developer mode off, debug options ignored, no debug log) |
| `play` | Boot straight into the campaign in retail mode |
| `dev` | Open the launch dialog with Developer mode ticked (dev menu, dev cheats, Level jump, debug options); does not skip the dialog |
| `autorun` | Development mode, boot straight in (the original vcproj behavior) |
| `mod <folder>` | Force one runtime profile and enable mod loading for this run (testing; `-mod=...` also works) |

Retail mode never writes a log file, ignores the dev-only debug options, and
starts clean. A VectoredExceptionHandler crash logger is always active and
writes a backtrace next to the exe on a hard crash.

Public releases ship a stripped `ma_win.exe` (about 7 MB; the unstripped build
is 70 MB because of DWARF). Development/test zips are deliberately left unstripped, so a crash address
can be resolved on the spot; only the release packager strips. The debug
information for each shipped build is archived as `ma_win_<build>.dbg` in
`releasedbg/`; binaries are not reproducible, so that file is the only way
back from a crash address:

```
addr2line -f -e ma_win_<build>.dbg 0x<address from the crash log>
```

Stripping does not move code, so addresses in the shipped exe and the `.dbg`
are identical.

### Reporting a problem

The build logs everything it might need; a report without the log usually
cannot be diagnosed. Press **Start Dev** in the launcher (development mode with
logging already on), or run `ma_win.exe dev` and tick **Debug log file** on the
Debug tab. Play until it happens again in one session if you can, then
quit and attach `ma_win_log.txt` from the game folder. Crashes write their own
backtrace next to the exe with no flags. File a GitHub issue rather than a
comment on a download page: issues allow replies and detail, page comments
cannot be replied to. Name the build id printed in the log header (e.g. R165), and
check what version you have first - fixes land continuously.

If startup stops at `_GameInit: FAILED at gameloop.cpp:779`, include the line
immediately above it. That line names the game system that failed; the generic
779 line alone does not identify the cause. A PAL/European disc is not a
supported source yet (see Known gaps).

## Configuration (`ma_win.ini`)

| Section | Key | Default | Meaning |
|---|---|---|---|
| `[Video]` | `Width` / `Height` / `ColorBits` | 640 / 480 / 32 | Present backbuffer size (Video tab) |
| `[Video]` | `Fullscreen` | 0 | 1 = fullscreen (Video tab) |
| `[Video]` | `Display` | 0 | Monitor/adapter index, 0 = main display (Video tab) |
| `[Video]` | `MovieScaling` | `fit` | Bink frame scaler: `fit` (aspect-locked, pillars where needed), `fill`, `stretch` (Video tab) |
| `[Video]` | `MSAA` | 0 | Multisample anti-aliasing: `0` off, or `2`/`4`/`8`/`16` samples; uses the highest level the driver reports at or below the request (Video tab) |
| `[Video]` | `FrameRateCap` | 60 | Frame-rate ceiling while the frame governor is off: the game logic was authored for the Xbox's 60 fps, so that is the default; `0` = uncapped (Video tab) |
| `[Audio]` | `Volume2D`, `MinDistanceFraction` | engine defaults | Speech/UI volume and 3D sound falloff start (Audio tab) |
| `[Input]` | `Backend` | `SDL` | Controller path: `SDL` (SDL3 gamepad layer, the default), `XInput`, `DirectInput` (the pre-SDL Windows stack, kept for A/B testing and very old setups), or `Auto` (the R158-R165 auto-detect). `SDL3.dll` is imported at startup no matter which backend runs (Input tab) |
| `[Mouse]` | `Sensitivity` | 1.0 | Mouse-look scale (Input tab) |
| `[KEYMAP]` | `Jump`, `SelectPrimary`, `SelectSecondary`, `Action`, `Start`, `Back`, `Fire`, `Aim`, `Black`, `White`, `Crouch`, `Melee` | default bindings | Keyboard overrides for the pad action layer (Input tab); buttons only (WASD / IJKL / arrows are fixed), blank restores the default, unknown key names fall back to the default |
| `[Paths]` | `MasterFile`, `Level`, `ScreenshotDir`, `ModRoot` | auto | Advanced; `MasterFile` is normally not needed. Files tab edits `MasterFile`, `ScreenshotDir` and `ModRoot`; `Level` (Gameplay tab) is a developer-mode direct-start level. `ModRoot` forces one profile for testing |
| `[Mods]` | `Enabled` | 0 | Files tab checkbox; 1 scans `mods/` for runtime profiles |
| `[Debug]` | `LogFile`, `TempProbes`, `WireLightForce`, `WireCullNone`, `ViewBounds`, `DebugAI`, `BrokenScatterBlaster` | off | Debug tab options; editable only with Developer mode ticked, saved only in that mode, and ignored in retail. `ViewBounds` draws wireframe mesh/sprite bounds; `DebugAI` opens the AI debug menu. `BrokenScatterBlaster` restores pre-R129 full damage per pellet (off keeps retail one-representative-pellet grouping) |
| `[Debug]` | `PlayerDeath` | 1 | Debug tab: `1` = player death enabled, `0` = player never dies. Editable only with Developer mode ticked, saved only in that mode, and ignored in retail (retail always forces player death on) |

`MSAA` is requested, not forced: `4` uses 4x only if the driver reports it,
otherwise the highest smaller level, and `0` stays off. With MSAA enabled,
movies are presented through an off-screen texture because a multisampled D3D8
back buffer cannot be locked; that switch is automatic. Default is off.

The launcher edits these settings in six tabs: **Video**, **Files**,
**Gameplay**, **Audio**, **Input** and **Debug**. MSAA sits next to Resolution
on the Video tab; the footer's **Extract from ISO** and **Start** stay
available on every tab. **Start Dev** starts in development mode with the log
enabled. Developer mode on the Debug tab is per-session (not saved) and
enables the debug controls; `-dev` opens the launcher with it already ticked.
Debug values are written to the ini only while Developer mode is ticked, and a
retail start ignores them even if an old ini still has them on.

On a screen wider than 4:3, the 3D view keeps the console's vertical field of
view and widens the horizontal one (the sniper scope zooms from the camera's
FOV, so it does not widen the picture twice); full-screen fades cover the whole
display, and UI/letterbox content stays in the authored 4:3 canvas centred on
screen. Before R166 the wide screen merely kept the 4:3 horizontal FOV and
cropped the top and bottom instead.

## Controls

- **Gamepads:** SDL3 is the default backend (`[Input] Backend=SDL`): the
  SDL3 gamepad layer owns enumeration, hotplug and mapping (modeled on
  OpenCE's `xinput_sdl.c`), and its state feeds the same retail Xbox
  translation the XInput path uses (per-slot stick deadzones/calibration,
  square-stick response, analog triggers). `Backend=XInput` and
  `Backend=DirectInput` keep the pre-SDL Windows stack selectable for A/B
  testing and very old setups; `Auto` restores the R158-R165 auto-detect.
  Layout matches the retail Xbox pad (stick move/look, triggers fire/aim,
  Black/White quick-select, etc.). Rumble is supported per slot on the SDL
  path (`SDL_RumbleGamepad`; note Bluetooth Xbox pads often cannot rumble
  regardless of backend - use USB or the Xbox Wireless Adapter).
- **Keyboard and mouse:** gameplay reads the same action layer, with mouse
  look built in - there is no separate keyboard/mouse consumer path.
- Keyboard overrides per mapping go through `[KEYMAP]` (key names like `Tab`,
  `Shift`, `Q`, `E`, ... unknown names fall back to the default binding).

## Testing

- The full single-player campaign has been completed end to end on **Linux
  under Wine** (D3D8 through WineD3D): every level, shop, movie and
  checkpoint in order.
- On **Windows**, every single-player level has been load-tested through the
  dev-menu level jump, and the versus multiplayer has been exercised over four
  Xbox One pads. The campaign has not been played through end to end on native
  Windows yet; it uses the same code through native D3D8, so it is expected to
  match the Wine run.
- The in-tree Bink decoder has been validated on both native Windows and Wine
  (loading screens, 44.1 kHz campaign intros and 22.05 kHz logos).
- R167's six-tab launcher was smoke-tested locally under Xvfb (Linux x86_64)
  and Wine 10 (Windows O2 build): tabs switch, Developer mode gates the debug
  controls, settings save/reload, and `-dev` pre-ticks Developer mode. That is
  emulation, not real-hardware gameplay validation of the new options.

## Building

The tree builds as a 32-bit Windows graphical exe with mingw-w64. It refuses
64-bit at CMake time on purpose: the code was written for a 2002-era 32-bit
ABI (32-bit `long`, 4-byte pointers) and is layout-sensitive at class
granularity, so a 64-bit build would corrupt struct layouts silently.

```
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw-i686.cmake
cmake --build build -j8
```

- CMake >= 3.20, a 32-bit mingw-w64 toolchain (i686-w64-mingw32), C++11.
- SDL3 is vendored under `third_party/SDL3` (3.4.22 i686-w64-mingw32
  release: headers, import library, runtime DLL - zlib license). CMake
  links it and the build copies `SDL3.dll` next to the exe automatically;
  nothing is downloaded at build time.
- `MA_BINK_BACKEND=internal` (the default) compiles the permissively licensed
  in-tree decoder from `Lib/Bink/internal` into the exe and removes the
  `binkw32.dll` import. `-DMA_BINK_BACKEND=external` keeps the RAD
  `binkw32.dll` fallback build. See
  `Lib/Bink/internal/README.md` for validation and known gaps.
- The original `*.vcproj`/`make_ma*.bat` Visual Studio .NET 2003 projects are
  kept for reference; the MFC debug shell (`MA_BUILD_SHELL`) is not buildable
  here and is excluded.
- The engine also served the GameCube/PS2 builds of the game (the PPC-era
  code paths are still in the tree under `FANG_PLATFORM_GC`/`_PS2`); the
  Windows build itself uses the Xbox layout rules - 16-byte alignment on the
  `FCLASS_ALIGN`-tagged classes, matching retail Xbox data.
- The `_FANGDEF_WINGC` switch (`MA_WINGC`) toggles the engine's GameCube
  compatibility mode on a Windows build: it disables the SSE (`__m128`) paths
  in the vector types and activates the `#if FANG_WINGC` code branches, which
  is where this port's gameplay parity fixes live. It must agree across every
  translation unit - the original vcprojs built some libraries with it and
  others without, which silently mismatched struct layouts. This port builds
  with `MA_WINGC=ON`; the retail-provenance leak paths remain in the `#else`.
- The engine (`Lib/Fang2/dx`) drives D3D8 directly. On modern Windows the game
  runs fine through any D3D8-capable path; on Linux/Wine it runs WineD3D.

### Linux build (x86_64 and aarch64)

The Linux build runs the same 64-bit port as the fork's macOS build: D3D8 goes
through DXVK native on Vulkan, the window/input/audio layer is SDL3
(`compat/posix`), and the engine's 32-bit data layout is kept with `FPTR32`
fields and a reserved 1 GB heap inside the low 4 GB.

Requirements: Linux (x86_64; aarch64 as described below), CMake >= 3.20,
g++ with C++11, SDL3 >= 3.2
(headers and runtime), a Vulkan loader and driver, and the DXVK native
libraries built by `tools/linux_dxvk.sh` at its pinned commit into
`build/deps/dxvk-install`. `SDL3_ttf` >= 3.2 and a system font (DejaVu Sans,
Liberation Sans, Noto Sans) are optional: the launcher loads them at run time
for its text, and falls back to SDL's debug font.

```
tools/linux_dxvk.sh                              # DXVK native -> build/deps/dxvk-install
cmake -S . -B build/linux -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux -j8
```

`build/linux/metalarms` links `libSDL3.so.0` and the two DXVK libraries, with
RUNPATH `$ORIGIN`; the release zip ships `libdxvk_d3d8.so.0` and
`libdxvk_d3d9.so.0` next to the binary. Run `./metalarms` for the launcher
(same six-tab dialog as Windows: Video, Files, Gameplay, Audio, Input and
Debug, with ISO extraction, Start and Start Dev in the footer). `-play` and
`-autorun` boot straight in; `-dev` opens the launcher with Developer mode
ticked. Profiling symbols are kept, so a crash address resolves with
`addr2line -f -e metalarms 0x<address>`.

The same tree builds for aarch64 Linux: point CMake at an aarch64 toolchain
(with SDL3 for that target) and build DXVK native for `lib/aarch64-linux-gnu`
into `build/deps/dxvk-install`; the result is `build/linux-aarch64/metalarms`
with the same low 4 GB window (the non-PIE image links at 0x400000). The
AArch64 port supplies the window-stack trampoline (`ma_window_CallOnStack`)
and reads `uc_mcontext.pc`/`regs[29]` in the crash logger.
`tools/dxvk-optional-storage-bits.patch` (applied by `tools/linux_dxvk.sh`)
makes DXVK's 8/16-bit storage-buffer requirements optional because the
D3D8/D3D9 shaders do not use them; Adreno 6xx Turnip lacks those features and
is otherwise Vulkan 1.3 capable. The aarch64 build reaches the title screen
on real ARM hardware (OnePlus 6, Adreno 630, Mesa 25.0.7 Turnip under
postmarketOS); gameplay on ARM has not been tested yet.

## Repository layout

```
App/ma        game code (bots, weapons, levels, HUD, scripts)
App/ma/win    the Windows shell: entry point, launcher, input glue, config
Lib/Fang2     Fang engine (render, D3D8 driver, audio, physics, world/coll)
Lib/Bink      Bink interface plus the in-tree decoder (`internal/`)
Exp, Plug     exporters and editor plug-ins from the original drop
Ref           reference material from the original drop
TidBits       bits and pieces from the original drop
cmake         toolchain + build scripts (mingw-w64 i686)
compat        compatibility shims added by the port
third_party   vendored SDL3 (headers, import lib, runtime DLL) for the
              default input backend; nothing to download separately
```

## Port notes

Heritage: this tree is the original 1.19.1 Swingin' Ape source, compiled
straight through a 32-bit mingw-w64 toolchain into a modern Windows exe.

How it was made: this is a mainly AI-written port. The work was driven
through the OpenCode agent harness in a long series of sessions using a
mixture of mimo-v2.6-flash, deepseek-v4.1-flash and glm-5.3-flash builds,
with a human steering direction and playtesting/verifying every round's
build before it shipped.

The port treats the retail Xbox build (`default.xbe`) as the source of truth:
gameplay fixes are verified against its code/data (addresses in the archive
notes) before shipping, and port-side changes are tagged under
`#if FANG_WINGC` (defined by this build) so the leak-provenance `#else` paths
stay intact. The work so far, in the order it mattered:

- **Boot, render, play.** Got the engine cross-compiling and the retail
  master file loading without the old toolchain; fixed the GCC-vs-MSVC
  anonymous-struct degeneracy that silently broke the engine's transform math
  (the first reason nothing on screen was trustworthy).
- **Renderer archaeology.** The PC paths had been hollowed out along the
  way: liquid rendering (water/lava/ooze) existed only as `#if`-guarded
  empties (three stacked faults: empty renderer bodies, a tick guard, an
  unregistered reflection render target); the cube-face water reflection pass
  and two missing pixel-shader table entries had to be re-ported; invisible
  flat geometry (fences, wires, cuttable floors) came from a stale
  prebuilt `ps.1.1` passthrough whose baked-in alpha multiply reduced every
  translucent draw to nothing; vertex-lit / lightmapped passes plus
  particle/glow/locked-on icons were re-derived from the retail image.
- **Dynamic-object lighting.** Destructible and dynamic objects (pipes,
  bridge segments, debris, bots, weapon models) rendered as if fully lit in
  correctly dark scenes, flipping between correct and over-lit as the camera
  moved. The lighting shaders compute point-light falloff as
  `1/(a0 + a1*d + a2*d^2)`; light passes that used fewer lights than slots left
  the unused attenuation rows at zero, so the division produced infinity and
  the shader's clamp turned the whole fill white. The reset now seeds every
  unused row with the neutral `(1,0,0)`.
- **Starting health.** A fresh profile started with three health batteries,
  where retail starts the first mission with one. The authored battery pickups
  are numbered 2 and 3, so both looked like already-owned repeats. New profiles
  now start with one; existing saves keep the count they carry.
- **Campaign plow through.** Level-load crash on EUK collectables beyond
  level 2, the never-appearing barter shops (retail table-name drift),
  "Unhandled Exception" load crash, the tether possession softlock, the rat
  chase's wrong-way drive (scalar XZ math), reactor cutscene hangs, arena
  wave spawns, end-of-level cutscenes and credits.
- **Combat parity.** Every difficulty setting was silently ignored (retail
  5-field CSV vs the leak's 2); debris groups, scout detonation, predator
  quad-laser spread, AA mortar rate, Sentinel cannon damage, flamer
  per-instance damage profiles (fixed possessed bots one-shotting runs),
  chip-grunt goodie acceptance, Scatter Blaster retail damage grouping (one
  representative pellet per entity, centrality x cubic-range falloff),
  washer attraction, arm-servo persistence across body spawns.
- **Audio.** Music, 3D world SFX and streamed bot dialog rebuilt end to end;
  retail weapon sound groups (the flamer was completely silent before), the
  2D attenuation ladder, stream-tail repetition, and two ini mix knobs.
- **Effects.** Retail laser colour/tracer and mining-laser grazing ricochet/wire continuation, the FPR v8 particle keyframe layout
  (impact sparks, dust and the old drifting glow blobs), jump-pad centring, the
  liquid-volume `EnableRender` suppression (the Wasteland drain plane), and the
  friendly Miner droids' authored death breakup instead of vanishing.
- **Fog.** The 52 levels that set fog (depth + height bands, per level CSV) get
  it: destination-alpha back buffer, vertex-shader fog amounts, and the
  full-screen fog blend pass, matching the retail Xbox renderer.
- **Input.** SDL3 gamepad backend by default (`[Input] Backend=SDL`,
  modeled on OpenCE's `xinput_sdl.c`) with XInput/DirectInput selectable,
  retail Xbox stick math and per-slot calibration on every path, raw mouse
  look with per-consumer behavior (driving, turrets, site weapons),
  rebindable pad actions via `[KEYMAP]`.
- **Packaging and running.** Retail mode by default with `-dev` for the
  development shell, `ma_win.ini` beside the exe, portable `assets/`/`saves/`
  layout with profile migration, built-in XDVDFS extractor behind the
  launcher's "Extract from ISO..." button, Bink movies scaled to any
  resolution (`fit`/`fill`/`stretch`), F12 screenshots, crash logger.
- **Fork port (R166).** The timing, lost-device, widescreen, window and
  gameplay-blocker work of [julian-perge's
  fork](https://github.com/julian-perge/metal-arms-pc-port) (diverged after
  R161) is ported: `[Video] FrameRateCap` (default 60) with a sleeping frame
  wait, QPC frame timers, frame-time-scaled AI/camera/water constants,
  retail-FOV widescreen, per-monitor DPI awareness with a centred movable
  window and a display-choice combo, a lost-display wait with Retry/Cancel
  instead of a crash on alt-tab, projected shadow/spot texture stages,
  the impact-buffer and rumble-envelope overrun fixes, retail cutscene-skip
  and vehicle-jump behavior, and the Coliseum inventory, lift-rider,
  checkpoint-wire and booth-scene blockers.

Known gaps:

- Movie playback uses the in-tree Bink decoder; no `binkw32.dll` is needed.
  The internal path has been exercised on both Wine and native Windows
  (loading screens, 44.1 kHz campaign intros and 22.05 kHz logos); edge-case
  reports are still welcome. The build-time fallback is
  `-DMA_BINK_BACKEND=external` (RAD `binkw32.dll`).
- PAL/European Xbox data is not supported yet. The port is developed against
  the USA release; a PAL image can extract but may stop during
  `_InitGameSystems()` because its data tables and localized resources differ.
  Reports with the full console output or `ma_win_log.txt` are welcome, but
  there is no PAL compatibility work yet.
