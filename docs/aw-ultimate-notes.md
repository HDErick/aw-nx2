# Advanced Warfare on the ultimate base: what was done, and how far it runs

The working notes of the rebase (the base's prompt asks for `docs/<SHORT>-ultimate-notes.md`): every game-specific
fix, the key table, and the state of each step. The plan and inventory are in
[ultimate-rebase-plan.md](ultimate-rebase-plan.md). Only what was seen is written as fact; the rest is marked
**[UNVERIFIED]**.

## R0: references and tools (2026-11-29)

| Tool | Here |
|---|---|
| Visual Studio Build Tools | 18 (MSVC 14.50.35717, Windows SDK 10.0.26100), with its CMake and Ninja, as `tools/pc_env.bat` expects |
| clang | LLVM 23.1.6 (`winget install LLVM.LLVM`, `C:\Program Files\LLVM`); the base uses MSYS2's clang 22. `LLVM_BIN` in `pc_env.bat` |
| Python | 3.12 with `xxhash` and `Pillow` (`REX_PYTHON_DIR`) |
| Host tools | `tools\cfg_host_nx.bat`, `tools\build_host_nx.bat rexglue`: `sdk/out/win-amd64/rexglue.exe`, 790 steps; `tools\build_glslang.bat`: `out/glslang/StandAlone/glslangValidator.exe` (the PC build stops without it) |
| devkitPro (the Switch build) | WSL Ubuntu-24.04, `/opt/devkitpro` (`D:\recomp\SwitchSetup\setup.md`): not used yet |

Not done in R0: `tools/deko3d_build_tools.sh` (SPIRV-Cross and the PC uam: R4), Ryujinx's data folder, RenderDoc.

### The three executables (`tools/extract_iso.py --xex-only`, `tools/stfs_extract.py`, `tools/xex_info.py`)

| | Campaign | Disc multiplayer | Title update |
|---|---|---|---|
| File | Game Disc `default.xex` | Game Disc `default_mp.xex` | `tu00000015_00000000`: `default_mp.xexp` (and a `default.xexp` for the campaign) |
| Size | 9,134,080 | 10,412,032 | 3,440,640 (1,411,072) |
| SHA-256 | `a8b1e99c…f8376a73` | `3ef96359…b717b265f8` | `53a3a9e7…75f0d45f` (`d94a7de6…01b31807`) |
| Original name | `default.pe` | `default_mp.pe` | a delta patch: source version 1.4.43850.250, target version 0.0.0.21 |
| Entry point | `0x8263ED28` | `0x8213A6D0` | |
| Image size at `0x82000000` | `0x2D90000` | `0x2CB0000` | `0x2F60000` after the patch |
| Imports | xam.xex 244 records, xboxkrnl.exe 344, both 2.0.21256.0 | 266 and 343 | |
| Static libraries | XGRAPHC, XAPILIB, XBOXKRNL, XAUDIO2, XAPOBA, XNET, XONLINE, XHV2, XPARTY, XMCORE, XGSVCEP, XAUTH, XHTTP and **D3D9LTCG, all 2.0.21256.0**; LIBCMT 2.0.11886.0 | the same | |

So the plan's first fact holds for both executables on the disc: XDK 2.0.21256 with the link-time-generated Direct3D,
for which the base has no hook signature table. The two disc hashes are the ones aw-recomp's notes give. The title
update package on the NAS has a `default.xexp` for the campaign too (aw-nx runs the campaign from the disc's
executable; so does this tree for now). Whether the SDK's patcher makes aw-nx's known patched image
(`9112629a…af55`) from `default_mp.xex` + `default_mp.xexp` is R7's check [UNVERIFIED].

## R2: the campaign's code generation

Config: `app/renut_manifest.toml` (the base's), `app/renut_config.toml`, `app/config/renut_funcs.toml`,
`app/overrides.toml`. `app/assets` is a junction to a folder holding only the disc's two executables.

| Step | Result |
|---|---|
| First generation, aw-recomp's 44 hand extents | refused: 3 overlap another (`0x8212A7B4`, `0x8212A7CC` inside `0x8212A768`; `0x825F8260` inside `0x825F8188`). Dropped: ReXGlue finds those entries itself |
| Second | 1 analysis error: `0x823F1FC8`, a leaf reached only by a tail jump. Declared with its end |
| Third | **clean: 35,405 functions**, 221 files, 114 MB, 39 s. No jump-table error; aw-recomp's switch-table lists were not needed to generate (not yet compared entry by entry) |
| `tools/post_codegen.py`, in full | runs to "optimised codegen steps done" (about 10 minutes); 0 machine copies (the lists are empty) |
| `tools/built_ptr_scan.py` | 2 candidates, both real, registered in `overrides.toml` (`0x824A7F38`, `0x825297F0`); 0 after |
| `tools/cc_entry_census.py` | "pointer-reached functions reading v0 or v32-v63 on entry (must be none): **none**" |
| `tools/cc_exit_census.py`, `cc_exit_reads.py` | 52 of 4,219 indirect call sites listed, 6 forms: `vsububm` / `vcmpgtsb` whose listed register is the **destination** (`vcmpgtsb v10,v0,v13` in `sub_82729B68`: the tool has no operand table for these two and counts the written register as read), and `twi 31,r0,22`, a trap. No value-dependent read |
| PC compile | 2 errors, one cause: aw-recomp's extents for `0x825D11A0` and `0x825F8188` run over the next function, and the generator wrote a `goto` to a label it never emitted. Both ended at the next function |

**Counting branches that leave their function.** Five functions have a `bdzf` chain (a small switch) whose first
branch goes to the address right after the function: padding (`0x825F7760` → `0x825F77A4`, `0x825F82E0` → `0x825F8334`,
both a zero word) or the next function's `mflr` (in `sub_825D11A0` → `0x825D1310`, `0x825F8078` → `0x825F8188`, in
`sub_825F8188` → `0x825F8260`). Where the
function has a frame at that point it is not a tail call: it reads as the compiler's unreachable case. The generator
writes `/* branch to 0x… outside function */ return;` for each. Harmless if the case is unreachable, as the code
says; a trap there would be the safer form [not changed].

**Not on yet:** `non_volatile_as_local`, `elide_lr_stores`, `non_argument_as_local` (each needs this game's audit),
and with them most of what the passes can remove. aw-recomp's instruction fixes (`rlwimi.` / `rldicl.` record forms,
`vupkd3d128`, `mulhd`, `vminsw`, ...) are not carried; ReXGlue's forms at those sites are not yet checked
[UNVERIFIED], and `tools/ppc_tests` was not run.

## Changes to the base that are not Advanced Warfare's own (for the handoff, step 11 of the prompt)

1. `sdk/src/system/runtime.cpp`, `sdk/src/ui/rex_app.cpp`, `app/src/renut_app.h`: `game_data_root` may be a disc
   image; a file is mounted with `DiscImageDevice`. The base only took a folder.
2. `tools/pc_env.bat`: the compiler's and Python's folders from the environment.
3. `tools/run_pc.ps1`: the game's path from `-Game` or `AW_GAME` (the default was the author's Katamari folder).
4. `tools/build_pc.bat` needs `tools\build_glslang.bat` first; `docs/building.md` does not say so.

## The keys: v0.3.0's `.env` lines and the base's

v0.3.0 reads `MW2_*` lines from the launcher's `.env`; the base reads toml keys (1,591 of them defined in this
tree). Nothing reads the old lines yet: the Switch build is R5, and this table is its to-do list. "None" means the
base has no such key and the behaviour is grafted or dropped as the plan says.

| v0.3.0 line | What it does | Base equivalent | The rebased build |
|---|---|---|---|
| `MW2_LOG_FILE`, `MW2_LOG_APPEND`, `MW2_LOG_TIME` | the log's path and form | `log_file` (the SDK numbers its logs) | keeps `sdmc:/aw-nx/aw.log`; the old lines ignored with a log line |
| `MW2_FPS_LIMIT` | frame cap | `frame_cap` ("Off" or a number) | reads the old line |
| `MW2_SHOW_FPS` | the counter | `banjo_show_fps` | reads the old line |
| `MW2_CPU_MHZ`, `MW2_GPU_MHZ`, `MW2_EMC_MHZ`, `MW2_CLOCKS` | sets or reports clocks | none sets clocks; `banjo_gpu_boost` asks `apm` for the official 460.8 MHz handheld profile | ignored with a log line: stock clocks are the target, and the clocks read back go on every report line (to be grafted into the 10-second line) |
| `MW2_CORE3`, `MW2_GUEST_PRIORITY`, `MW2_GUEST_PRIORITIES`, `MW2_HOST_ORDER` | threads and cores | `four_core_mode`, `switch_thread_cores`, `switch_thread_priorities`, `banjo_renut_core_layout` | decided again from this game's own profiles (R8) |
| `MW2_REPORT`, `MW2_REPORT_SECONDS`, `MW2_REPORT_EVERY`, `MW2_HEARTBEAT`, `MW2_POWER_LOG`, `MW2_STUTTERS`, `MW2_PROFILE`, `MW2_WATCH`, `MW2_WATCHDOG` | our reports, profiler and watchdog | Renut's 10-second lines, `app/src/profiler` (`switch_profile_*`), `banjo_stall_watch_seconds` | the base's; per-thread CPU ms and GPU ms a frame must be on the line (the 16.6 ms budget) |
| `MW2_NO_MSAA` | MSAA off | `msaa_level` (1, 2, 4) | reads the old line as `msaa_level = 1` |
| `MW2_NO_SHADOW`, `MW2_POST`, `MW2_LOD_BIAS`, `MW2_SCENE_DYNAMIC`, `MW2_ADAPTIVE`, `MW2_VERTEX_UNIFORMS` | picture-changing options of our renderer | `banjo_renut_dynamic_resolution*`, `disable_shadows`, `resolution_scale` exist; the rest none | ignored at first (stock baseline is the title's own picture); back as named configs |
| `MW2_PIPELINE_CACHE`, `MW2_SHADER_CACHE`, `MW2_ASYNC_PIPELINES` | our Vulkan caches | `banjo_renut_pipeline_cache`, the DKSH cache | ignored: another renderer |
| `MW2_FOV` | field of view | none | graft (`field_of_view.cpp`), reads the old line |
| `MW2_BUTTONS` | button letters | `input_xbox_layout`, the `[input_pN]` tables | reads the old line |
| `MW2_NAME` | the player's name | the SDK's profile (guest sign-in, `gamer_picture_user`) | reads the old line [UNVERIFIED which key] |
| `MW2_BOTS`, `MW2_BOT_SKILL`, `MW2_BOT_TEAMS`, `MW2_UNLOCK_ALL` | bots, unlocks | none | graft (R6), reads the old lines |
| `MW2_NETWORK`, `MW2_SERVER`, `MW2_SERVER_PASSWORD`, `MW2_LIVE`, `MW2_LAN_ACCEPT`, `MW2_NET_LINK` | the online service and relay | none (`guest_network`, `net_offline_sockets` are the SDK's own) | graft with `runtime/online` (R6), reads the old lines |
| `MW2_NO_RECORDING`, `MW2_FAULT_TEST` | diagnostics | none | dropped |

## R2: the PC build and the first runs (2026-11-29)

**The build.** `tools\build_pc.bat` (clang 23, VS 18 Build Tools): `app/out/pc/renut.exe` (64.7 MB),
`rexruntime.dll`, `rexgpu-xenos.dll`. Three things stood in the way, none of them the game's:

1. `out/glslang/StandAlone/glslangValidator.exe` must exist first (`tools\build_glslang.bat`).
2. **The build without Renut does not link** (`BANJO_RENUT_RENDERER=OFF`, `build_pc.bat`'s default): the frame
   limiter and the profiler overlay call `banjo::display_sync` and `renut::frame_stats`, compiled only by
   `cmake/banjo_renut_gpu.cmake`, and those need plume. Built instead with
   `-DBANJO_RENUT_RENDERER=ON -DKATAMARI_RENUT_HOOKS=OFF`: Renut compiled in, none of its hooks registered (they are at
   Katamari's addresses), and the run uses `--gpu_plugin=xenos --banjo_renderer=emulated`.
3. Renut's XenosRecomp needs Microsoft's DXC binaries (`app/thirdparty/reblue-XenosRecomp/thirdparty/dxc-bin/lib/x64`,
   `bin/x64`), which the base's tree does not carry: copied from github.com/renderbag/dxc-bin (`12395e3`), git-ignored.

**`tools/pointer_fixpoint.py`.** The first run stopped on a virtual function in a gap (below). The tool's first pass
rejected all 52 candidates as "no code": two of them (`0x82240A2C`, `0x825A7744`) lie inside hand-declared leaf
functions, and the generator refused the whole scratch config. Fixed in the tool (candidates inside a declared extent
are left out); then 35 + 1 accepted into `app/overrides.toml`, 15 rejected rightly (`0x827039E4` ...: import thunks,
a record word pair and `mtctr r11; bctr`), fixpoint at pass 3. `built_ptr_scan.py` after: 0 candidates, 35,730
functions registered.

**The run** (`tools/run_pc.ps1 -Visible -Game <Game Disc .iso> -UserData <folder> -Extra "--gpu_plugin=xenos
--banjo_renderer=emulated --renut_dlc_folder=<folder with the Install Disc's two packages>"`):

| Run | How far | Evidence (`out/pc_runs/<name>/<name>.log`, not committed) |
|---|---|---|
| `boot1` | The disc image mounted; both Install Disc packages registered and read in place ("DLC: 2 package(s) read in place ... (nothing unpacked)"); the instruction forms self-check "44534 of 44534 results as expected"; five guest threads; `SetInterruptCallback(820DF010, ...)`; then **"Call to invalid or unregistered function at guest address 0x826578E0"** (lr `826576A0`, a virtual call) | 1.0 s of log |
| `boot2`, after the fixpoint | Past that: 13 guest threads, the audio endpoint opened and "render driver client 0 registered (callback 8266DAD0)", two notification listeners, the fastfile loads begin (`update:\...` paths fail as no update device is mounted; no failure is logged for the disc's own). Then the title calls **`XamLoaderLaunchTitle '\Device\Harddisk0\Partition1\default.xex'` with 1016 bytes of launch data** and the PC host ends ("Execution complete") | 0.5 s after the first guest thread; no frame presented, **no screenshot** |

So the PC run does not reach a picture yet.

**Next blockers, in order:**

1. **The title's relaunch of itself.** 1016 bytes is the 0x3F8-byte launch data aw-recomp's notes describe
   (`XamLoaderGetLaunchData`). The SDK carries a self-relaunch across on the Switch only (`xam_relaunch_self`, port
   205: `relaunch.bin` and the homebrew loader); on the PC `XamLoaderLaunchTitle` terminates. Needed: why the campaign
   relaunches at once (aw-recomp's runtime booted this executable without it [UNVERIFIED which answer differs: the
   sign-in state, the installed packages, a missing file]), and a PC form of the relaunch for the cases that are real
   (the campaign-to-multiplayer hand-over is one).
2. **`update:`**: mount the title update's files (`--update_data_root`) or confirm the title only probes it.
3. The kernel checklist of ultimate-rebase-plan.md: every import on the list exists in the SDK by name (grep of
   `sdk/src/kernel`; `XamBackgroundDownloadSetMode` and the six ducker calls as stubs). Seen at run time so far only:
   `XamVoiceSetMicArrayIdleUsers` logged as a stub four times. None of the seven items is tested yet.
4. `tools/run_pc_verify.ps1`, the CG-13 census and the other censuses need gameplay: not run.
