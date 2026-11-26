#!/usr/bin/env bash
# Recompiles Advanced Warfare's executables to C++ for the Switch build, the way
# setup/setup.sh does for Android (steps 3-4), without the Android SDK.
#   ISO=<game disc image>   the 2014 game disc (default: the NAS share mounted at /mnt/media)
#   TITLES="aw awmp"        which executables (default: aw, the campaign)
#   JOBS=<n>                compiles for XenonRecomp's own build (default: nproc)
# Writes aw/tu0/default(_mp).xex, XenonRecomp/ (patched, built) and ppc_aw/ (ppc_aw_mp/), all git-ignored.
set -euo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ISO=${ISO:-"/mnt/media/Xbox 360 ISOs/Call of Duty - Advanced Warfare (USA, Europe) (En,Fr,De,Es,It,Pl,Ru) (Game Disc).iso"}
TITLES=${TITLES:-aw}
JOBS=${JOBS:-$(nproc)}
CLANG=${CLANG:-clang++-18}
XENON=$REPO/XenonRecomp
XENON_COMMIT=$(sed -n 's/^XENON_COMMIT=//p' build.sh)
PATCH=$REPO/patches/xenonrecomp-mw2.patch
XENON_EXE=$XENON/build/XenonRecomp/XenonRecomp
ANALYSE_EXE=$XENON/build/XenonAnalyse/XenonAnalyse
LOGS=$REPO/out/logs
mkdir -p "$LOGS" aw/tu0
step() { printf '\n==> %s\n' "$*"; }

step "extract the executables from the game disc"
for x in default default_mp; do
    [ -f aw/tu0/$x.xex ] || python3 tools/xdvdfs.py "$ISO" aw/tu0 $x.xex
    python3 tools/check_aw_xex.py aw/tu0/$x.xex
done

if [ ! -x "$XENON_EXE" ] || [ ! -x "$ANALYSE_EXE" ]; then
    if [ ! -f "$XENON/CMakeLists.txt" ]; then
        step "clone XenonRecomp at ${XENON_COMMIT:0:12} and patch it"
        git clone -q -c core.autocrlf=false https://github.com/hedge-dev/XenonRecomp.git "$XENON"
        git -C "$XENON" checkout -q "$XENON_COMMIT"
        git -C "$XENON" submodule update -q --init --recursive
        git -C "$XENON" apply "$PATCH"
    fi
    step "build XenonRecomp ($CLANG)"
    cmake -S "$XENON" -B "$XENON/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        "-DCMAKE_C_COMPILER=${CLANG/++/}" "-DCMAKE_CXX_COMPILER=$CLANG" > "$LOGS/xenon_configure.log"
    cmake --build "$XENON/build" --target XenonAnalyse XenonRecomp -j "$JOBS" > "$LOGS/xenon_build.log"
fi

for t in $TITLES; do
    case "$t" in
        aw)   XEX=default;    PPC=ppc_aw;    TOML=AW.toml;   TABLES=aw_switch_tables.toml;   WANT="207 210 415" ;;
        awmp) XEX=default_mp; PPC=ppc_aw_mp; TOML=AWMP.toml; TABLES=awmp_switch_tables.toml; WANT="204 230 415" ;;
        *) echo "TITLES: aw or awmp, not $t" >&2; exit 1 ;;
    esac
    export MW2_TITLE=$t MW2_VERSION=tu0
    step "recompile $XEX.xex ($t) into $PPC/"
    python3 tools/xexdump.py aw/tu0/$XEX.xex aw/tu0/$XEX.pe > "$LOGS/${t}_xexdump.log" 2>&1
    "$ANALYSE_EXE" aw/tu0/$XEX.xex config/$TABLES > "$LOGS/${t}_analyse.log" 2>&1
    python3 tools/intext_switch_tables.py > "$LOGS/${t}_intext_tables.log" 2>&1
    rm -rf "$PPC" && mkdir "$PPC"
    (cd config && "$XENON_EXE" "$TOML" ../XenonRecomp/XenonUtils/ppc_context.h) > "$LOGS/${t}_recomp.log" 2>&1
    files=$(find "$PPC" -maxdepth 1 -type f | wc -l)
    tables=$(grep -cF '[[switch]]' "config/$TABLES" || true)
    bad=$(grep -cE 'Unrecognized instruction|trying to jump outside function' "$LOGS/${t}_recomp.log" || true)
    echo "    files $files, jump tables $tables, recompiler errors $bad (the tested disc gives $WANT)"
    python3 tools/genshared.py > "$LOGS/${t}_genshared.log" 2>&1
    python3 tools/gen_kernel_stubs.py > "$LOGS/${t}_stubs.log" 2>&1
done
step "done"
