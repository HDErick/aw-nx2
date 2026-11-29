"""A build on renut_nx_ultimate_base (ChanseyIsTheBest) in the loop: its settings file and its logs.

Such a build is told what to do by a TOML file beside its NRO (`input_script`,
`log_level`, ...) rather than by `.env`, and says what it did in two files:

  logs/<run>.log               "[renut] 10.0 s: 600 game frames (60.00 fps), render thread busy 9.10 ms a frame
                               (...), GPU 11.20 ms a frame (...); 1400 draws, ..."   every ten seconds
  logs/rex/rex_profile.log     "==== 10.0 s | mode: gameplay | game 59.8 fps | CPU total 212% ..." with a
                               '-- thread N "name": CPU x% | ...' line a thread, a "clocks: CPU ... MHz, GPU ...
                               MHz, memory ... MHz | process cores N" line and "console in <mode> mode"

(the formats are app/src/renut_engine/gpu/banjo_renut_tuning.cpp and sdk/src/ui/switch_perf.cpp of the base, read on
29 November 2026). `runs()` turns them into the same figures report.py has for today's runtime, so a baseline, a
comparison and the stock-clock rule are the same for both.
"""
import re
import statistics
import tomllib

import report

_RENUT = re.compile(r"\[renut\] ([\d.]+) s: (\d+) game frames \(([\d.]+) fps\), render thread busy ([\d.]+) ms a frame"
                    r".*?GPU ([\d.]+) ms a frame.*?; (\d+) draws")
_REPORT = re.compile(r"^==== ([\d.]+) s \| mode: (\w+) \| game ([\d.]+) fps \| CPU total (\d+)%")
_THREAD = re.compile(r'^-- thread (\d+) "([^"]*)": CPU ([\d.]+)%')
_CLOCKS = re.compile(r"clocks: CPU ([\d.]+) MHz, GPU ([\d.]+) MHz, memory ([\d.]+) MHz.*?process cores (\d+)")
_MODE = re.compile(r"console in (handheld|docked) mode")

# Our pad script's names (runtime/kernel/input.cpp) in the base's (sdk/src/input/input_system.cpp).
_BUTTONS = {"a": "A", "b": "B", "x": "X", "y": "Y", "start": "START", "back": "BACK", "up": "UP", "down": "DOWN",
            "left": "LEFT", "right": "RIGHT", "lb": "LB", "rb": "RB", "lt": "LT", "rt": "RT",
            "ly+": "LSUP", "ly-": "LSDOWN", "lx+": "LSRIGHT", "lx-": "LSLEFT",
            "ry+": "RSUP", "ry-": "RSDOWN", "rx+": "RSRIGHT", "rx-": "RSLEFT", "ls": "LS", "rs": "RS"}


def input_script(ours):
    """`8:start,60:a:0.2,110.0:ly+:2.4` as the base's `8:START,60:A,110.0:LSUP@2.4`."""
    steps = []
    for step in filter(None, ours.split(",")):
        parts = step.split(":")
        name = _BUTTONS.get(parts[1].lower())
        if name is None:
            raise ValueError(f"the base has no button for '{parts[1]}' ({step})")
        held = float(parts[2]) if len(parts) > 2 else 0.2
        steps.append(f"{parts[0]}:{name}" + ("" if abs(held - 0.2) < 1e-6 else f"@{held:g}"))
    return ",".join(steps)


def _value(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, (int, float)):
        return str(value)
    return '"' + str(value).replace("\\", "\\\\").replace('"', '\\"') + '"'


def settings_file(base_text, keys):
    """The package's TOML with these keys set: a key it has is replaced where it stands (TOML
    refuses a key twice, and the NRO then ignores the whole file), a new one goes at the top."""
    left = dict(keys)
    lines = []
    for line in base_text.splitlines():
        found = re.match(r"\s*#?\s*([A-Za-z_][\w.]*)\s*=", line)
        if found and found.group(1) in left and not line.lstrip().startswith("#"):
            name = found.group(1)
            lines.append(f"{name} = {_value(left.pop(name))}")
        else:
            lines.append(line)
    # Before the first table: a bare key after a [table] line would belong to that table.
    at = next((index for index, line in enumerate(lines) if line.lstrip().startswith("[")), len(lines))
    lines[at:at] = [f"{name} = {_value(value)}" for name, value in left.items()]
    text = "\n".join(lines) + "\n"
    tomllib.loads(text)
    return text


def run(main_log, profile_log, window=None, **about):
    """A run's figures from the main log's text and rex_profile.log's (either may be empty)."""
    out = report.Run(**about)
    out.window = list(window) if window else None
    inside = (lambda at: window[0] <= at <= window[1]) if window else (lambda at: True)
    at = 0.0
    for line in main_log.splitlines():
        found = _RENUT.search(line)
        if not found:
            continue
        length, frames, fps, render, chip, draws = (float(value) for value in found.groups())
        at += length
        if not inside(at) or frames <= 0:
            continue
        out.seconds.append(report.Second(int(at), int(round(fps)), 0, 0, chip, render, 0.0, 0.0, 0.0, 100,
                                         draws / frames, at))
    # The profile's reports, each as long as its first figure says: the threads' shares, the clocks
    # and the mode of the measured part, and its frame rates where the main log has no "[renut]"
    # line (log_level above info).
    threads, reports, clocks, cores, rates_of_profile = {}, 0, [], None, []
    use = False
    stamp = 0.0
    for line in profile_log.splitlines():
        found = _REPORT.match(line)
        if found:
            stamp += float(found.group(1))
            use = inside(stamp) and found.group(2) == "gameplay"
            reports += use
            if use:
                rates_of_profile.append((stamp, float(found.group(3))))
            continue
        if not use:
            continue
        found = _THREAD.match(line)
        if found:
            name = re.sub(r"[0-9A-F]{8}", "", found.group(2)).strip() or "?"
            threads[name] = threads.get(name, 0.0) + float(found.group(3))
        found = _CLOCKS.search(line)
        if found:
            clocks.append(tuple(float(value) for value in found.groups()[:3]))
            cores = found.group(4)
        found = _MODE.search(line)
        if found:
            out.mode = found.group(1)
    if not out.seconds:
        out.seconds = [report.Second(int(when), int(round(fps)), 0, 0, None, None, 0.0, 0.0, 0.0, 100, None, when)
                       for when, fps in rates_of_profile]
    rows = out.seconds
    out.play_seconds = len(rows) * 10
    if rows:
        rates = sorted(row.frames for row in rows)
        out.fps = statistics.fmean(rates)
        out.fps_median = float(statistics.median(rates))
        out.fps_low = float(rates[0])
        if rows[0].chip_ms is not None:
            for name in ("chip_ms", "renderer_ms", "draws"):
                setattr(out, name, statistics.fmean(getattr(row, name) for row in rows))
    if reports:
        busiest = sorted(threads.items(), key=lambda item: -item[1])[:8]
        out.threads = ", ".join(f"{name} {share / reports:.0f}" for name, share in busiest)
        out.processor_busy = int(sum(threads.values()) / reports / 4)
    if clocks:
        out.clocks_seen = {name: [min(c[i] for c in clocks), max(c[i] for c in clocks)]
                           for i, name in enumerate(("cpu", "gpu", "memory"))}
        out.cores = cores
    out.finished = bool(rows)   # the base has no closing report: a run is whole when it has its windows
    out.stock, out.stock_why = report._stock(out)
    if not rows:
        out.faults.append("no play: neither log has a report of the measured part")
    if out.stock is False:
        out.faults.append("not stock: " + out.stock_why)
    return out
