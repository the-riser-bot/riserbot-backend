// 電腦控制訊息的轉換與檢查（用途見 pc_ctl.h）。
//
//   UI 指令 ──pc_ctl_to_agent──> 桌面端訊息     （檢查參數；pc.macro 用內建巨集表換成 keys 或 power）
//   桌面端 levels / launcher.catalog / app.launch.result ──檢查、重組──> pc.levels / launcher.catalog / app.launch.result
//   桌面端 info ──檢查、重組──> pc.info
#include "pc_ctl.h"
#include "json_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// 內建巨集：keys 是桌面端要按的組合鍵；action 非 NULL 時改成 power 動作（鎖定畫面不能用按鍵模擬）。
static const struct { const char *id, *name, *keys, *action; } kMacros[] = {
    {"mute", "Mute", "volumemute", NULL},
    {"screenshot", "Screenshot", "win+printscreen", NULL},
    {"lock", "Lock", NULL, "lock"},
};
#define N_MACROS ((int) (sizeof(kMacros) / sizeof(kMacros[0])))

static const char *const kPower[] = {"shutdown", "sleep", "reboot", "logout", "lock"};

// 只允許 ^[a-z0-9][a-z0-9_-]{0,31}$。
static bool id_ok(const char *s) {
    size_t n = strlen(s);
    if (n < 1 || n > 32) return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (i > 0 && (c == '_' || c == '-'));
        if (!ok) return false;
    }
    return true;
}
static bool icon_ok(const char *s) {   // ^[a-z0-9_-]{1,32}$
    size_t n = strlen(s);
    if (n < 1 || n > 32) return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

// 顯示用字串：合法的 UTF-8、min–max 個字元（以碼點計）、沒有控制字元。
// Mongoose 把 \u00e9 這類逸出解成單一位元組，不檢查的話會把壞的 UTF-8 轉給 UI。
static bool text_ok(const char *s, int min, int max) {
    int chars = 0;
    const unsigned char *p = (const unsigned char *) s;
    while (*p) {
        int extra = 0;
        unsigned cp;
        if (*p < 0x80) { cp = *p; }
        else if (*p >= 0xC2 && *p <= 0xDF) { extra = 1; cp = *p & 0x1F; }
        else if (*p >= 0xE0 && *p <= 0xEF) { extra = 2; cp = *p & 0x0F; }
        else if (*p >= 0xF0 && *p <= 0xF4) { extra = 3; cp = *p & 0x07; }
        else return false;                                   // 孤立的後續位元組、C0/C1、F5 以上
        for (int i = 1; i <= extra; i++) {
            if ((p[i] & 0xC0) != 0x80) return false;         // 也涵蓋字串提早結束
            cp = (cp << 6) | (p[i] & 0x3F);
        }
        if ((extra == 2 && cp < 0x800) || (extra == 3 && (cp < 0x10000 || cp > 0x10FFFF))) return false;   // 過長編碼、超出範圍
        if (cp >= 0xD800 && cp <= 0xDFFF) return false;      // 代理碼位
        if (cp < 0x20 || cp == 0x7f) return false;           // 控制字元
        chars++;
        p += extra + 1;
    }
    return chars >= min && chars <= max;
}
static bool name_ok(const char *s) { return text_ok(s, 1, 24); }   // App 名稱

// 把字串寫成 JSON 字串（含引號）。只需處理 " 與 \（控制字元已被 text_ok 擋掉）。回傳寫入長度，不夠回 0。
static size_t put_str(char *out, size_t outlen, const char *s) {
    size_t n = 0;
    if (outlen < 3) return 0;
    out[n++] = '"';
    for (; *s; s++) {
        if (n + 3 >= outlen) return 0;
        if (*s == '"' || *s == '\\') out[n++] = '\\';
        out[n++] = *s;
    }
    out[n++] = '"';
    out[n] = 0;
    return n;
}

static bool int_pct(struct mg_str msg, const char *path, int *out) {
    double d;
    if (!mg_json_get_num(msg, path, &d) || d < 0 || d > 100 || d != (double) (int) d) return false;
    *out = (int) d;
    return true;
}
static bool boolean(struct mg_str msg, const char *path, bool *out) {
    int len = 0;
    int ofs = mg_json_get(msg, path, &len);
    if (ofs < 0) return false;
    if (len == 4 && memcmp(msg.buf + ofs, "true", 4) == 0) { *out = true; return true; }
    if (len == 5 && memcmp(msg.buf + ofs, "false", 5) == 0) { *out = false; return true; }
    return false;
}

// snprintf 的結果轉成回傳值：寫得下回傳長度，寫不下回傳 PC_CMD_BAD。
static int fit(int n, size_t outlen) { return n > 0 && (size_t) n < outlen ? n : PC_CMD_BAD; }
#define EMIT(out, outlen, ...) fit(snprintf((out), (outlen), __VA_ARGS__), (outlen))

int pc_ctl_to_agent(const char *type, struct mg_str msg, char *out, size_t outlen) {
    if (strncmp(type, "pc.", 3) == 0) {
        const char *t = type + 3;
        for (size_t i = 0; i < sizeof(kPower) / sizeof(kPower[0]); i++)
            if (strcmp(t, kPower[i]) == 0) return EMIT(out, outlen, "{\"type\":\"power\",\"action\":\"%s\"}", t);
        int v;
        bool b;
        if (strcmp(t, "volume") == 0 || strcmp(t, "brightness") == 0 || strcmp(t, "mic") == 0)
            return int_pct(msg, "$.value", &v) ? EMIT(out, outlen, "{\"type\":\"%s\",\"value\":%d}", t, v) : PC_CMD_BAD;
        if (strcmp(t, "micMute") == 0)
            return boolean(msg, "$.muted", &b) ? EMIT(out, outlen, "{\"type\":\"micMute\",\"muted\":%s}", b ? "true" : "false") : PC_CMD_BAD;
        if (strcmp(t, "macro") == 0) {
            char *id = mg_json_get_str(msg, "$.id");
            int r = PC_CMD_BAD;
            for (int i = 0; id && i < N_MACROS && r == PC_CMD_BAD; i++) {
                if (strcmp(id, kMacros[i].id) != 0) continue;
                r = kMacros[i].action ? EMIT(out, outlen, "{\"type\":\"power\",\"action\":\"%s\"}", kMacros[i].action)
                                      : EMIT(out, outlen, "{\"type\":\"keys\",\"keys\":\"%s\"}", kMacros[i].keys);
            }
            free(id);
            return r;
        }
        return PC_CMD_NONE;
    }
    if (strcmp(type, "app.launch") == 0) {
        char *id = mg_json_get_str(msg, "$.id");
        int r = id && id_ok(id) ? EMIT(out, outlen, "{\"type\":\"app.launch\",\"id\":\"%s\"}", id) : PC_CMD_BAD;
        free(id);
        return r;
    }
    return PC_CMD_NONE;
}

size_t pc_macros_json(char *out, size_t outlen) {
    size_t n = (size_t) snprintf(out, outlen, "{\"type\":\"pc.macros\",\"macros\":[");
    for (int i = 0; i < N_MACROS && n < outlen; i++)
        n += (size_t) snprintf(out + n, outlen - n, "%s{\"id\":\"%s\",\"name\":\"%s\"}", i ? "," : "", kMacros[i].id, kMacros[i].name);
    if (n < outlen) n += (size_t) snprintf(out + n, outlen - n, "]}");
    return n < outlen ? n : 0;
}

bool pc_parse_levels(struct mg_str msg, pc_levels *out) {
    static const char *const known[] = {"type", "volume", "brightness", "muted", "mic", "micMuted"};
    pc_levels l;
    if (msg.len == 0 || msg.buf[0] != '{' || !json_keys_in(msg, known, 6)) return false;
    if (!int_pct(msg, "$.volume", &l.volume) || !int_pct(msg, "$.brightness", &l.brightness) || !int_pct(msg, "$.mic", &l.mic) ||
        !boolean(msg, "$.muted", &l.muted) || !boolean(msg, "$.micMuted", &l.mic_muted))
        return false;
    *out = l;
    return true;
}

size_t pc_levels_json(const pc_levels *lv, char *out, size_t outlen) {
    int n = snprintf(out, outlen, "{\"type\":\"pc.levels\",\"volume\":%d,\"brightness\":%d,\"muted\":%s,\"mic\":%d,\"micMuted\":%s}",
                     lv->volume, lv->brightness, lv->muted ? "true" : "false", lv->mic, lv->mic_muted ? "true" : "false");
    return n > 0 && (size_t) n < outlen ? (size_t) n : 0;
}

bool pc_parse_catalog(struct mg_str msg, pc_catalog *out) {
    static const char *const top[] = {"type", "apps"}, *const item[] = {"id", "name", "icon"};
    pc_catalog c;
    memset(&c, 0, sizeof(c));
    int alen = 0;
    if (msg.len == 0 || msg.buf[0] != '{' || !json_keys_in(msg, top, 2) || mg_json_get(msg, "$.apps", &alen) < 0) return false;
    for (int i = 0;; i++) {
        char path[32];
        int len = 0;
        snprintf(path, sizeof(path), "$.apps[%d]", i);
        int ofs = mg_json_get(msg, path, &len);
        if (ofs < 0) break;
        if (i >= PC_MAX_APPS) return false;
        struct mg_str o = mg_str_n(msg.buf + ofs, (size_t) len);
        char *id = mg_json_get_str(o, "$.id"), *name = mg_json_get_str(o, "$.name"), *icon = mg_json_get_str(o, "$.icon");
        bool ok = o.len > 0 && o.buf[0] == '{' && json_keys_in(o, item, 3) && id && name && icon && id_ok(id) && name_ok(name) &&
                  icon_ok(icon) && strlen(name) < sizeof(c.app[0].name);
        if (ok) {
            strcpy(c.app[i].id, id);
            strcpy(c.app[i].name, name);
            strcpy(c.app[i].icon, icon);
            c.count = i + 1;
        }
        free(id);
        free(name);
        free(icon);
        if (!ok) return false;
    }
    *out = c;
    return true;
}

size_t pc_catalog_json(const pc_catalog *cat, char *out, size_t outlen) {
    size_t n = (size_t) snprintf(out, outlen, "{\"type\":\"launcher.catalog\",\"apps\":[");
    for (int i = 0; cat && i < cat->count; i++) {
        if (n >= outlen) return 0;
        n += (size_t) snprintf(out + n, outlen - n, "%s{\"id\":\"%s\",\"name\":", i ? "," : "", cat->app[i].id);
        if (n >= outlen) return 0;
        size_t w = put_str(out + n, outlen - n, cat->app[i].name);
        if (!w) return 0;
        n += w;
        if (n >= outlen) return 0;
        n += (size_t) snprintf(out + n, outlen - n, ",\"icon\":\"%s\"}", cat->app[i].icon);
    }
    if (n >= outlen) return 0;
    n += (size_t) snprintf(out + n, outlen - n, "]}");
    return n < outlen ? n : 0;
}

// 讀一個必填字串欄位到 out（最多 max 個字元，可為空）。
static bool text_field(struct mg_str msg, const char *path, char *out, size_t outlen, int max) {
    char *s = mg_json_get_str(msg, path);
    bool ok = s && text_ok(s, 0, max) && strlen(s) < outlen;
    if (ok) strcpy(out, s);
    free(s);
    return ok;
}

bool pc_parse_info(struct mg_str msg, pc_info *out) {
    static const char *const known[] = {"type", "name", "cpu", "gpu", "os"};
    pc_info i;
    if (msg.len == 0 || msg.buf[0] != '{' || !json_keys_in(msg, known, 5)) return false;
    if (!text_field(msg, "$.name", i.name, sizeof(i.name), 64) || !text_field(msg, "$.cpu", i.cpu, sizeof(i.cpu), 120) ||
        !text_field(msg, "$.gpu", i.gpu, sizeof(i.gpu), 120) || !text_field(msg, "$.os", i.os, sizeof(i.os), 120))
        return false;
    *out = i;
    return true;
}

size_t pc_info_json(const pc_info *info, char *out, size_t outlen) {
    const struct { const char *key, *value; } field[] = {
        {"name", info->name}, {"cpu", info->cpu}, {"gpu", info->gpu}, {"os", info->os}};
    size_t n = (size_t) snprintf(out, outlen, "{\"type\":\"pc.info\"");
    for (int i = 0; i < 4; i++) {
        if (n >= outlen) return 0;
        n += (size_t) snprintf(out + n, outlen - n, ",\"%s\":", field[i].key);
        if (n >= outlen) return 0;
        size_t w = put_str(out + n, outlen - n, field[i].value);
        if (!w) return 0;
        n += w;
    }
    if (n >= outlen) return 0;
    n += (size_t) snprintf(out + n, outlen - n, "}");
    return n < outlen ? n : 0;
}

size_t pc_launch_result_json(struct mg_str msg, char *out, size_t outlen) {
    static const char *const known[] = {"type", "id", "ok", "error"};
    static const char *const errs[] = {"unknown_id", "not_found", "spawn_failed"};
    if (msg.len == 0 || msg.buf[0] != '{' || !json_keys_in(msg, known, 4)) return 0;
    char *id = mg_json_get_str(msg, "$.id"), *err = mg_json_get_str(msg, "$.error");
    bool ok = false;
    size_t r = 0;
    bool valid = id && id_ok(id) && boolean(msg, "$.ok", &ok);
    if (valid && err) {
        valid = false;
        for (size_t i = 0; i < 3; i++) valid = valid || strcmp(err, errs[i]) == 0;
    }
    if (valid) {
        int n = err ? snprintf(out, outlen, "{\"type\":\"app.launch.result\",\"id\":\"%s\",\"ok\":%s,\"error\":\"%s\"}", id, ok ? "true" : "false", err)
                    : snprintf(out, outlen, "{\"type\":\"app.launch.result\",\"id\":\"%s\",\"ok\":%s}", id, ok ? "true" : "false");
        r = n > 0 && (size_t) n < outlen ? (size_t) n : 0;
    }
    free(id);
    free(err);
    return r;
}
