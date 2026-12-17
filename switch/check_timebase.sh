#!/usr/bin/env bash
# The last look at a linked program: its recompiled code must not read the ARM
# counter directly. The recompiler's timebase patch (patches/xenonrecomp-mw2.patch)
# turns the game's mftb into PPC_QUERY_TIMEBASE(), the runtime's 50 MHz counter;
# without it a tree recompiled by older tools keeps the raw "mrs xN, cntvct_el0",
# and CNTVCT is not enabled for the Switch's homebrew EL0 context, so the program
# traps at its start -- how v0.3.3's stale ppc trees broke the awmp17 builds even
# after their owners updated. switch/build.sh runs this on the linked .elf after
# ninja; a current stamp (switch/ppc_stamp.sh) is what stops such a tree being
# linked at all, this is the backstop.
#   switch/check_timebase.sh <the linked .elf>
# Fails (1) when the program contains a raw counter read or the disassembler
# could not read the file; passes quietly when it is clean, and with a note when
# no AArch64 objdump is on PATH (the stamp is the guard there).
set -euo pipefail
elf=${1:?usage: check_timebase.sh <the linked .elf>}
if [ ! -f "$elf" ]; then
    echo "check_timebase.sh: no $elf to check"
    exit 2
fi
OBJDUMP=${OBJDUMP:-aarch64-none-elf-objdump}
if ! command -v "$OBJDUMP" >/dev/null 2>&1; then
    echo "check_timebase.sh: skipped, no $(basename "$OBJDUMP") here to disassemble $elf with"
    exit 0
fi
dis=$(mktemp)
trap 'rm -f "$dis"' EXIT
if ! "$OBJDUMP" -d "$elf" >"$dis" 2>/dev/null; then
    echo "check_timebase.sh: $OBJDUMP could not disassemble $elf"
    exit 1
fi
# Only this one system register: a clean program's own runtime reads others
# (measured on the working awmp17.elf: 288 tpidrro_el0, 83 cntpct_el0 -- a
# pattern wider than cntvct_el0 fails every good build).
n=$(grep -c 'cntvct_el0' "$dis" || true)
if [ "$n" -gt 0 ]; then
    echo "check_timebase.sh: $elf contains $n raw reads of the ARM counter (mrs xN, cntvct_el0): the program traps at start, because its recompiled code predates the recompiler's timebase patch."
    exit 1
fi
