// weather_parse 的單元測試。
//
//   樣本 JSON ──> weather_parse ──> 比對輸出的兩則 IPC 訊息，或確認被拒絕
#include "weather_parse.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CUR "\"current\":{\"temperature_2m\":27.4,\"apparent_temperature\":30.1,\"relative_humidity_2m\":72,\"weather_code\":3}"
#define DAILY(time, code, hi, lo) \
    "\"utc_offset_seconds\":28800,\"daily\":{\"time\":" time ",\"weather_code\":" code ",\"temperature_2m_max\":" hi ",\"temperature_2m_min\":" lo "}"
#define OK_DAILY DAILY("[1797350400,1797436800]", "[0,61]", "[22,19]", "[15,14]")

static char cur[512], fc[2048];
static bool parse(const char *json, bool en) { return weather_parse(mg_str(json), en, cur, sizeof(cur), fc, sizeof(fc)); }

int main(void) {
    setenv("TZ", "Asia/Taipei", 1);  // Pi 的時區
    tzset();
    assert(parse("{" CUR "," OK_DAILY "}", false));
    assert(strcmp(cur, "{\"type\":\"weather.current\",\"temp\":27.4,\"feels\":30.1,\"humidity\":72,"
                       "\"condition\":\"cloudy\",\"description\":\"陰\"}") == 0);
    assert(strcmp(fc, "{\"type\":\"weather.forecast\",\"days\":["
                      "{\"dayMs\":1797393600000,\"code\":\"clear\",\"hi\":22,\"lo\":15},"
                      "{\"dayMs\":1797480000000,\"code\":\"rain\",\"hi\":19,\"lo\":14}]}") == 0);
    assert(parse("{" CUR "," OK_DAILY "}", true) && strstr(cur, "\"description\":\"Overcast\""));

    assert(!parse("<html><body>Sign in to Wi-Fi</body></html>", false));
    assert(!parse("{\"error\":true,\"reason\":\"x\"}", false));
    assert(!parse("{\"current\":{\"apparent_temperature\":30,\"relative_humidity_2m\":72,\"weather_code\":3}," OK_DAILY "}", false));
    assert(!parse("{\"current\":{\"temperature_2m\":1,\"apparent_temperature\":30,\"relative_humidity_2m\":101,\"weather_code\":3}," OK_DAILY "}", false));
    assert(!parse("{" CUR "," DAILY("[]", "[]", "[]", "[]") "}", false));
    assert(!parse("{" CUR "," DAILY("[1797350400,1797436800]", "[0,61]", "[22,null]", "[15,14]") "}", false));
    assert(!parse("{" CUR "," DAILY("[1797350400,1797436800]", "[0,61]", "[22,19]", "[15]") "}", false));

    // 只有 UI 會顯示的 6 天算數：第 7 天是 null 不影響
    assert(parse("{" CUR "," DAILY("[1797350400,1797436800,1797523200,1797609600,1797696000,1797782400,1797868800,1797955200]",
                                   "[0,0,0,0,0,0,0,0]", "[1,2,3,4,5,6,null,8]", "[0,0,0,0,0,0,0,0]") "}", false));
    assert(strstr(fc, "\"hi\":6,") && !strstr(fc, "\"hi\":8,"));

    // 地點在洛杉磯（UTC-8）、Pi 在台北：dayMs 要是「該地點的日期」在 Pi 時區的中午，星期才不會差一天
    assert(parse("{" CUR ",\"utc_offset_seconds\":-28800,\"daily\":{\"time\":[1797408000],\"weather_code\":[0],"
                 "\"temperature_2m_max\":[20],\"temperature_2m_min\":[10]}}", false));
    assert(strstr(fc, "\"dayMs\":1797393600000,"));
    puts("weather_parse ok");
    return 0;
}
