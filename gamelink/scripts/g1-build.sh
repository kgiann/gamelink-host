#!/usr/bin/env bash
# Build gamelink-host on Windows (MSYS2 UCRT64).
# Usage: g1-build.sh [branch] [--reconfigure] [--tests] [--filter=GTEST_FILTER] [--tests-while-streaming]
# --tests turns on BUILD_TESTS (it stays on in the build directory) and runs test_sunshine afterwards.
# test_sunshine creates real virtual pads, keyboards and mice and switches the default audio device, so it refuses to
# run while the installed host is streaming unless --tests-while-streaming is given.
# Native Node.js is required for the web UI (winget install OpenJS.NodeJS.LTS).
set -euo pipefail
export PATH="$PATH:/c/Program Files/nodejs"
cd "$(dirname "$0")/../.."

branch="" reconfigure=0 tests=0 filter="" while_streaming=0
for arg in "$@"; do
  case "$arg" in
    --reconfigure) reconfigure=1 ;;
    --tests) tests=1 ;;
    --filter=*) tests=1 filter="${arg#--filter=}" ;;
    --tests-while-streaming) while_streaming=1 ;;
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
if [ "$tests" = 1 ] && ! grep -q '^BUILD_TESTS:BOOL=ON' build/CMakeCache.txt; then
  cmake -B build -DBUILD_TESTS=ON
fi
ninja -C build
echo "built $(git rev-parse --short HEAD) on $(git branch --show-current): build/gamelink.exe, build/tools/gamelinksvc.exe"

if [ "$tests" = 1 ] && [ "$while_streaming" = 0 ] &&
  curl -s -m 5 http://localhost:47989/serverinfo 2>/dev/null | grep -q SUNSHINE_SERVER_BUSY; then
  echo "not running test_sunshine: GameLink is streaming, and the tests would disturb its pads and audio" >&2
  echo "run the tests after the stream, or pass --tests-while-streaming" >&2
  exit 3
fi

if [ "$tests" = 1 ]; then
  cd build/tests
  ./test_sunshine.exe ${filter:+--gtest_filter="$filter"}
fi
