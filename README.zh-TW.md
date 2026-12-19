# riserbot-backend

[English](README.md) | [繁體中文](README.zh-TW.md)

`riserbotd`：跑在 [RiserBot](https://github.com/the-riser-bot/riserbot) 的 Raspberry Pi CM4 上的背景服務。以 C 搭配 [Mongoose](https://github.com/cesanta/mongoose) 撰寫。

目前負責 UI 通道、設定、番茄鐘、裝置端 Wi-Fi 設定、桌面端通道（含轉送電腦控制指令）與螢幕背光。完整規劃見 [plan.md](https://github.com/the-riser-bot/riserbot/blob/master/docs/plan.md)，目前進度見 [history.md](https://github.com/the-riser-bot/riserbot/blob/master/docs/history.md)。

## 目錄
| 路徑 | 內容 |
|---|---|
| `src/` | riserbotd 原始碼 |
| `tests/` | 單元測試（C）與整合測試（Python） |
| `cmake/` | aarch64 交叉編譯 toolchain 檔 |
| `scripts/` | `deploy.sh`（交叉編譯並複製到 Pi）、`setup-debug.sh`（VS Code 遠端除錯） |
| `system/` | 安裝到 Pi 的 udev 與 polkit 規則 |
| `third_party/mongoose/` | 內附的 Mongoose |
| `external/contracts/` | 協定 schema（[riserbot-contracts](https://github.com/the-riser-bot/riserbot-contracts)，git submodule） |

## 取得程式碼
```bash
git clone --recursive https://github.com/the-riser-bot/riserbot-backend.git
```
clone 時忘了加 `--recursive`，就執行 `git submodule update --init`。

## 在 PC 建置與測試
只支援 Linux 或 WSL。需要 C 編譯器、CMake 3.20 以上、Python 3（沒有 Python 會略過兩項整合測試）。
```bash
cmake -S . -B build && cmake --build build && ctest --test-dir build
```
在本機執行：
```bash
echo '{"agent.token":"dev-token-1234"}' > /tmp/rb.json
RISERBOT_SOCK=/tmp/rb.sock RISERBOT_CONFIG=/tmp/rb.json ./build/riserbotd
```
接著在 [riserbot-frontend](https://github.com/the-riser-bot/riserbot-frontend) 讓 UI 連上它：`scripts/dev.sh --backend socket=/tmp/rb.sock`。

| 環境變數 | 用途 |
|---|---|
| `RISERBOT_SOCK` | UI socket 路徑 |
| `RISERBOT_CONFIG` | 設定檔路徑 |
| `RISERBOT_AGENT_URL` | 桌面端監聽位址（預設 `http://0.0.0.0:8000`） |
| `RISERBOT_BACKLIGHT` | 背光目錄（預設 `/sys/class/backlight`） |
| `RISERBOT_WEATHER_URL` | Open-Meteo 的位址（預設 `https://api.open-meteo.com`；測試時指向本機伺服器） |
| `RISERBOT_WEATHER_CACHE` | 最後一次成功的天氣資料（預設為設定檔同目錄的 `weather-cache.json`） |
| `RISERBOT_WEATHER_CA` | 驗證 Open-Meteo 憑證用的 CA bundle（預設 `/etc/ssl/certs/ca-certificates.crt`） |
| `RISERBOT_AIR_URL` | Open-Meteo 空氣品質 API 位址（預設 `https://air-quality-api.open-meteo.com`；設為空字串停用） |
| `RISERBOT_OTA_SOCK` | 系統更新提示用的 SWUpdate 進度 socket（預設 `/tmp/swupdateprog`；空字串停用） |
| `RISERBOT_DEBUG` | 設為 `1` 開啟詳細 log |
| `RISERBOT_LOG_DIR` | 依日期分檔的 log 目錄：`riserbotd-YYYY-MM-DD.log`、`ipc-YYYY-MM-DD.log`（預設 `/data/log`，不能寫就退回 `/var/log`）。IPC log 記錄前端往來的每一行，`token`/`password`/`psk`/`secret`/`apikey` 的字串值會遮成 `"***"` |

## Pi 開發環境
1. 用 Raspberry Pi Imager 燒錄 Raspberry Pi OS Lite 64-bit（trixie）；設定使用者、主機名稱 `riserbot`、啟用 ssh 並加入你的公鑰。
2. 在 PC 的 Git Bash 或 WSL，於 [riserbot-device](https://github.com/the-riser-bot/riserbot-device) 執行：
   ```bash
   PI_HOST=riserbot.local PI_USER=pi ./setup-pi.sh
   ```
   `PI_DSI_PORT` 預設為空：官方 7 吋螢幕交給 `display_auto_detect`，不改 `config.txt`。CM4 的螢幕接在 DSI0 時加上 `PI_DSI_PORT=dsi0`。
3. 重新開機，讓新群組、Wi-Fi 地區碼、螢幕 overlay 與背光權限生效。

## 部署到 Pi
需要 Linux 或 WSL，並安裝 `gcc-aarch64-linux-gnu`、CMake、Ninja、rsync。
```bash
PI_HOST=riserbot.local scripts/deploy.sh --run      # 交叉編譯、複製到 ~/riserbot、執行
PI_HOST=riserbot.local scripts/deploy.sh --debug    # 同上，但用 gdbserver 啟動（埠 2345）
```
要用 VS Code 遠端除錯：先執行一次 `scripts/setup-debug.sh <Pi 位址>`（需要 `gdb-multiarch` 與 C/C++ 擴充套件），啟動 `deploy.sh --debug`，再按 F5。「Pi: riserbot-frontend」這個設定預期 `riserbot-frontend` 放在本 repo 旁邊。

## 通訊
訊息格式定義在 [riserbot-contracts](https://github.com/the-riser-bot/riserbot-contracts)。
- riserbot-frontend ↔ riserbotd：本機 Unix socket `/run/riserbot/frontend.sock`（NDJSON）
- 桌面端 → riserbotd：`ws://riserbot.local:8000/ws/agent`。目前用預先共用的 token（配對尚未實作）：在 riserbotd 停止時，於 Pi 的 `/etc/riserbot/config.json` 設定 `"agent.token"`（8–63 個可列印 ASCII 字元）。見 [backend-agent-channel.md](https://github.com/the-riser-bot/riserbot/blob/master/docs/backend-agent-channel.md)。
- 桌面端 → riserbotd：`GET/POST http://riserbot.local:8000/api/config`，帶 `Authorization: Bearer <token>`
- 規劃中、尚未實作：經 PCIe 轉接卡開啟 PC、透過 USB CDC-ACM 與擴充模組通訊（COBS + CRC16）

## 第三方程式碼
mbedTLS 3.6.4（[Mbed-TLS/mbedtls](https://github.com/Mbed-TLS/mbedtls)，Apache-2.0 OR GPL-2.0-or-later）由 CMake 下載（驗證 SHA256，所以第一次 configure 需要網路）並靜態連結，用於 HTTPS；HTTPS 的測試另外需要 `openssl` 指令。

`third_party/mongoose/` 是 Mongoose 7.24（[cesanta/mongoose](https://github.com/cesanta/mongoose)），原樣內附、未修改。授權為 GPL-2.0-only 或商業授權（見 `mongoose.c` 檔頭）。RiserBot 以 GPL 選項建置；散布執行檔之前請再確認一次授權。
