// 把 Open-Meteo 的回應轉成給 UI 的 IPC 訊息（weather.schema.json）。純函式，不碰網路與檔案。
#ifndef RISERBOT_BACKEND_WEATHER_PARSE_H_
#define RISERBOT_BACKEND_WEATHER_PARSE_H_

#include <stdbool.h>
#include <stddef.h>

#include "mongoose.h"

// body 是 /v1/forecast 的回應（current + daily，timeformat=unixtime）。成功時把完整的 weather.current 與
// weather.forecast（最多 6 天）寫進 current、forecast；en 決定描述的語言。
// dayMs 依本機時區計算。不是 JSON、缺欄位、daily 為空或含 null、或輸出放不下時回傳 false（兩個輸出都不可使用）。
bool weather_parse(struct mg_str body, bool en, char *current, size_t current_len, char *forecast, size_t forecast_len);

#endif  // RISERBOT_BACKEND_WEATHER_PARSE_H_
