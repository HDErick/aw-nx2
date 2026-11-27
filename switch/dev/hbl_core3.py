#!/usr/bin/env python3
"""Lets homebrew started by title takeover use the Switch's fourth CPU core.

An application may run on cores 0 to 2; core 3 is the system's. hbl.nsp's
NPDM says so in its ThreadInfo kernel capability, in both its ACID and ACI0,
and an NRO it starts gets that process's limits. This raises the highest
core in both to 3 (11% more of the processor for aw-nx: MW2_CORE3 in
docs/switches.md). Atmosphere's loader checks ACI0 against ACID but not ACID's
signature for hbl.

    python3 switch/dev/hbl_core3.py hbl.nsp hbl_core3.nsp

Keep the original: copy it to sdmc:/atmosphere/hbl.nsp.orig before putting the
patched one at sdmc:/atmosphere/hbl.nsp. It takes effect at the next title
takeover.
"""
import struct
import sys

THREAD_INFO_MASK, THREAD_INFO_BITS = 0xF, 0x7   # the capability's low bits: 0111


def pfs0_file(data, wanted):
    if data[:4] != b"PFS0":
        raise SystemExit("not an NSP (PFS0)")
    count, strings = struct.unpack_from("<II", data, 4)
    entries = 0x10
    names = entries + count * 0x18
    base = names + strings
    for i in range(count):
        offset, size, name_at = struct.unpack_from("<QQI", data, entries + i * 0x18)
        name = data[names + name_at:data.index(b"\0", names + name_at)].decode()
        if name == wanted:
            return base + offset, size
    raise SystemExit(f"{wanted} is not in the NSP")


def raise_core(data, caps_at, caps_size, where):
    changed = 0
    for at in range(caps_at, caps_at + caps_size, 4):
        cap, = struct.unpack_from("<I", data, at)
        if cap & THREAD_INFO_MASK != THREAD_INFO_BITS:
            continue
        lowest, highest = (cap >> 16) & 0xFF, (cap >> 24) & 0xFF
        print(f"{where}: ThreadInfo {cap:#010x}, priorities {(cap >> 4) & 0x3F}..{(cap >> 10) & 0x3F},"
              f" cores {lowest}..{highest}")
        if highest < 3:
            struct.pack_into("<I", data, at, (cap & 0x00FFFFFF) | (3 << 24))
            changed += 1
    return changed


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    data = bytearray(open(sys.argv[1], "rb").read())
    npdm, size = pfs0_file(data, "main.npdm")
    if data[npdm:npdm + 4] != b"META":
        raise SystemExit("main.npdm has no META header")
    aci0, _, acid, _ = struct.unpack_from("<IIII", data, npdm + 0x70)
    aci0 += npdm
    acid += npdm
    if data[aci0:aci0 + 4] != b"ACI0" or data[acid + 0x200:acid + 0x204] != b"ACID":
        raise SystemExit("main.npdm's ACI0 or ACID is not where its header says")
    changed = raise_core(data, acid + struct.unpack_from("<I", data, acid + 0x230)[0],
                         struct.unpack_from("<I", data, acid + 0x234)[0], "ACID")
    changed += raise_core(data, aci0 + struct.unpack_from("<I", data, aci0 + 0x30)[0],
                          struct.unpack_from("<I", data, aci0 + 0x34)[0], "ACI0")
    if not changed:
        raise SystemExit("nothing to change: core 3 is allowed already, or no ThreadInfo was found")
    open(sys.argv[2], "wb").write(data)
    print(f"{sys.argv[2]}: core 3 allowed ({changed} capabilities)")


if __name__ == "__main__":
    main()
