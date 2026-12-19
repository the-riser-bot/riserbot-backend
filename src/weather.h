// 天氣（plan.md F1）：定時向 Open-Meteo 抓目前天氣與預報，推 weather.* 給 UI，並把最後一次成功的結果存檔，
// 斷網或重開機時仍可顯示。設定來自 config 的 weather.* 與 locale；不需要 API key，啟動後就會抓。
#ifndef RISERBOT_BACKEND_WEATHER_H_
#define RISERBOT_BACKEND_WEATHER_H_

#include <stdbool.h>
#include <stdint.h>

#include "mongoose.h"

// 載入快取並準備抓取。base_url 不含路徑（如 "https://api.open-meteo.com"）；air_url 是空氣品質的主機（如
// "https://air-quality-api.open-meteo.com"，空字串 = 不抓空氣品質）；ca_path 是驗證 https 憑證用的
// CA bundle，讀不到時 https 請求一律不送。字串都會被複製。config_init 之後呼叫一次。
void weather_init(struct mg_mgr *mgr, const char *base_url, const char *air_url, const char *cache_path, const char *ca_path);
// 定期呼叫（now_ms 用 mg_millis()）：到期或相關設定改變就開始抓，並處理逾時。不會阻塞。
void weather_tick(uint64_t now_ms);
// 處理 UI 指令。type 是 weather.refresh 時安排立刻重抓並回傳 true，其他回傳 false。
bool weather_command(const char *type);
// UI 連上時送目前的 weather.current / forecast / hourly / air / updated；還沒有任何資料就不送。
void weather_snapshot(void);

#endif  // RISERBOT_BACKEND_WEATHER_H_
