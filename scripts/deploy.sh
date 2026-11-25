#!/usr/bin/env bash
# Cross-build riserbotd for the Pi (aarch64) and copy it over.
# Usage: scripts/deploy.sh [--no-build] [--run | --debug]
#   --debug: start riserbotd under gdbserver on the Pi (port GDB_PORT, default 2345) and wait for VS Code "Pi: riserbotd" (F5)
#   PI_HOST (default riserbot.local)  PI_USER (default pi)  PI_DIR (default ~/riserbot)
#   BUILD_TYPE (default Debug)  RB_STATIC (default ON; OFF = dynamic link, needs Pi glibc >= PC glibc)
set -euo pipefail
src="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
host="${PI_HOST:-riserbot.local}"; user="${PI_USER:-pi}"; dir="${PI_DIR:-riserbot}"
type="${BUILD_TYPE:-Debug}"; out="$src/build/aarch64"
build=1; run=0; debug=0; port="${GDB_PORT:-2345}"
for a in "$@"; do case "$a" in --no-build) build=0;; --run) run=1;; --debug) debug=1;; *) echo "unknown: $a" >&2; exit 2;; esac; done

if [ $build = 1 ]; then
  command -v aarch64-linux-gnu-gcc >/dev/null || { echo "missing: sudo apt install gcc-aarch64-linux-gnu" >&2; exit 1; }
  cmake -S "$src" -B "$out" -G Ninja -DCMAKE_BUILD_TYPE="$type" -DCMAKE_C_FLAGS="-g" -DRB_STATIC="${RB_STATIC:-ON}" \
        -DCMAKE_TOOLCHAIN_FILE="$src/cmake/aarch64-linux.cmake"
  cmake --build "$out" --target riserbotd
fi

file "$out/riserbotd"
ssh "$user@$host" "mkdir -p ~/$dir"
rsync -av --progress "$out/riserbotd" "$user@$host:$dir/"
echo "deployed -> $user@$host:~/$dir/riserbotd"

env="RISERBOT_SOCK=/tmp/ui.sock RISERBOT_CONFIG=/tmp/config.json RISERBOT_DEBUG=1"
if [ $run = 1 ]; then
  ssh -t "$user@$host" "cd ~/$dir && $env ./riserbotd"
elif [ $debug = 1 ]; then
  echo "gdbserver on $host:$port - press F5 in VS Code (Pi: riserbotd). Ctrl+C to stop."
  ssh -t "$user@$host" "command -v gdbserver >/dev/null || { echo 'Pi: sudo apt install gdbserver' >&2; exit 1; }; cd ~/$dir && $env gdbserver :$port ./riserbotd"
fi
