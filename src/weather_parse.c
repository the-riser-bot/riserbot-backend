// Open-Meteo 回應 → IPC 訊息。
//
//   /v1/forecast 回應
//     ├─ current：溫度、體感、濕度、weather_code ──缺任何一項──> false
//     |     └──> weather.current（代碼與描述查 weather_code.c）
//     └─ daily：time、weather_code、max、min 四個平行陣列，逐日讀取（最多 6 天）
//           ──沒有任何一天、某項缺少或是 null──> false
//           └──> weather.forecast；time 是「地點」的午夜，先用 utc_offset_seconds 算出地點的日期，
//                dayMs 取該日期在「Pi 時區」的中午，UI 用 Pi 時區格式化時星期才會對
#include "weather_parse.h"

#include <time.h>

#include "weather_code.h"

#define MAX_DAYS 6  // UI 顯示今天 + 5 天

// 地點午夜 t（該地 UTC 偏移 offset 秒）的那個日期，在本機時區的 12:00，單位 ms。
static long long noon_ms(double t, double offset) {
    time_t inside = (time_t) (t + offset) + 43200;  // 取日中再拆日期，日光節約時間差一小時也不會跨日
    struct tm tm;
    gmtime_r(&inside, &tm);
    tm.tm_hour = 12;
    tm.tm_min = tm.tm_sec = 0;
    tm.tm_isdst = -1;
    return (long long) mktime(&tm) * 1000;
}

// 讀 $.daily.<field>[i]。null 或超出陣列時回傳 false。
static bool daily(struct mg_str body, const char *field, int i, double *out) {
    char path[64];
    mg_snprintf(path, sizeof(path), "$.daily.%s[%d]", field, i);
    return mg_json_get_num(body, path, out);
}

bool weather_parse(struct mg_str body, bool en, char *current, size_t current_len, char *forecast, size_t forecast_len) {
    double temp, feels, humidity, code, offset;
    if (!mg_json_get_num(body, "$.utc_offset_seconds", &offset) ||
        !mg_json_get_num(body, "$.current.temperature_2m", &temp) ||
        !mg_json_get_num(body, "$.current.apparent_temperature", &feels) ||
        !mg_json_get_num(body, "$.current.relative_humidity_2m", &humidity) ||
        !mg_json_get_num(body, "$.current.weather_code", &code))
        return false;
    if (humidity < 0 || humidity > 100) return false;
    size_t n = mg_snprintf(current, current_len,
                           "{\"type\":\"weather.current\",\"temp\":%g,\"feels\":%g,\"humidity\":%d,"
                           "\"condition\":\"%s\",\"description\":%m}",
                           temp, feels, (int) humidity, weather_code_from_wmo((int) code),
                           MG_ESC(weather_description((int) code, en)));
    if (n >= current_len) return false;

    size_t len = mg_snprintf(forecast, forecast_len, "{\"type\":\"weather.forecast\",\"days\":[");
    int days = 0;
    double t, hi, lo;
    for (; days < MAX_DAYS && daily(body, "time", days, &t) && len < forecast_len; days++) {
        if (!daily(body, "weather_code", days, &code) || !daily(body, "temperature_2m_max", days, &hi) ||
            !daily(body, "temperature_2m_min", days, &lo))
            return false;
        len += mg_snprintf(forecast + len, forecast_len - len, "%s{\"dayMs\":%lld,\"code\":\"%s\",\"hi\":%g,\"lo\":%g}",
                           days ? "," : "", noon_ms(t, offset), weather_code_from_wmo((int) code), hi, lo);
    }
    if (days == 0 || len >= forecast_len) return false;
    char path[32];
    mg_snprintf(path, sizeof(path), "$.daily.time[%d]", days);
    if (days < MAX_DAYS && mg_json_get(body, path, NULL) >= 0) return false;  // time 中間有 null
    len += mg_snprintf(forecast + len, forecast_len - len, "]}");
    return len < forecast_len;
}
