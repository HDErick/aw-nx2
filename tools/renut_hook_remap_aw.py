#!/usr/bin/env python3
"""aw-nx (2026-11-29, R3): moves Renut's hook table (app/src/renut_engine/gpu/d3d/hooks/*.cpp and gpu/guest/*.cpp, at
Beautiful Katamari's XDK 2.0.5632 addresses) to Call of Duty: Advanced Warfare's campaign (default.xex, XDK 2.0.21256,
D3D9LTCG). The pattern of tools/renut_hook_remap_katamari.py; docs/aw-renut-hooks.md has the evidence.

A hook is known by the Direct3D name in its line's comment (`// D3DDevice_SetTexture  // katamari-nx: ...`), which
this tool never changes, so a second run changes nothing. Sources, in this order:

  1. tools/renut_hook_map_aw.txt: `<name> <address or -> <evidence>` lines written by hand (`-` = leave unhooked).
  2. The game's own render and sampler state tables in the image (records of {getter, setter, default}, 12 bytes
     each: RENDER_TABLE, 91 records; SAMPLER_TABLE, 20). Renut's SetRenderStateHook<N> / GetRenderStateHook<N> take
     record N - 10 (Katamari's table has ten records before ZEnable that this XDK's does not; all 109 render state
     functions that tools/xdk_sigmatch.py finds by Katamari's and Poker Smash's signatures sit at N - 10, and all 11
     sampler ones at N), and the sampler hooks record N.

A hook none of them places becomes its BANJO_RENUT_UNHOOKED_ form (compiled, registered nowhere: Katamari's address is
another function in this game). Two hooks may not take one address: the second is left unhooked and reported.

  python tools/renut_hook_remap_aw.py [--image out/renut_image.bin] [--dry-run]

After any change of a hook address: tools/post_codegen.py in full, then tools/hook_bypass_check.py (docs/xdk-notes.md).
"""
import argparse
import glob
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GPU = os.path.join(ROOT, 'app', 'src', 'renut_engine', 'gpu')
FILES = sorted(glob.glob(os.path.join(GPU, 'd3d', 'hooks', '*.cpp')) + glob.glob(os.path.join(GPU, 'guest', '*.cpp')))
BASE = 0x82000000
RENDER_TABLE, RENDER_COUNT, RENDER_SHIFT = 0x82836708, 91, 10
SAMPLER_TABLE, SAMPLER_COUNT = 0x82836B50, 20
# The Direct3D library's code in this executable (the state tables' functions, the Vd* imports' callers).
D3D_LO, D3D_HI = 0x820A0000, 0x820F2000

LINE = re.compile(r'^(\s*)BANJO_RENUT_(UNHOOKED_)?(HOOK(?:_RAW)?(?:_SHARED)?)\((sub_\w+)([,)])(.*)$')
STATE = re.compile(r'^\s*(Set|Get)(Render|Sampler)StateHook<(\d+)>\)')
NAME = re.compile(r'//\s*([A-Za-z_]\w*)')
NOTE = re.compile(r'\s*// aw-nx: .*$')


def tables(image):
    img = open(image, 'rb').read()

    def record(table, k):
        return struct.unpack_from('>3I', img, table - BASE + 12 * k)

    out = {}
    for kind, table, count in (('Render', RENDER_TABLE, RENDER_COUNT), ('Sampler', SAMPLER_TABLE, SAMPLER_COUNT)):
        for k in range(count):
            getter, setter, _ = record(table, k)
            for a in (getter, setter):
                if not (D3D_LO <= a < D3D_HI and a % 4 == 0):
                    sys.exit('renut_hook_remap_aw: %s state record %d is not {getter, setter, default}: %08X' %
                             (kind.lower(), k, a))
            out[(kind, 'Get', k)] = getter
            out[(kind, 'Set', k)] = setter
    return out


def hand_map():
    out = {}
    path = os.path.join(ROOT, 'tools', 'renut_hook_map_aw.txt')
    for n, line in enumerate(open(path, encoding='utf-8'), 1):
        line = line.split('#', 1)[0].strip()
        if not line:
            continue
        parts = line.split(None, 2)
        if len(parts) < 3 or not (parts[1] == '-' or re.fullmatch(r'[0-9A-F]{8}', parts[1])):
            sys.exit('renut_hook_map_aw.txt:%d: want `<name> <8 hex digits or -> <evidence>`' % n)
        if parts[0] in out:
            sys.exit('renut_hook_map_aw.txt:%d: %s is there twice' % (n, parts[0]))
        out[parts[0]] = (None if parts[1] == '-' else parts[1], parts[2])
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', default=os.path.join(ROOT, 'out', 'renut_image.bin'))
    ap.add_argument('--dry-run', action='store_true')
    a = ap.parse_args()
    state = tables(a.image)
    hand = hand_map()
    taken = {}
    used_hand = set()
    counts = {'hand': 0, 'state table': 0, 'unhooked': 0}
    changed = 0
    for path in FILES:
        lines = open(path, encoding='utf-8', newline='').read().split('\n')
        new = []
        for line in lines:
            m = LINE.match(line.rstrip('\r'))
            if not m:
                new.append(line)
                continue
            cr = '\r' if line.endswith('\r') else ''
            indent, _, form, sub, sep, rest = m.groups()
            rest = NOTE.sub('', rest)
            name = NAME.search(rest)
            name = name.group(1) if name else sub  # a raw hook with no comment: Katamari's own game function
            address = note = None
            if name in hand:
                used_hand.add(name)
                address, note = hand[name]
                source = 'hand'
            else:
                s = STATE.match(rest.lstrip(' ,')) if sep == ',' else None
                if s:
                    k = int(s.group(3)) - (RENDER_SHIFT if s.group(2) == 'Render' else 0)
                    target = state.get((s.group(2), s.group(1), k))
                    if target is not None:
                        address = '%08X' % target
                        note = '%s state table record %d, %ster' % (s.group(2).lower(), k, s.group(1).lower())
                        source = 'state table'
            if address and address in taken:
                print('%s: %s wants %s, which %s has: left unhooked' % (os.path.basename(path), name, address,
                                                                          taken[address]))
                address = None
            if address:
                taken[address] = name
                counts[source] += 1
                out = '%sBANJO_RENUT_%s(sub_%s%s%s  // aw-nx: %s' % (indent, form, address, sep, rest, note)
            else:
                counts['unhooked'] += 1
                out = '%sBANJO_RENUT_UNHOOKED_%s(%s%s%s' % (indent, form, sub, sep, rest)
                if note:
                    out += '  // aw-nx: not hooked: ' + note
            if out + cr != line:
                changed += 1
            new.append(out + cr)
        if new != lines and not a.dry_run:
            open(path, 'w', encoding='utf-8', newline='').write('\n'.join(new))
    for name in sorted(set(hand) - used_hand):
        print('renut_hook_map_aw.txt: no hook is named %s' % name)
    print('renut_hook_remap_aw: %d placed by hand, %d by the state tables, %d unhooked; %d lines %s' %
          (counts['hand'], counts['state table'], counts['unhooked'], changed,
           'would change' if a.dry_run else 'changed'))


if __name__ == '__main__':
    main()
