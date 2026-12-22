#!/usr/bin/env bash
# Compile-time hints for hot recompiled functions: the script VM of the campaign (ppc_aw) and of the two multiplayer
# trees (ppc_aw_mp, ppc_aw_mp_tu17). The code is the recompiler's own; only what the compiler may assume at one join
# changes. Idempotent; run after switch/recomp.sh (and mark_stores.sh), before switch/build_ppc.sh:
#   switch/tune_ppc.sh ppc_aw
#
# The script VM (sub_82442C78, Advanced Warfare's campaign: the bytecode interpreter of the game's scripts, 5% of all the
# game threads' running time on the console, 38% of the Server thread's) is one function of 14,000 instructions whose
# every opcode jumps back to one place, loc_82442D6C / loc_82442D70, with every guest register live across the join. The
# compiler gave all of them a place on the stack and moved every one of them from one slot to another each time round:
# 300 of the 330 instructions the dispatch head runs for each bytecode were such copies (aw.elf of nx-review5: 14,300
# instructions in the function, 3,578 of them loads and stores of those slots). An empty asm statement that may read and
# write memory at the two labels makes the guest registers (fields of the context) memory at the join, which is what
# they are: the function is 11,000 instructions with 29 slot loads and stores, the arithmetic of every opcode unchanged.
#
# Multiplayer and Exo Zombies have the same interpreter (154 opcodes from 29, the same two table jumps and one setjmp),
# compiled differently in each executable: sub_82452940 of ppc_aw_mp comes back to loc_82452A78 / loc_82452A7C, and
# sub_82426910 of ppc_aw_mp_tu17 (title update 17, the tree Exo Zombies runs) to loc_82426A04 / loc_82426A08 /
# loc_82426A0C. Measured in the compiled code only (clang 18; llvm-objdump, loads and stores through sp or x29; awmp17
# built whole with and without the barriers from one tree, awmp's one file compiled alone both ways): awmp17's function
# goes from 12,904 instructions with 3,050 loads and stores of stack slots to 9,246 with 84, and what runs from the join
# to the table jump from 475 instructions, 387 of them such loads and stores, to 76 with 4; awmp's from 18,294 with
# 3,860 to 13,995 with 236, and from 622 with 546 to 67 with 2. No other function of awmp17.elf changes size. NOT
# measured: neither program has run on a console with the barriers, so the function's share of the Server thread and
# the frame rate in Zombies or multiplayer with them are not known.
set -euo pipefail
mark='switch/tune_ppc.sh'
barrier='__asm__ __volatile__("" :: "r"(&ctx) : "memory"); // switch/tune_ppc.sh'
for dir in "$@"; do
    case "$(basename "$dir")" in
        ppc_aw) labels='loc_82442D6C|loc_82442D70' ;;
        ppc_aw_mp) labels='loc_82452A78|loc_82452A7C' ;;
        ppc_aw_mp_tu17) labels='loc_82426A04|loc_82426A08|loc_82426A0C' ;;
        *) echo "$dir: nothing tuned (no hint for this tree)"; continue ;;
    esac
    changed=0
    for f in $(grep -lE "^($labels):$" "$dir"/ppc_recomp.*.cpp || true); do
        out="$f.tuned"
        awk -v labels="^($labels):$" -v b="$barrier" -v mark="$mark" '
            { print }
            $0 ~ labels {
                if ((getline nxt) > 0) { if (index(nxt, mark) == 0) print "\t" b; print nxt }
                else print "\t" b
            }' "$f" > "$out"
        if cmp -s "$f" "$out"; then rm -f "$out"; else mv -f "$out" "$f"; changed=$((changed + 1)); fi
    done
    echo "$dir: $changed files changed now, $(cat "$dir"/ppc_recomp.*.cpp | grep -cF "$mark") barriers in place"
done
