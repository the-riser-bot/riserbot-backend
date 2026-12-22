// 設定存放區：riserbotd 所有設定的唯一來源，存成 JSON 檔。
//
// 讀取、修改、存檔流程：
//
//   啟動 config_init
//     |  1. 全部設為預設值（表格 g[] 裡的每一列）
//     |  2. 有設定檔 ──> 逐項讀入 ──> parse 驗證通過才採用，否則忽略並記 log
//     v
//   執行中
//     |
//     |-- config_get_*  讀值（鍵不存在回傳預設值）
//     |-- config_snapshot  輸出全部設定（機密不輸出，只給 agent.tokenSet 這類旗標）
//     |
//     `-- config_set（UI 送來 config.set）
//           |  先把每一項都 parse 驗證，放進暫存區 pending
//           |  有任何一項不合法 ──> 整批放棄，什麼都不改（回 false）
//           v  全部合法
//         一次寫入 → save（寫 xxx.tmp → fsync → rename，避免斷電留下半個檔）
//           → 把已改的項目回傳，給 UI 的 config.changed（機密項目只回 "<鍵>Set" 旗標）
//
//   config_reset：全部回預設（機密保留）並存檔
//
// 新增設定項：只要在下面的表格 g[] 加一列（鍵名以 riserbot-frontend 的 SettingsViewModel 為準）。
//
#include "config.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// 設定值的型別：字串、整數、小數、布林。
enum kind { K_STR, K_INT, K_NUM, K_BOOL };

// 表格中的一列 = 一個設定項。
struct entry {
    const char *key;
    enum kind kind;
    double lo, hi;        // 數值的合法範圍
    const char *choices;  // 列舉字串的合法選項，格式 "|a|b|"；其他型別為 NULL
    bool secret;          // 機密（只寫）：不會出現在快照與 config.changed
    const char *dstr;     // 預設值（字串型別用 dstr，其他用 dnum）
    double dnum;
    char s[64];           // 目前的值（字串型別用 s，其他用 n）
    double n;
};

// 下面五個巨集只是讓表格好讀：每個對應一種型別，參數是鍵名、範圍、預設值。
#define STR(k, d) { k, K_STR, 0, 0, NULL, false, d, 0, "", 0 }
#define ENUM(k, c, d) { k, K_STR, 0, 0, c, false, d, 0, "", 0 }
#define INT(k, lo, hi, d) { k, K_INT, lo, hi, NULL, false, NULL, d, "", 0 }
#define NUM(k, lo, hi, d) { k, K_NUM, lo, hi, NULL, false, NULL, d, "", 0 }
#define BOOL(k, d) { k, K_BOOL, 0, 1, NULL, false, NULL, d, "", 0 }

// 設定表：鍵名依 riserbot-frontend 的 SettingsViewModel::defaults()（名稱由 UI 決定）。
static struct entry g[] = {
    ENUM("locale", "|en|zh_CN|zh_TW|", "en"),

    ENUM("weather.units", "|metric|imperial|", "metric"),
    INT("weather.interval", 1, 1440, 15),
    STR("weather.city", "Taipei"),
    NUM("weather.lat", -90, 90, 25.033),
    NUM("weather.lon", -180, 180, 121.565),

    BOOL("calendar.google", 0),
    BOOL("calendar.outlook", 0),
    BOOL("calendar.caldav", 0),
    INT("calendar.remind", 0, 1440, 10),
    INT("calendar.sync", 1, 1440, 5),

    INT("pomodoro.focus", 1, 180, 25),
    INT("pomodoro.short", 1, 60, 5),
    INT("pomodoro.long", 1, 120, 15),
    INT("pomodoro.rounds", 1, 12, 4),
    BOOL("pomodoro.autoNext", 1),

    BOOL("pc.confirmPower", 1),

    ENUM("appearance.mode", "|dark|light|auto|", "light"),
    ENUM("appearance.accent", "|red|orange|yellow|green|blue|indigo|violet|white|black|", "blue"),
    ENUM("appearance.clockFont", "|system|lcd|pixel|aldrich|bungee|", "system"),  // 首頁時鐘字型（UI 設定 > 外觀）

    ENUM("home.panel", "|calendar|todo|", "calendar"),  // 首頁左下卡片：行事曆或待辦（UI 設定 > 外觀 > 首頁）

    INT("system.brightness", 0, 100, 80),
    BOOL("system.nightDim", 1),
    INT("system.nightFrom", 0, 23, 22),
    INT("system.nightTo", 0, 23, 7),
    INT("system.lockAfter", 0, 600, 60),  // 閒置幾秒後進入鎖定畫面（F10）；0 = 關閉
    // 時區（IANA 名稱）；清單要與 riserbot-frontend settings.slint 的選單一致
    ENUM("system.timezone", "|Asia/Taipei|Asia/Tokyo|Asia/Seoul|Asia/Shanghai|Asia/Hong_Kong|Asia/Singapore|Asia/Bangkok|Asia/Dubai|Asia/Kolkata|Europe/London|Europe/Paris|Europe/Berlin|Europe/Moscow|America/New_York|America/Chicago|America/Denver|America/Los_Angeles|Australia/Sydney|Pacific/Auckland|UTC|", "Asia/Taipei"),
    STR("system.backend", "/run/riserbot/frontend.sock"),

    // 桌面端連線用的預先共用 token（機密；空字串 = 一律拒絕）。字元與長度規則見 parse。
    { "agent.token", K_STR, 0, 0, NULL, true, "", 0, "", 0 },
};
#define N (sizeof(g) / sizeof(g[0]))

static char g_path[256];  // 設定檔路徑；空字串 = 不存檔（測試用）

// 依鍵名找到表格中的那一列；找不到回傳 NULL。
static struct entry *find(struct mg_str key) {
    for (size_t i = 0; i < N; i++)
        if (strlen(g[i].key) == key.len && memcmp(g[i].key, key.buf, key.len) == 0) return &g[i];
    return NULL;
}

// 把一項設回預設值；keep_secret = true 時機密項目不動（reset 不該清掉 token）。
static void set_default(struct entry *e, bool keep_secret) {
    if (e->secret && keep_secret) return;
    if (e->kind == K_STR) snprintf(e->s, sizeof(e->s), "%s", e->dstr);
    else e->n = e->dnum;
}

// 驗證一個 JSON 值是否符合該項的型別、範圍、選項，合法才解析到 (s, n)；不合法回傳 false。
static bool parse(const struct entry *e, struct mg_str v, char *s, size_t slen, double *n) {
    if (e->kind == K_STR) {
        char *u = (v.len >= 2 && v.buf[0] == '"') ? mg_json_get_str(v, "$") : NULL;
        if (!u) return false;
        bool ok = strlen(u) < slen;
        if (ok && e->choices) {
            char pat[80];
            snprintf(pat, sizeof(pat), "|%s|", u);
            ok = u[0] != 0 && strstr(e->choices, pat) != NULL;
        }
        // agent.token：空字串，或 8–63 個可列印 ASCII（'!'–'~'，不含空白），與 agent.schema.json 的 pattern 一致
        if (ok && strcmp(e->key, "agent.token") == 0 && u[0]) {
            size_t n = strlen(u);
            ok = n >= 8 && n <= 63;
            for (size_t i = 0; ok && i < n; i++) ok = u[i] >= '!' && u[i] <= '~';
        }
        if (ok) snprintf(s, slen, "%s", u);
        free(u);
        return ok;
    }
    if (e->kind == K_BOOL) {
        if (v.len == 4 && memcmp(v.buf, "true", 4) == 0) { *n = 1; return true; }
        if (v.len == 5 && memcmp(v.buf, "false", 5) == 0) { *n = 0; return true; }
        return false;
    }
    char buf[40];
    if (v.len == 0 || v.len >= sizeof(buf) || v.buf[0] == '"') return false;
    memcpy(buf, v.buf, v.len);
    buf[v.len] = 0;
    char *end;
    double d = strtod(buf, &end);
    if (*end != 0 || d < e->lo || d > e->hi) return false;
    if (e->kind == K_INT && d != (double) (long) d) return false;
    *n = d;
    return true;
}

// 輸出 "鍵":值 到緩衝區（非第一項前面補逗號）。
static void print_entry(struct mg_iobuf *io, const struct entry *e, bool *first) {
    if (!*first) mg_xprintf(mg_pfn_iobuf, io, ",");
    *first = false;
    mg_xprintf(mg_pfn_iobuf, io, "%m:", MG_ESC(e->key));
    if (e->kind == K_STR) mg_xprintf(mg_pfn_iobuf, io, "%m", MG_ESC(e->s));
    else if (e->kind == K_BOOL) mg_xprintf(mg_pfn_iobuf, io, "%s", e->n != 0 ? "true" : "false");
    else if (e->kind == K_INT) mg_xprintf(mg_pfn_iobuf, io, "%ld", (long) e->n);
    else mg_xprintf(mg_pfn_iobuf, io, "%g", e->n);
}

// 機密 "<鍵>" 只輸出旗標 "<鍵>Set"（有沒有設定），不輸出值。快照與 config.changed 都用它。
static void print_flag(struct mg_iobuf *io, const struct entry *e, bool *first) {
    if (!*first) mg_xprintf(mg_pfn_iobuf, io, ",");
    *first = false;
    char flag[80];
    snprintf(flag, sizeof(flag), "%sSet", e->key);
    mg_xprintf(mg_pfn_iobuf, io, "%m:%s", MG_ESC(flag), e->s[0] ? "true" : "false");
}

// 輸出整個 JSON 物件。for_file = true 寫入真正的機密（存檔用）；false 只寫旗標（給 UI）。
static void print_all(struct mg_iobuf *io, bool for_file) {
    bool first = true;
    mg_xprintf(mg_pfn_iobuf, io, "{");
    for (size_t i = 0; i < N; i++) {
        if (g[i].secret && !for_file) {
            print_flag(io, &g[i], &first);
        } else {
            print_entry(io, &g[i], &first);
        }
    }
    mg_xprintf(mg_pfn_iobuf, io, "}");
}

// 原子存檔：寫到 .tmp 並 fsync，再 rename 蓋過正式檔；權限 0600。失敗只記 log。
static void save(void) {
    if (!g_path[0]) return;
    struct mg_iobuf io = {0, 0, 0, 256};
    print_all(&io, true);
    mg_xprintf(mg_pfn_iobuf, &io, "\n");
    char tmp[300];
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        MG_ERROR(("config: cannot write %s: %s", tmp, strerror(errno)));
    } else {
        bool ok = write(fd, io.buf, io.len) == (ssize_t) io.len;
        ok = (fsync(fd) == 0) && ok;
        close(fd);
        if (!ok || rename(tmp, g_path) != 0) {
            MG_ERROR(("config: saving %s failed: %s", g_path, strerror(errno)));
            unlink(tmp);
        }
    }
    mg_iobuf_free(&io);
}

void config_init(const char *path) {
    snprintf(g_path, sizeof(g_path), "%s", path ? path : "");
    for (size_t i = 0; i < N; i++) set_default(&g[i], false);
    FILE *f = g_path[0] ? fopen(g_path, "rb") : NULL;
    if (!f) return;
    char *buf = malloc(64 * 1024);
    size_t len = buf ? fread(buf, 1, 64 * 1024 - 1, f) : 0;
    fclose(f);
    if (buf && len > 0) {
        struct mg_str json = mg_str_n(buf, len), k, v;
        for (size_t ofs = 0; (ofs = mg_json_next(json, ofs, &k, &v)) > 0;) {
            struct entry *e = k.len >= 2 ? find(mg_str_n(k.buf + 1, k.len - 2)) : NULL;
            char s[64];
            double n = 0;
            if (e && parse(e, v, s, sizeof(s), &n)) {
                snprintf(e->s, sizeof(e->s), "%s", s);
                if (e->kind != K_STR) e->n = n;
            } else {
                MG_INFO(("config: ignoring an entry in %s", g_path));
            }
        }
    }
    free(buf);
}

void config_reset(void) {
    for (size_t i = 0; i < N; i++) set_default(&g[i], true);
    save();
}

bool config_set(struct mg_str values, char *out, size_t outlen) {
    struct pend { struct entry *e; char s[64]; double n; } pending[N];
    size_t np = 0;
    struct mg_str k, v;
    if (values.len == 0 || values.buf[0] != '{') return false;
    for (size_t ofs = 0; (ofs = mg_json_next(values, ofs, &k, &v)) > 0;) {
        if (k.len < 2 || np >= N) return false;
        struct entry *e = find(mg_str_n(k.buf + 1, k.len - 2));
        pending[np].n = 0;
        if (!e || !parse(e, v, pending[np].s, sizeof(pending[np].s), &pending[np].n)) return false;
        pending[np++].e = e;
    }
    if (np == 0) return false;
    struct mg_iobuf io = {0, 0, 0, 128};
    bool first = true;
    mg_xprintf(mg_pfn_iobuf, &io, "{");
    for (size_t i = 0; i < np; i++) {
        struct entry *e = pending[i].e;
        if (e->kind == K_STR) snprintf(e->s, sizeof(e->s), "%s", pending[i].s);
        else e->n = pending[i].n;
        if (e->secret) print_flag(&io, e, &first);  // UI 要知道「已設定」，否則設完 token 畫面仍是未設定
        else print_entry(&io, e, &first);
    }
    mg_xprintf(mg_pfn_iobuf, &io, "}");
    save();
    bool ok = io.len + 1 <= outlen;
    if (ok) {
        memcpy(out, io.buf, io.len);
        out[io.len] = 0;
    }
    mg_iobuf_free(&io);
    return ok;
}

size_t config_snapshot(char *out, size_t outlen) {
    struct mg_iobuf io = {0, 0, 0, 1024};
    print_all(&io, false);
    size_t len = io.len + 1 <= outlen ? io.len : 0;
    if (len) {
        memcpy(out, io.buf, len);
        out[len] = 0;
    }
    mg_iobuf_free(&io);
    return len;
}

long config_get_int(const char *key, long dflt) {
    const struct entry *e = find(mg_str(key));
    return e && e->kind != K_STR ? (long) e->n : dflt;
}
double config_get_num(const char *key, double dflt) {
    const struct entry *e = find(mg_str(key));
    return e && e->kind != K_STR ? e->n : dflt;
}
bool config_get_bool(const char *key, bool dflt) {
    const struct entry *e = find(mg_str(key));
    return e && e->kind == K_BOOL ? e->n != 0 : dflt;
}
bool config_get_str(const char *key, char *dst, size_t dstlen) {
    const struct entry *e = find(mg_str(key));
    if (!e || e->kind != K_STR) return false;
    snprintf(dst, dstlen, "%s", e->s);
    return true;
}
