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
| Exo Zombies (`awmp17`) | works: the launcher's entry, Outbreak, round 1 at 55 to 58 fps (OC, adaptive) |
| Campaign to multiplayer | the game closes with a notice; opening it again carries on in multiplayer with the campaign's launch data |
| Crossplay with Android (relay server) | the Switch signs in to the same relay as the Android port and was heard by, and heard, another player's Android copy there (copies only meet with the same title and network version); a match between them is untested |
| Handheld / docked | tested handheld; docked untested (clocks are re-applied when the system changes them) |

### Performance (Switch OLED, handheld)

Averages over a whole run after its first minute, output at 1280x720, 60 fps
cap. "Adaptive" (the default, the launcher's **Graphics** setting) draws the 3D
scene at 92 down to 58% of its 1024x600 as the frame needs and lets a governor
turn the sun's shadows off and on; the HUD and menus stay at full resolution.
"Full quality" (`MW2_ADAPTIVE=0`) keeps the whole scene and the shadows. "OC" is
CPU 1963.5 / GPU 1075.2 / memory 1600 MHz through Horizon-OC (see
[Overclocking](#overclocking-optional)); "stock" is 1785 / 921.6 / 1600, the
fastest rates of the console's own tables.

| Scene | Stock, full quality | OC, full quality | Stock, adaptive | **OC, adaptive** |
| --- | --- | --- | --- | --- |
| Multiplayer, System Link on `mp_venus`, 6 bots | 40.3 | 44.6 | 56.0 | **55 to 57** |
| Multiplayer (title update 17), `mp_sideshow` in a match, 6 bots | | | | **45.5** |
| Campaign, Induction's opening (the heaviest scene tested) | 28.1 | | | **49.5** |
| Exo Zombies (title update 17), Outbreak, round 1 | | | | **55 to 58** |
| Menus, front end, virtual lobby | 60 | 60 | 60 | **60** |

By the size of the frame (OC, adaptive): about 56 fps at 1,000 draws, 53.5 at
1,500 and 50.5 at 2,000; Sideshow's 2,500 to 3,000-draw views are 36 to 44.
Where the remaining time goes:

- Multiplayer's heaviest views (1,500 to 2,000 draws) are limited by the
  renderer's thread, 17 to 20 ms a frame, with the GPU at 14.5 to 16 ms.
- The campaign is limited by the GPU, about 20 ms a frame even at the smallest
  scene: the scene's passes are 11 to 16 ms of it, the full-size post and HUD
  passes about 3. Sideshow is limited by both, 22 to 25 ms each.

How it got there, from 10 fps in the first level at the start of the Switch
work: NVIDIA's shader layout (uniform blocks and texel buffers) in place of the
Adreno/Mali one (106 to 44 ms of GPU a frame), the post effects below (13% of
the GPU's frame), NEON index encoding, the write watch kept by the recompiled
code's own stores (vertex copies and texture hashing went from 14 to 19 ms of
the renderer's thread to almost nothing; see [Notes](#notes-for-other-nvkhorizon-ports)),
D3D's GPU waits sleeping instead of spinning, the adaptive scene, models'
coarser meshes nearer (the campaign's opening 44.7 to 49.5 fps on the same
views), pipelines compiled off the render thread and cached, and the clocks.

What the defaults trade: `MW2_POST=light` turns off depth of field, glow
(bloom), lens veil, chromatic aberration and distortion. The title's 2x/4x MSAA
surfaces are drawn at one sample (`MW2_NO_MSAA=1`). With Adaptive, models
change to their coarser meshes 4 times nearer than on the console
(`MW2_LOD_BIAS=4`); where a model stops being drawn at all stays the console's,
so nothing disappears sooner and a match is the same on every device.
`MW2_POST=full`, `MW2_NO_MSAA=0` and `MW2_LOD_BIAS=1` give them back; the
launcher's Graphics setting of **Full** keeps the whole scene, the shadows and
the console's meshes.

The OLED is not a slower console: it has the same Mariko chip (T210B01) as the
V2 and the Lite and gets the same clocks. A Lite's power limit is lower, so it
may hold the overclock for less long. The original 2017 console (Erista) tops
out at the stock rates: there the game runs at those, which is the "stock"
column.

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

Optional, for 11% more of the processor at any clocks: let homebrew use the
fourth CPU core, which is otherwise the system's. Patch Atmosphere's
`hbl.nsp`, keeping the original:

```sh
python3 switch/dev/hbl_core3.py hbl.nsp hbl_core3.nsp
# sdmc:/atmosphere/hbl.nsp -> hbl.nsp.orig, hbl_core3.nsp -> sdmc:/atmosphere/hbl.nsp
```

It takes effect at the next title takeover, and the log's `switch: the process
may run on cores 0xF` line confirms it.

## Settings

`sdmc:/aw-nx/.env` takes one `NAME=value` per line. The full list is in
[docs/switches.md](docs/switches.md). The ones that matter most on the Switch:

| Switch | Default | |
| --- | --- | --- |
| `MW2_POST=full\|light\|off` | `light` | the title's post effects (see above) |
| `MW2_NO_MSAA=0\|1` | `1` | `0` multisamples the title's MSAA surfaces |
| `MW2_SHADOWS=0\|1` | `1` | `0`: no sun shadows (~4 ms of GPU) |
| `MW2_ADAPTIVE=0\|1` | `1` | the launcher's Graphics setting: `1` (Adaptive) draws the scene smaller under load, lets the shadows go and sets `MW2_LOD_BIAS=4`; `0` (Full) keeps all three |
| `MW2_LOD_BIAS=<1 to 8>` | `4` with Adaptive | how many times nearer than on the console models change to their coarser meshes; never draws fewer models |
| `MW2_SCENE_SHARE=<percent>` | | a fixed smaller 3D scene, HUD and text stay sharp |
| `MW2_FPS_LIMIT=30` | 60 | an even 30 fps |
| `MW2_CLOCKS=oc\|stock\|0` | `oc` | the launcher's Clocks setting: `oc` asks Horizon-OC for CPU 1963.5 / GPU 1075.2 MHz and falls back to the stock rates without it; `stock` is 1785 / 921.6; `0` leaves the system's. The memory is 1600 in both. The system's are put back at exit |
| `MW2_CPU_MHZ`, `MW2_GPU_MHZ`, `MW2_EMC_MHZ` | | a rate of one's own for one clock |
| `MW2_LOG_FILE=sdmc:/aw-nx/aw.log` | off | the runtime's log |

## Overclocking (optional)

Everything above runs without it: at the stock rates a match is 56 fps with
the adaptive default. With [Horizon-OC](https://github.com/Horizon-OC/Horizon-OC)
(tested: 1.1.0 on Atmosphere 1.10.2) the game asks its `hoc-clk` sysmodule for
the CPU and GPU overclock through the same temporary override its overlay uses,
and clears it at exit, so Horizon-OC's own caps, thermal and power limits still
apply:

1. Copy Horizon-OC's release to the SD card (`atmosphere/kips/hoc.kip`, the
   `hoc-clk` contents, `config/horizon-oc/`, the overlay).
2. Load the kip from hekate: a copy of your CFW entry in
   `bootloader/hekate_ipl.ini` with `kip1=atmosphere/kips/hoc.kip` after its
   `fss0=` line.
3. **Turn its memory overclock off**: Mariko RAM max 1600 MHz
   (`mariko_emc_max_clock=1600000`). With the loader's default 1866 MHz, or
   even with it moved to 1600 within its own tables, the GPU faulted
   mid-match (Vulkan device lost, error 2520-0000) in three of four
   full-quality matches; with it off, none in many. Set it in Horizon-OC's
   configurator. hoc-clk copies `config.ini` into the kip at boot when the
   kip's CRC32 differs from the config's `crc32`, so if you edit the file by
   hand, change both together. The game's log warns when the memory overclock
   is on.
4. In the hand, turn on the overlay's **Uncapped Clocks**: otherwise hoc-clk
   holds the GPU at the handheld cap. The log warns when that happens.

Measured on an OLED: the SoC peaked at 47 °C in a match. Battery life is
shorter than a stock game's at either rate; `MW2_POWER_LOG=<seconds>` logs
battery, charger and temperatures (every 60 s by default).

## Development loop (`switch/dev/`)

| Tool | What it does |
| --- | --- |
| `nxdev/` | Switch NRO: disables sleep and serves a small TCP file/launch protocol on port 5555 (LIST/GET/PUT/DEL/MKDIR/MOVE/LAUNCH/REBOOT), with a heartbeat on screen. |
| `nxdev.py` | PC client: `info`, `ls`, `put`, `puttree`, `get`, `cat`, `rm`, `mkdir`, `mv`, `launch`, `reboot`. |
| `stage.py` | Pushes a folder to the SD card through nxdev, resumably. |
| `bot.py` | sys-botbase client (TCP 6000): screenshots and button presses. |
| `recover.py` | Hands-free recovery after a run: HOME menu, close the title, hbmenu by title takeover, nxdev back by nxlink, every step checked against a screenshot. |
| `hbl_core3.py` | Patches `hbl.nsp`'s NPDM so homebrew may use core 3 (see Installing). |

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
  SharedCode) read-only again, so the write watch cannot use page protection.
  The recompiled code's stores keep it instead: every store clears a byte for
  its 4 KB page in a table (`runtime/mmio_hook.h`), and the renderer re-reads
  only the pages written since it last looked. The scalar stores do this
  through `mmio_hook.h` at compile time. The vector stores, reservations and
  `dcbz` must be rewritten in the generated sources by `switch/mark_stores.sh`
  (`switch/recomp.sh` runs it). A library built from sources it has not been
  through does not link: it would draw vertex and UI data the watch never saw
  change, which shows as garbage text and stretched triangles. The 512 MB
  shadow of guest memory is not allocated (`MW2_NO_SHADOW=1`): with it, the
  first level ran the 3.2 GB heap out a few minutes in.
- D3D's waits on the GPU spin on the title's own thread. On four cores that
  took time from the renderer, so they sleep until progress instead
  (`MW2_WAIT_SLEEP`, a per-title hook).
- Writing to the SD card is slow in small pieces: stdio's buffer is a few KB,
  and the 2 MB shader list took 8 s to write in thousands of `fwrite`s. It now
  takes about 0.1 s as one. The game holds the HOME menu's close
  (`appletLockExit`) for its caches to be written, and the system kills it
  15 s on. The driver's 140 MB pipeline cache is written only once it has
  grown by 8 MB, or as the game closes.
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
