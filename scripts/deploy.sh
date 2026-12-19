#!/usr/bin/env bash
# Cross-build riserbotd for the Pi (aarch64) and copy it over.
# Usage: scripts/deploy.sh [--no-build] [--run | --debug]
#   --debug: start riserbotd under gdbserver on the Pi (port GDB_PORT, default 2345) and wait for VS Code "Pi: riserbotd" (F5)
#   PI_HOST (default riserbot.local; prompted when unset on a terminal)  PI_USER (default pi)  PI_DIR (default riserbot under ~; may be absolute)
#   BUILD_TYPE (default Debug)  RB_STATIC (default ON; OFF = dynamic link, needs Pi glibc >= PC glibc)
# Flow (stops at the first failing step; each step prints ==> [n/4]):
#   ┌───────────────────────┐  --no-build
#   │ 1/4 cross-compile riserbotd on the PC ├──▶ prints Skipped, go to step 2
#   └───────────┬───────────┘
#               ▼
#   ┌───────────────────────┐
#   │ 2/4 create the directory on the Pi │
#   │ 3/4 rsync the executable to the Pi │
#   └───────────┬───────────┘
#               ▼
#   ┌─────────────────────────────────────────┐
#   │ 4/4 --run: run on the Pi  --debug: start gdbserver │
#   │     neither given: deploy only           │
#   └─────────────────────────────────────────┘
set -euo pipefail
src="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# An unset PI_HOST / PI_USER is asked for on an interactive terminal (Enter takes the default); not asked when the variable is set or when non-interactive (CI). An unset PI_DIR just uses its default
ask() { # ask <var> <prompt> <default>
  local v="${!1:-}"
  if [ -z "$v" ]; then
    if [ -t 0 ]; then read -r -p "$2 [$3]: " v; fi
    v="${v:-$3}"
  fi
  printf -v "$1" '%s' "$v"
}
ask PI_HOST "Pi host/IP" riserbot.local; ask PI_USER "Pi user" pi
host="$PI_HOST"; user="$PI_USER"; dir="${PI_DIR:-riserbot}"
# Resolve the Pi-side directory to ONE absolute path (PI_DIR may be relative to the Pi's $HOME, absolute, or ~/...)
pi_home="$(ssh "$user@$host" 'printf %s "$HOME"')" || { echo "cannot ssh to $user@$host" >&2; exit 1; }
case "$dir" in
  "~") dir="$pi_home" ;; "~/"*) dir="$pi_home/${dir#\~/}" ;; /*) ;; *) dir="$pi_home/$dir" ;;
esac
dir="${dir%/}"
type="${BUILD_TYPE:-Debug}"; out="$src/build/aarch64"
build=1; run=0; debug=0; port="${GDB_PORT:-2345}"
step() { echo "==> [$1/4] $2"; }
for a in "$@"; do case "$a" in --no-build) build=0;; --run) run=1;; --debug) debug=1;; *) echo "unknown: $a" >&2; exit 2;; esac; done

if [ $build = 1 ]; then
  step 1 "Cross-compiling riserbotd (aarch64, $type)"
  command -v aarch64-linux-gnu-gcc >/dev/null || { echo "missing: sudo apt install gcc-aarch64-linux-gnu" >&2; exit 1; }
  cmake -S "$src" -B "$out" -G Ninja -DCMAKE_BUILD_TYPE="$type" -DCMAKE_C_FLAGS="-g" -DRB_STATIC="${RB_STATIC:-ON}" \
        -DCMAKE_TOOLCHAIN_FILE="$src/cmake/aarch64-linux.cmake"
  cmake --build "$out" --target riserbotd
else
  step 1 "Skipped build (--no-build)"
fi

file "$out/riserbotd"
step 2 "Preparing $dir on the Pi"
ssh "$user@$host" "mkdir -p '$dir'"
step 3 "Copying riserbotd to the Pi"
rsync -av --progress "$out/riserbotd" "$user@$host:$dir/"
echo "deployed -> $user@$host:$dir/riserbotd"

env="RISERBOT_SOCK=/tmp/frontend.sock RISERBOT_CONFIG=/tmp/config.json RISERBOT_DEBUG=1"
if [ $run = 1 ]; then
  step 4 "Running riserbotd on the Pi"
  ssh -t "$user@$host" "cd '$dir' && $env ./riserbotd"
elif [ $debug = 1 ]; then
  step 4 "Starting gdbserver on the Pi"
  echo "gdbserver on $host:$port - press F5 in VS Code (Pi: riserbotd). Ctrl+C to stop."
  ssh -t "$user@$host" "command -v gdbserver >/dev/null || { echo 'Pi: sudo apt install gdbserver' >&2; exit 1; }; cd '$dir' && $env gdbserver :$port ./riserbotd"
else
  step 4 "Done (deployed only; add --run or --debug to start)"
fi
