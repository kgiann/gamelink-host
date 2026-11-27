#!/usr/bin/env bash
# Wake g1 with Wake-on-LAN if SSH does not answer, then wait until it does.
set -euo pipefail
# The MAC and broadcast address are local details and are not kept in git: they come from the environment or from
# an untracked config file, ~/.config/gamelink/host.env by default (see gamelink/README.md).
CONFIG="${GAMELINK_CONFIG:-$HOME/.config/gamelink/host.env}"
if [ -f "$CONFIG" ]; then
  set -a
  # shellcheck disable=SC1090
  . "$CONFIG"
  set +a
fi
HOST="${GAMELINK_HOST:-g1}"
MAC="${GAMELINK_HOST_MAC:-}"
BROADCAST="${GAMELINK_BROADCAST:-}"

ssh -o ConnectTimeout=5 -o BatchMode=yes "$HOST" 'echo' >/dev/null 2>&1 && exit 0

if [ -z "$MAC" ] || [ -z "$BROADCAST" ]; then
  echo "$HOST is not answering and cannot be woken: set GAMELINK_HOST_MAC and GAMELINK_BROADCAST in $CONFIG" >&2
  exit 1
fi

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
  ssh -o ConnectTimeout=10 -o BatchMode=yes "$HOST" 'echo' >/dev/null 2>&1 && exit 0
  sleep 5
done
echo "$HOST did not wake" >&2
exit 1
