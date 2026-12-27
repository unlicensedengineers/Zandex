#!/usr/bin/env bash
# What tools/build-world.sh needs on a fresh Ubuntu 24.04 (GitHub's
# ubuntu-24.04 runner, or a container): the packages of the Zandex WSL distro
# (docs/wsl-setup.md) minus QEMU and OVMF, which only running Zandex needs.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
SUDO=; [ "$(id -u)" = 0 ] || SUDO=sudo
$SUDO apt-get update -q
$SUDO apt-get install -y -q --no-install-recommends \
  build-essential clang lld llvm clang-20 lld-20 llvm-20 \
  cmake ninja-build meson make nasm pkg-config \
  autoconf automake libtool bison flex gawk gperf texinfo perl \
  python3 python3-pil git curl wget ca-certificates unzip xz-utils file \
  xorriso mtools dosfstools e2fsprogs parted zstd \
  libgmp-dev libmpc-dev libmpfr-dev libpng-dev libjpeg-dev \
  llvm-20-dev libclang-20-dev libclang-cpp20-dev libclc-20-dev libllvmspirvlib-20-dev \
  libclang-rt-20-dev zlib1g-dev spirv-tools glslang-tools python3-mako python3-yaml
