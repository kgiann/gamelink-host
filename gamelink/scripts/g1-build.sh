#!/usr/bin/env bash
# Build gamelink-host on Windows (MSYS2 UCRT64).
# Usage: g1-build.sh [branch] [--reconfigure] [--tests] [--filter=GTEST_FILTER] [--tests-while-streaming]
# --tests turns on BUILD_TESTS (it stays on in the build directory) and runs test_sunshine afterwards.
# test_sunshine creates real virtual pads, keyboards and mice and switches the default audio device, so it refuses to
# run while a client is connected to the installed host unless --tests-while-streaming is given (exit code 3).
# /serverinfo alone can't tell: it stays SUNSHINE_SERVER_BUSY while the Big Picture app session is open, even with
# no client connected. So the host's log decides: CLIENT CONNECTED adds a client, CLIENT DISCONNECTED or a ping
# timeout removes one. GAMELINK_LOG overrides the log's path.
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

# Prints how many clients the installed host's log shows as connected, or "unknown" if the log can't be read.
# The service starts a new log each time it starts, so the count starts from zero then.
connected_clients() {
  local log="${GAMELINK_LOG:-/c/Program Files/GameLink/config/gamelink.log}"
  if [ ! -r "$log" ]; then
    echo unknown
    return
  fi
  { grep -aE 'CLIENT (DIS)?CONNECTED|: Ping Timeout' "$log" || true; } | awk '
    /CLIENT CONNECTED/ { n++; next }
    { if (n > 0) n-- }
    END { print n + 0 }'
}

if [ "$tests" = 1 ] && [ "$while_streaming" = 0 ] &&
  curl -s -m 5 http://localhost:47989/serverinfo 2>/dev/null | grep -q SUNSHINE_SERVER_BUSY; then
  clients="$(connected_clients)"
  if [ "$clients" != 0 ]; then
    if [ "$clients" = unknown ]; then
      echo "not running test_sunshine: GameLink is busy and its log can't be read to tell if a client is connected" >&2
    else
      echo "not running test_sunshine: $clients client(s) connected to GameLink, and the tests would disturb its pads and audio" >&2
    fi
    echo "run the tests after the stream, or pass --tests-while-streaming" >&2
    exit 3
  fi
  echo "GameLink is busy but no client is connected (its log), running the tests"
fi

if [ "$tests" = 1 ]; then
  cd build/tests
  ./test_sunshine.exe ${filter:+--gtest_filter="$filter"}
fi
