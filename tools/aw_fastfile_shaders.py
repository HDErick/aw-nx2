#!/usr/bin/env python3
"""aw-nx (2026-11-29): every compiled shader of Advanced Warfare (Xbox 360), found in the fastfiles of the player's own
disc, written as the containers Renut's translator builds its shader cache from: <out>/{vs,ps}_<xxh3_64>.bin, the hash
of header + program as the game hands them to Direct3D (the name Renut looks a shader up by, tools/renut_shader_dump.py).
So the cache covers the whole game, not only what test runs came across. Game data: the output is never committed or
published.

A fastfile (S1ffu100, or S1ff0100 for a signed one):
  +0x18  the number of streamed pictures, then 12 bytes for each, then two sizes (8 bytes)
  signed only: "S1ffs100" and its signature block, 0x2000 bytes; then before every 0x200000 bytes of the stream a block
  of 0x2000 bytes of hashes
  the stream: XMemCompress LZX blocks (tools/aw_xmem_lzx.c decompresses it)

In the zone a shader asset is: 12 bytes of 0xFF, a word whose low half is the program's size, a word, the shader's
name ("..._vs.hlsl*packed_hdr", NUL-ended), the program (the microcode), a record (40 bytes for a pixel shader, 872
for a vertex shader), then the container (tag 0x102A1100 for a pixel shader, 0x102A1101 for a vertex shader; +4 the
container's size, +8 the program's). A container is taken only if its own tables agree with its sizes (as
renut_shader_dump.py checks) and the name and size word stand before the program; the summary counts the ones left
out.

  python tools/aw_fastfile_shaders.py --iso "<Game Disc>.iso" [--folder <dir of .ff>] --out out/aw_ff_shaders
         [--lzx out/tools/aw_xmem_lzx.exe] [--only REGEX] [--known out/renut_shader_dump] [--jobs N]
  --known: a folder of containers captured in runs (true hashes): prints how many of them the finder made and lists
           the ones it did not.
"""
import argparse
import collections
import concurrent.futures
import os
import re
import struct
import subprocess
import sys
import tempfile

import xxhash

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_iso  # noqa: E402

TAG = re.compile(rb"\x10\x2a\x11[\x00\x01]")
RECORD_GAPS = (40, 872)  # between the end of a program and its container: a pixel shader's, a vertex shader's
NAME_BYTES = frozenset(range(0x20, 0x7F))
ASSET_HEAD = b"\xff" * 12


def fastfile_stream(data):
    """The LZX stream of a fastfile, the signed form's hash blocks taken out."""
    if data[:8] not in (b"S1ffu100", b"S1ff0100"):
        raise ValueError("not an Advanced Warfare fastfile (%r)" % data[:8])
    count = struct.unpack_from(">I", data, 0x18)[0]
    start = 0x1C + 12 * count + 8
    if data[:8] == b"S1ffu100":
        return data[start:]
    if data[start:start + 8] != b"S1ffs100":
        raise ValueError("signed fastfile without its S1ffs100 block")
    body = memoryview(data)[start + 0x2000:]
    out = bytearray()
    for pos in range(0, len(body), 0x202000):
        out += body[pos + 0x2000:pos + 0x202000]
    return bytes(out)


def unpack_zone(lzx, data, tmp):
    stream = fastfile_stream(data)
    with tempfile.NamedTemporaryFile(dir=tmp, suffix=".lzx", delete=False) as f:
        f.write(stream)
        src = f.name
    dst = src[:-4] + ".zone"
    try:
        run = subprocess.run([lzx, src, dst], capture_output=True, text=True)
        if run.returncode:
            raise ValueError(run.stderr.strip() or "LZX failed")
        with open(dst, "rb") as f:
            return f.read()
    finally:
        for p in (src, dst):
            if os.path.exists(p):
                os.remove(p)


def containers(zone):
    """(offset, container size, program size) of every container whose tables agree with its sizes."""
    for m in TAG.finditer(zone):
        o = m.start()
        if o + 0x24 > len(zone):
            continue
        virt, phys = struct.unpack_from(">II", zone, o + 4)
        ct, dt, so = struct.unpack_from(">III", zone, o + 0x10)
        if not (0x24 <= virt < 0x10000 and 0 < phys < 0x100000 and o + virt <= len(zone)):
            continue
        if ct >= virt or dt >= virt or not (0x24 <= so < virt - 8):
            continue
        poff, psize = struct.unpack_from(">II", zone, o + so)
        if poff + psize != phys:
            continue
        yield o, virt, phys


def program_at(zone, p, phys):
    """True if a shader asset's head (the 0xFF bytes, the size word, a word, the name) stands before the program at p."""
    if p < 24 or zone[p - 1] != 0:
        return False
    head = zone.rfind(ASSET_HEAD, max(0, p - 1024), p)
    if head < 0 or struct.unpack_from(">H", zone, head + 14)[0] != phys & 0xFFFF:
        return False
    name = zone[head + 20:p - 1]
    return len(name) >= 4 and all(c in NAME_BYTES for c in name)


def scan_zone(zone):
    """{file name: blob} of the zone's shaders, the containers seen, and those whose program was not found."""
    found = {}
    seen = 0
    lost = collections.Counter()
    for o, virt, phys in containers(zone):
        seen += 1
        kind = "vs" if zone[o + 3] & 1 else "ps"
        for gap in (RECORD_GAPS if kind == "ps" else RECORD_GAPS[::-1]):
            p = o - gap - phys
            if program_at(zone, p, phys):
                blob = zone[o:o + virt] + zone[p:p + phys]
                found["%s_%s.bin" % (kind, xxhash.xxh3_64_hexdigest(blob))] = blob
                break
        else:
            lost[kind] += 1
    return found, seen, lost


def sources(args):
    """(name, reader) of every fastfile."""
    for image in args.iso:
        fh = open(image, "rb")
        base, _ = extract_iso.find_partition(fh)
        sector, size = extract_iso.read_volume_descriptor(fh, base)
        for path, entry in extract_iso.walk(fh, base, sector, size):
            if entry["is_dir"] or not path.lower().endswith(".ff"):
                continue

            def read(fh=fh, at=base + entry["sector"] * extract_iso.SECTOR, n=entry["size"]):
                fh.seek(at)
                return fh.read(n)
            yield path, read
    for folder in args.folder:
        for root, _, files in os.walk(folder):
            for name in sorted(files):
                if name.lower().endswith(".ff"):
                    full = os.path.join(root, name)
                    yield os.path.relpath(full, folder).replace("\\", "/"), lambda full=full: open(full, "rb").read()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", action="append", default=[], help="a disc image (XDVDFS); may be given more than once")
    ap.add_argument("--folder", action="append", default=[], help="a folder of extracted fastfiles")
    ap.add_argument("--out", required=True)
    ap.add_argument("--lzx", default=os.path.join("out", "tools", "aw_xmem_lzx.exe" if os.name == "nt" else "aw_xmem_lzx"))
    ap.add_argument("--only", help="regular expression of the fastfiles' names")
    ap.add_argument("--known", help="a folder of captured containers to check the finder against")
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 4) // 2))
    args = ap.parse_args()
    if not args.iso and not args.folder:
        ap.error("--iso or --folder")
    if not os.path.exists(args.lzx):
        ap.error("%s is not built (see tools/aw_xmem_lzx.c)" % args.lzx)
    os.makedirs(args.out, exist_ok=True)
    only = re.compile(args.only, re.I) if args.only else None
    known = set(os.listdir(args.known)) if args.known else set()

    names = set()
    totals = collections.Counter()
    lost = collections.Counter()
    failed = []

    def one(item):
        name, read = item
        data = read()  # the image is read on this thread: one file handle
        return name, data

    def work(name, data):
        with tempfile.TemporaryDirectory(prefix="awff") as tmp:
            zone = unpack_zone(args.lzx, data, tmp)
        found, seen, zone_lost = scan_zone(zone)
        return name, len(zone), found, seen, zone_lost

    todo = [s for s in sources(args) if not only or only.search(s[0])]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        pending = set()
        it = iter(todo)

        def drain(wait_all):
            nonlocal pending
            done, pending = concurrent.futures.wait(
                pending, return_when=concurrent.futures.ALL_COMPLETED if wait_all else concurrent.futures.FIRST_COMPLETED)
            for fut in done:
                try:
                    name, zone_size, found, seen, zone_lost = fut.result()
                except Exception as e:  # one bad file does not stop the rest
                    failed.append("%s: %s" % (fut.name, e))
                    continue
                new = 0
                for file_name, blob in found.items():
                    if file_name in names:
                        continue
                    names.add(file_name)
                    new += 1
                    path = os.path.join(args.out, file_name)
                    if not os.path.exists(path):
                        with open(path, "wb") as f:
                            f.write(blob)
                totals["fastfiles"] += 1
                totals["zone bytes"] += zone_size
                totals["containers"] += seen
                lost.update(zone_lost)
                if seen:
                    print("%-44s %7.1f MB zone, %5d containers, %5d new" % (name, zone_size / 1e6, seen, new), flush=True)

        for item in it:
            name, data = one(item)
            fut = pool.submit(work, name, data)
            fut.name = name
            pending.add(fut)
            if len(pending) >= args.jobs * 2:
                drain(False)
        drain(True)

    vs = sum(1 for n in names if n.startswith("vs_"))
    print("\n%d fastfiles, %.1f GB of zones, %d containers: %d shaders (%d vertex, %d pixel) in %s"
          % (totals["fastfiles"], totals["zone bytes"] / 1e9, totals["containers"], len(names), vs, len(names) - vs,
             args.out))
    print("containers left out (no name and size word before a program where one should lie): %d vertex, %d pixel"
          % (lost["vs"], lost["ps"]))
    if known:
        missed = sorted(known - names)
        print("captured containers (%s): %d of %d found by the finder" % (args.known, len(known) - len(missed), len(known)))
        for name in missed[:40]:
            print("  not found: " + name)
    for line in failed:
        print("FAILED " + line)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
