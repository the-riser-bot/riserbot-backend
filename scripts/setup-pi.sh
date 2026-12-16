#!/usr/bin/env bash
# 一次性設定 Pi 開發環境：用 ssh 安裝 Qt 6 執行／開發套件與除錯工具，建立 riserbot 群組、目錄與 eglfs 環境變數，
# 以及裝置端 Wi-Fi 設定需要的 NetworkManager 權限與無線地區碼（plan.md F9）。
# 適用官方 Raspberry Pi OS Lite 64-bit（trixie）；可重複執行。
# Usage: scripts/setup-pi.sh        PI_HOST (default riserbot.local; prompted when unset)  PI_USER (default pi)  PI_DSI_PORT (default empty; dsi0 for CM4)
# 流程（任一步失敗就停止）：
#   ┌───────────────────────┐
#   │ 1. ssh 連線測試          │
#   └───────────┬───────────┘
#               ▼
#   ┌───────────────────────┐  不是 arm64 trixie  ┌──────────────┐
#   │ 2. 檢查系統版本           ├───────────────────▶│ 印出偵測結果後結束 │
#   └───────────┬───────────┘                    └──────────────┘
#               ▼
#   ┌───────────────────────┐
#   │ 3. apt 安裝套件          │
#   └───────────┬───────────┘
#               ▼
#   ┌───────────────────────┐
#   │ 4. 群組  5. 目錄  6. Qt   │（同一次 ssh 在 Pi 上執行，少問一次 sudo 密碼）
#   │ 7. Wi-Fi 權限與地區碼     │（polkit 規則先用 scp 複製過去）
#   │ 8. DSI 螢幕 overlay      │（預設交給 display_auto_detect；PI_DSI_PORT 才加 dtoverlay）
#   │ 9. 背光寫入權限          │（udev 規則先用 scp 複製過去）
#   └───────────┬───────────┘
#               ▼
#        印出版本與下一步指令
set -euo pipefail
bl_rules="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)/system/udev/60-riserbot-backlight.rules"
rules="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)/system/polkit/50-riserbot-network.rules"
ask() { # ask <var> <prompt> <default>
  local v="${!1:-}"
  if [ -z "$v" ]; then
    if [ -t 0 ]; then read -r -p "$2 [$3]: " v; fi
    v="${v:-$3}"
  fi
  printf -v "$1" '%s' "$v"
}
step() { echo "==> [$1/9] $2"; }
ask PI_HOST "Pi host/IP" riserbot.local; ask PI_USER "Pi user" pi
# 空 = 不加 overlay（官方 7 吋螢幕由 display_auto_detect 偵測，3A+ 接 DSI1 屬此類）；CM4 接 DSI0 要設 dsi0
PI_DSI_PORT="${PI_DSI_PORT:-}"
case "$PI_DSI_PORT" in ""|dsi0|dsi1) ;; *) echo "PI_DSI_PORT must be empty, dsi0 or dsi1 (got '$PI_DSI_PORT')" >&2; exit 1;; esac
target="$PI_USER@$PI_HOST"

# 套件名稱依 Debian 13 trixie（Qt 6.8）
pkgs=(
  # Qt 執行環境：riserbot-frontend 需要 Quick、QuickControls2 (Material)、Network；libqt6opengl6 含 eglfs 平台外掛
  libqt6quick6 libqt6quickcontrols2-6 libqt6network6 libqt6opengl6 qt6-qpa-plugins
  qt6-svg-plugins   # 「關於」頁的 SVG logo
  qml6-module-qtqml qml6-module-qtqml-workerscript qml6-module-qtquick
  qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-shapes
  qml6-module-qtquick-templates qml6-module-qtquick-window
  # eglfs 用的 KMS/DRM 與觸控（不需要桌面環境）、繁中字型
  libgl1-mesa-dri libegl1 libgles2 libgbm1 libinput10 libxkbcommon0 fontconfig fonts-noto-cjk
  # 開發工具：部署 (rsync)、遠端除錯 (gdbserver)、IPC 檢查 (socat)、hostname.local (avahi)
  rsync gdbserver socat jq evtest libinput-tools avahi-daemon
  # 在 Pi 上建置 riserbot-frontend
  build-essential cmake ninja-build qt6-base-dev qt6-base-dev-tools qt6-declarative-dev
  qt6-declarative-dev-tools qt6-tools-dev qt6-tools-dev-tools qt6-l10n-tools
  # 裝置端 Wi-Fi 設定：riserbotd 呼叫 nmcli；CM4 無線韌體與法規資料庫
  network-manager polkitd firmware-brcm80211 wireless-regdb
)

step 1 "Checking ssh connection"
ssh "$target" true || { echo "ssh to $target failed" >&2; exit 1; }

step 2 "Checking target OS"
os=$(ssh "$target" '. /etc/os-release; echo "$VERSION_CODENAME $(dpkg --print-architecture)"')
if [ "$os" != "trixie arm64" ]; then
  echo "unsupported system: '$os' (need Raspberry Pi OS Lite 64-bit, 'trixie arm64')" >&2; exit 1
fi

step 3 "Installing packages"
ssh -t "$target" "sudo apt-get update && sudo apt-get install -y ${pkgs[*]}"

scp -q "$rules" "$target:.riserbot-network.rules"
scp -q "$bl_rules" "$target:.riserbot-backlight.rules"

# 步驟 4-7 在 Pi 上執行；內容以引數傳入（不走 stdin，sudo 才能在終端機詢問密碼）
remote=$(cat <<'EOF'
set -eu
u="$(id -un)"
echo "==> [4/9] Configuring user groups"
# eglfs 直接開 /dev/dri 與 /dev/input；riserbot 群組供前後端共用 socket 與設定
sudo groupadd -r -f riserbot
sudo usermod -aG video,render,input,riserbot "$u"
echo "==> [5/9] Creating directories"
# ~/riserbot：後端 deploy.sh 的目的地；/etc/riserbot：設定檔；/run/riserbot：frontend.sock（plan.md：群組 riserbot、0770）
mkdir -p "$HOME/riserbot"
sudo install -d -m 0750 -o "$u" -g riserbot /etc/riserbot
echo "d /run/riserbot 0770 $u riserbot -" | sudo tee /etc/tmpfiles.d/riserbot.conf >/dev/null
sudo systemd-tmpfiles --create /etc/tmpfiles.d/riserbot.conf
echo "==> [6/9] Configuring Qt environment"
# 從 ssh 啟動 UI 時直接畫在 KMS 上
echo "export QT_QPA_PLATFORM=eglfs" | sudo tee /etc/profile.d/riserbot-qt.sh >/dev/null
echo "==> [7/9] Configuring Wi-Fi permissions and country"
sudo install -d -m 0755 /etc/polkit-1/rules.d
sudo install -m 0644 "$HOME/.riserbot-network.rules" /etc/polkit-1/rules.d/50-riserbot-network.rules
rm -f "$HOME/.riserbot-network.rules"
echo "options cfg80211 ieee80211_regdom=TW" | sudo tee /etc/modprobe.d/riserbot-wifi.conf >/dev/null
# Raspberry Pi OS 預設以 rfkill 封鎖無線，只設地區碼不會解除，需要手動自己解除
sudo rfkill unblock wifi
sudo nmcli radio wifi on
echo "==> [8/9] DSI display overlay"
# 預設不動 config.txt：官方 7 吋螢幕由 display_auto_detect 偵測（3A+ 接 DSI1：背光節點 10-0045）。
# CM4 的 DSI0 偵測不到，要以 PI_DSI_PORT=dsi0 明確加上；已有就不重複加。
cfg=/boot/firmware/config.txt
if [ -n "$dsi_port" ]; then
  line="dtoverlay=vc4-kms-dsi-7inch,$dsi_port"
  grep -qxF "$line" "$cfg" || echo "$line" | sudo tee -a "$cfg" >/dev/null
else
  echo "    PI_DSI_PORT not set: leaving $cfg alone (display_auto_detect)"
  grep -n "vc4-kms-dsi-7inch" "$cfg" || true   # 舊版腳本寫過的行會讓假的背光節點出現，請自行檢查
fi
echo "==> [9/9] Allowing the riserbot group to set the backlight"
sudo install -m 0644 "$HOME/.riserbot-backlight.rules" /etc/udev/rules.d/60-riserbot-backlight.rules
rm -f "$HOME/.riserbot-backlight.rules"
sudo udevadm control --reload
sudo udevadm trigger --subsystem-match=backlight --action=add
EOF
)
ssh -t "$target" "dsi_port='$PI_DSI_PORT'; $remote"

# 版本只供參考，查不到不算設定失敗
ssh "$target" 'cmake --version | head -1; qmake6 -query QT_VERSION' || echo "warning: could not read cmake/Qt versions" >&2
echo "done. Reboot the Pi so the new groups, the Wi-Fi country and the DSI overlay and the backlight permission take effect."
echo "next (in riserbot-backend):  PI_HOST=$PI_HOST PI_USER=$PI_USER scripts/deploy.sh --run"
echo "next (in riserbot-frontend): PI_HOST=$PI_HOST PI_USER=$PI_USER scripts/deploy.sh --run"
