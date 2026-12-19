// 天氣的排程、HTTP、快取與推送。解析在 weather_parse.c。
//
//   weather_tick
//     |  座標／語言變了，或 refresh，或間隔到期
//     v  （進行中的請求若是舊設定的，直接丟棄）
//   （https：DNS 用 /etc/resolv.conf 的伺服器、以 CA bundle 驗證憑證與主機名；沒有 CA 就不送）
//     v
//   GET /v1/forecast（目前天氣、每日預報與接下來幾小時在同一個回應）
//     | 成功                      | 失敗 = 連不上、非 200、內容不對、10 秒逾時
//     v                           v
//   取代舊資料、寫快取         舊資料不動
//   推 current、forecast、hourly、     推 updated(stale:true)（從沒成功過就不推）
//   updated(stale:false)       1 分鐘後重試
//     |
//     └──> weather.interval 分鐘後再抓
//
//   天氣抓成功後再向 air-quality-api 問 /v1/air-quality（空氣品質）：成功推 weather.air，失敗保留舊的，不影響天氣
//
//   語言變了 ──> 用存著的 WMO code 重組 description、推 current、寫快取（不等網路，離線也會換）
#include "weather.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "ipc_frontend.h"
#include "weather_code.h"
#include "weather_parse.h"

#define TIMEOUT_MS 10000
#define RETRY_MS 60000

enum { IDLE, FETCHING };

static struct mg_mgr *g_weather_mgr;
static char g_base[128], g_cache[300];
static struct mg_str g_ca;  // CA bundle 的內容；啟動時讀一次

// 目前顯示的資料（空字串 = 還沒有）。兩則都是完整的 IPC 訊息。
static char g_current[512], g_forecast[2048], g_hourly[1280], g_sun[128], g_air[160];
static long long g_updated_ms;
static bool g_stale;
static int g_wmo = -1, g_new_wmo;  // g_current 的 WMO code，換語言時重組描述用；-1 = 不知道（舊版快取）

// 進行中的一次抓取。
static int g_stage;
static struct mg_connection *g_conn;
static uintptr_t g_req;                 // 每個請求一個編號，用來忽略已丟棄的請求的事件
static uint64_t g_deadline_ms, g_due_ms;
static char g_new_current[512], g_new_forecast[2048], g_new_hourly[1280], g_new_sun[128];
static char g_settings[192];            // 這次抓取所依據的座標、語言
static bool g_force;

static void push_updated(void) {
    char buf[96];
    mg_snprintf(buf, sizeof(buf), "{\"type\":\"weather.updated\",\"updatedMs\":%lld,\"stale\":%s}", g_updated_ms,
                g_stale ? "true" : "false");
    ipc_frontend_send(buf);
}

void weather_snapshot(void) {
    if (!g_current[0]) return;
    ipc_frontend_send(g_current);
    ipc_frontend_send(g_forecast);
    if (g_hourly[0]) ipc_frontend_send(g_hourly);  // 舊版快取沒有
    if (g_sun[0]) ipc_frontend_send(g_sun);
    if (g_air[0]) ipc_frontend_send(g_air);        // 空氣品質：沒有資料（或舊版快取）就不送
    push_updated();
}

// 快取七行：current、forecast、更新時間（ms）、WMO code、hourly、air、sun（舊版快取沒有後面幾行，air 也可能是空行）。先寫 .tmp 再 rename，斷電不會留下半個檔。
static void save_cache(void) {
    char tmp[320], text[4800];
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_cache);
    int len = snprintf(text, sizeof(text), "%s\n%s\n%lld\n%d\n%s\n%s\n%s\n", g_current, g_forecast, g_updated_ms, g_wmo, g_hourly, g_air, g_sun);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        MG_ERROR(("weather: cannot write the cache"));
        return;
    }
    bool ok = write(fd, text, (size_t) len) == len;
    ok = (fsync(fd) == 0) && ok;
    close(fd);
    if (!ok || rename(tmp, g_cache) != 0) {
        MG_ERROR(("weather: saving the cache failed"));
        unlink(tmp);
    }
}

// 讀快取的一行到 dst，必須以 prefix 開頭。
static bool read_line(FILE *f, char *dst, size_t len, const char *prefix) {
    if (!fgets(dst, (int) len, f)) return false;
    char *nl = strchr(dst, '\n');
    if (!nl) return false;
    *nl = 0;
    return strncmp(dst, prefix, strlen(prefix)) == 0 && mg_json_get(mg_str(dst), "$", NULL) >= 0;
}

static void load_cache(void) {
    FILE *f = fopen(g_cache, "re");
    if (!f) return;
    bool ok = read_line(f, g_current, sizeof(g_current), "{\"type\":\"weather.current\"") &&
              read_line(f, g_forecast, sizeof(g_forecast), "{\"type\":\"weather.forecast\"") &&
              fscanf(f, "%lld", &g_updated_ms) == 1;
    if (!ok || fscanf(f, "%d", &g_wmo) != 1) g_wmo = -1;
    g_hourly[0] = 0;
    g_air[0] = g_sun[0] = 0;
    if (ok && g_wmo >= 0 && fgetc(f) == '\n') {
        if (!read_line(f, g_hourly, sizeof(g_hourly), "{\"type\":\"weather.hourly\"")) g_hourly[0] = 0;
        else {
            if (!read_line(f, g_air, sizeof(g_air), "{\"type\":\"weather.air\"")) g_air[0] = 0;
            if (!read_line(f, g_sun, sizeof(g_sun), "{\"type\":\"weather.sun\"")) g_sun[0] = 0;
        }
    }
    fclose(f);
    if (!ok) g_current[0] = g_forecast[0] = 0, g_updated_ms = 0;
    g_stale = ok;
}

// g_current 的描述與目前語言不符時重組、推給 UI 並存檔。
static void relabel(void) {
    if (!g_current[0] || g_wmo < 0) return;
    struct mg_str cur = mg_str(g_current);
    double temp, feels, humidity;
    char locale[16] = "", next[sizeof(g_current)];
    if (!mg_json_get_num(cur, "$.temp", &temp) || !mg_json_get_num(cur, "$.feels", &feels) ||
        !mg_json_get_num(cur, "$.humidity", &humidity))
        return;
    config_get_str("locale", locale, sizeof(locale));
    size_t n = mg_snprintf(next, sizeof(next),
                           "{\"type\":\"weather.current\",\"temp\":%g,\"feels\":%g,\"humidity\":%d,"
                           "\"condition\":\"%s\",\"description\":%m}",
                           temp, feels, (int) humidity, weather_code_from_wmo(g_wmo),
                           MG_ESC(weather_description(g_wmo, locale)));
    if (n >= sizeof(next) || strcmp(next, g_current) == 0) return;
    memcpy(g_current, next, n + 1);
    save_cache();
    ipc_frontend_send(g_current);
}

// ---- 空氣品質：天氣抓成功之後再問一次（另一個主機，失敗不影響天氣，只是保留舊的／沒有）----
static char g_air_base[128];
static struct mg_connection *g_air_conn;
static uintptr_t g_air_req;
static uint64_t g_air_deadline_ms;
static char g_air_settings[192];  // 這次請求所依據的座標、語言；回應來時設定變了就丟掉

static void air_end(void) {
    g_air_conn = NULL;
    g_air_req++;
}

static void current_settings(char *out);

static void on_air_response(struct mg_http_message *hm) {
    char now[sizeof(g_air_settings)], next[sizeof(g_air)];
    current_settings(now);
    if (strcmp(now, g_air_settings) != 0) return air_end();  // 座標已改，下一次天氣抓完會重問
    int status = mg_http_status(hm);
    if (status != 200) {
        MG_INFO(("weather: air quality answered %d", status));
        return air_end();
    }
    if (!weather_parse_air(hm->body, next, sizeof(next))) next[0] = 0;  // 這個地點沒有資料：清掉舊的
    air_end();
    if (strcmp(next, g_air) == 0) return;
    memcpy(g_air, next, sizeof(g_air));
    save_cache();
    if (g_air[0]) ipc_frontend_send(g_air);
}

static void air_handler(struct mg_connection *c, int ev, void *ev_data) {
    if ((uintptr_t) c->fn_data != g_air_req || !g_air_conn) {
        if (ev == MG_EV_POLL) c->is_closing = 1;
        return;
    }
    if (ev == MG_EV_CONNECT) {
        if (c->is_tls) {
            struct mg_tls_opts opts = {.ca = g_ca, .name = mg_url_host(g_air_base)};
            mg_tls_init(c, &opts);
            if (c->is_closing) return;
        }
        struct mg_str host = mg_url_host(g_air_base);
        char req[384];
        int n = snprintf(req, sizeof(req),
                         "GET /v1/air-quality?latitude=%.4f&longitude=%.4f&current=us_aqi,pm2_5,pm10&timezone=auto"
                         "&timeformat=unixtime HTTP/1.1\r\nHost: %.*s\r\nConnection: close\r\n\r\n",
                         config_get_num("weather.lat", 0), config_get_num("weather.lon", 0), (int) host.len, host.buf);
        mg_send(c, req, (size_t) n);
    } else if (ev == MG_EV_HTTP_MSG) {
        c->is_closing = 1;
        on_air_response(ev_data);
    } else if (ev == MG_EV_ERROR) {
        MG_INFO(("weather: air quality request failed: %s", (char *) ev_data));
        air_end();
    } else if (ev == MG_EV_CLOSE) {
        air_end();
    }
}

static void use_system_dns(void);

static void start_air(void) {
    if (!g_air_base[0]) return;
    if (g_air_conn) g_air_conn->is_closing = 1;
    g_air_req++;
    g_air_conn = NULL;
    if (mg_url_is_ssl(g_air_base) && g_ca.len == 0) return;  // 沒有 CA 就不送（同天氣）
    current_settings(g_air_settings);
    use_system_dns();
    g_air_deadline_ms = mg_millis() + TIMEOUT_MS;
    g_air_conn = mg_http_connect(g_weather_mgr, g_air_base, air_handler, (void *) g_air_req);
}

static void finish(bool ok) {
    g_stage = IDLE;
    g_conn = NULL;
    g_req++;
    uint64_t wait = RETRY_MS;
    if (ok) {
        memcpy(g_current, g_new_current, sizeof(g_current));
        memcpy(g_forecast, g_new_forecast, sizeof(g_forecast));
        memcpy(g_hourly, g_new_hourly, sizeof(g_hourly));
        memcpy(g_sun, g_new_sun, sizeof(g_sun));
        g_wmo = g_new_wmo;
        g_updated_ms = (long long) time(NULL) * 1000;
        g_stale = false;
        save_cache();
        weather_snapshot();
        start_air();
        wait = (uint64_t) config_get_int("weather.interval", 15) * 60000;
    } else {
        g_stale = true;
        if (g_current[0]) push_updated();
    }
    g_due_ms = mg_millis() + wait;
}

static void start_request(void);

// 目前設定中會影響請求內容的部分：座標與語言。out 至少要有 sizeof(g_settings)。
static void current_settings(char *out) {
    char locale[16] = "";
    config_get_str("locale", locale, sizeof(locale));
    snprintf(out, sizeof(g_settings), "%.4f|%.4f|%s", config_get_num("weather.lat", 0),
             config_get_num("weather.lon", 0), locale);
}

static void on_response(struct mg_http_message *hm) {
    // 設定可能在同一輪 poll 裡剛被改掉、weather_tick 還沒跑到：這份回應屬於舊設定，丟掉，下一次 tick 會重抓
    char now[sizeof(g_settings)];
    current_settings(now);
    if (strcmp(now, g_settings) != 0) {
        g_stage = IDLE;
        g_conn = NULL;
        g_req++;
        return;
    }
    int status = mg_http_status(hm);
    if (status != 200) MG_INFO(("weather: Open-Meteo answered %d", status));
    char locale[16] = "";
    config_get_str("locale", locale, sizeof(locale));
    double wmo = -1;
    mg_json_get_num(hm->body, "$.current.weather_code", &wmo);
    g_new_wmo = (int) wmo;
    finish(status == 200 && weather_parse(hm->body, locale, g_new_current, sizeof(g_new_current),
                                          g_new_forecast, sizeof(g_new_forecast), g_new_hourly, sizeof(g_new_hourly), g_new_sun,
                                          sizeof(g_new_sun)));
}

// Mongoose 自己做 DNS 而且預設問 8.8.8.8，改用系統的設定。每次抓之前重讀，因為換 Wi-Fi 會變。
static void use_system_dns(void) {
    static char url[80];
    char line[256], ip[64], found[80] = "";
    FILE *f = fopen("/etc/resolv.conf", "re");
    if (!f) return;
    while (!found[0] && fgets(line, sizeof(line), f))
        if (sscanf(line, "nameserver %63s", ip) == 1 && !strchr(ip, ':')) snprintf(found, sizeof(found), "udp://%s:53", ip);
    fclose(f);
    if (!found[0] || strcmp(found, url) == 0) return;
    memcpy(url, found, sizeof(url));
    g_weather_mgr->dns4.url = url;
    if (g_weather_mgr->dns4.c) g_weather_mgr->dns4.c->is_closing = 1;  // 舊伺服器的 UDP 連線不再使用
}

// 送出 GET。座標在這裡才組，不放進 mg_http_connect 的網址，因為 Mongoose 的 debug log 會印網址。
static void send_get(struct mg_connection *c) {
    double lat = config_get_num("weather.lat", 0), lon = config_get_num("weather.lon", 0);
    struct mg_str host = mg_url_host(g_base);
    char req[512];
    int n = snprintf(req, sizeof(req),
                     "GET /v1/forecast?latitude=%.4f&longitude=%.4f"
                     "&current=temperature_2m,apparent_temperature,relative_humidity_2m,weather_code"
                     "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset"
                     "&hourly=temperature_2m,weather_code,precipitation_probability&forecast_hours=14"
                     "&timezone=auto&timeformat=unixtime&forecast_days=6 HTTP/1.1\r\n"
                     "Host: %.*s\r\nConnection: close\r\n\r\n",
                     lat, lon, (int) host.len, host.buf);
    mg_send(c, req, (size_t) n);
}

static void handler(struct mg_connection *c, int ev, void *ev_data) {
    if ((uintptr_t) c->fn_data != g_req || g_stage == IDLE) {
        if (ev == MG_EV_POLL) c->is_closing = 1;
        return;
    }
    if (ev == MG_EV_CONNECT) {
        if (c->is_tls) {
            struct mg_tls_opts opts = {.ca = g_ca, .name = mg_url_host(g_base)};
            mg_tls_init(c, &opts);
            if (c->is_closing) return;
        }
        send_get(c);
    } else if (ev == MG_EV_HTTP_MSG) {
        c->is_closing = 1;
        on_response(ev_data);
    } else if (ev == MG_EV_ERROR) {
        MG_INFO(("weather: request failed: %s", (char *) ev_data));
        finish(false);
    } else if (ev == MG_EV_CLOSE) {
        finish(false);  // 還沒等到回應就斷了
    }
}

static void start_request(void) {
    g_stage = FETCHING;
    g_req++;
    g_deadline_ms = mg_millis() + TIMEOUT_MS;
    // Mongoose 拿到空的 CA 會跳過憑證驗證，所以這裡要先擋掉，不然中間人可以看到座標、塞假資料
    if (mg_url_is_ssl(g_base) && g_ca.len == 0) {
        MG_ERROR(("weather: no CA bundle, refusing to connect without certificate verification"));
        return finish(false);
    }
    use_system_dns();
    g_conn = mg_http_connect(g_weather_mgr, g_base, handler, (void *) g_req);
    if (!g_conn) finish(false);
}

void weather_init(struct mg_mgr *mgr, const char *base_url, const char *air_url, const char *cache_path, const char *ca_path) {
    g_ca = mg_file_read(&mg_fs_posix, ca_path);
    g_weather_mgr = mgr;
    snprintf(g_base, sizeof(g_base), "%s", base_url);
    snprintf(g_air_base, sizeof(g_air_base), "%s", air_url ? air_url : "");
    snprintf(g_cache, sizeof(g_cache), "%s", cache_path);
    load_cache();
}

bool weather_command(const char *type) {
    if (strcmp(type, "weather.refresh") != 0) return false;
    g_force = true;
    return true;
}

void weather_tick(uint64_t now_ms) {
    if (g_air_conn && now_ms >= g_air_deadline_ms) {
        MG_INFO(("weather: air quality request timed out"));
        g_air_conn->is_closing = 1;
        air_end();
    }
    char settings[sizeof(g_settings)];
    current_settings(settings);
    bool changed = strcmp(settings, g_settings) != 0;
    if (changed) relabel();
    if (g_stage != IDLE && !changed) {
        if (now_ms >= g_deadline_ms) {
            MG_INFO(("weather: request timed out"));
            g_conn->is_closing = 1;
            finish(false);
        }
        return;
    }
    if (!changed && !g_force && now_ms < g_due_ms) return;
    if (g_stage != IDLE) g_conn->is_closing = 1;  // 舊設定的請求不要了
    g_force = false;
    memcpy(g_settings, settings, sizeof(g_settings));
    start_request();
}
