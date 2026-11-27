#!/usr/bin/env bash
# From the Mac: push the current commit straight to g1 (no GitHub), wake it if needed, and build it there.
# Usage: gamelink/scripts/remote-build.sh [--reconfigure]
# One-time: git remote add g1 ssh://g1/c/Users/kgiann/code/gamelink-host
#           git config remote.g1.uploadpack "C:/msys64/usr/bin/env.exe PATH=/usr/bin git-upload-pack"
#           git config remote.g1.receivepack "C:/msys64/usr/bin/env.exe PATH=/usr/bin git-receive-pack"
set -euo pipefail
HOST="${GAMELINK_HOST:-g1}"
REMOTE_REPO='C:\Users\kgiann\code\gamelink-host'
cd "$(dirname "$0")/../.."

"$(dirname "$0")/wake-g1.sh"

branch="$(git branch --show-current)"
git push -q --force g1 "HEAD:refs/heads/$branch"

# Switch g1's checkout first: the build scripts themselves come from the pushed branch.
ssh -o BatchMode=yes "$HOST" "C:\\msys64\\usr\\bin\\git.exe -C $REMOTE_REPO checkout -q -f $branch"
ssh -o BatchMode=yes -o ServerAliveInterval=30 "$HOST" \
  "powershell -NoProfile -ExecutionPolicy Bypass -File $REMOTE_REPO\\gamelink\\scripts\\g1-build.ps1 $*"
