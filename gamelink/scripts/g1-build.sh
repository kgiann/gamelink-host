#!/usr/bin/env bash
# Build gamelink-host on Windows (MSYS2 UCRT64). Usage: g1-build.sh [branch] [--reconfigure]
# Native Node.js is required for the web UI (winget install OpenJS.NodeJS.LTS).
set -euo pipefail
export PATH="$PATH:/c/Program Files/nodejs"
cd "$(dirname "$0")/../.."

branch="" reconfigure=0
for arg in "$@"; do
  case "$arg" in
    --reconfigure) reconfigure=1 ;;
    *) branch="$arg" ;;
  esac
done

# The Mac pushes commits straight into this repo (remote "g1"), so just switch to the pushed branch.
if [ -n "$branch" ]; then
  git checkout -q -f "$branch"
fi
git submodule update --init --recursive --depth 1 -q

if [ "$reconfigure" = 1 ] || [ ! -f build/build.ninja ]; then
  cmake -B build -G Ninja -S . \
    -DBUILD_DOCS=OFF -DBUILD_TESTS=OFF \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DSUNSHINE_ASSETS_DIR=assets
fi
ninja -C build
echo "built $(git rev-parse --short HEAD) on $(git branch --show-current): build/sunshine.exe"
