#!/usr/bin/env bash
# XenonRecomp, the recompiler, for the Switch build: where it is, and
# build_recompiler, which clones it at build.sh's XENON_COMMIT, applies
# patches/xenonrecomp-mw2.patch and builds XenonRecomp and XenonAnalyse, each
# only when it is not done yet.
#   bash switch/build_recompiler.sh   does that and nothing else, into XenonRecomp/
#   JOBS=<n>             compiles at a time (default: nproc)
#   XENON_USE_AS_IS=1    see switch/recomp.sh
# switch/recomp.sh takes this file in and calls build_recompiler once the disc's
# executables are accepted. A tree that has the two programs skips the build, so
# only a fresh clone runs those lines: .github/workflows/switch.yml runs this
# file on a clean runner for that reason (v0.3.4 had a misspelt target name
# here, and no fresh clone could build).
set -euo pipefail
REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$REPO"
JOBS=${JOBS:-$(nproc)}
CLANG=${CLANG:-clang++-18}
XENON=$REPO/XenonRecomp
XENON_COMMIT=$(sed -n 's/^XENON_COMMIT=//p' build.sh)
PATCH=$REPO/patches/xenonrecomp-mw2.patch
# Under Windows (devkitPro's MSYS2, switch/windows/build.ps1) the recompiler is
# built with clang-cl and Microsoft's libraries beforehand, and is a .exe.
EXE=""
case "$(uname -s)" in MSYS*|MINGW*) EXE=.exe ;; esac
XENON_EXE=$XENON/build/XenonRecomp/XenonRecomp$EXE
ANALYSE_EXE=$XENON/build/XenonAnalyse/XenonAnalyse$EXE
LOGS=$REPO/out/logs
mkdir -p "$LOGS"
step() { printf '\n==> %s\n' "$*"; }

# XenonRecomp must be cloned AND patched. The patch redirects the recompiled
# mftb from __rdtsc() -- a raw "mrs cntvct_el0" that TRAPS on Switch, because
# CNTVCT access is not enabled for the homebrew EL0 context -- to
# PPC_QUERY_TIMEBASE(), the runtime's 50 MHz counter backed by clock_gettime
# (a Horizon service, always available). v0.3.3 shipped a trapping binary
# because the old guard patched only on a fresh clone: a pre-existing,
# unpatched XenonRecomp/ (or a prebuilt recompiler) was silently used, so the
# emitted mftb kept the raw counter read. Apply the patch whenever it is not
# already present, and rebuild whenever we patch or the binaries are missing.
build_recompiler() {
    if [ ! -f "$XENON/CMakeLists.txt" ]; then
        step "clone XenonRecomp at ${XENON_COMMIT:0:12}"
        git clone -q -c core.autocrlf=false https://github.com/hedge-dev/XenonRecomp.git "$XENON"
        git -C "$XENON" checkout -q "$XENON_COMMIT"
        git -C "$XENON" submodule update -q --init --recursive
    fi
    # The commit that runs is the one the stamp records. A checkout that was already
    # there at another commit than the pin stops here (XENON_USE_AS_IS=1 uses it as it
    # is); a folder that is no git checkout is used as always, and stamped "unknown".
    XENON_HEAD=$(bash switch/ppc_stamp.sh commit "$REPO" "$XENON")
    recomp_patched=0
    if ! grep -q 'PPC_QUERY_TIMEBASE' "$XENON/XenonRecomp/recompiler.cpp" 2>/dev/null; then
        step "patch XenonRecomp (mftb __rdtsc -> PPC_QUERY_TIMEBASE)"
        git -C "$XENON" apply "$PATCH" || {
            echo "recomp.sh: $PATCH did not apply to XenonRecomp at $(git -C "$XENON" rev-parse --short HEAD 2>/dev/null); refusing to build an unpatched recompiler" >&2
            exit 1
        }
        recomp_patched=1
    fi
    if [ "$recomp_patched" = 1 ] || [ ! -x "$XENON_EXE" ] || [ ! -x "$ANALYSE_EXE" ]; then
        step "build XenonRecomp ($CLANG)"
        cmake -S "$XENON" -B "$XENON/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
            "-DCMAKE_C_COMPILER=${CLANG/++/}" "-DCMAKE_CXX_COMPILER=$CLANG" > "$LOGS/xenon_configure.log"
        cmake --build "$XENON/build" --target XenonAnalyse XenonRecomp -j "$JOBS" > "$LOGS/xenon_build.log"
        # The build made the two programs the recompile runs, where it looks for them.
        for program in "$XENON_EXE" "$ANALYSE_EXE"; do
            [ -x "$program" ] || { echo "recomp.sh: XenonRecomp's build did not make $program (out/logs/xenon_build.log)" >&2; exit 1; }
        done
    fi
}

# Run by itself, not taken in by recomp.sh: the recompiler and nothing else.
if [ "${BASH_SOURCE[0]}" = "$0" ]; then build_recompiler; fi
