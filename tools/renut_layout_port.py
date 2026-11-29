#!/usr/bin/env python3
"""aw-nx (2026-11-29, R3): Renut's device layout from another port of the same Direct3D layout.

The base's renut_engine carries Beautiful Katamari's device offsets (XDK 2.0.5632), each on a line whose comment
reads `katamari-nx: <N&B's value>-><Katamari's>`. A port at another XDK changed the same lines to its own values and
left the code alone. For every such line here this finds the other port's line of the same code (numbers aside) and
takes its numbers. Advanced Warfare's device (XDK 2.0.21256, 0x6080 bytes) has asura-nx's layout (2.0.20871): the
offsets d3d.h names were each checked against this game's own functions first (docs/aw-renut-hooks.md).

  python tools/renut_layout_port.py --from <other>/app/src/renut_engine/gpu [--apply]

Game addresses (0x82......) are never taken: they are the other game's. Lines it cannot match are listed.

A second pass takes what the base's comments do not mark (offsets Katamari shares with N&B): lines of the two trees
that stand at the same place (difflib over the lines with their numbers blanked) and differ only in numbers that are
device offsets in both (0x2A80 up to the allocation's 0x6080).
"""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GPU = os.path.join(ROOT, 'app', 'src', 'renut_engine', 'gpu')
FILES = ['d3d/d3d.h', 'd3d/d3d_native.h', 'd3d/d3d_native_state.cpp', 'd3d/hooks/device.cpp', 'd3d/hooks/draw.cpp',
         'd3d/hooks/resource.cpp', 'd3d/hooks/state.cpp', 'd3d/hooks/shader.cpp', 'render/draw.h']
NUM = re.compile(r'\b(0x[0-9A-Fa-f]+|\d{3,})\b')
PAIR = re.compile(r'(0x[0-9A-Fa-f]+|\d+)->(0x[0-9A-Fa-f]+|\d+)')


def val(s):
    return int(s, 0)


def is_game_address(v):
    return 0x82000000 <= v < 0x90000000


def code_of(line):
    i = line.find('//')
    return line if i < 0 else line[:i]


def pattern(code, ours):
    """The line's code with the numbers that are layout values (ours) as groups and every other number as it is."""
    def lit(s):
        return re.sub(r'(\\\s|\s)+', r'\\s*', re.escape(s))
    out, last = [], 0
    for m in NUM.finditer(code):
        out.append(lit(code[last:m.start()]))
        out.append(r'(0x[0-9A-Fa-f]+|\d+)' if val(m.group(1)) in ours else re.escape(m.group(1)))
        last = m.end()
    out.append(lit(code[last:].rstrip()))
    return re.compile(r'^\s*' + re.sub(r'^(\\s\*)+', '', ''.join(out)) + r'\s*(//.*)?$')


def fmt(like, v):
    if like.lower().startswith('0x'):
        return '0x%X' % v
    return str(v)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--from', dest='other', required=True)
    ap.add_argument('--apply', action='store_true')
    ap.add_argument('--tag', default='asura-nx (XDK 2.0.20871)')
    args = ap.parse_args()
    changed = unmatched = same = 0
    for rel in FILES:
        here, there = os.path.join(GPU, rel), os.path.join(args.other, rel)
        if not os.path.exists(there):
            continue
        lines = open(here, encoding='utf-8', newline='').read().split('\n')
        other = [l.rstrip('\r') for l in open(there, encoding='utf-8', errors='replace').read().split('\n')]
        used, at = set(), 0
        for n, line in enumerate(lines):
            if 'katamari-nx:' not in line:
                continue
            pairs = [(val(a), val(b)) for a, b in PAIR.findall(line[line.find('katamari-nx:'):])]
            code = code_of(line)
            nums = [m for m in NUM.finditer(code)]
            if not pairs or not nums:
                continue
            ours = {b for _, b in pairs}
            was = {b: a for a, b in pairs}  # Katamari's value -> N&B's
            if all(is_game_address(val(m.group(1))) for m in nums if val(m.group(1)) in ours):
                continue  # a game address: found by hand
            targets = [m for m in nums if val(m.group(1)) in ours]
            pat = pattern(code, ours)

            def plausible(i):
                # The device only grew between the XDKs: a private offset (N&B's 0x2AC0 on) is the other port's by
                # 0x80 to 0x900 more. Rejects a line of the same shape that names another field.
                for m, t in zip(targets, pat.match(other[i]).groups()):
                    nb = was[val(m.group(1))]
                    if nb >= 0x2AC0 and not 0x80 <= val(t) - nb <= 0x900:
                        return False
                return True

            hits = [i for i, o in enumerate(other) if i not in used and pat.match(o) and plausible(i)]
            if not hits:
                unmatched += 1
                print(f'UNMATCHED {rel}:{n + 1}: {line.strip()[:150]}')
                continue
            i = min(hits, key=lambda h: (h < at, abs(h - at)))  # the next one in the file's order
            used.add(i)
            at = i
            theirs = iter(pat.match(other[i]).groups())
            new, last, did = [], 0, False
            for m in nums:
                new.append(code[last:m.start()])
                v = val(m.group(1))
                t = val(next(theirs)) if v in ours else v
                if t != v:
                    new.append(fmt(m.group(1), t))
                    did = True
                else:
                    new.append(m.group(1))
                last = m.end()
            new.append(code[last:])
            if not did:
                same += 1
                continue
            comment = line[len(code):].rstrip('\r')
            comment = comment.replace('katamari-nx:', f'aw-nx: {args.tag}; katamari-nx was', 1)
            cr = '\r' if line.endswith('\r') else ''
            lines[n] = ''.join(new) + comment + cr
            changed += 1
            if not args.apply:
                print(f'{rel}:{n + 1}: {lines[n].strip()[:170]}')
        if args.apply:
            open(here, 'w', encoding='utf-8', newline='').write('\n'.join(lines))
    print(f'{changed} lines take the other port\'s numbers, {same} already equal, {unmatched} unmatched', file=sys.stderr)
    aligned(args)


def aligned(args):
    import difflib
    import glob
    anynum = re.compile(r'\b(0x[0-9A-Fa-f]+|[1-9]\d*|0)\b')

    def offset(v):
        return 0x2A80 <= v < 0x6080

    changed = 0
    for here in sorted(glob.glob(os.path.join(GPU, '**', '*'), recursive=True)):
        rel = os.path.relpath(here, GPU)
        there = os.path.join(args.other, rel)
        if not here.endswith(('.cpp', '.h')) or not os.path.exists(there):
            continue
        lines = open(here, encoding='utf-8', newline='').read().split('\n')
        other = [l.rstrip('\r') for l in open(there, encoding='utf-8', errors='replace').read().split('\n')]
        blank = lambda l: anynum.sub('#', code_of(l).rstrip())
        sm = difflib.SequenceMatcher(None, [blank(l) for l in lines], [blank(l) for l in other], autojunk=False)
        did_file = False
        for tag, i1, i2, j1, _ in sm.get_opcodes():
            if tag != 'equal':
                continue
            for k in range(i2 - i1):
                line = lines[i1 + k]
                code = code_of(line)
                mine = list(anynum.finditer(code))
                theirs = [val(x) for x in anynum.findall(code_of(other[j1 + k]))]
                if len(mine) != len(theirs) or [val(m.group(1)) for m in mine] == theirs:
                    continue
                if not all(val(m.group(1)) == t or (offset(val(m.group(1))) and offset(t)) for m, t in zip(mine, theirs)):
                    continue
                new, last = [], 0
                for m, t in zip(mine, theirs):
                    new.append(code[last:m.start()])
                    new.append(m.group(1) if val(m.group(1)) == t else fmt(m.group(1), t))
                    last = m.end()
                new.append(code[last:])
                rest = line[len(code):]
                cr = '\r' if line.endswith('\r') else ''
                had = ', '.join(m.group(1) for m, t in zip(mine, theirs) if val(m.group(1)) != t)
                note = f'aw-nx: {args.tag}; the base had {had}'
                if rest.strip():
                    lines[i1 + k] = ''.join(new) + rest.rstrip('\r') + f' ({note})' + cr
                else:
                    lines[i1 + k] = ''.join(new).rstrip() + f'  // {note}' + cr
                changed += 1
                did_file = True
                if not args.apply:
                    print(f'{rel}:{i1 + k + 1}: {lines[i1 + k].strip()[:170]}')
        if args.apply and did_file:
            open(here, 'w', encoding='utf-8', newline='').write('\n'.join(lines))
    print(f'{changed} more lines by position', file=sys.stderr)


if __name__ == '__main__':
    main()
