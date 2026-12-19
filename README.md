# riserbot-backend

[English](README.md) | [繁體中文](README.zh-TW.md)

`riserbotd`, the service that runs on the [RiserBot](https://github.com/the-riser-bot/riserbot) Raspberry Pi CM4. Written in C with [Mongoose](https://github.com/cesanta/mongoose).

It currently handles the UI channel, settings, the Pomodoro timer, on-device Wi-Fi setup, the desktop agent channel (including relaying PC control commands) and the screen backlight. The full plan is in [plan.md](https://github.com/the-riser-bot/riserbot/blob/master/docs/plan.md); current status is in [history.md](https://github.com/the-riser-bot/riserbot/blob/master/docs/history.md).

## Layout
| Path | Contents |
|---|---|
| `src/` | riserbotd sources |
| `tests/` | Unit tests (C) and integration tests (Python) |
| `cmake/` | aarch64 cross-compile toolchain file |
| `scripts/` | `deploy.sh` (cross-build and copy to the Pi), `setup-debug.sh` (VS Code remote debugging) |
| `system/` | udev and polkit rules installed on the Pi |
| `third_party/mongoose/` | Vendored Mongoose |
| `external/contracts/` | Protocol schemas ([riserbot-contracts](https://github.com/the-riser-bot/riserbot-contracts), git submodule) |

## Get the code
```bash
git clone --recursive https://github.com/the-riser-bot/riserbot-backend.git
```
Already cloned without `--recursive`? Run `git submodule update --init`.

## Build and test on a PC
Linux or WSL only. Needs a C compiler, CMake 3.20+ and Python 3 (without Python the integration tests are skipped; the HTTPS test also needs the `openssl` command). The first configure downloads mbedTLS 3.6.4 (checksum-verified), so it needs an internet connection.
```bash
cmake -S . -B build && cmake --build build && ctest --test-dir build
```
To run it locally:
```bash
echo '{"agent.token":"dev-token-1234"}' > /tmp/rb.json
RISERBOT_SOCK=/tmp/rb.sock RISERBOT_CONFIG=/tmp/rb.json ./build/riserbotd
```
Then point the UI at it from [riserbot-frontend](https://github.com/the-riser-bot/riserbot-frontend): `scripts/dev.sh --backend socket=/tmp/rb.sock`.

| Environment variable | Meaning |
|---|---|
| `RISERBOT_SOCK` | Path of the UI socket |
| `RISERBOT_CONFIG` | Path of the settings file |
| `RISERBOT_AGENT_URL` | Listen address for the desktop agent (default `http://0.0.0.0:8000`) |
| `RISERBOT_BACKLIGHT` | Backlight directory (default `/sys/class/backlight`) |
| `RISERBOT_WEATHER_URL` | Open-Meteo base URL (default `https://api.open-meteo.com`; tests point it at a local server) |
| `RISERBOT_WEATHER_CACHE` | Last successful weather data (default `weather-cache.json` next to the settings file) |
| `RISERBOT_WEATHER_CA` | CA bundle used to verify Open-Meteo's certificate (default `/etc/ssl/certs/ca-certificates.crt`) |
| `RISERBOT_AIR_URL` | Open-Meteo air-quality base URL (default `https://air-quality-api.open-meteo.com`; set to an empty string to disable) |
| `RISERBOT_OTA_SOCK` | SWUpdate progress socket for the system-update notice (default `/tmp/swupdateprog`; empty string disables) |
| `RISERBOT_DEBUG` | Set to `1` for verbose logs |
| `RISERBOT_LOG_DIR` | Directory for the dated logs `riserbotd-YYYY-MM-DD.log` and `ipc-YYYY-MM-DD.log` (default `/data/log`, falls back to `/var/log`). The IPC log records every frontend line in both directions with `token`/`password`/`psk`/`secret`/`apikey` string values masked as `"***"` |

## Pi development environment
1. Flash Raspberry Pi OS Lite 64-bit (trixie) with Raspberry Pi Imager; set the user, set the hostname to `riserbot`, enable ssh and add your public key.
2. From [riserbot-device](https://github.com/the-riser-bot/riserbot-device), in Git Bash or WSL on your PC, run:
   ```bash
   PI_HOST=riserbot.local PI_USER=pi ./setup-pi.sh
   ```
   `PI_DSI_PORT` is empty by default: the official 7" display is left to `display_auto_detect` and `config.txt` is not changed. On a CM4 with the display on DSI0, add `PI_DSI_PORT=dsi0`.
3. Reboot the Pi so the new groups, the Wi-Fi country, the display overlay and the backlight permission take effect.

## Deploy to the Pi
Needs Linux or WSL with `gcc-aarch64-linux-gnu`, CMake, Ninja and rsync.
```bash
PI_HOST=riserbot.local scripts/deploy.sh --run      # cross-build, copy to ~/riserbot, run
PI_HOST=riserbot.local scripts/deploy.sh --debug    # same, but under gdbserver (port 2345)
```
For VS Code remote debugging, run `scripts/setup-debug.sh <pi-address>` once (needs `gdb-multiarch` and the C/C++ extension), start `deploy.sh --debug`, then press F5. The "Pi: riserbot-frontend" configuration expects `riserbot-frontend` to be cloned next to this repository.

## Communication
Message formats are defined in [riserbot-contracts](https://github.com/the-riser-bot/riserbot-contracts).
- riserbot-frontend ↔ riserbotd: local Unix socket `/run/riserbot/frontend.sock` (NDJSON)
- Desktop agent → riserbotd: `ws://riserbot.local:8000/ws/agent`. It uses a pre-shared token for now (pairing is not implemented): set `"agent.token"` (8-63 printable ASCII characters) in the Pi's `/etc/riserbot/config.json` while riserbotd is stopped. See [backend-agent-channel.md](https://github.com/the-riser-bot/riserbot/blob/master/docs/backend-agent-channel.md).
- Desktop agent → riserbotd: `GET/POST http://riserbot.local:8000/api/config` with `Authorization: Bearer <token>`
- Planned, not implemented yet: PC power-on through a PCIe card, expansion modules over USB CDC-ACM (COBS + CRC16)

## Third-party code
mbedTLS 3.6.4 ([Mbed-TLS/mbedtls](https://github.com/Mbed-TLS/mbedtls), Apache-2.0 OR GPL-2.0-or-later) is downloaded by CMake and linked statically, for HTTPS.

`third_party/mongoose/` is Mongoose 7.24 ([cesanta/mongoose](https://github.com/cesanta/mongoose)), vendored unmodified. It is licensed GPL-2.0-only or commercial (see the header of `mongoose.c`). RiserBot builds with the GPL option; check the licence again before distributing binaries.
