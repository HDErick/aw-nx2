# aw-nx

Call of Duty: Advanced Warfare (Xbox 360, 2014) running natively on a modded
Nintendo Switch. It is not emulated: the game's PowerPC executable is statically
recompiled to C++ ([XenonRecomp](https://github.com/hedge-dev/XenonRecomp)),
compiled for the Switch's ARM cores and linked with a runtime that stands in for
the Xbox 360's kernel, D3D9/Xenos GPU, audio and input. It is a fork of
[aw-recomp](https://github.com/yassinsolim/aw-recomp), the Android port, with a
Horizon/libnx platform layer. Mesa's NVK is statically linked in as the Vulkan
driver. The Switch-side approach (guest memory window, NVK on Tegra X1) follows
[mw2nx](https://github.com/kyokoxdev/mw2nx).

**No game data is included or ever committed.** You need your own AW Game Disc
and Install Disc (USA/EUR 2014). The map packs and Exo Zombies need your own
title update 17 and DLC packages, copied off the console they were bought on
([docs/dlc.md](docs/dlc.md)).

## Status

| Area | State |
| --- | --- |
| Boot, menus, Bink cutscenes | works, 60 fps in menus |
| Campaign levels | playable; the first mission (Induction) was tested for minutes at a time |
| Audio (XMA through FFmpeg, 5.1 to stereo via audout) | works |
| Input (handheld Joy-Cons, controllers 1-4; positional: Switch B = Xbox A, Y = X) | works |
| Launcher (`aw-nx.nro`) | the one Homebrew Menu entry: campaign, multiplayer, Exo Zombies, bots and settings |
| Multiplayer, disc (`awmp`) | works: signs in to the relay server, System Link games with bots (Team Deathmatch on Retreat, 3 against 3) |
| Multiplayer, title update 17 (`awmp17`) | works with the player's update and packs: the owned map packs are in Map Select (Atlas Gorge, Havoc, Supremacy, Reckoning); Sideshow with 6 bots |
| Exo Zombies (`awmp17`) | works: the launcher's entry, Outbreak, round 1 |
| Campaign to multiplayer | the game closes with a notice; opening it again carries on in multiplayer with the campaign's launch data |
| Crossplay with Android (relay server) | the Switch signs in to the same relay as the Android port and was heard by, and heard, another player's Android copy there (copies only meet with the same title and network version); a match between them is untested |
| Handheld / docked | tested handheld; docked untested (clocks are re-applied when the system changes them) |

### Performance (Switch OLED, the first level, same scene replay)

The GPU is the limit in levels. Figures are averages over 150 s of play at 1040x600
internal resolution, output at 1280x720.

| Configuration | GPU ms/frame | fps |
| --- | --- | --- |
| Start of the Switch work (Adreno/Mali shader layout on NVK) | 105.7 | 10.0 |
| NVIDIA shader layout (uniform blocks + texel buffers) | 44.5 | 23.0 |
| + NEON index encoding (CPU side: 39 to 27.5 ms) | 44.4 | 23.1 |
| **Default: `MW2_POST=light`** | **38.8** | **26.4** |
| `MW2_POST=off` (no colour grade either) | 36.0 | 28.6 |
| `MW2_SCENE_SHARE=70` (70% scene resolution) | -2.5 ms | +1.5 |

The later part of Induction, past the drop-pod sequence, is heavier: about 20 fps
(51 ms of GPU a frame, and the renderer thread is at about 51 ms there too, 14 ms
of it hashing texture reads). The heap keeps about 500 MB free there for as long
as it was tested (about five minutes in the level).

Menus and front end hold 60 fps. 30 fps in levels needs about 33 ms of GPU a
frame. `MW2_FPS_LIMIT=30` paces at an even 30 where the GPU keeps up.

Multiplayer matches with 6 bots (Retreat, Sideshow) run at 25 to 30 fps: 27 to
35 ms of GPU a frame, and the renderer thread at 34 to 44 ms, 14 to 19 ms of it
hashing texture reads. Exo Zombies on Outbreak is about 24 fps.

What the defaults trade: `MW2_POST=light` turns off depth of field, glow
(bloom), lens veil, chromatic aberration and distortion. The title's 2x/4x MSAA
surfaces are drawn at one sample (`MW2_NO_MSAA=1`). `MW2_POST=full` and
`MW2_NO_MSAA=0` give them back.

## Requirements

- A Switch running Atmosphere (developed on an OLED, Atmosphere 1.10.2, firmware
  20.4.0, emuMMC). The game needs ~3.2 GB, so it must run as an application
  (**hold R while starting a game** to open hbmenu in title takeover), not from
  the album applet.
- About 12 GB free on the SD card.
- A PC with Ubuntu 24.04 (WSL2 works) for the build.
- The two disc images.

## Building

In Ubuntu or WSL as root:

```sh
# Host packages (LLVM 18, Meson, Rust for NVK's compiler, ...); devkitPro
# (devkitA64, libnx, switch-zlib/expat/zstd) is installed separately.
bash switch/install_deps.sh

# Recompile, build NVK, build the recompiled code and the runtime:
ISO="/path/to/Call of Duty - Advanced Warfare (Game Disc).iso" bash switch/build.sh
```

`switch/build.sh` runs `switch/recomp.sh` (once), `switch/build_mesa.sh` (once),
`switch/build_ppc.sh` and the CMake/Ninja build of `switch/CMakeLists.txt`. The
result is `out/switch-aw/aw.nro`. After the first build, `ninja -C out/switch-aw`
rebuilds the runtime alone.

The multiplayer is a program of its own, built the same way with `TITLE=awmp`
(the disc's `default_mp.xex`, to `out/switch-awmp/awmp.nro`) or `TITLE=awmp17`
(the same executable with title update 17 applied at its start, for the map
packs and Exo Zombies, to `out/switch-awmp17/awmp17.nro`). The launcher, the
homebrew menu's one entry, is a small libnx program:

```sh
cmake -S switch/launcher -B out/switch-launcher -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
ninja -C out/switch-launcher            # out/switch-launcher/aw-nx.nro
```

## Installing

```sh
# The Game Disc's files, and the Install Disc's content/ folder:
python3 tools/xdvdfs.py "<Game Disc>.iso" stage/game
python3 tools/xdvdfs.py "<Install Disc>.iso" stage/dlc content/
```

| On the SD card | From |
| --- | --- |
| `sdmc:/switch/aw-nx/aw-nx.nro` | `out/switch-launcher/aw-nx.nro` (the homebrew menu's entry) |
| `sdmc:/aw-nx/bin/aw.nro` | `out/switch-aw/aw.nro` (the campaign) |
| `sdmc:/aw-nx/bin/awmp.nro` | `out/switch-awmp/awmp.nro` (multiplayer, the disc's) |
| `sdmc:/aw-nx/bin/awmp17.nro` | `out/switch-awmp17/awmp17.nro` (optional: multiplayer with title update 17) |
| `sdmc:/aw-nx/game/` | `stage/game/` (default.xex, default_mp.xex, the .ff and .bik files) |
| `sdmc:/aw-nx/dlc/` | `stage/dlc/`, and any map packs, Compatibility Packs and the title update (below) |
| `sdmc:/aw-nx/.env` | the launcher writes it; more `MW2_...=value` lines can be added, see below |

Copy them with the card in a reader, or over the network with
`switch/dev/stage.py` (resumable, through nxdev). The first start of a level
compiles its shaders and pipelines; they are cached in `sdmc:/aw-nx/cache/`, and
later starts are quick.

## Settings

`sdmc:/aw-nx/.env` takes one `NAME=value` per line. The full list is in
[docs/switches.md](docs/switches.md). The ones that matter most on the Switch:

| Switch | Default | |
| --- | --- | --- |
| `MW2_POST=full\|light\|off` | `light` | the title's post effects (see above) |
| `MW2_NO_MSAA=0\|1` | `1` | `0` multisamples the title's MSAA surfaces |
| `MW2_SHADOWS=0\|1` | `1` | `0`: no sun shadows (~4 ms of GPU) |
| `MW2_SCENE_SHARE=<percent>`, `MW2_SCENE_DYNAMIC=1` | 100 | a smaller 3D scene, HUD and text stay sharp |
| `MW2_FPS_LIMIT=30` | off | an even 30 fps |
| `MW2_CPU_MHZ`, `MW2_GPU_MHZ`, `MW2_EMC_MHZ` | 1785, 921.6, 1600 | clocks while the game runs (stock rates, not overclocks; more heat and battery than a stock game). `MW2_CLOCKS=0` leaves the system's |
| `MW2_LOG_FILE=sdmc:/aw-nx/aw.log` | off | the runtime's log |

## Development loop (`switch/dev/`)

| Tool | What it does |
| --- | --- |
| `nxdev/` | Switch NRO: disables sleep and serves a small TCP file/launch protocol on port 5555 (LIST/GET/PUT/DEL/MKDIR/MOVE/LAUNCH/REBOOT), with a heartbeat on screen. |
| `nxdev.py` | PC client: `info`, `ls`, `put`, `puttree`, `get`, `cat`, `rm`, `mkdir`, `mv`, `launch`, `reboot`. |
| `stage.py` | Pushes a folder to the SD card through nxdev, resumably. |
| `bot.py` | sys-botbase client (TCP 6000): screenshots and button presses. |
| `recover.py` | Hands-free recovery after a run: HOME menu, close the title, hbmenu by title takeover, nxdev back by nxlink, every step checked against a screenshot. |

A test cycle writes `.env`, pushes the NRO if it changed, launches, drives the
game with sys-botbase, records the screen with SysDVR (RTSP), recovers, and
fetches `aw.log`, `exit.txt`, `crash.txt` and `profile.txt`. Atmosphere's crash
reports are diffed before and after.

Diagnostics on the Switch (all in [docs/switches.md](docs/switches.md)):

- `MW2_REPORT=1 MW2_REPORT_SECONDS=1`: a line a second with frames, GPU time
  (from NVK timestamps), the renderer thread's time and what it waited on,
  draws, and bytes copied.
- `MW2_HEARTBEAT=<ms>`: fps lines, and a `STALL` report with every thread's
  stack when nothing is presented.
- `MW2_PROFILE=<ms>`: samples every registered thread into `profile.txt`, which
  `tools/switch_profile.py` symbolises.
- `MW2_TIME_PASSES=<frames>`: GPU time per render pass.
- `MW2_SHADER_STATS=1`: NVK's per-shader instruction and register counts.
- Exits, aborts and faults leave `sdmc:/aw-nx/exit.txt` / `crash.txt` with a
  backtrace.

## Notes for other NVK/Horizon ports

- NVK on the Switch reported `timestampPeriod` in the wrong unit, so GPU timings
  read low. The runtime corrects for it (`runtime/gpu/vulkan/gpu_time.cpp`).
- Shader layout defaults tuned for Adreno/Mali (constants fetched per pixel from
  a storage buffer) cost NVK more than half its frame. Uniform blocks for pixel
  constants and texel buffers for vertex data took the first level from 106 to
  44 ms of GPU.
- Horizon has no way to make the guest's memory views (`svcMapProcessMemory`,
  SharedCode) read-only again, so the runtime's write watch is off. Vertex data
  is copied per draw and textures are re-hashed instead of trusting page
  protection. The 512 MB shadow of guest memory the watch would fill is not
  allocated either (`MW2_NO_SHADOW=1`): with it, the first level ran the 3.2 GB
  heap out a few minutes in.
- The heartbeat (`MW2_HEARTBEAT`) logs the heap's free megabytes; the process
  takes all its memory at the start, so that is the figure to watch.
- libnx has no `pthread_detach`. `runtime/switch/posix_switch.c` supplies one
  that frees finished threads' stacks, and `StartThread` collects them before
  it asks for a new 8 MB stack.

## Credits

[aw-recomp](https://github.com/yassinsolim/aw-recomp) and the recompilation
projects it builds on, [mw2nx](https://github.com/kyokoxdev/mw2nx) (the Switch
approach and the Mesa patches in `switch/patches/`),
[danfromtico/mesa-switch](https://github.com/danfromtico/mesa-switch) (NVK on
Horizon), [XenonRecomp](https://github.com/hedge-dev/XenonRecomp),
[devkitPro/libnx](https://github.com/switchbrew/libnx), Atmosphere,
sys-botbase and SysDVR. See [THIRD_PARTY.md](THIRD_PARTY.md).

## License

GPL-3.0, matching aw-recomp and mw2nx.
