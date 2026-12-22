// Open-Meteo 的 WMO 天氣代碼 → UI 用的天氣代碼與描述文字。
#ifndef RISERBOT_BACKEND_WEATHER_CODE_H_
#define RISERBOT_BACKEND_WEATHER_CODE_H_

#include <stdbool.h>

// 回傳 clear、partly、cloudy、rain、storm、snow、fog 其中之一（靜態字串，不用釋放）。不認得的 code 回傳 cloudy。
const char *weather_code_from_wmo(int code);
// 給 UI 顯示的描述（靜態字串，非空，48 字元以內）。locale 是設定的 `locale`："zh_TW" 繁體中文、"zh_CN" 簡體中文，其他（含 NULL）英文。
// 不認得的 code 回傳「多雲」／「多云」／"Cloudy"。
const char *weather_description(int code, const char *locale);

#endif  // RISERBOT_BACKEND_WEATHER_CODE_H_
