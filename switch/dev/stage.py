#!/usr/bin/env python3
"""Push a local tree to the Switch's SD card through nxdev, resumably.

Each remote directory is listed once and files already there at the same size
are skipped, so an interrupted copy (Wi-Fi drop, console asleep) picks up where
it stopped. nxdev writes in place, so a file cut short keeps a smaller size and
is sent again.

    stage.py /root/nx/stage/game sdmc:/aw-nx/game
"""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from nxdev import NxDev, DEFAULT_HOST  # noqa: E402


def remote_sizes(nx, path):
    sizes = {}
    for line in nx.until_end(f"LIST {path}"):
        if line.startswith("ERR"):
            return {}
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "f":
            sizes[parts[2]] = int(parts[1])
    return sizes


def stage(nx, local_root, remote_root, settled=0):
    plan, skipped, busy = [], 0, 0
    now = time.time()
    for dirpath, dirs, files in os.walk(local_root):
        dirs.sort()
        rel = os.path.relpath(dirpath, local_root).replace("\\", "/")
        rdir = remote_root.rstrip("/") + ("" if rel == "." else "/" + rel)
        have = remote_sizes(nx, rdir)
        for fn in sorted(files):
            local = os.path.join(dirpath, fn)
            size = os.path.getsize(local)
            if have.get(fn) == size:
                skipped += 1
            elif settled and now - os.path.getmtime(local) < settled:
                busy += 1  # still being written by whatever fills the tree
            else:
                # Shorter there: a transfer cut short, which carries on from its end.
                at = have.get(fn, 0)
                plan.append((local, rdir + "/" + fn, size, at if 0 < at < size else 0))
    # Small files first and movies last: the fastfiles a title needs to reach its
    # menu arrive within minutes instead of after gigabytes of streamed data.
    plan.sort(key=lambda p: (p[0].lower().endswith(".bik"), p[2]))
    total = sum(s - at for _, _, s, at in plan)
    print(f"{len(plan)} files to send ({total / 1e9:.2f} GB), {skipped} already there, {busy} still changing",
          flush=True)
    sent, t0 = 0, time.time()
    for i, (local, remote, size, at) in enumerate(plan, 1):
        nx.put(local, remote, quiet=size < (64 << 20), offset=at)
        sent += size - at
        dt = max(time.time() - t0, 1e-6)
        rate = sent / dt
        eta = (total - sent) / rate if rate else 0
        print(f"[{i}/{len(plan)}] {sent / 1e9:.2f}/{total / 1e9:.2f} GB, {rate / 1e6:.1f} MB/s, "
              f"{eta / 60:.0f} min left: {remote}", flush=True)
    return len(plan)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=DEFAULT_HOST)
    ap.add_argument("--retries", type=int, default=20)
    ap.add_argument("--settled", type=int, default=0,
                    help="skip files modified in the last N seconds (a tree still being extracted)")
    ap.add_argument("local")
    ap.add_argument("remote")
    a = ap.parse_args()
    for attempt in range(a.retries):
        try:
            nx = NxDev(a.host, timeout=120)
            try:
                stage(nx, a.local, a.remote, a.settled)
                return 0
            finally:
                nx.close()
        except (OSError, ConnectionError, RuntimeError) as e:
            print(f"attempt {attempt}: {e}; retrying in 10 s", flush=True)
            time.sleep(10)
    return 1


if __name__ == "__main__":
    sys.exit(main())
