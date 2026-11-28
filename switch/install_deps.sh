#!/usr/bin/env bash
# Host packages for the Switch build (Ubuntu 24.04 / WSL2, as root): the Mesa NVK
# driver's host tools and cross build (switch/build_mesa.sh) and the recompiler
# (switch/recomp.sh). devkitPro (switch-dev, switch-zlib, switch-libexpat and
# switch-libzstd) is installed separately and found through DEVKITPRO;
# switch/setup.sh does both and needs this only for --build-mesa.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
apt-get update -q
apt-get install -y -q --no-install-recommends \
    clang-18 lld-18 llvm-18-dev libclang-18-dev libclang-cpp18-dev libclc-18 libclc-18-dev \
    libllvmspirvlib-18-dev spirv-tools spirv-headers glslang-tools \
    flex bison pkg-config python3-pip python3-mako python3-yaml python3-packaging \
    zlib1g-dev libzstd-dev libexpat1-dev git curl ca-certificates ninja-build cmake
# Meson >= 1.4 (the distribution's is 1.3).
pip install -q --break-system-packages --upgrade 'meson>=1.4'
# Rust for NAK, Mesa's Maxwell compiler: the wrapper in mesa-switch builds it
# for aarch64-unknown-linux-gnu and links the objects into the Horizon program.
if [ ! -x "$HOME/.cargo/bin/rustup" ]; then
    curl -sSf https://sh.rustup.rs | sh -s -- -y -q --profile minimal
fi
. "$HOME/.cargo/env"
rustup target add aarch64-unknown-linux-gnu
export LIBCLANG_PATH=/usr/lib/llvm-18/lib
command -v bindgen >/dev/null || cargo install -q bindgen-cli
command -v cbindgen >/dev/null || cargo install -q cbindgen
meson --version; rustc --version; bindgen --version; cbindgen --version
