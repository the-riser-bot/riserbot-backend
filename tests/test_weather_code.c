// WMO code → UI 天氣代碼與描述文字的單元測試：每個大類與邊界各測一次。
//
//   code ──> weather_code_from_wmo / weather_description ──> 與期望比對，不同就印出來並失敗
#include "weather_code.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static int bad;

static void check(const char *what, int code, const char *got, const char *want) {
    if (strcmp(got, want) == 0) return;
    printf("%s %d: want %s, got %s\n", what, code, want, got);
    bad++;
}

int main(void) {
    static const struct { int code; const char *want; } cases[] = {
        {0, "clear"}, {1, "partly"}, {2, "partly"}, {3, "cloudy"}, {45, "fog"},  {48, "fog"},
        {51, "rain"}, {67, "rain"},  {71, "snow"},  {77, "snow"},  {80, "rain"}, {82, "rain"},
        {85, "snow"}, {86, "snow"},  {95, "storm"}, {99, "storm"}, {4, "cloudy"}, {-1, "cloudy"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        check("code", cases[i].code, weather_code_from_wmo(cases[i].code), cases[i].want);
    check("zh", 3, weather_description(3, "zh_TW"), "陰");
    check("cn", 3, weather_description(3, "zh_CN"), "阴");
    check("cn", 96, weather_description(96, "zh_CN"), "雷雨夹冰雹");
    check("en", 3, weather_description(3, "en"), "Overcast");
    check("zh", 999, weather_description(999, "zh_TW"), "多雲");
    check("cn", 999, weather_description(999, "zh_CN"), "多云");
    check("en", 999, weather_description(999, "en"), "Cloudy");
    check("en", 3, weather_description(3, NULL), "Overcast");
    return bad != 0;
}
