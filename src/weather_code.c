// WMO weather code（Open-Meteo 的 weather_code 欄位）→ UI 天氣代碼與描述。
//
//   code ──> 查下表 ──> {UI 代碼, 繁中, 簡中, 英文}；表中沒有 ──> cloudy、多雲／多云、Cloudy
//
//     0       clear   |  51–67、80–82  rain
//     1、2    partly  |  71–77、85–86  snow
//     3       cloudy  |  95–99         storm
//     45、48  fog     |
//
// code 列表：https://open-meteo.com/en/docs（WMO Weather interpretation codes）
#include "weather_code.h"

#include <stddef.h>
#include <string.h>

static const struct row {
    int code;
    const char *ui, *zh, *cn, *en;
} rows[] = {
    {0, "clear", "晴", "晴", "Clear"},
    {1, "partly", "大致晴朗", "大致晴朗", "Mainly clear"},
    {2, "partly", "局部多雲", "局部多云", "Partly cloudy"},
    {3, "cloudy", "陰", "阴", "Overcast"},
    {45, "fog", "霧", "雾", "Fog"},
    {48, "fog", "霧淞", "雾凇", "Rime fog"},
    {51, "rain", "小毛毛雨", "小毛毛雨", "Light drizzle"},
    {53, "rain", "毛毛雨", "毛毛雨", "Drizzle"},
    {55, "rain", "大毛毛雨", "大毛毛雨", "Dense drizzle"},
    {56, "rain", "凍毛毛雨", "冻毛毛雨", "Freezing drizzle"},
    {57, "rain", "強凍毛毛雨", "强冻毛毛雨", "Dense freezing drizzle"},
    {61, "rain", "小雨", "小雨", "Light rain"},
    {63, "rain", "雨", "雨", "Rain"},
    {65, "rain", "大雨", "大雨", "Heavy rain"},
    {66, "rain", "凍雨", "冻雨", "Freezing rain"},
    {67, "rain", "強凍雨", "强冻雨", "Heavy freezing rain"},
    {71, "snow", "小雪", "小雪", "Light snow"},
    {73, "snow", "雪", "雪", "Snow"},
    {75, "snow", "大雪", "大雪", "Heavy snow"},
    {77, "snow", "雪粒", "雪粒", "Snow grains"},
    {80, "rain", "小陣雨", "小阵雨", "Light showers"},
    {81, "rain", "陣雨", "阵雨", "Showers"},
    {82, "rain", "強陣雨", "强阵雨", "Violent showers"},
    {85, "snow", "陣雪", "阵雪", "Snow showers"},
    {86, "snow", "強陣雪", "强阵雪", "Heavy snow showers"},
    {95, "storm", "雷雨", "雷雨", "Thunderstorm"},
    {96, "storm", "雷雨夾冰雹", "雷雨夹冰雹", "Thunderstorm with hail"},
    {99, "storm", "強雷雨夾冰雹", "强雷雨夹冰雹", "Thunderstorm with heavy hail"},
};

static const struct row *find(int code) {
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
        if (rows[i].code == code) return &rows[i];
    return NULL;
}

const char *weather_code_from_wmo(int code) {
    const struct row *r = find(code);
    if (r) return r->ui;
    // 表中沒列、但落在已知區段內的 code 仍歸到該大類
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return "rain";
    if (code >= 71 && code <= 77) return "snow";
    if (code >= 95 && code <= 99) return "storm";
    return "cloudy";
}

const char *weather_description(int code, const char *locale) {
    bool tw = locale && strcmp(locale, "zh_TW") == 0, cn = locale && strcmp(locale, "zh_CN") == 0;
    const struct row *r = find(code);
    if (!r) return tw ? "多雲" : cn ? "多云" : "Cloudy";
    return tw ? r->zh : cn ? r->cn : r->en;
}
