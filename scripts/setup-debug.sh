#!/usr/bin/env bash
# Set up VS Code remote debugging: ask for the Pi's IP, copy launch.json.example to <repo>/.vscode/launch.json,
# and replace the localhost in miDebuggerServerAddress with that IP.
# Usage: scripts/setup-debug.sh [PI_IP]     (asked interactively when PI_IP is omitted; the PI_HOST environment variable is the default)
#   GDB_PORT (default 2345)
# Flow:
#   get the IP -> validate it -> if launch.json exists, ask before overwriting (backed up as .bak) -> copy the example and replace the address
#   each step prints ==> [n/4] while running
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/.." && pwd)"
example="$here/launch.json.example"
target="$root/.vscode/launch.json"
port="${GDB_PORT:-2345}"

step() { echo "==> [$1/4] $2"; }
step 1 "Reading the Pi address"
[ -f "$example" ] || { echo "missing: $example" >&2; exit 1; }

ip="${1:-}"
if [ -z "$ip" ]; then
  def="${PI_HOST:-}"
  read -r -p "Pi IP${def:+ [$def]}: " ip
  ip="${ip:-$def}"
fi
# IPv4 or a host name (e.g. riserbot.local) is accepted
[[ "$ip" =~ ^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?$ ]] || { echo "invalid IP/host: '$ip'" >&2; exit 2; }

step 2 "Checking the address and any existing launch.json"
mkdir -p "$root/.vscode"
if [ -f "$target" ]; then
  read -r -p "$target already exists. Overwrite? (the old file is backed up as launch.json.bak) [y/N] " ans
  [[ "$ans" =~ ^[Yy]$ ]] || { echo "canceled"; exit 0; }
  cp "$target" "$target.bak"
fi

step 3 "Writing $target"
sed "s|\"localhost:[0-9]*\"|\"$ip:$port\"|" "$example" > "$target"
grep -q "\"$ip:$port\"" "$target" || { echo "failed to set miDebuggerServerAddress" >&2; exit 1; }

step 4 "Done"
echo "wrote $target  (miDebuggerServerAddress = $ip:$port)"
echo "next: PI_HOST=$ip scripts/deploy.sh --debug   then F5 on \"Pi: riserbotd\""
