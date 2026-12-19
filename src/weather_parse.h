// 把 Open-Meteo 的回應轉成給 UI 的 IPC 訊息（weather.schema.json）。純函式，不碰網路與檔案。
#define WEATHER_HOURS 12  // weather.hourly 最多幾筆：現在之後的 12 個整點
#ifndef RISERBOT_BACKEND_WEATHER_PARSE_H_
#define RISERBOT_BACKEND_WEATHER_PARSE_H_

#include <stdbool.h>
#include <stddef.h>

#include "mongoose.h"

// body 是 /v1/forecast 的回應（current + daily，timeformat=unixtime）。成功時把完整的 weather.current 與
// weather.forecast（最多 6 天）寫進 current、forecast；locale（設定的 `locale`）決定描述的語言。
// dayMs 依本機時區計算。不是 JSON、缺欄位、daily 為空或含 null、或輸出放不下時回傳 false（三個輸出都不可使用）。
// 另外寫 weather.sun 到 sun：今天（daily 第一筆）的日出、日落；缺少或 null 時該欄位是 null，不算失敗。
// 另外寫 weather.hourly 到 hourly：hourly.time／temperature_2m／weather_code 中時間晚於 current.time 的前 WEATHER_HOURS 筆
// （current.time 缺少時略過第一筆）。每筆帶 hourly.precipitation_probability（降雨機率 %，缺少或 null 時 rain 是 null）。
// hourly 缺少、不是陣列或含 null 時只是少幾筆或空陣列，不算失敗。
bool weather_parse(struct mg_str body, const char *locale, char *current, size_t current_len, char *forecast, size_t forecast_len,
                   char *hourly, size_t hourly_len, char *sun, size_t sun_len);

// 空氣品質（Open-Meteo Air Quality API 的 /v1/air-quality 回應，current.us_aqi／pm2_5／pm10）→ weather.air。
// us_aqi 缺少或是 null（該地點沒有資料）時回傳 false；pm2_5、pm10 缺少或 null 時輸出 null。
bool weather_parse_air(struct mg_str body, char *out, size_t out_len);

#endif  // RISERBOT_BACKEND_WEATHER_PARSE_H_
