#!/usr/bin/env bash
# The stamp switch/recomp.sh leaves in each recompiled ppc_* folder, and the rule
# for whether such a folder is current. A tree recompiled before the recompiler's
# timebase patch (v0.3.3 and earlier) relinks into a program that traps as soon
# as the game reads its clock, and a folder left half-written by a stopped
# recompile builds nothing sensible: neither has a stamp here, or has another
# one, and switch/build.sh then recompiles instead of skipping (it skipped on
# "the folder exists" until this stamp existed, which is how v0.3.3 trees that
# only got a `git pull` kept their broken awmp17).
#
#   bash switch/ppc_stamp.sh need <repo> <ppc_folder>
#       Exit 0 when the folder must be made again, with one plain sentence on
#       why (silent when the folder is simply not there yet); exit 1, silent,
#       when it is current.
#   bash switch/ppc_stamp.sh write <repo> <ppc_folder>
#       A recompile of it just finished: note in the folder what tools made it.
#
# The stamp's version number lives once, in the repository's build.sh next to
# XENON_COMMIT; bump it whenever what the tools emit changes meaning. The
# recompiler commit and the hash of this repository's patch to it travel with
# it, so either changing makes the trees stale on its own.
set -euo pipefail
action=${1:?usage: ppc_stamp.sh need|write <repo> <ppc_folder>}
repo=${2:?usage: ppc_stamp.sh need|write <repo> <ppc_folder>}
ppc=${3:?usage: ppc_stamp.sh need|write <repo> <ppc_folder>}
[ -f "$repo/build.sh" ] || { echo "ppc_stamp.sh: no build.sh in $repo" >&2; exit 2; }
version=$(sed -n 's/^RECOMP_STAMP_VERSION=//p' "$repo/build.sh")
commit=$(sed -n 's/^XENON_COMMIT=//p' "$repo/build.sh")
name=$(basename "$ppc")
want_stamp() {   # the three lines a current folder carries
    printf 'stamp %s\nrecompiler %s\nrecompiler-patch %s\n' \
        "$version" "$commit" \
        "$(sha256sum "$repo/patches/xenonrecomp-mw2.patch" | cut -d' ' -f1)"
}
case "$action" in
    need)
        if [ ! -d "$ppc" ]; then exit 0; fi   # nothing made yet: recompile, nothing to say
        if [ ! -f "$ppc/.recomp-stamp" ]; then
            printf 'The recompiled game code in %s has no .recomp-stamp: an older version of the tools made it, or a recompile stopped part-way; making it again (about 5 minutes).\n' "$name"
            exit 0
        fi
        if [ "$(tr -d '\r' < "$ppc/.recomp-stamp")" != "$(want_stamp)" ]; then
            printf 'The recompiled game code in %s was made by an older version of the tools; making it again (about 5 minutes).\n' "$name"
            exit 0
        fi
        exit 1 ;;
    write)
        # A finished recompile's last act, and atomic: a run stopped before
        # this line leaves no stamp, which is a stamp missing.
        want_stamp > "$ppc/.recomp-stamp.tmp"
        mv -f "$ppc/.recomp-stamp.tmp" "$ppc/.recomp-stamp" ;;
    *) echo "ppc_stamp.sh: need or write, not $action" >&2; exit 2 ;;
esac
