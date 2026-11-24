#include "config.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum kind { K_STR, K_INT, K_NUM, K_BOOL };

struct entry {
    const char *key;
    enum kind kind;
    double lo, hi;        // numeric range
    const char *choices;  // "|a|b|" for enum strings, NULL otherwise
    bool secret;          // write-only: never in snapshots / config.changed
    const char *dstr;     // defaults
    double dnum;
    char s[64];           // current values
    double n;
};

#define STR(k, d) { k, K_STR, 0, 0, NULL, false, d, 0, "", 0 }
#define ENUM(k, c, d) { k, K_STR, 0, 0, c, false, d, 0, "", 0 }
#define INT(k, lo, hi, d) { k, K_INT, lo, hi, NULL, false, NULL, d, "", 0 }
#define NUM(k, lo, hi, d) { k, K_NUM, lo, hi, NULL, false, NULL, d, "", 0 }
#define BOOL(k, d) { k, K_BOOL, 0, 1, NULL, false, NULL, d, "", 0 }

// Key names follow SettingsViewModel::defaults() in device/ui (the UI owns the names).
static struct entry g[] = {
    ENUM("locale", "|zh_TW|en|", "zh_TW"),

    ENUM("weather.units", "|metric|imperial|", "metric"),
    INT("weather.interval", 1, 1440, 15),
    STR("weather.city", "Taipei"),
    NUM("weather.lat", -90, 90, 25.033),
    NUM("weather.lon", -180, 180, 121.565),
    { "weather.apiKey", K_STR, 0, 0, NULL, true, "", 0, "", 0 },

    BOOL("calendar.google", 1),
    BOOL("calendar.outlook", 0),
    INT("calendar.remind", 0, 1440, 10),
    BOOL("calendar.sound", 1),
    INT("calendar.sync", 1, 1440, 5),

    INT("pomodoro.focus", 1, 180, 25),
    INT("pomodoro.short", 1, 60, 5),
    INT("pomodoro.long", 1, 120, 15),
    INT("pomodoro.rounds", 1, 12, 4),
    BOOL("pomodoro.autoNext", 1),
    BOOL("pomodoro.sound", 1),

    STR("pc.mac", ""),
    BOOL("pc.confirmPower", 1),
    INT("pc.wakeRetries", 0, 10, 3),
    INT("pc.wakeTimeout", 10, 600, 90),

    ENUM("appearance.mode", "|dark|light|auto|", "light"),
    ENUM("appearance.accent", "|red|orange|yellow|green|blue|indigo|violet|white|black|", "blue"),

    INT("system.brightness", 0, 100, 80),
    BOOL("system.nightDim", 1),
    INT("system.nightFrom", 0, 23, 22),
    INT("system.nightTo", 0, 23, 7),
    STR("system.backend", "/run/riserbot/ui.sock"),
};
#define N (sizeof(g) / sizeof(g[0]))

static char g_path[256];

static struct entry *find(struct mg_str key) {
    for (size_t i = 0; i < N; i++)
        if (strlen(g[i].key) == key.len && memcmp(g[i].key, key.buf, key.len) == 0) return &g[i];
    return NULL;
}

static void set_default(struct entry *e, bool keep_secret) {
    if (e->secret && keep_secret) return;
    if (e->kind == K_STR) snprintf(e->s, sizeof(e->s), "%s", e->dstr);
    else e->n = e->dnum;
}

// Validate one JSON value token for an entry and parse it into (s, n).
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

static void print_entry(struct mg_iobuf *io, const struct entry *e, bool *first) {
    if (!*first) mg_xprintf(mg_pfn_iobuf, io, ",");
    *first = false;
    mg_xprintf(mg_pfn_iobuf, io, "%m:", MG_ESC(e->key));
    if (e->kind == K_STR) mg_xprintf(mg_pfn_iobuf, io, "%m", MG_ESC(e->s));
    else if (e->kind == K_BOOL) mg_xprintf(mg_pfn_iobuf, io, "%s", e->n != 0 ? "true" : "false");
    else if (e->kind == K_INT) mg_xprintf(mg_pfn_iobuf, io, "%ld", (long) e->n);
    else mg_xprintf(mg_pfn_iobuf, io, "%g", e->n);
}

// for_file=true writes the real secret; false writes only its flag.
static void print_all(struct mg_iobuf *io, bool for_file) {
    bool first = true;
    mg_xprintf(mg_pfn_iobuf, io, "{");
    for (size_t i = 0; i < N; i++) {
        if (g[i].secret && !for_file) {
            if (!first) mg_xprintf(mg_pfn_iobuf, io, ",");
            first = false;
            mg_xprintf(mg_pfn_iobuf, io, "%m:%s", MG_ESC("weather.apiKeySet"), g[i].s[0] ? "true" : "false");
        } else {
            print_entry(io, &g[i], &first);
        }
    }
    mg_xprintf(mg_pfn_iobuf, io, "}");
}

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
        if (!e->secret) print_entry(&io, e, &first);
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
