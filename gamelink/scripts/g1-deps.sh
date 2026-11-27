#!/usr/bin/env bash
# Install the MSYS2 UCRT64 packages needed to build gamelink-host on Windows.
# Run once inside an MSYS2 UCRT64 shell. Mirrors .github/workflows/ci-windows.yml,
# plus the static-Qt pkg-config deps (libtiff, harfbuzz, ...) that CI gets implicitly.
set -euo pipefail
T=ucrt-x86_64
pacman -Syu --noconfirm
pacman -S --needed --noconfirm git \
  mingw-w64-$T-boost mingw-w64-$T-cmake mingw-w64-$T-cppwinrt mingw-w64-$T-curl-winssl \
  mingw-w64-$T-miniupnpc mingw-w64-$T-nlohmann-json mingw-w64-$T-onevpl mingw-w64-$T-openssl \
  mingw-w64-$T-opus mingw-w64-$T-toolchain mingw-w64-$T-qt6-static mingw-w64-$T-MinHook \
  mingw-w64-$T-nsis mingw-w64-$T-ninja \
  mingw-w64-$T-libtiff mingw-w64-$T-harfbuzz mingw-w64-$T-freetype \
  mingw-w64-$T-double-conversion mingw-w64-$T-md4c
cmake --version | head -1
gcc --version | head -1
