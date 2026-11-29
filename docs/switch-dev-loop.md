# The Switch development loop

One command builds the port, runs a scripted scenario, reads what the game
logged and compares it with a baseline, on three machines of rising cost:

    tools/switch/loop.sh pc  <scenario>    the Windows build of the runtime        4 min a turn (build 45 s from nothing)
    tools/switch/loop.sh emu <scenario>    the NRO in Ryujinx on the PC            3.5 min a turn (build 8 s, run 208 s)
    tools/switch/loop.sh hw  <scenario>    the NRO on the console                  6 to 7 min a turn; the truth for speed

    tools/switch/loop.sh list              campaign (Seoul), tdm (Sideshow, 6 bots), zombies (Outbreak)
    tools/switch/loop.sh report <run> [<other run>]

Nothing is pressed by hand and nothing from outside presses during play: a
scenario is a console script (`MW2_CONSOLE`), a pad script
(`MW2_INPUT_SCRIPT`) and a length (`MW2_RUN_SECONDS`) on the game's own
clock, the same on all three, so a run is the same run every time
(`tools/switch/loop_scenarios.py`). The model is the phones' Visual QA
([visualqa.md](visualqa.md)), whose checks the loop reuses for the pictures.

**The target is a locked 60 frames a second in play at the console's own
clocks, in the hand and docked.** Every report says how far a frame is from
16.6 ms on the graphics chip and on the renderer's thread, and how many of
the measured seconds had 59 frames or more.

## What each layer is for, and what it cannot say

| layer | a turn | says | cannot say |
|---|---|---|---|
| `pc` | build 45 s (a change to the runtime: seconds), run 3 to 4 min | the shared runtime's logic: the title boots, a level or a match loads, the scripts reach it, saves, the network code, the picture of the Vulkan renderer on a desktop driver | anything of `runtime/switch/`, libnx, Horizon's memory and threads, NVK or deko3d, and no number that means anything on the console |
| `emu` | build 10 s to 3 min, run about as long as the scenario | what is Switch-only without the console: the NRO starts, Horizon's services, the file system layout on the card, the guest memory mapping, threads, the log and the reports, a crash's address | speed (the PC's processor and graphics chip, no clocks, no memory pressure: the emulator gives 3.2 GB and never runs short as the console does), heat, the card's write speed, and with today's NVK renderer the picture (below) |
| `hw` | deploy and launch about 1 min, the scenario, 1 min to fetch | frames a second, a frame's time on the chip and on the renderer's thread, each thread's processor time, the memory left, the clocks and the temperature the run had | nothing; it is slow, and one console is one queue |

Measured on 29 November 2026 on this checkout (an i9-14900KF, RTX 5080; the
console an OLED):

- `pc`: all three scenarios reach their level (campaign "level: seoul",
  tdm "level: mp_clowntown3", zombies "level: mp_zombie_lab" and round 1):
  the build 44 s from nothing, a run 180 to 220 s, the pictures the game
  wrote checked.
- `hw campaign` (two runs, the console in the hand on the overclock's boot
  entry, the clocks read back at the console's own): the NRO sent in 6 s
  (38 MB at 7.7 MB/s), the game started, ended by itself, `nxdev` back in
  22 s, the log fetched and reported, 351 s the turn. The second run
  passes and is the layer's first baseline (the report below). The first
  showed three things:
  - the campaign's console is up only 129 s after the program starts on the
    console and Seoul is in play 88 s after that, so the scenario is 310 s
    there and the last 60 are measured;
  - with `MW2_CLOCKS=0` the runtime said nothing of the clocks, so the run
    could not be called stock: it now reads and logs them without asking
    for any (`runtime/switch/system_switch.cpp`);
  - the game's exit at its run length leaves the system's "The software was
    closed because an error occurred", not the Homebrew Menu; the loop waits
    the run's length and `recover` gets past it.
  `tdm` and `zombies` have not been run on the console by the loop: their
  pad script there is the one the console's measured run of 28 November
  used, and zombies' is that with the mode's launch data, untried. A
  comparison (`--abba`) was run in the emulator (four runs, 13 min 40 s),
  not yet on the console.
- `emu campaign`: the NRO built from this checkout in WSL, 180 s of the
  game's clock in about 200 s, Seoul reached, the closing report read. Two
  things had to be learnt first:
  - **Ryujinx wants a `system/prod.keys` file** before it starts anything
    (RYU-0001). For a homebrew NRO an empty file is enough: nothing is
    decrypted. No keys, firmware or game data are needed or kept.
  - **The emulator hands a program none of its own faults.** The runtime
    commits what the guest touches outside its heap in its exception
    handler; in the emulator the first such touch ended the run ("Invalid
    memory access", 16 s in). `MW2_COMMIT=70000000-80000000` commits that
    part at the start instead; the loop sets it for the emulator alone.
  - **The picture is black there with NVK.** Ryujinx's shader translator
    does not follow NVK's bindless textures ("Failed to find handle source
    for bindless access"), so every frame the game wrote was black while the
    log shows a normal run. The emulator layer judges today's build by its
    log; `SWITCH_LOOP_EMU_FRAMES=1` writes the frames anyway. The fork the
    loop uses (ChanseyIsTheBest/ryujinx) is the one the deko3d ports are
    tested in, which is the renderer the port is moving to.

## A report

    PASS  hw campaign [clocks]
      title: AW campaign; NVIDIA Tegra X1 (GM20B) (NVK GM20B)
      measured: 59 s (seconds 248 to 308 of the run); 33.3 fps on average, median 33.0, slowest tenth 22.8, longest frame 341 ms; 0 stutters, 0 stalls; ...
      a frame: graphics chip 22.2 ms, renderer's thread 17.6 ms (2.6 reading textures), 890 draws, scene at 58% of its width
      against 60 fps (16.6 ms): graphics chip +5.6 ms, renderer's thread +1.0 ms; 0% of the measured seconds had 59 frames or more
      threads (% of one core): main thread 51, guest thread 18 50, gpu ring consumer 48, guest thread 5 28, ...
      memory: 3.1 GB usable; ...; heap free at least 717 MB
      clocks, MHz (handheld, cores 0xF): cpu 1020.0 -> 1020.0 (seen 1020.0 to 1020.0), gpu 460.8 -> 460.8 (seen 460.8 to 460.8), memory 1331.2 -> 1331.2 (...)  STOCK
      chip 39 to 42 C, battery 35% to 35%

(the console, 29 November 2026. "cores 0xF": the Homebrew Menu's loader on
this console lets the game use the fourth core, which is not the console's
own three; a gate run should say which it had.)

`report.txt` and `report.json` are in the run's folder
(`<work>/runs/<layer>/<scenario>/<time>-<label>/`) with the log, the
switches the run had, and its pictures. A run fails when the game did not
finish, did not reach the level (`reached` in the scenario: a run that sat in
a menu measures the menu), stalled in the measured part, drew a faulty
picture, or, on the console, **was not at the stock clocks**.

The measured part is the last minute of the run (for Exo Zombies, which
ends by itself, seconds 5 to 40 of play), not everything the game calls
play: a lobby and a cutscene are drawn too, and they are not the level. A
run whose level was not in play before it, or that drew the world in under
half of it, fails.

### Stock clocks

The console's own rates are the processor at 1020 MHz, the graphics chip at
307.2 MHz in the hand (460.8 with the system's own performance
configuration) and 768 docked, the memory at 1331.2 or 1600. The loop never
asks for a clock (`MW2_CLOCKS=0`): it reads them from the log, at the start
(`clocks:`) and every five seconds after (`power:`, with the temperature and
the battery), and refuses a run where any was above those as a measurement.
What the launcher calls "stock" (1785 / 921.6) is not stock.

### Each thread's processor time

`MW2_REPORT=1` now ends with each thread's share on the console too
("the game's threads in % of one processor thread: gpu ring consumer 45,
main thread 37, ..." in the console's run above): Horizon keeps a
thread's ticks and any thread of the process may read them
(`runtime/switch/platform_switch.cpp`, `ThreadTime`). It is read once a
second by the report and costs nothing without `MW2_REPORT`. The whole
processor's load is not known there: the kernel gives the idle time of the
calling thread's core alone.

## Comparing

    loop.sh hw tdm --save-baseline                 this run is the layer's baseline for the scenario
    loop.sh hw tdm                                 compared with it
    loop.sh hw tdm --baseline <run>                or with any run
    loop.sh hw tdm --abba --a "MW2_ZCULL=0" --b "" four runs, A B B A, one verdict

ABBA is for a change with a switch, which every change should have: the two
A's and the two B's say how much a run differs from itself, and a difference
no larger than that, or than 2%, is called none. The table has the frames a
second, the slowest tenth, the chip's and the renderer's thread's time a
frame, and the difference second by second (the scripts are the same, so
the nth measured second is the same place). A side that was not at the stock
clocks, or in another mode than the other, makes the verdict "not a
measurement".

## Setting it up on a machine

Where things are is in `<work>/loop.json` (`<work>` is
`~/SwitchLoop-work`, or `SWITCH_LOOP_WORK`), not in the repository:

| key | what |
|---|---|
| `AW_GAME_DIR`, `AW_DLC_DIRS` | the Game Disc's folder (with `default.xex`, `default_mp.xex`) and the folders of its packages, for `pc` and `emu` |
| `LLVM_MINGW`, `CMAKE`, `NINJA` | the Windows build's tools ([building.md](building.md), Windows) |
| `RYUJINX`, `RYUJINX_DOTNET_ROOT` | the emulator (ChanseyIsTheBest/ryujinx's release, unpacked) and a .NET 10 runtime for it |
| `NX_HOST`, `SWITCH_LOOP_LOCKS`, `SWITCH_LOOP_OWNER` | the console's address, the folder its lock is made in (`switch.lock`, as the phones'), who holds it |
| `SWITCH_LOOP_WSL`, `SWITCH_LOOP_TREE`, `SWITCH_LOOP_BASE`, `NVK_SDK`, `DEVKITPRO` | the Switch build: the WSL distribution, the checkout there the loop copies this one's sources to and builds in, and the checkout `switch/setup.sh` built, whose recompiled code and NVK SDK it links |
| `PORT_KIND`, `RENUT_*`, `NX_FTP_PORT` | a build on renut_nx_ultimate_base (below) |

`pc` needs the recompiled code (`ppc_aw`, `ppc_aw_mp_tu17`) in the checkout,
and Python with `numpy` and `opencv-python` for the pictures. `emu` and `hw`
build with devkitPro in WSL (or on Linux, where the loop runs the same
commands directly): the sources go to `SWITCH_LOOP_TREE` by rsync and only
what changed is compiled; the recompiled code's library is never built by
the loop.

`python tools/switch/test_loop.py` checks the log readers with no game.

## The console

A turn of `hw`:

1. takes the console's lock;
2. brings up `nxdev` (`switch/dev/recover.py`: through sys-botbase to the
   HOME menu, the Homebrew Menu by title takeover, its netloader, `nxlink`
   of `nxdev.nro`, every step checked against a screenshot);
3. sends the NRO when the one on the card is another (its SHA-256 lies
   beside it), keeps the player's `.env` and writes the run's;
4. starts the program and leaves it alone: screenshots only before and
   after the measured part (one stops the game for a quarter of a second);
5. when the run's time is over, brings `nxdev` up again (the game's exit
   leaves a system error screen, which `recover` closes), fetches
   `aw.log`, `exit.txt`, `crash.txt` and `profile.txt`, and puts the
   player's `.env` back.

The caches of the loop's runs are their own (`sdmc:/aw-nx/cache_loop`): the
first run of a scenario compiles what it has not seen and says so ("first
visit"); a baseline is taken from the second.

### What the console needs

For the loop as it is, only what it has: **sys-botbase** (TCP 6000) and a
game on the HOME menu's first tile to open the Homebrew Menu over. To make
it quicker and to measure honestly:

| what | why | where |
|---|---|---|
| **sys-botbase** 2.5 (installed) | buttons, screenshots, the running title | `atmosphere/contents/430000000000000B` |
| **sys-ftpd-light** (installed 29 November: 1.0.5, TCP 5000, anonymous) | the card's files while a game runs, and what the tools of renut_nx_ultimate_base expect. The loop uses it for a build on that base (its logs are fetched while the game still runs); for today's runtime it still goes through `nxdev`. Not for a file that matters: an overwrite cut by the console falling asleep left a file of no bytes | its release, on the card's root |
| **a boot entry without the overclock** | the console's hekate entry loads Horizon-OC's `hoc.kip`; with it the memory and the clock tables are not the console's. A second entry in `bootloader/hekate_ipl.ini` without the `kip1=` line, chosen for measuring | the owner's edit |
| sys-clk / Horizon-OC's overlay left alone | no profile for the Homebrew Menu's title that raises a clock; the loop refuses the run otherwise | |
| SaltyNX 0.7.0 or later, nx-ovlloader, Tesla menu, Status Monitor Overlay (optional) | a frame counter and the clocks on the console's own screen, for a person; the loop reads the log | |

One sysmodule for files, input and screenshots would be sys-autopilot (an
HTTP API on 4150). It is not what the loop uses: sys-botbase is installed
and proven, and neither can start an NRO, which is what `nxdev` is for.

And on the console itself:

- **Auto-Sleep off**, both "playing on console screen" and "connected to
  TV" (`nxdev` sets both to Never when it starts): sleep drops the network.
- **On the charger.** In the hand on the official charger the system gives
  the graphics chip 460.8 MHz where the program asks for it; the report
  says which it had.
- **Both modes are measured**, each against its own baseline: in the hand
  (1280 by 720, the chip at 307.2 or 460.8) and docked (the chip at 768).
  A run's mode is in its report, and two modes are never compared.
- Left on the HOME menu or in the Homebrew Menu between runs, a game on the
  first tile, nothing else running.

## A build on renut_nx_ultimate_base

The port is moving to that base and to deko3d. Such a build is told what to
do by a TOML beside its NRO and logs differently; with `"PORT_KIND":
"renut"` in `loop.json` the `emu` and `hw` layers run it (`pc` stays today's
runtime: the game's logic):

| | today's runtime | the base |
|---|---|---|
| settings | `sdmc:/aw-nx/.env`, `MW2_NAME=value` | `<RENUT_SD>/<RENUT_TOML>`, the package's file (`RENUT_BASE_TOML`) with the run's keys set in place |
| pad script | `MW2_INPUT_SCRIPT=8:start,110:ly+:2.4` | `input_script = "8:START,110:LSUP@2.4"` (translated by `tools/switch/renut.py`) |
| the run's end | `MW2_RUN_SECONDS`: the game reports and exits | none: the loop stops it after the scenario's seconds |
| figures | `report: second n: ...` each second | `[renut] 10.0 s: n game frames (f fps), render thread busy x ms a frame, GPU y ms a frame; d draws` each ten seconds (an info line; with `--set log_level=warn` the frame rate comes from the profile alone) |
| threads, clocks, mode | the closing report, `clocks:`, `power:` | `logs/rex/rex_profile.log`: `==== 10.0 s \| mode: gameplay \| game f fps \| CPU total p%`, a `-- thread` line each, `clocks: CPU .. MHz, GPU .. MHz, memory .. MHz`, `console in handheld mode` |
| pictures | `MW2_DUMP_FRAMES` | `nfsmw_captura_cada_s` (the emulator), a screenshot at the end (the console) |
| where time goes | `MW2_PROFILE=<ms>` and `tools/switch_profile.py` | `banjo_cpu_profiler = true`: `logs/rex/banjo_profiler.log`, fetched with the rest; the base's `tools/switch-cpu-profile.py` names it |

Both give the same report, the same baseline and comparison and the same
stock-clock rule. The base's reader was written from its sources' format
strings and checked on lines made from them and on its package's TOML files
(`tools/switch/test_loop.py`); **no Advanced Warfare build on the base
exists yet, so it has not read a real run.** A scenario for it also needs
the keys that load a level or a match there, which that build will define.
