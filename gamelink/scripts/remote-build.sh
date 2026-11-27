#!/usr/bin/env bash
# From the Mac: push the current branch, wake g1 if needed, and build it there.
# Usage: gamelink/scripts/remote-build.sh [--reconfigure]
set -euo pipefail
HOST="${GAMELINK_HOST:-g1}"
MAC="${GAMELINK_HOST_MAC:-}"
BROADCAST="${GAMELINK_BROADCAST:-}"
REMOTE_REPO='C:\Users\kgiann\code\gamelink-host'

branch="$(git branch --show-current)"
git push -q origin "$branch"

if ! ssh -o ConnectTimeout=5 -o BatchMode=yes "$HOST" 'echo' >/dev/null 2>&1; then
  echo "waking $HOST"
  python3 -I - "$MAC" "$BROADCAST" <<'EOF'
import socket, sys
mac = bytes.fromhex(sys.argv[1].replace(':', ''))
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
for port in (9, 7):
    s.sendto(b'\xff' * 6 + mac * 16, (sys.argv[2], port))
EOF
  for _ in $(seq 1 12); do
    ssh -o ConnectTimeout=10 -o BatchMode=yes "$HOST" 'echo' >/dev/null 2>&1 && break
    sleep 5
  done
fi

ssh -o BatchMode=yes -o ServerAliveInterval=30 "$HOST" \
  "powershell -NoProfile -ExecutionPolicy Bypass -File $REMOTE_REPO\\gamelink\\scripts\\g1-build.ps1 $branch $*"
