#!/usr/bin/env bash
# Builds Mesa's NVK Vulkan driver for the Switch as a static SDK (lib/libvulkan.a),
# from danfromtico/mesa-switch at 1a8c1a66d6f plus switch/patches/mesa-mw2nx.patch
# (kyokoxdev/mw2nx's Maxwell, memory and descriptor fixes). Adapted from mw2nx's
# tools/build_mesa_linux.sh to use the distribution's LLVM 18 (switch/install_deps.sh)
# rather than an unpacked clang-21.
#   MESA_DIR   checkout and build folder (default /root/nx/mesa)
#   JOBS       parallel compiles (default 3)
#   --resume   ninja + install again without reconfiguring
# Output: $MESA_DIR/mesa-unified-install/opt/devkitpro/portlibs/switch (the MESA_SDK of the Switch build).
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd)"
MESA="${MESA_DIR:-/root/nx/mesa}"
PATCH="$REPO/switch/patches/mesa-mw2nx.patch"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
LLVM_BIN="${LLVM_BIN:-/usr/lib/llvm-18/bin}"
JOBS="${JOBS:-3}"

if [ ! -d "$MESA" ]; then
  git clone --filter=blob:none --no-checkout https://github.com/danfromtico/mesa-switch.git "$MESA"
  git -C "$MESA" checkout 1a8c1a66d6f
fi
if git -C "$MESA" apply --check "$PATCH" 2>/dev/null; then
  git -C "$MESA" apply "$PATCH"
elif ! git -C "$MESA" apply --check -R "$PATCH" 2>/dev/null; then
  echo "switch/patches/mesa-mw2nx.patch neither applies nor is already applied to $MESA" >&2
  exit 1
fi

. "$HOME/.cargo/env"
export PATH="$LLVM_BIN:$HOME/.cargo/bin:$PATH"
export LIBCLANG_PATH="$("$LLVM_BIN/llvm-config" --libdir)"  # bindgen

GEN="$MESA/build/linux-gen"
mkdir -p "$GEN"
# portlibs .pc files hard-code /opt/devkitpro; rewritten in case DEVKITPRO is elsewhere.
cat > "$GEN/pkg-config" <<EOF
#!/usr/bin/env bash
set -o pipefail
export PKG_CONFIG_DIR= PKG_CONFIG_PATH= PKG_CONFIG_SYSROOT_DIR= PKG_CONFIG_LIBDIR="$DEVKITPRO/portlibs/switch/lib/pkgconfig"
[ "\${1:-}" = --version ] && exec /usr/bin/pkg-config --version
/usr/bin/pkg-config --static "\$@" | sed 's|/opt/devkitpro|$DEVKITPRO|g'
EOF
chmod +x "$GEN/pkg-config"
# Meson >= 1.10 probes rustc with meson-private/sanity.rs, which must build for the host.
cat > "$GEN/rustc" <<EOF
#!/usr/bin/env bash
case "\$*" in *meson-private/sanity.rs*) export MESA_SWITCH_RUST_TARGET= ;; esac
exec bash "$MESA/rustc-switch-wrapper.sh" "\$@"
EOF
chmod +x "$GEN/rustc"
sed -e "s|/opt/devkitpro/portlibs/switch/bin/aarch64-none-elf-pkg-config|$GEN/pkg-config|" \
    -e "s|/opt/devkitpro|$DEVKITPRO|g" \
    -e "s|'/usr/local/libexec/rustc'|'$GEN/rustc'|" \
    -e "s|'/usr/local/libexec/bindgen'|['sh', '$MESA/bindgen-switch-wrapper.sh']|" \
    "$MESA/switch_cross_file.txt" > "$GEN/cross.txt"
HOST_DIR="$MESA/builddir-native-linux-host"
cat > "$GEN/native.txt" <<EOF
[binaries]
mesa_clc = '$HOST_DIR/src/compiler/clc/mesa_clc'
vtn_bindgen2 = '$HOST_DIR/src/compiler/spirv/vtn_bindgen2'
cbindgen = '$HOME/.cargo/bin/cbindgen'
EOF

export MESA_SWITCH_RUST_TARGET=aarch64-unknown-linux-gnu
export MESA_SWITCH_RUSTC="$HOME/.cargo/bin/rustc"
export MESA_SWITCH_BINDGEN="$HOME/.cargo/bin/bindgen"
export SOURCE_DATE_EPOCH="$(git -C "$MESA" show -s --format=%ct HEAD)"

cd "$MESA"
BUILD="$MESA/builddir-linux-switch"
DEST="$MESA/mesa-unified-install"

if [ "${1:-}" != "--resume" ]; then
  # 1. Host tools: mesa_clc (OpenCL C -> SPIR-V for NVK's precompiled kernels) and vtn_bindgen2.
  if [ ! -x "$HOST_DIR/src/compiler/clc/mesa_clc" ] || [ ! -x "$HOST_DIR/src/compiler/spirv/vtn_bindgen2" ]; then
    wipe=(); [ -f "$HOST_DIR/meson-private/coredata.dat" ] && wipe=(--wipe)
    CC=gcc CXX=g++ meson setup "$HOST_DIR" "${wipe[@]}" \
      --buildtype=release \
      -Dvulkan-drivers= -Dgallium-drivers= -Dshader-cache=disabled -Dplatforms= \
      -Dglx=disabled -Degl=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled \
      -Dtools=[] -Dllvm=enabled -Dmesa-clc=enabled -Dprecomp-compiler=enabled -Dinstall-mesa-clc=true
    ninja -C "$HOST_DIR" -j "$JOBS" src/compiler/clc/mesa_clc src/compiler/spirv/vtn_bindgen2
  fi

  # 2. The Horizon cross build: Vulkan (NVK) only, static.
  wipe=(); [ -f "$BUILD/meson-private/coredata.dat" ] && wipe=(--wipe)
  meson setup "$BUILD" "${wipe[@]}" \
    --cross-file "$GEN/cross.txt" --native-file "$GEN/native.txt" \
    --default-library=static --prefix=/opt/devkitpro/portlibs/switch --libdir=lib \
    --buildtype=release -Doptimization=2 -Db_lto=false -Db_ndebug=true \
    -Dvulkan-drivers=nouveau -Dgallium-drivers= -Dgallium-rusticl=false -Dplatforms=switch \
    -Dglx=disabled -Degl=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled \
    -Dvideo-codecs= -Dshader-cache=enabled -Dxmlconfig=enabled -Dexpat=enabled -Dtools=[] \
    -Dllvm=disabled -Dshared-glapi=disabled -Dshared-llvm=disabled \
    -Dmesa-clc=system -Dprecomp-compiler=system -Dcpp_rtti=false -Dbuild-tests=false
fi

ninja -C "$BUILD" -j "$JOBS"
rm -rf -- "$DEST"
meson install -C "$BUILD" --destdir "$DEST"

SDK="$DEST/opt/devkitpro/portlibs/switch"
for pc in "$SDK"/lib/pkgconfig/*.pc; do sed -i 's|^prefix=.*|prefix=${pcfiledir}/../..|' "$pc"; done
[ -f "$SDK/lib/libvulkan.a" ] || { echo "no lib/libvulkan.a under $SDK" >&2; exit 1; }
echo
echo "Vulkan SDK: $SDK"
ls -la "$SDK/lib/libvulkan.a"
