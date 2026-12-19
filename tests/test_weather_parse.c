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

static char cur[512], fc[2048], hr[1280], su[128];
static bool parse(const char *json, bool en) { return weather_parse(mg_str(json), en ? "en" : "zh_TW", cur, sizeof(cur), fc, sizeof(fc), hr, sizeof(hr), su, sizeof(su)); }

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
    assert(weather_parse(mg_str("{" CUR "," OK_DAILY "}"), "zh_CN", cur, sizeof(cur), fc, sizeof(fc), hr, sizeof(hr), su, sizeof(su)) && strstr(cur, "\"description\":\"阴\""));

    // weather.hourly: no hourly block -> an empty list, the rest still parses
    assert(parse("{" CUR "," OK_DAILY "}", false));
    assert(strcmp(hr, "{\"type\":\"weather.hourly\",\"hours\":[]}") == 0);
    assert(strcmp(su, "{\"type\":\"weather.sun\",\"sunriseMs\":null,\"sunsetMs\":null}") == 0);   // no sunrise / sunset in the answer
    // sunrise and sunset of today (the first daily entry), in ms
    assert(parse("{" CUR ",\"utc_offset_seconds\":28800,\"daily\":{\"time\":[1797350400],\"weather_code\":[0],\"temperature_2m_max\":[22],"
                 "\"temperature_2m_min\":[15],\"sunrise\":[1797375000],\"sunset\":[1797415000]}}", false));
    assert(strcmp(su, "{\"type\":\"weather.sun\",\"sunriseMs\":1797375000000,\"sunsetMs\":1797415000000}") == 0);
    // hours after current.time (3600 s steps); the hour we are in (t <= current.time) is dropped
    assert(parse("{\"current\":{\"time\":3700,\"temperature_2m\":27.4,\"apparent_temperature\":30.1,\"relative_humidity_2m\":72,\"weather_code\":3},"
                 OK_DAILY ",\"hourly\":{\"time\":[3600,7200,10800,14400],\"temperature_2m\":[27,26.5,26,25],\"weather_code\":[3,61,61,0],"
                 "\"precipitation_probability\":[10,80,null,0]}}", false));
    assert(strcmp(hr, "{\"type\":\"weather.hourly\",\"hours\":[{\"tMs\":7200000,\"temp\":26.5,\"code\":\"rain\",\"rain\":80},"
                      "{\"tMs\":10800000,\"temp\":26,\"code\":\"rain\",\"rain\":null},{\"tMs\":14400000,\"temp\":25,\"code\":\"clear\",\"rain\":0}]}") == 0);
    // at most WEATHER_HOURS (12) entries, even when the source sends 14
    {
        static char big[2048];
        size_t n = (size_t) snprintf(big, sizeof(big), "{\"current\":{\"time\":0,\"temperature_2m\":27.4,\"apparent_temperature\":30.1,"
                                     "\"relative_humidity_2m\":72,\"weather_code\":3}," OK_DAILY ",\"hourly\":{\"time\":[");
        for (int i = 1; i <= 14; i++) n += (size_t) snprintf(big + n, sizeof(big) - n, "%s%d", i > 1 ? "," : "", i * 3600);
        n += (size_t) snprintf(big + n, sizeof(big) - n, "],\"temperature_2m\":[");
        for (int i = 1; i <= 14; i++) n += (size_t) snprintf(big + n, sizeof(big) - n, "%s%d", i > 1 ? "," : "", 20 + i);
        n += (size_t) snprintf(big + n, sizeof(big) - n, "],\"weather_code\":[");
        for (int i = 1; i <= 14; i++) n += (size_t) snprintf(big + n, sizeof(big) - n, "%s0", i > 1 ? "," : "");
        snprintf(big + n, sizeof(big) - n, "]}}");
        assert(parse(big, false));
        int hours = 0;
        for (const char *p = hr; (p = strstr(p, "\"tMs\"")) != NULL; p++) hours++;
        assert(hours == WEATHER_HOURS && strstr(hr, "\"tMs\":43200000,") && !strstr(hr, "\"tMs\":46800000"));
    }
    // without current.time the first entry (the current hour) is skipped; a null stops the list instead of failing the parse
    assert(parse("{" CUR "," OK_DAILY ",\"hourly\":{\"time\":[3600,7200,10800],\"temperature_2m\":[27,26,null],\"weather_code\":[3,3,3]}}", false));
    assert(strcmp(hr, "{\"type\":\"weather.hourly\",\"hours\":[{\"tMs\":7200000,\"temp\":26,\"code\":\"cloudy\",\"rain\":null}]}") == 0);
    assert(parse("{" CUR "," OK_DAILY "}", false));

    // air quality: us_aqi is required, a missing / null particle value becomes null
    {
        char air[200];
        assert(weather_parse_air(mg_str("{\"current\":{\"time\":1,\"us_aqi\":42,\"pm2_5\":9.5,\"pm10\":15.2}}"), air, sizeof(air)));
        assert(strcmp(air, "{\"type\":\"weather.air\",\"aqi\":42,\"pm25\":9.5,\"pm10\":15.2}") == 0);
        assert(weather_parse_air(mg_str("{\"current\":{\"us_aqi\":80,\"pm2_5\":null}}"), air, sizeof(air)));
        assert(strcmp(air, "{\"type\":\"weather.air\",\"aqi\":80,\"pm25\":null,\"pm10\":null}") == 0);
        assert(!weather_parse_air(mg_str("{\"current\":{\"us_aqi\":null,\"pm2_5\":3}}"), air, sizeof(air)));
        assert(!weather_parse_air(mg_str("{\"error\":true}"), air, sizeof(air)));
        assert(!weather_parse_air(mg_str("<html>x</html>"), air, sizeof(air)));
    }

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
