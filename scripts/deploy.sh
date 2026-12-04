#!/usr/bin/env bash
# Cross-build riserbotd for the Pi (aarch64) and copy it over.
# Usage: scripts/deploy.sh [--no-build] [--run | --debug]
#   --debug: start riserbotd under gdbserver on the Pi (port GDB_PORT, default 2345) and wait for VS Code "Pi: riserbotd" (F5)
#   PI_HOST (default riserbot.local; prompted when unset on a terminal)  PI_USER (default pi)  PI_DIR (default ~/riserbot)
#   BUILD_TYPE (default Debug)  RB_STATIC (default ON; OFF = dynamic link, needs Pi glibc >= PC glibc)
# 流程（任一步失敗就停止；執行時每步會印 ==> [n/4]）：
#   ┌───────────────────────┐  --no-build
#   │ 1/4 PC 交叉編譯 riserbotd ├─────────────▶ 印出 Skipped，直接進第 2 步
#   └───────────┬───────────┘
#               ▼
#   ┌───────────────────────┐
#   │ 2/4 在 Pi 建立目錄       │
#   │ 3/4 rsync 執行檔到 Pi    │
#   └───────────┬───────────┘
#               ▼
#   ┌─────────────────────────────────────────┐
#   │ 4/4 --run：Pi 上直接執行  --debug：啟動 gdbserver │
#   │     都沒給：只部署                           │
#   └─────────────────────────────────────────┘
set -euo pipefail
src="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# 未設定的 PI_HOST / PI_USER / PI_DIR 在互動終端機下會詢問（Enter 採預設值）；已設環境變數或非互動(CI)則不問
ask() { # ask <var> <prompt> <default>
  local v="${!1:-}"
  if [ -z "$v" ]; then
    if [ -t 0 ]; then read -r -p "$2 [$3]: " v; fi
    v="${v:-$3}"
  fi
  printf -v "$1" '%s' "$v"
}
ask PI_HOST "Pi host/IP" riserbot.local; ask PI_USER "Pi user" pi; ask PI_DIR "Pi dir (under ~)" riserbot
host="$PI_HOST"; user="$PI_USER"; dir="$PI_DIR"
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
step 2 "Preparing ~/$dir on the Pi"
ssh "$user@$host" "mkdir -p ~/$dir"
step 3 "Copying riserbotd to the Pi"
rsync -av --progress "$out/riserbotd" "$user@$host:$dir/"
echo "deployed -> $user@$host:~/$dir/riserbotd"

env="RISERBOT_SOCK=/tmp/frontend.sock RISERBOT_CONFIG=/tmp/config.json RISERBOT_DEBUG=1"
if [ $run = 1 ]; then
  step 4 "Running riserbotd on the Pi"
  ssh -t "$user@$host" "cd ~/$dir && $env ./riserbotd"
elif [ $debug = 1 ]; then
  step 4 "Starting gdbserver on the Pi"
  echo "gdbserver on $host:$port - press F5 in VS Code (Pi: riserbotd). Ctrl+C to stop."
  ssh -t "$user@$host" "command -v gdbserver >/dev/null || { echo 'Pi: sudo apt install gdbserver' >&2; exit 1; }; cd ~/$dir && $env gdbserver :$port ./riserbotd"
else
  step 4 "Done (deployed only; add --run or --debug to start)"
fi
