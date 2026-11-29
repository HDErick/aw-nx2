"""What a run's log says, as numbers, and two runs (or an ABBA of four) against each other.

The figures are the game's own (`MW2_REPORT=1`, `MW2_REPORT_SECONDS=1`): the
frames of each second of play, a frame's time on the graphics chip and on the
renderer's thread, the threads' processor time, the memory, and on the
console the clocks the run had (`clocks:` at the start and every `power:`
line after it). A console run that was not at the stock clocks is refused as
a measurement.
"""
from dataclasses import dataclass, field, asdict
import json
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "visualqa"))
import gamelog  # noqa: E402  (tools/visualqa/gamelog.py)

_SECOND = re.compile(
    r"report: second (\d+): (\d+) frames, (\d+) on time, the longest (\d+) ms; a frame: the graphics chip ([\d.]+) ms,"
    r" the renderer's thread ([\d.]+) ms \(([\d.]+) waiting for the chip, ([\d.]+) reading textures, ([\d.]+) compiling\)"
    r"(?:; the scene at (\d+)% of its width)?.*?; ([\d.]+) draws")
_CLOCKS = re.compile(r"clocks: CPU ([\d.]+) -> ([\d.]+) MHz, GPU ([\d.]+) -> ([\d.]+) MHz, memory ([\d.]+) -> ([\d.]+) MHz"
                     r" \((handheld|docked), ([^)]*)\)")
_POWER = re.compile(r"power: SoC (-?\d+) C, board (-?\d+) C, battery (\d+)%, ([^;]*); CPU ([\d.]+), GPU ([\d.]+),"
                    r" memory ([\d.]+) MHz")
_AVERAGE = re.compile(r"report: in play, ([\d.]+) frames a second on average; the longest frame took (\d+) ms")
_SPREAD = re.compile(r"report: frame times: (.*)")
_RENDERER = re.compile(r"report: in play, the renderer's thread was at work (\d+)% of the time: (\d+)% waiting for the"
                       r" graphics chip")
_CHIP = re.compile(r"report: in play, the graphics chip was at work (\d+)% of the time, ([\d.]+) ms a frame")
_THREADS = re.compile(r"report: in play, the game's threads in % of one processor thread: (.*)")
_PROCESSOR = re.compile(r"report: in play, the processor's (\d+) threads were (\d+)% busy")
_MEMORY = re.compile(r"report: memory: (.*)")
_COMPILED = re.compile(r"report: compiled at a draw: (\d+) shaders in (\d+) ms")
_CORES = re.compile(r"switch: the process may run on cores (0x[0-9A-Fa-f]+)")
_TITLE = re.compile(r"--- MW2 recompilation runtime \((.*)\) ---")
_HEAP = re.compile(r"heartbeat \d+: .*?(\d+) MB of the heap free")
_DEVICE = re.compile(r"vulkan: (.*\(.*\))\s*$")

# The console's own rates, in MHz (docs/switch-dev-loop.md, "Stock clocks"): the processor never
# above 1020; the graphics chip 307.2 in the hand, 460.8 there with the system's own performance
# configuration, 768 docked; the memory 1331.2 in the hand and 1600 docked or with that configuration.
STOCK_CPU = 1020.0
STOCK_GPU = {"handheld": (307.2, 384.0, 460.8), "docked": (768.0,)}
STOCK_MEMORY = 1600.0
BUDGET_MS = 1000.0 / 60


@dataclass
class Second:
    second: int
    frames: int
    on_time: int
    longest_ms: int
    chip_ms: float
    renderer_ms: float
    chip_wait_ms: float
    textures_ms: float
    compiling_ms: float
    scene_percent: int
    draws: float
    at: float = None          # the second of the run the line was written in (MW2_LOG_TIME)


@dataclass
class Run:
    path: str = ""
    layer: str = ""
    scenario: str = ""
    label: str = ""
    title: str = None
    finished: bool = False
    in_play_at: float = None
    play_seconds: int = 0
    fps: float = None             # of the measured seconds
    fps_game: float = None        # the game's own average over everything it called play
    window: list = None           # the seconds of the run that were measured
    fps_median: float = None      # of the seconds of play
    fps_low: float = None         # the mean of the slowest tenth of the seconds
    longest_ms: int = None
    chip_ms: float = None         # a frame's time on the graphics chip, the mean of the seconds
    renderer_ms: float = None     # and on the renderer's thread
    textures_ms: float = None
    draws: float = None
    scene_percent: float = None
    spread: str = None
    renderer_busy: int = None
    chip_busy: int = None
    threads: str = None
    processor_busy: int = None
    memory: str = None
    heap_free_least_mb: int = None
    shaders_at_draw: int = None
    stalls: int = 0
    stutters: int = 0
    cores: str = None
    device: str = None
    mode: str = None              # handheld or docked
    clocks_start: dict = None     # {"cpu": [before, in the run], "gpu": [...], "memory": [...]}
    clocks_seen: dict = None      # {"cpu": [least, most], ...} over the power lines
    temperature: list = None      # the chip's, [least, most]
    battery: list = None
    stock: bool = None            # None where the log names no clocks (not a console)
    stock_why: str = ""
    faults: list = field(default_factory=list)
    seconds: list = field(default_factory=list)


def _stock(run):
    """Whether every clock the log named was one the console sets itself."""
    if run.clocks_start is None and run.clocks_seen is None:
        return None, "the log names no clocks"
    seen = {name: list(values) for name, values in (run.clocks_seen or {}).items()}
    for name, (_, during) in (run.clocks_start or {}).items():
        low, high = seen.get(name, [during, during])
        seen[name] = [min(low, during), max(high, during)]
    why = []
    if seen["cpu"][1] > STOCK_CPU + 1:
        why.append(f"the processor at {seen['cpu'][1]:.1f} MHz (stock is {STOCK_CPU:.0f})")
    allowed = STOCK_GPU.get(run.mode or "handheld")
    if seen["gpu"][1] > max(allowed) + 1:
        why.append(f"the graphics chip at {seen['gpu'][1]:.1f} MHz ({run.mode or 'handheld'}: at most {max(allowed):.1f})")
    if seen["memory"][1] > STOCK_MEMORY + 1:
        why.append(f"the memory at {seen['memory'][1]:.1f} MHz (at most {STOCK_MEMORY:.0f})")
    return not why, "; ".join(why)


_LINE_TIME = re.compile(r"\s*(\d+\.\d+) \[")


def parse(text, window=None, **about):
    """The last run in a log's text; `window` is the (first, last) second of the run that is measured.

    The log has a line for every second the world was drawn, a lobby's and a
    cutscene's too: the window is the part the scenario walks through, and
    the averages are of its seconds alone.
    """
    start = text.rfind("--- MW2 recompilation runtime")
    if start > 0:
        text = text[text.rfind("\n", 0, start) + 1:]
    base = gamelog.parse(text)
    run = Run(**about)
    run.finished = base.finished
    run.in_play_at = base.in_play_at
    run.window = list(window) if window else None
    inside = (lambda at: at is None or window[0] <= at <= window[1]) if window else (lambda at: True)
    # A fight has pauses of its own (a death, a killcam): a stall counts from three seconds.
    run.stalls = sum(1 for stall in base.stalls if inside(stall.start) and (stall.length is None or stall.length >= 3))
    run.stutters = sum(1 for stutter in base.stutters if inside(stutter.seconds))
    powers = []
    heap = []
    for line in text.splitlines():
        if "report: second" in line:
            found = _SECOND.search(line)
            if found:
                g = found.groups()
                said = _LINE_TIME.match(line)
                run.seconds.append(Second(int(g[0]), int(g[1]), int(g[2]), int(g[3]), float(g[4]), float(g[5]),
                                          float(g[6]), float(g[7]), float(g[8]), int(g[9] or 100), float(g[10]),
                                          float(said.group(1)) if said else None))
            continue
        for pattern, take in (
                (_AVERAGE, lambda m: (setattr(run, "fps", float(m.group(1))), setattr(run, "longest_ms", int(m.group(2))))),
                (_SPREAD, lambda m: setattr(run, "spread", m.group(1))),
                (_RENDERER, lambda m: setattr(run, "renderer_busy", int(m.group(1)))),
                (_CHIP, lambda m: setattr(run, "chip_busy", int(m.group(1)))),
                (_THREADS, lambda m: setattr(run, "threads", m.group(1))),
                (_PROCESSOR, lambda m: setattr(run, "processor_busy", int(m.group(2)))),
                (_MEMORY, lambda m: setattr(run, "memory", m.group(1))),
                (_COMPILED, lambda m: setattr(run, "shaders_at_draw", int(m.group(1)))),
                (_CORES, lambda m: setattr(run, "cores", m.group(1))),
                (_TITLE, lambda m: setattr(run, "title", m.group(1))),
                (_DEVICE, lambda m: run.device is None and setattr(run, "device", m.group(1)))):
            found = pattern.search(line)
            if found:
                take(found)
        found = _CLOCKS.search(line)
        if found and run.clocks_start is None:
            g = found.groups()
            run.clocks_start = {"cpu": [float(g[0]), float(g[1])], "gpu": [float(g[2]), float(g[3])],
                                "memory": [float(g[4]), float(g[5])]}
            run.mode = g[6]
        found = _POWER.search(line)
        if found:
            g = found.groups()
            powers.append((int(g[0]), int(g[2]), float(g[4]), float(g[5]), float(g[6])))
        found = _HEAP.search(line)
        if found:
            heap.append(int(found.group(1)))
    if powers:
        run.clocks_seen = {name: [min(p[i] for p in powers), max(p[i] for p in powers)]
                           for name, i in (("cpu", 2), ("gpu", 3), ("memory", 4))}
        run.temperature = [min(p[0] for p in powers), max(p[0] for p in powers)]
        run.battery = [powers[0][1], powers[-1][1]]
    if heap:
        run.heap_free_least_mb = min(heap)
    rows = [row for row in run.seconds if inside(row.at)]
    run.seconds = rows
    run.play_seconds = len(rows)
    run.fps_game = run.fps
    run.fps = None
    if rows:
        rates = sorted(row.frames for row in rows)
        run.fps = statistics.fmean(rates)
        run.fps_median = float(statistics.median(rates))
        run.fps_low = statistics.fmean(rates[:max(1, len(rates) // 10)])
        run.longest_ms = max(row.longest_ms for row in rows)
        for name in ("chip_ms", "renderer_ms", "textures_ms", "draws", "scene_percent"):
            setattr(run, name, statistics.fmean(getattr(row, name) for row in rows))
    run.stock, run.stock_why = _stock(run)
    if not run.finished:
        run.faults.append("unfinished: the log has no closing report (the game stopped, or was closed)")
    if not rows:
        run.faults.append("no play: the log has no second of play" + (f" between {window[0]:.0f} and {window[1]:.0f} s"
                                                                      if window else ""))
    if rows and window and len(rows) < 0.5 * (window[1] - window[0]):
        run.faults.append(f"little play: the world was drawn in {len(rows)} of the {window[1] - window[0]:.0f} measured"
                          f" seconds (a loading screen, a menu or a dialog took the rest)")
    if run.stalls:
        run.faults.append(f"stall: {run.stalls} in the measured part (three seconds or more without a world frame)")
    if run.stock is False:
        run.faults.append("not stock: " + run.stock_why)
    return run


def read(path, window=None, **about):
    with open(path, encoding="utf-8", errors="replace") as stream:
        return parse(stream.read(), window=window, path=str(path), **about)


def _number(value, form="{:.1f}"):
    return "-" if value is None else form.format(value)


def text_of(run):
    lines = [f"{'PASS' if not run.faults else 'FAIL'}  {run.layer} {run.scenario}" + (f" [{run.label}]" if run.label else ""),
             f"  log: {run.path}"]
    if run.title:
        lines.append(f"  title: {run.title}" + (f"; {run.device}" if run.device else ""))
    for fault in run.faults:
        lines.append(f"  FAULT {fault}")
    where = f"seconds {run.window[0]:.0f} to {run.window[1]:.0f} of the run" if run.window else "all of its play"
    lines.append(f"  measured: {run.play_seconds} s ({where}); {_number(run.fps)} fps on average,"
                 f" median {_number(run.fps_median)}, slowest tenth {_number(run.fps_low)}, longest frame"
                 f" {_number(run.longest_ms, '{:d}')} ms; {run.stutters} stutters, {run.stalls} stalls"
                 + (f"; the game's own average over everything it drew of the world {run.fps_game:.1f}"
                    if run.fps_game is not None else ""))
    lines.append(f"  a frame: graphics chip {_number(run.chip_ms)} ms, renderer's thread {_number(run.renderer_ms)} ms"
                 f" ({_number(run.textures_ms)} reading textures), {_number(run.draws, '{:.0f}')} draws, scene at"
                 f" {_number(run.scene_percent, '{:.0f}')}% of its width")
    if run.seconds and run.chip_ms is not None:
        # The target is a locked 60: 16.6 ms a frame for the chip and for the renderer's thread each.
        full = sum(1 for row in run.seconds if row.frames >= 59)
        lines.append(f"  against 60 fps (16.6 ms): graphics chip {run.chip_ms - BUDGET_MS:+.1f} ms, renderer's thread"
                     f" {run.renderer_ms - BUDGET_MS:+.1f} ms; {100 * full // len(run.seconds)}% of the measured"
                     f" seconds had 59 frames or more")
    if run.spread:
        lines.append(f"  frame times: {run.spread}")
    if run.renderer_busy is not None or run.chip_busy is not None:
        lines.append(f"  at work: renderer's thread {_number(run.renderer_busy, '{:d}')}%, graphics chip"
                     f" {_number(run.chip_busy, '{:d}')}%")
    if run.threads:
        lines.append(f"  threads (% of one core): {run.threads}")
    if run.memory:
        lines.append(f"  memory: {run.memory}" + (f"; heap free at least {run.heap_free_least_mb} MB"
                                                    if run.heap_free_least_mb is not None else ""))
    if run.shaders_at_draw:
        lines.append(f"  first visit: {run.shaders_at_draw} shaders compiled at a draw (a warm cache has none)")
    if run.clocks_start or run.clocks_seen:
        start = run.clocks_start or {}
        seen = run.clocks_seen or {}
        parts = []
        for name in ("cpu", "gpu", "memory"):
            part = name
            if name in start:
                part += f" {start[name][0]:.1f} -> {start[name][1]:.1f}"
            if name in seen:
                part += f" (seen {seen[name][0]:.1f} to {seen[name][1]:.1f})"
            parts.append(part)
        lines.append(f"  clocks, MHz ({run.mode or '?'}, cores {run.cores or '?'}): " + ", ".join(parts)
                     + ("  STOCK" if run.stock else "  NOT STOCK: " + run.stock_why))
        if run.temperature:
            lines.append(f"  chip {run.temperature[0]} to {run.temperature[1]} C, battery {run.battery[0]}% to"
                         f" {run.battery[1]}%")
    return "\n".join(lines)


def save(run, folder):
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "report.txt"), "w", encoding="utf-8") as stream:
        stream.write(text_of(run) + "\n")
    with open(os.path.join(folder, "report.json"), "w", encoding="utf-8") as stream:
        json.dump(asdict(run), stream, indent=1)


def load(path):
    """A run from its folder, its report.json or its log."""
    if os.path.isdir(path):
        path = os.path.join(path, "report.json")
    if not path.endswith(".json"):
        return read(path)
    with open(path, encoding="utf-8") as stream:
        values = json.load(stream)
    values["seconds"] = [Second(**row) for row in values.get("seconds", [])]
    return Run(**values)


_COMPARED = (("fps", "frames a second", 1), ("fps_low", "slowest tenth, fps", 1), ("chip_ms", "graphics chip, ms", -1),
             ("renderer_ms", "renderer's thread, ms", -1), ("textures_ms", "reading textures, ms", -1))


def _mean(runs, name):
    values = [getattr(run, name) for run in runs if getattr(run, name) is not None]
    return statistics.fmean(values) if values else None


def compare(before, after, names=("A", "B")):
    """Two sets of runs of one scenario against each other; returns (text, verdict).

    With two runs a side (ABBA: A B B A) the two A's and the two B's say how
    much a run differs from itself, and a difference smaller than that, or
    than 2%, is called none.
    """
    lines = [f"{names[0]}: {len(before)} run(s), {names[1]}: {len(after)} run(s)"
             f" of {before[0].layer} {before[0].scenario}"]
    usable = True
    for name, runs in zip(names, (before, after)):
        for run in runs:
            if run.faults:
                usable = False
                lines.append(f"  {name} is not a measurement: " + "; ".join(run.faults) + f" ({run.path})")
    modes = {run.mode for run in before + after}
    if len(modes) > 1:
        usable = False
        lines.append(f"  the runs were not all in one mode: {sorted(str(mode) for mode in modes)}")
    clocks = {json.dumps(run.clocks_seen or run.clocks_start, sort_keys=True) for run in before + after}
    if len(clocks) > 1:
        lines.append("  note: the clocks differ between the runs (see each report)")
    verdict = "no difference"
    for index, (name, label, better) in enumerate(_COMPARED):
        a, b = _mean(before, name), _mean(after, name)
        if a is None or b is None:
            continue
        noise = 0.0
        for runs in (before, after):
            values = [getattr(run, name) for run in runs if getattr(run, name) is not None]
            if len(values) > 1:
                noise = max(noise, max(values) - min(values))
        floor = max(noise, 0.02 * abs(a))
        change = b - a
        if abs(change) <= floor:
            word = "the same"
        else:
            word = "better" if change * better > 0 else "worse"
        lines.append(f"  {label:26s} {a:8.2f} -> {b:8.2f}  ({change:+.2f}, {100 * change / a if a else 0:+.1f}%;"
                     f" a run differs from itself by {noise:.2f})  {word}")
        if index == 0 and word != "the same":
            verdict = f"{names[1]} is {word}: {change:+.1f} fps ({100 * change / a:+.1f}%)"
    # Second by second: the scripts are the same, so the nth measured second is the same place.
    paired = []
    for a_run, b_run in zip(before, after):
        paired += [b_row.frames - a_row.frames for a_row, b_row in zip(a_run.seconds, b_run.seconds)]
    if len(paired) > 5:
        lines.append(f"  second by second: {statistics.fmean(paired):+.2f} fps over {len(paired)} seconds of play"
                     f" (spread {statistics.pstdev(paired):.1f})")
    if not usable:
        verdict = "not a measurement"
    lines.append(f"  VERDICT: {verdict}")
    return "\n".join(lines), verdict


if __name__ == "__main__":
    # report.py <log or run folder>            one run's figures
    # report.py <before> <after>               two runs against each other
    arguments = sys.argv[1:]
    if len(arguments) == 1:
        print(text_of(load(arguments[0])))
    elif len(arguments) == 2:
        print(compare([load(arguments[0])], [load(arguments[1])], ("before", "after"))[0])
    else:
        raise SystemExit(__doc__)
