#!/usr/bin/env bash
# 設定 VS Code 遠端除錯環境：詢問 Pi 的 IP，把 launch.json.example 複製到 <repo>/.vscode/launch.json，
# 並把 miDebuggerServerAddress 的 localhost 換成該 IP。
# Usage: scripts/setup-debug.sh [PI_IP]     （省略 PI_IP 時會互動詢問；PI_HOST 環境變數可作預設值）
#   GDB_PORT (default 2345)
# 流程：
#   取得 IP -> 檢查格式 -> 已有 launch.json 則詢問是否覆蓋(備份為 .bak) -> 複製 example 並替換位址
#   執行時每步會印 ==> [n/4]
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../../.." && pwd)"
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
# 允許 IPv4 或主機名稱（例如 riserbot.local）
[[ "$ip" =~ ^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?$ ]] || { echo "invalid IP/host: '$ip'" >&2; exit 2; }

step 2 "Checking the address and any existing launch.json"
mkdir -p "$root/.vscode"
if [ -f "$target" ]; then
  read -r -p "$target 已存在，覆蓋？(原檔備份為 launch.json.bak) [y/N] " ans
  [[ "$ans" =~ ^[Yy]$ ]] || { echo "canceled"; exit 0; }
  cp "$target" "$target.bak"
fi

step 3 "Writing $target"
sed "s|\"localhost:[0-9]*\"|\"$ip:$port\"|" "$example" > "$target"
grep -q "\"$ip:$port\"" "$target" || { echo "failed to set miDebuggerServerAddress" >&2; exit 1; }

step 4 "Done"
echo "wrote $target  (miDebuggerServerAddress = $ip:$port)"
echo "next: PI_HOST=$ip scripts/deploy.sh --debug   then F5 on \"Pi: riserbotd\""
