#!/usr/bin/env bash
# Builds a Switch program, out/switch-<title>/<title>.nro, from a checkout (WSL2 or
# Ubuntu 24.04, as root, after switch/install_deps.sh and devkitPro):
#   1. switch/recomp.sh     the disc's executable to C++ (once; needs ISO=)
#   2. switch/build_mesa.sh NVK as a static library (once)
#   3. switch/build_ppc.sh  the recompiled code with clang
#   4. cmake + ninja        the runtime with devkitA64, linked into the NRO
# A step whose output is there is skipped; FORCE=1 runs them all again.
#   TITLE=aw|awmp|awmp17    campaign (default), multiplayer, or multiplayer with title
#                           update 17 (its recompile needs DLC=, see switch/recomp.sh)
#   JOBS=<n>                parallel compiles (default 2; the recompiled sources are large)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TITLE="${TITLE:-aw}"
JOBS="${JOBS:-2}"
MESA_DIR="${MESA_DIR:-/root/nx/mesa}"
FORCE="${FORCE:-0}"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export PATH="$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH"

case "$TITLE" in
    aw)     PPC_DIR="$ROOT/ppc_aw" ;;
    awmp)   PPC_DIR="$ROOT/ppc_aw_mp" ;;
    awmp17) PPC_DIR="$ROOT/ppc_aw_mp_tu17" ;;
    *) echo "TITLE: aw, awmp or awmp17, not $TITLE" >&2; exit 1 ;;
esac
if [ "$FORCE" = 1 ] || [ ! -d "$PPC_DIR" ]; then
    TITLES="$TITLE" JOBS="$JOBS" bash "$ROOT/switch/recomp.sh"
fi
if [ "$FORCE" = 1 ] || [ ! -f "$MESA_DIR/mesa-unified-install/opt/devkitpro/portlibs/switch/lib/libvulkan.a" ]; then
    MESA_DIR="$MESA_DIR" JOBS="$JOBS" bash "$ROOT/switch/build_mesa.sh"
fi
TITLE="$TITLE" JOBS="$JOBS" bash "$ROOT/switch/build_ppc.sh"

BUILD="$ROOT/out/switch-$TITLE"
if [ ! -f "$BUILD/build.ninja" ]; then
    cmake -S "$ROOT/switch" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" -DAW_NX_TITLE="$TITLE" \
        -DAW_NX_MESA_SDK="$MESA_DIR/mesa-unified-install/opt/devkitpro/portlibs/switch" \
        -DAW_NX_MESA_SOURCE="$MESA_DIR"
fi
ninja -C "$BUILD" -j "$JOBS"
ls -la "$BUILD/$TITLE.nro"
