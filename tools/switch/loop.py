#!/usr/bin/env python3
"""The Switch port's loop: build, run a scenario, measure, compare. docs/switch-dev-loop.md.

    loop.sh pc  <scenario>     the Windows build of the same runtime (seconds to minutes)
    loop.sh emu <scenario>     the NRO in Ryujinx on this PC (minutes; what is Switch-only)
    loop.sh hw  <scenario>     the NRO on the console (the truth for speed)
    loop.sh list               the scenarios
    loop.sh report <run>       a run's figures again; `report <before> <after>` compares two

    --set NAME=value           one more switch for the run (repeatable)
    --label <word>             names the run's folder
    --no-build                 run what was built last
    --bins <folder>            NROs built elsewhere (emu, hw) instead of building
    --baseline <run>           compare with that run; without it, with the saved baseline
    --save-baseline            keep this run as the layer's baseline for the scenario
    --abba --a "N=v ..." --b "N=v ..."   four runs, A B B A, and the verdict

Where things are on a machine is in <work>/loop.json or the environment
(`settings()` below); nothing of a machine's paths is in the repository.
"""
import argparse
import binascii
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import time

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(REPO / "switch" / "dev"))

import renut  # noqa: E402
import report  # noqa: E402
import loop_scenarios as scenarios  # noqa: E402

WINDOWS = os.name == "nt"


def say(*words):
    print(time.strftime("%H:%M:%S"), *words, flush=True)


def settings():
    """Every path and address the loop needs, each with the name that overrides it."""
    work = Path(os.environ.get("SWITCH_LOOP_WORK", Path.home() / "SwitchLoop-work"))
    values = {
        "SWITCH_LOOP_WORK": str(work),
        # The game's files for the Windows build and the emulator: the Game Disc's folder with
        # default.xex and default_mp.xex in it, and the folders its packages are in.
        "AW_GAME_DIR": "",
        "AW_DLC_DIRS": "",
        # The Windows build (docs/building.md, Windows).
        "LLVM_MINGW": "", "CMAKE": "cmake", "NINJA": "ninja",
        # The emulator.
        "RYUJINX": "", "RYUJINX_DOTNET_ROOT": "",
        # The console.
        "NX_HOST": "192.168.1.242",
        "SWITCH_LOOP_LOCKS": str(work / "locks"),
        "SWITCH_LOOP_OWNER": os.environ.get("USERNAME") or os.environ.get("USER") or "loop",
        # The Switch build: the WSL distribution (Windows), the checkout there the loop builds in,
        # and the checkout whose recompiled code and NVK SDK it links (switch/setup.sh made them).
        "SWITCH_LOOP_WSL": "Ubuntu-24.04",
        "SWITCH_LOOP_TREE": "/root/nx/loop/aw-nx",
        "SWITCH_LOOP_BASE": "/root/nx/aw-nx",
        "NVK_SDK": "",
        "DEVKITPRO": "/opt/devkitpro",
        # Which build the Switch layers run: "mw2" (today's runtime: .env and aw.log in
        # sdmc:/aw-nx) or "renut" (a build on renut_nx_ultimate_base: a TOML beside the NRO, logs/).
        "PORT_KIND": "mw2",
        "RENUT_SD": "/switch/aw-nx", "RENUT_NRO": "aw-nx.nro", "RENUT_TOML": "aw-nx.toml",
        "RENUT_BUILT": "",       # the NRO the base's build made
        "RENUT_BASE_TOML": "",   # the package's TOML the run's keys are set in
        "NX_FTP_PORT": "5000",   # sys-ftpd-light
    }
    file = Path(os.environ.get("SWITCH_LOOP_CONFIG", work / "loop.json"))
    if file.is_file():
        values.update(json.loads(file.read_text(encoding="utf-8")))
    for name in values:
        if name in os.environ:
            values[name] = os.environ[name]
    return values


S = settings()
WORK = Path(S["SWITCH_LOOP_WORK"])


def need(name):
    if not S[name]:
        raise SystemExit(f"{name} is not set (in {WORK / 'loop.json'} or the environment); see docs/switch-dev-loop.md")
    return S[name]


# ---- the Linux side: WSL from Windows, the shell itself on Linux


def linux_path(path):
    path = Path(path).resolve()
    if not WINDOWS:
        return str(path)
    return f"/mnt/{path.drive[0].lower()}{path.as_posix()[2:]}"


def linux(command, check=True, timeout=None, capture=False):
    full = (["wsl", "-d", S["SWITCH_LOOP_WSL"], "-u", "root", "--"] if WINDOWS else []) + ["bash", "-lc", command]
    done = subprocess.run(full, timeout=timeout, capture_output=capture, text=True)
    if check and done.returncode:
        raise SystemExit(f"failed ({done.returncode}): {command}\n{(done.stdout or '') + (done.stderr or '')}")
    return done


# ---- builds


def build_pc(program):
    """The Windows build of a title from this checkout; returns its executable."""
    build = WORK / "pc" / f"build-{program}"
    if not (build / "build.ninja").is_file():
        ppc = {"aw": "ppc_aw", "awmp": "ppc_aw_mp", "awmp17": "ppc_aw_mp_tu17"}[program]
        if not (REPO / ppc / "ppc_config.h").is_file():
            raise SystemExit(f"{REPO / ppc} is missing: the recompiled code of {program} (docs/building.md)")
        environment = dict(os.environ, MW2_TITLE=program, MW2_VERSION="tu0")
        subprocess.run([sys.executable, str(REPO / "tools" / "gen_kernel_stubs.py")], cwd=REPO, env=environment,
                       check=True, stdout=subprocess.DEVNULL)
        subprocess.run([S["CMAKE"], "-S", str(REPO), "-B", str(build), "-G", "Ninja",
                        f"-DCMAKE_MAKE_PROGRAM={S['NINJA']}", "-DCMAKE_BUILD_TYPE=Release",
                        f"-DCMAKE_TOOLCHAIN_FILE={REPO / 'cmake' / 'mingw-w64.cmake'}",
                        f"-DLLVM_MINGW={need('LLVM_MINGW')}", f"-DMW2_TITLE={program}", "-DMW2_VERSION=tu6",
                        "-DMW2_PGO=OFF", "-DMW3_RECOMP_ONLY=ON", "-DMW3_LINK_PROBE=ON"],
                       check=True, stdout=subprocess.DEVNULL)
    began = time.monotonic()
    done = subprocess.run([S["CMAKE"], "--build", str(build), "--target", "mw2"], capture_output=True, text=True)
    if done.returncode:
        raise SystemExit("the Windows build failed:\n" + (done.stdout + done.stderr)[-4000:])
    say(f"built {program}.exe in {time.monotonic() - began:.0f} s")
    return build / f"{program}.exe"


def build_switch(programs):
    """The NROs of these titles from this checkout, built with devkitPro; returns their folder."""
    tree, base = S["SWITCH_LOOP_TREE"], S["SWITCH_LOOP_BASE"]
    out = WORK / "nro"
    out.mkdir(parents=True, exist_ok=True)
    began = time.monotonic()
    nvk = S["NVK_SDK"] or f"{base}/out/nvk-sdk"
    script = [
        "set -euo pipefail",
        f"export DEVKITPRO={S['DEVKITPRO']}; export PATH=$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH",
        f"mkdir -p {tree}/out",
        # The sources only: the recompiled code and its library are the base checkout's.
        f"rsync -a --delete --exclude .git --exclude '/ppc*' --exclude /out --exclude /XenonRecomp --exclude /aw"
        f" --exclude '*.nro' --exclude '*.elf' --exclude '*.o' --exclude /switch/dev/nxdev/build"
        f" {shlex.quote(linux_path(REPO))}/ {tree}/",
        f"for d in ppc_aw ppc_aw_mp ppc_aw_mp_tu17 XenonRecomp; do [ -e {base}/$d ] && ln -sfn {base}/$d {tree}/$d;"
        f" done; true",
        f"find {tree}/switch {tree}/tools/switch -name '*.sh' -o -name '*.cmake' -o -name CMakeLists.txt"
        f" | xargs -r dos2unix -q 2>/dev/null || true",
        f"[ -f {tree}/switch/dev/nxdev/nxdev.nro ] && [ {tree}/switch/dev/nxdev/nxdev.nro -nt"
        f" {tree}/switch/dev/nxdev/source/main.c ] || make -s -C {tree}/switch/dev/nxdev",
        f"cp {tree}/switch/dev/nxdev/nxdev.nro {shlex.quote(linux_path(out))}/",
    ]
    for program in programs:
        build = f"{tree}/out/switch-{program}"
        script += [
            f"[ -f {build}/build.ninja ] || cmake -S {tree}/switch -B {build} -G Ninja -DCMAKE_BUILD_TYPE=Release"
            f" -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake -DAW_NX_TITLE={program} -DAW_NX_MESA_SDK={nvk}"
            f" -DAW_NX_PPC_LIBRARY={base}/out/switch-ppc-{program}/libppc_{program}.a > {build}.configure.log 2>&1"
            f" || {{ tail -30 {build}.configure.log; exit 1; }}",
            f"ninja -C {build} > {build}.build.log 2>&1 || {{ grep -E 'error|FAILED' -A8 {build}.build.log | head -60;"
            f" exit 1; }}",
            f"cp {build}/{program}.nro {build}/{program}.elf {shlex.quote(linux_path(out))}/",
        ]
    # As a file: wsl.exe does not pass a command of several lines whole.
    file = out / "build.sh"
    file.write_text("\n".join(script) + "\n", encoding="utf-8", newline="\n")
    linux(f"bash {shlex.quote(linux_path(file))}")
    say(f"built {', '.join(programs)} for the Switch in {time.monotonic() - began:.0f} s")
    return out


# ---- a run's folder, its switches and its report


def run_folder(layer, scenario, label):
    name = time.strftime("%Y%m%d-%H%M%S") + (f"-{label}" if label else "")
    folder = WORK / "runs" / layer / scenario.name / name
    folder.mkdir(parents=True)
    return folder


def env_file(values):
    return "".join(f"{name}={value}\n" for name, value in values.items())


def pictures_of(folder, frames, scenario, layer):
    """The game's own frames through tools/visualqa's checks; a few kept as JPEGs, the rest removed."""
    files = sorted(frames.glob("*.pnm")) if frames.is_dir() else []
    if not files:
        return None
    try:
        sys.path.insert(0, str(REPO / "tools" / "visualqa"))
        import cv2
        import gamelog
        import visualqa
    except ImportError as missing:
        say(f"the frames were not checked: {missing} (pip install --user numpy opencv-python)")
        return None
    log = gamelog.read(folder / "game.log") if (folder / "game.log").is_file() else None
    _, play_from = scenario.timing(layer)
    checked = visualqa.examine([(frames, 0.0)], folder / "visualqa", log=log, mask="hud", play_from=play_from,
                               combat_from=scenario.combat_from)
    visualqa.write_report(checked, folder / "visualqa", f"{layer}/{scenario.name}")
    shots = folder / "shots"
    shots.mkdir(exist_ok=True)
    for file in files[::max(1, len(files) // 8)]:
        picture = cv2.imread(str(file))
        if picture is not None:
            cv2.imwrite(str(shots / (file.stem + ".jpg")), picture, [cv2.IMWRITE_JPEG_QUALITY, 85])
    shutil.rmtree(frames)
    return checked


def finish(folder, layer, scenario, label, arguments, variant=None):
    """Reads a run's log and frames, writes its report; returns the run."""
    log = folder / "game.log"
    window = scenario.window(layer)
    if S["PORT_KIND"] == "renut" and layer != "pc":
        main, profile = renut_logs(folder)
        run = renut.run(main.read_text(encoding="utf-8", errors="replace") if main else "",
                        profile.read_text(encoding="utf-8", errors="replace") if profile else "",
                        window=window, path=str(main or folder), layer=layer, scenario=scenario.name, label=label)
    elif not log.is_file():
        run = report.Run(path=str(log), layer=layer, scenario=scenario.name, label=label)
        run.faults.append("no log: the game wrote none (it did not start, or the log was not fetched)")
    else:
        text = log.read_text(encoding="utf-8", errors="replace")
        level = re.search(r"^\s*([\d.]+) \[.*?" + scenario.reached, text, re.M) if scenario.reached else None
        # In play, by the game's own word, after the level was loaded.
        plays = [float(at) for at in re.findall(r"stutters: in play at ([\d.]+) s", text)]
        first = min((at for at in plays if at > float(level.group(1))), default=None) if level else None
        if scenario.after_play and first is not None:
            # A mode that ends by itself (Exo Zombies: a player who only walks is down in under a
            # minute): the measured part is counted from play, not back from the end.
            window = (first + scenario.after_play[0], first + scenario.after_play[1])
        run = report.read(log, window=window, layer=layer, scenario=scenario.name, label=label)
        if scenario.reached and not level:
            run.faults.append(f"not reached: the log has no \"{scenario.reached}\": the run did not get to"
                              f" {scenario.what}, and what was measured is a menu")
        elif level and (first is None or first > window[0]):
            run.faults.append(f"too early: the level was loaded at {float(level.group(1)):.0f} s and in play "
                              + (f"from {first:.0f} s" if first else "never")
                              + f", after the measured part began ({window[0]:.0f} s): the scenario needs more seconds")
    checked = pictures_of(folder, folder / "frames", scenario, layer)
    if checked:
        for finding in checked["findings"]:
            if finding["severity"] == "FAIL" and finding["check"] not in ("unfinished", "stall", "pacing", "driver") \
                    and window[0] <= finding["seconds"] <= window[1]:
                run.faults.append(f"picture: {finding['check']} at {finding['seconds']:.0f} s: {finding['text']}")
    if layer == "hw" and run.stock is None and not run.faults:
        run.faults.append("not stock: the log names no clocks, so the run cannot be called stock")
    report.save(run, folder)
    print(report.text_of(run), flush=True)
    return run


def baseline_of(layer, scenario):
    return WORK / "baselines" / f"{layer}-{scenario.name}"


def against_baseline(run, folder, layer, scenario, arguments):
    chosen = Path(arguments.baseline) if arguments.baseline else baseline_of(layer, scenario)
    if arguments.save_baseline:
        if run.faults:
            say("not kept as the baseline: the run has faults")
        else:
            kept = baseline_of(layer, scenario)
            kept.mkdir(parents=True, exist_ok=True)
            for name in ("report.json", "report.txt", "game.log"):
                if (folder / name).is_file():
                    shutil.copy(folder / name, kept / name)
            say(f"baseline kept: {kept}")
        return
    if not (chosen / "report.json").is_file() and not chosen.is_file():
        say(f"no baseline to compare with ({chosen}); --save-baseline keeps this run as one")
        return
    text, _ = report.compare([report.load(str(chosen))], [run], ("baseline", "this run"))
    print(text, flush=True)
    (folder / "compare.txt").write_text(text + "\n", encoding="utf-8")


# ---- the Windows build


def run_pc(scenario, arguments, extra, label):
    exe = WORK / "pc" / f"build-{scenario.program}" / f"{scenario.program}.exe"
    if not arguments.no_build:
        exe = build_pc(scenario.program)
    game = Path(need("AW_GAME_DIR"))
    folder = run_folder("pc", scenario, label)
    seconds, play_from = scenario.timing("pc")
    values = scenario.switches("pc")
    values.update({
        "MW2_LOG_FILE": str(folder / "game.log"), "MW2_WINDOW": "0", "MW2_NO_AUDIO": "1", "MW2_MOUSE": "0",
        "MW2_DUMP_FRAMES": str(folder / "frames"), "MW2_DUMP_FRAME_EVERY": "30",
        "MW2_DUMP_FRAMES_AFTER_SECONDS": str(int(play_from)),
    })
    if S["AW_DLC_DIRS"]:
        values["MW2_DLC_DIR"] = S["AW_DLC_DIRS"]
    if scenario.launch_data:
        values["MW2_LAUNCH_DATA"] = binascii.hexlify(scenario.launch_data).decode()
    values.update(extra)
    (folder / "frames").mkdir()
    (folder / "switches.env").write_text(env_file(values), encoding="utf-8")
    home = WORK / "pc" / "home"   # the saves and caches of the loop's runs, apart from a player's
    home.mkdir(parents=True, exist_ok=True)
    say(f"pc/{scenario.name}: {scenario.what} ({seconds} s) -> {folder}")
    began = time.monotonic()
    with open(folder / "game.out", "wb") as out:
        try:
            subprocess.run([str(exe), str(game / scenario.executable), str(game)], env=dict(os.environ, **values),
                           cwd=home, stdout=out, stderr=subprocess.STDOUT, timeout=seconds + 240, check=False)
        except subprocess.TimeoutExpired:
            say("the game did not end by itself and was stopped")
    say(f"ran in {time.monotonic() - began:.0f} s")
    return folder


# ---- the emulator


def emulator_card():
    """The emulator's SD card, with the game's folders linked in; returns sdmc:/aw-nx there."""
    home = WORK / "emu" / "data" / "sdcard" / "aw-nx"
    (home / "bin").mkdir(parents=True, exist_ok=True)
    (home / "dlc").mkdir(exist_ok=True)
    links = [(home / "game", Path(need("AW_GAME_DIR")))]
    for index, folder in enumerate(filter(None, S["AW_DLC_DIRS"].split(";"))):
        links.append((home / "dlc" / f"pc{index}", Path(folder)))
    for link, target in links:
        if link.exists():
            continue
        if WINDOWS:
            subprocess.run(["cmd", "/c", "mklink", "/J", str(link), str(target)], check=True, stdout=subprocess.DEVNULL)
        else:
            link.symlink_to(target, target_is_directory=True)
    return home


def run_emu(scenario, arguments, extra, label):
    bins = Path(arguments.bins) if arguments.bins else (WORK / "nro")
    if not arguments.no_build and not arguments.bins:
        bins = build_switch([scenario.program])
    home = emulator_card()
    nro = home / "bin" / f"{scenario.program}.nro"
    shutil.copy(bins / f"{scenario.program}.nro", nro)
    folder = run_folder("emu", scenario, label)
    seconds, play_from = scenario.timing("emu")
    values = scenario.switches("emu")
    values.update({
        "MW2_LOG_FILE": "sdmc:/aw-nx/aw.log", "MW2_HEARTBEAT": "2000", "MW2_CLOCKS": "0",
        # The emulator hands a program none of its own faults, and the runtime commits what the
        # guest touches outside its heap by one: those parts are committed at the start instead.
        "MW2_COMMIT": os.environ.get("SWITCH_LOOP_EMU_COMMIT", "70000000-80000000"),
        "MW2_PIPELINE_CACHE": "sdmc:/aw-nx/cache_loop/pipeline.vkcache",
        "MW2_SHADER_CACHE": "sdmc:/aw-nx/cache_loop/shaders.bin",
    })
    # The game's own frames, when asked (SWITCH_LOOP_EMU_FRAMES=1): the emulator's shader translator
    # does not follow NVK's bindless textures, and what today's renderer draws there is black.
    if os.environ.get("SWITCH_LOOP_EMU_FRAMES") == "1":
        values.update({"MW2_DUMP_FRAMES": "sdmc:/aw-nx/frames", "MW2_DUMP_FRAME_EVERY": "60",
                       "MW2_DUMP_FRAMES_AFTER_SECONDS": str(int(play_from))})
    values.update(extra)
    (home / ".env").write_text(env_file(values), encoding="utf-8", newline="\n")
    (folder / "switches.env").write_text(env_file(values), encoding="utf-8")
    (home / "cache_loop").mkdir(exist_ok=True)
    shutil.rmtree(home / "frames", ignore_errors=True)
    (home / "frames").mkdir()
    for old in ("aw.log", "exit.txt", "crash.txt", "launchdata.bin"):
        (home / old).unlink(missing_ok=True)
    if scenario.launch_data:
        (home / "launchdata.bin").write_bytes(scenario.launch_data)
    environment = dict(os.environ)
    if S["RYUJINX_DOTNET_ROOT"]:
        environment["DOTNET_ROOT"] = S["RYUJINX_DOTNET_ROOT"]
    say(f"emu/{scenario.name}: {scenario.what} ({seconds} s of the game's clock) -> {folder}")
    began = time.monotonic()
    log = home / "aw.log"
    # The emulated processor is slower than the console's at this game and its clock is the
    # game's: the run is over when the game says so, however long that takes here.
    limit = float(os.environ.get("SWITCH_LOOP_EMU_LIMIT", seconds * 12 + 600))
    with open(folder / "ryujinx.log", "wb") as out:
        emulator = subprocess.Popen([need("RYUJINX"), "-r", str(WORK / "emu" / "data"), str(nro)], env=environment,
                                    stdout=out, stderr=subprocess.STDOUT)
        try:
            ended = "the time allowed ran out"
            size, still = -1, time.monotonic()
            while time.monotonic() - began < limit:
                time.sleep(5)
                if emulator.poll() is not None:
                    ended = f"the emulator ended ({emulator.returncode})"
                    break
                text = log.read_text(encoding="utf-8", errors="replace") if log.is_file() else ""
                if "report: shaders compiled before play" in text or (home / "exit.txt").is_file() \
                        or (home / "crash.txt").is_file():
                    ended = "the game ended"
                    time.sleep(5)   # its last lines
                    break
                if len(text) != size:
                    size, still = len(text), time.monotonic()
                elif time.monotonic() - still > 300:
                    ended = "the log stood still for five minutes"
                    break
        finally:
            if emulator.poll() is None:
                emulator.kill()
                emulator.wait()
    say(f"{ended}; ran in {time.monotonic() - began:.0f} s")
    for name in ("aw.log", "exit.txt", "crash.txt"):
        if (home / name).is_file():
            shutil.copy(home / name, folder / ("game.log" if name == "aw.log" else name))
    if (home / "frames").is_dir():
        shutil.move(str(home / "frames"), str(folder / "frames"))
    return folder


# ---- the console


class Lock:
    """The console's lock, as the phones' (docs/visualqa.md): a folder, its owner in owner.txt."""

    def __init__(self):
        self.folder = Path(S["SWITCH_LOOP_LOCKS"]) / "switch.lock"

    def __enter__(self):
        waited = 0
        while True:
            try:
                self.folder.mkdir(parents=True)
                break
            except FileExistsError:
                owner = self.folder / "owner.txt"
                if waited % 120 == 0:
                    say(f"the console is taken ({owner.read_text().strip() if owner.is_file() else '?'}); waiting")
                time.sleep(10)
                waited += 10
        (self.folder / "owner.txt").write_text(f"{S['SWITCH_LOOP_OWNER']} {time.strftime('%Y-%m-%d %H:%M:%S')}\n")
        return self

    def __exit__(self, *_):
        shutil.rmtree(self.folder, ignore_errors=True)


def console_tools():
    """switch/dev's tools, told where nxlink and nxdev.nro are on this machine."""
    os.environ["NX_HOST"] = S["NX_HOST"]
    nxdev_nro = WORK / "nro" / "nxdev.nro"
    if WINDOWS:
        os.environ["NXLINK"] = f"wsl -d {S['SWITCH_LOOP_WSL']} -u root -- {S['DEVKITPRO']}/tools/bin/nxlink"
        os.environ["NXDEV_NRO"] = linux_path(nxdev_nro)
    else:
        os.environ["NXDEV_NRO"] = str(nxdev_nro)
    os.environ.setdefault("NX_SHOTS", str(WORK / "runs" / "hw" / "recover"))
    Path(os.environ["NX_SHOTS"]).mkdir(parents=True, exist_ok=True)
    import bot
    import nxdev
    import recover
    return bot, nxdev, recover


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def fetch(nx, remote, local):
    try:
        nx.get(remote, str(local))
        return True
    except (RuntimeError, OSError):
        return False


def run_hw(scenario, arguments, extra, label):
    bins = Path(arguments.bins) if arguments.bins else (WORK / "nro")
    if not arguments.no_build and not arguments.bins:
        bins = build_switch([scenario.program])
    elif not (WORK / "nro" / "nxdev.nro").is_file():
        build_switch([])
    bot, nxdev, recover = console_tools()
    host = S["NX_HOST"]
    folder = run_folder("hw", scenario, label)
    seconds, _ = scenario.timing("hw")
    values = scenario.switches("hw")
    values.update({
        "MW2_LOG_FILE": "sdmc:/aw-nx/aw.log", "MW2_HEARTBEAT": "2000", "MW2_POWER_LOG": "5",
        # The clocks are never asked for: the system's own, read back from the log.
        "MW2_CLOCKS": "0",
        "MW2_PIPELINE_CACHE": "sdmc:/aw-nx/cache_loop/pipeline.vkcache",
        "MW2_SHADER_CACHE": "sdmc:/aw-nx/cache_loop/shaders.bin",
    })
    values.update(extra)
    (folder / "switches.env").write_text(env_file(values), encoding="utf-8")
    env_local = folder / "run.env"
    env_local.write_text(env_file(values), encoding="utf-8", newline="\n")
    say(f"hw/{scenario.name}: {scenario.what} ({seconds} s) on {host} -> {folder}")
    began = time.monotonic()
    with Lock():
        if not recover.recover():
            raise SystemExit("the console's file server (nxdev) could not be brought up; see " + os.environ["NX_SHOTS"])
        nx = nxdev.NxDev(host)
        info = nx.until_end("INFO")
        nx.until_end("NOSLEEP")
        (folder / "console.txt").write_text("\n".join(info) + "\n", encoding="utf-8")
        # The program, when it is not the one there: its hash lies beside it on the card.
        local = bins / f"{scenario.program}.nro"
        remote = f"sdmc:/aw-nx/bin/{scenario.program}.nro"
        digest = sha256(local)
        mark = folder / "pushed.sha256"
        there = fetch(nx, remote + ".sha256", mark) and mark.read_text().strip() == digest
        if not there:
            nx.put(str(local), remote)
            mark.write_text(digest + "\n", newline="\n")
            nx.put(str(mark), remote + ".sha256", quiet=True)
        else:
            say(f"{scenario.program}.nro is already on the card")
        # The player's settings are in .env: kept, and put back after the run.
        kept = folder / "player.env"
        had = fetch(nx, "sdmc:/aw-nx/.env", kept)
        nx.put(str(env_local), "sdmc:/aw-nx/.env", quiet=True)
        for old in ("aw.log", "exit.txt", "crash.txt", "launchdata.bin"):
            nx.simple(f"DEL sdmc:/aw-nx/{old}")
        if scenario.launch_data:
            data = folder / "launchdata.bin"
            data.write_bytes(scenario.launch_data)
            nx.put(str(data), "sdmc:/aw-nx/launchdata.bin", quiet=True)
        say("deployed in", f"{time.monotonic() - began:.0f} s;", nx.simple(f"LAUNCH {remote}"))
        nx.s.close()
        started = time.monotonic()
        shots = folder / "shots"
        shots.mkdir()
        pad = bot.Bot(host)
        screen = recover.Screen(pad)
        ended = "the time allowed ran out"
        # A screenshot stops the game for a quarter of a second: none in the measured part.
        quiet = scenario.window("hw")[0] - 8   # the last picture, a few seconds before the measured part
        next_shot = 20.0
        # The game ends itself at its run length; the system then shows "The software was closed
        # because an error occurred" (not the Homebrew Menu), which recover gets past. So the wait
        # is the run and a little more, and the Homebrew Menu any earlier is a game that stopped.
        while time.monotonic() - started < seconds + 15:
            time.sleep(1)
            at = time.monotonic() - started
            if at < next_shot or quiet + 3 < at < seconds + 3:
                continue
            next_shot = at + (20.0 if at < quiet - 20 else 5.0 if at > seconds else max(1.0, quiet - at))
            try:
                picture = screen.grab()
            except Exception as failed:   # a screenshot can time out under load
                say(f"no screenshot at {at:.0f} s: {failed}")
                pad.close()
                pad = bot.Bot(host)
                screen = recover.Screen(pad)
                continue
            picture.save(shots / f"t{int(at):04d}.jpg", quality=85)
            if at > 30 and screen.is_hbmenu(picture):
                ended = "the Homebrew Menu is back"
                break
        else:
            ended = "the run's time is over"
        pad.close()
        say(f"{ended}, {time.monotonic() - started:.0f} s after the start")
        ok = recover.recover()
        if ok:
            nx = nxdev.NxDev(host)
            for name in ("aw.log", "exit.txt", "crash.txt", "profile.txt"):
                fetch(nx, f"sdmc:/aw-nx/{name}", folder / ("game.log" if name == "aw.log" else name))
            if had:
                nx.put(str(kept), "sdmc:/aw-nx/.env", quiet=True)
            else:
                nx.simple("DEL sdmc:/aw-nx/.env")
            nx.simple("DEL sdmc:/aw-nx/launchdata.bin")
            nx.close()
        else:
            say("nxdev did not come back: the log was not fetched and the player's .env is still in " + str(kept))
    say(f"the whole turn took {time.monotonic() - began:.0f} s")
    return folder


# ---- a build on renut_nx_ultimate_base (PORT_KIND=renut): its TOML beside the NRO, its logs

REX_LOGS = ("rex_profile.log", "banjo_profiler.log", "rex_stderr.log", "rex_crash.log")


def typed(text):
    """A --set value as TOML takes it: true, false and numbers as they are, the rest a string."""
    if text in ("true", "false"):
        return text == "true"
    for kind in (int, float):
        try:
            return kind(text)
        except ValueError:
            pass
    return text


def renut_settings(scenario, layer, extra, folder):
    keys = {"input_script": renut.input_script(scenario.switches(layer)["MW2_INPUT_SCRIPT"]),
            # The "[renut]" line (frames, the render thread's and the chip's time a frame) is an
            # info line; --set log_level=warn measures without it, from rex_profile.log alone.
            "log_level": "info", "log_file_writer": True}
    if layer == "emu":
        # The emulator hangs with the stall watchdog (the base's tools/make_emu_toml.py); the
        # game's own pictures every 15 s stand in for screenshots.
        keys.update({"banjo_stall_watch_seconds": 0, "nfsmw_captura_cada_s": 15, "nfsmw_captura_max": 60})
    keys.update({name: typed(value) for name, value in extra.items()})
    text = renut.settings_file(Path(need("RENUT_BASE_TOML")).read_text(encoding="utf-8"), keys)
    (folder / "settings.toml").write_text(text, encoding="utf-8", newline="\n")
    return text


def renut_logs(folder):
    """The main log (the newest in logs/, not rex's) and rex_profile.log, as fetched into the run's folder."""
    logs = [file for file in (folder / "logs").glob("*.log")] if (folder / "logs").is_dir() else []
    main = max(logs, key=lambda file: file.stat().st_mtime, default=None)
    profile = next((file for file in (folder / "logs" / "rex" / "rex_profile.log", folder / "rex_profile.log")
                    if file.is_file()), None)
    return main, profile


def run_emu_renut(scenario, arguments, extra, label):
    built = Path(arguments.bins) / S["RENUT_NRO"] if arguments.bins else Path(need("RENUT_BUILT"))
    card = WORK / "emu" / "data" / "sdcard"
    home = card / S["RENUT_SD"].strip("/")
    home.mkdir(parents=True, exist_ok=True)
    folder = run_folder("emu", scenario, label)
    seconds, _ = scenario.timing("emu")
    shutil.copy(built, home / S["RENUT_NRO"])
    settings = home / S["RENUT_TOML"]
    kept = settings.read_bytes() if settings.is_file() else None
    settings.write_text(renut_settings(scenario, "emu", extra, folder), encoding="utf-8", newline="\n")
    # Without argv (the emulator gives none) rex's logs land in the folder above the NRO's.
    above = home.parent
    shutil.rmtree(home / "logs", ignore_errors=True)
    for name in REX_LOGS:
        (above / name).unlink(missing_ok=True)
    environment = dict(os.environ)
    if S["RYUJINX_DOTNET_ROOT"]:
        environment["DOTNET_ROOT"] = S["RYUJINX_DOTNET_ROOT"]
    say(f"emu/{scenario.name} (renut): {scenario.what} ({seconds} s) -> {folder}")
    began = time.time()
    with open(folder / "ryujinx.log", "wb") as out:
        emulator = subprocess.Popen([need("RYUJINX"), "-r", str(WORK / "emu" / "data"), str(home / S["RENUT_NRO"])],
                                    env=environment, stdout=out, stderr=subprocess.STDOUT)
        try:
            emulator.wait(timeout=seconds)   # the base has no run length of its own: the time is the run
        except subprocess.TimeoutExpired:
            emulator.kill()
            emulator.wait()
    if kept is None:
        settings.unlink(missing_ok=True)
    else:
        settings.write_bytes(kept)
    if (home / "logs").is_dir():
        shutil.copytree(home / "logs", folder / "logs")
    for name in REX_LOGS:
        if (above / name).is_file():
            shutil.copy(above / name, folder / name)
    shots = folder / "shots"
    shots.mkdir()
    for picture in home.rglob("*.png"):
        if picture.stat().st_mtime >= began:
            shutil.move(str(picture), str(shots / picture.name))
    return folder


def ftp_card():
    """sys-ftpd-light on the console (TCP 5000, anonymous), or None: files while a game runs."""
    from ftplib import FTP
    try:
        ftp = FTP()
        ftp.connect(S["NX_HOST"], int(S["NX_FTP_PORT"]), timeout=5)
        ftp.login()
        return ftp
    except OSError:
        return None


def ftp_get_tree(ftp, remote, local, deeper=("rex",)):
    """A folder of the card's files, and those of the folders named in `deeper` one level down."""
    from ftplib import error_perm
    local.mkdir(parents=True, exist_ok=True)
    try:
        names = ftp.nlst(remote)
    except error_perm:
        return
    for name in names:
        path = name if name.startswith("/") else f"{remote}/{name}"
        leaf = path.rsplit("/", 1)[-1]
        try:
            with open(local / leaf, "wb") as out:
                ftp.retrbinary(f"RETR {path}", out.write)
        except error_perm:   # a folder
            (local / leaf).unlink(missing_ok=True)
            if leaf in deeper:
                ftp_get_tree(ftp, path, local / leaf, deeper=())


def run_hw_renut(scenario, arguments, extra, label):
    built = Path(arguments.bins) / S["RENUT_NRO"] if arguments.bins else Path(need("RENUT_BUILT"))
    if not (WORK / "nro" / "nxdev.nro").is_file():
        build_switch([])
    bot, nxdev, recover = console_tools()
    host, home = S["NX_HOST"], S["RENUT_SD"].rstrip("/")
    sd = "sdmc:" + home
    folder = run_folder("hw", scenario, label)
    seconds, _ = scenario.timing("hw")
    text = renut_settings(scenario, "hw", extra, folder)
    say(f"hw/{scenario.name} (renut): {scenario.what} ({seconds} s) on {host} -> {folder}")
    began = time.monotonic()
    with Lock():
        if not recover.recover():
            raise SystemExit("the console's file server (nxdev) could not be brought up; see " + os.environ["NX_SHOTS"])
        nx = nxdev.NxDev(host)
        nx.until_end("NOSLEEP")
        (folder / "console.txt").write_text("\n".join(nx.until_end("INFO")) + "\n", encoding="utf-8")
        digest = sha256(built)
        mark = folder / "pushed.sha256"
        remote = f"{sd}/{S['RENUT_NRO']}"
        if not (fetch(nx, remote + ".sha256", mark) and mark.read_text().strip() == digest):
            nx.put(str(built), remote)
            mark.write_text(digest + "\n", newline="\n")
            nx.put(str(mark), remote + ".sha256", quiet=True)
        kept = folder / "player.toml"
        had = fetch(nx, f"{sd}/{S['RENUT_TOML']}", kept)
        nx.put(str(folder / "settings.toml"), f"{sd}/{S['RENUT_TOML']}", quiet=True)
        nx.simple(f"DEL {sd}/logs")
        say("deployed in", f"{time.monotonic() - began:.0f} s;", nx.simple(f"LAUNCH {remote} {remote}"))
        nx.s.close()
        # A picture a few seconds before the measured part: what the window was measured in.
        before = max(0, scenario.window("hw")[0] - 8)
        time.sleep(before)
        pad = bot.Bot(host)
        recover.Screen(pad).grab().save(folder / "play.jpg", quality=85)
        pad.close()
        time.sleep(seconds - before)
        # The base has no run length of its own: the game is closed from the HOME menu, which
        # recover does on its way back to nxdev; with sys-ftpd-light the logs come while it runs.
        ftp = ftp_card()
        if ftp:
            ftp_get_tree(ftp, f"{home}/logs", folder / "logs")
            ftp.quit()
        pad = bot.Bot(host)
        recover.Screen(pad).grab().save(folder / "end.jpg", quality=85)
        pad.close()
        if recover.recover():
            nx = nxdev.NxDev(host)
            if not ftp:
                for name in nx.until_end(f"LIST {sd}/logs"):
                    parts = name.split(None, 2)
                    if len(parts) == 3 and parts[0] == "f":
                        (folder / "logs").mkdir(exist_ok=True)
                        fetch(nx, f"{sd}/logs/{parts[2]}", folder / "logs" / parts[2])
                for name in REX_LOGS:
                    (folder / "logs" / "rex").mkdir(parents=True, exist_ok=True)
                    fetch(nx, f"{sd}/logs/rex/{name}", folder / "logs" / "rex" / name)
            if had:
                nx.put(str(kept), f"{sd}/{S['RENUT_TOML']}", quiet=True)
            nx.close()
        else:
            say("nxdev did not come back: the player's settings file is still in " + str(kept))
    say(f"the whole turn took {time.monotonic() - began:.0f} s")
    return folder


RUNNERS = {"pc": run_pc, "emu": run_emu, "hw": run_hw}
if S["PORT_KIND"] == "renut":
    # The Windows layer stays today's runtime's (gameplay logic); the Switch layers run the base's build.
    RUNNERS.update({"emu": run_emu_renut, "hw": run_hw_renut})


def pairs(text):
    values = {}
    for item in shlex.split(text or ""):
        name, _, value = item.partition("=")
        values[name] = value
    return values


def command_run(arguments):
    scenario = scenarios.named(arguments.scenario)
    if S["PORT_KIND"] == "renut" and arguments.layer != "pc":
        scenario = scenario.for_base()   # no console script there: the menus and the level's prompts by the pad
    layer = arguments.layer
    extra = {}
    for item in arguments.set or []:
        extra.update(pairs(item))
    if not arguments.abba:
        folder = RUNNERS[layer](scenario, arguments, extra, arguments.label)
        run = finish(folder, layer, scenario, arguments.label, arguments)
        against_baseline(run, folder, layer, scenario, arguments)
        say(f"report: {folder / 'report.txt'}")
        return 1 if run.faults else 0
    sides = {"A": dict(extra, **pairs(arguments.a)), "B": dict(extra, **pairs(arguments.b))}
    runs = {"A": [], "B": []}
    for index, side in enumerate("ABBA"):
        folder = RUNNERS[layer](scenario, arguments, sides[side], f"{arguments.label or 'abba'}-{index + 1}{side}")
        runs[side].append(finish(folder, layer, scenario, side, arguments))
        arguments.no_build = True
    text, verdict = report.compare(runs["A"], runs["B"], (f"A ({arguments.a or 'as built'})", f"B ({arguments.b})"))
    print(text, flush=True)
    out = WORK / "runs" / layer / scenario.name / (time.strftime("%Y%m%d-%H%M%S") + "-abba.txt")
    out.write_text(text + "\n", encoding="utf-8")
    say(f"report: {out}")
    return 0 if verdict != "not a measurement" else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("layer", choices=["pc", "emu", "hw", "list", "report"])
    parser.add_argument("scenario", nargs="?")
    parser.add_argument("other", nargs="?")
    parser.add_argument("--set", action="append")
    parser.add_argument("--label", default="")
    parser.add_argument("--no-build", action="store_true")
    parser.add_argument("--bins")
    parser.add_argument("--baseline")
    parser.add_argument("--save-baseline", action="store_true")
    parser.add_argument("--abba", action="store_true")
    parser.add_argument("--a", default="")
    parser.add_argument("--b", default="")
    arguments = parser.parse_args()
    if arguments.layer == "list":
        for scenario in scenarios.SCENARIOS:
            print(f"{scenario.name:10s} {scenario.program:7s} {scenario.seconds:4d} s  {scenario.what}")
        return 0
    if arguments.layer == "report":
        if not arguments.scenario:
            parser.error("report <run> [<other run>]")
        if arguments.other:
            print(report.compare([report.load(arguments.scenario)], [report.load(arguments.other)],
                                 ("before", "after"))[0])
        else:
            print(report.text_of(report.load(arguments.scenario)))
        return 0
    if not arguments.scenario:
        parser.error("which scenario? `loop.sh list` names them")
    return command_run(arguments)


if __name__ == "__main__":
    sys.exit(main())
