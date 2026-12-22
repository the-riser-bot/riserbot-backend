// 行程的接收、驗證、快取與推送。格式見 agent.schema.json 的 calendar.events。
//
//   calendar_on_frame(frame)
//     |  欄位不對、seq 不連續、sources 中途改變、行程不合法、超過 100 筆 ──> 丟棄整批，回 false
//     v
//   seq 0 開新的一批；行程累積在 g_batch
//     |  last:false ──> 等下一個 frame（斷線則 calendar_abort）
//     v  last:true
//   依 startMs 排序、組成 UI 訊息 ──> 取代 g_message、寫快取
//     ──> sources 寫回 calendar.google / calendar.outlook / calendar.caldav（有變才推 config.changed）
//     ──> 推 calendar.events
//
// 行程標題是私人資料：不寫進 log。
#include "calendar.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config.h"
#include "ipc_frontend.h"
#include "json_util.h"

#define MAX_EVENTS 100
#define MAX_MESSAGE (64 * 1024)              // UI 端一行的上限

enum { GOOGLE = 1, OUTLOOK = 2, CALDAV = 4 };

struct event {
    char title[JSON_TITLE_MAX_BYTES + 1];
    long long start_ms, end_ms;
    int source;
    bool all_day;
};

// 收到一半的那一批。g_next_seq == 0 表示目前沒有。
static struct event g_batch[MAX_EVENTS];
static int g_count, g_batch_sources;
static long g_next_seq;

// 目前生效的清單：完整的 IPC 訊息（空字串 = 從沒收過）與它的來源。
static char g_message[MAX_MESSAGE];
static int g_sources;
static char g_cache[300];

static int source_bit(struct mg_str tok) {
    if (mg_strcmp(tok, mg_str("\"google\"")) == 0) return GOOGLE;
    if (mg_strcmp(tok, mg_str("\"outlook\"")) == 0) return OUTLOOK;
    if (mg_strcmp(tok, mg_str("\"caldav\"")) == 0) return CALDAV;
    return 0;
}

static const char *source_name(int bit) {
    return bit == GOOGLE ? "google" : bit == OUTLOOK ? "outlook" : "caldav";
}

static bool parse_sources(struct mg_str msg, int *out) {
    struct mg_str list = mg_json_get_tok(msg, "$.sources"), k, v;
    if (list.len == 0 || list.buf[0] != '[') return false;
    *out = 0;
    for (size_t ofs = 0; (ofs = mg_json_next(list, ofs, &k, &v)) > 0;) {
        int bit = source_bit(v);
        if (!bit || (*out & bit)) return false;
        *out |= bit;
    }
    return true;
}

static bool parse_ms(struct mg_str item, const char *path, long long *out) {
    double d;
    if (!mg_json_get_num(item, path, &d)) return false;
    if (d < 0 || d > 9007199254740991.0 || d != (double) (long long) d) return false;
    *out = (long long) d;
    return true;
}

static bool parse_event(struct mg_str item, int sources, struct event *e) {
    static const char *const keys[] = {"title", "startMs", "endMs", "source", "allDay"};
    if (item.len == 0 || item.buf[0] != '{' || !json_keys_in(item, keys, 5)) return false;
    if (!json_get_title(item, e->title)) return false;
    if (!parse_ms(item, "$.startMs", &e->start_ms) || !parse_ms(item, "$.endMs", &e->end_ms) || e->end_ms < e->start_ms)
        return false;
    e->source = source_bit(mg_json_get_tok(item, "$.source"));
    if (!(e->source & sources)) return false;
    return mg_json_get_bool(item, "$.allDay", &e->all_day);
}

static int by_start(const void *a, const void *b) {
    long long x = ((const struct event *) a)->start_ms, y = ((const struct event *) b)->start_ms;
    return (x > y) - (x < y);
}

// 快取兩行：來源位元、完整的 calendar.events 訊息。先寫 .tmp 再 rename，斷電不會留下半個檔。
static void save_cache(void) {
    char tmp[320];
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_cache);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "w");
    if (!f) {
        if (fd >= 0) close(fd);
        MG_ERROR(("calendar: cannot write the cache"));
        return;
    }
    bool ok = fprintf(f, "%d\n%s\n", g_sources, g_message) > 0 && fflush(f) == 0 && fsync(fd) == 0;
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp, g_cache) != 0) {
        MG_ERROR(("calendar: saving the cache failed"));
        unlink(tmp);
    }
}

void calendar_init(const char *cache_path) {
    static const char prefix[] = "{\"type\":\"calendar.events\"";
    snprintf(g_cache, sizeof(g_cache), "%s", cache_path);
    FILE *f = fopen(g_cache, "re");
    if (!f) return;
    bool ok = fscanf(f, "%d\n", &g_sources) == 1 && g_sources >= 0 && g_sources <= (GOOGLE | OUTLOOK | CALDAV) &&
              fgets(g_message, sizeof(g_message), f) != NULL;
    fclose(f);
    char *nl = ok ? strchr(g_message, '\n') : NULL;
    if (nl) *nl = 0;
    if (!nl || strncmp(g_message, prefix, sizeof(prefix) - 1) != 0 || mg_json_get(mg_str(g_message), "$", NULL) < 0)
        g_message[0] = 0, g_sources = 0;
}

void calendar_apply_sources(bool notify) {
    if (!g_message[0]) return;
    bool google = g_sources & GOOGLE, outlook = g_sources & OUTLOOK, caldav = g_sources & CALDAV;
    if (config_get_bool("calendar.google", false) == google && config_get_bool("calendar.outlook", false) == outlook &&
        config_get_bool("calendar.caldav", false) == caldav)
        return;
    char values[128], out[160], msg[224];
    mg_snprintf(values, sizeof(values), "{\"calendar.google\":%s,\"calendar.outlook\":%s,\"calendar.caldav\":%s}",
                google ? "true" : "false", outlook ? "true" : "false", caldav ? "true" : "false");
    if (!config_set(mg_str(values), out, sizeof(out)) || !notify) return;
    mg_snprintf(msg, sizeof(msg), "{\"type\":\"config.changed\",\"values\":%s}", out);
    ipc_frontend_send(msg);
}

// g_batch 組成 IPC 訊息並讓它生效。
static bool commit(void) {
    static char next[MAX_MESSAGE];
    qsort(g_batch, (size_t) g_count, sizeof(g_batch[0]), by_start);
    size_t len = mg_snprintf(next, sizeof(next), "{\"type\":\"calendar.events\",\"events\":[");
    for (int i = 0; i < g_count && len < sizeof(next); i++) {
        const struct event *e = &g_batch[i];
        len += mg_snprintf(next + len, sizeof(next) - len,
                           "%s{\"title\":%m,\"startMs\":%lld,\"endMs\":%lld,\"source\":\"%s\",\"allDay\":%s}", i ? "," : "",
                           MG_ESC(e->title), e->start_ms, e->end_ms, source_name(e->source),
                           e->all_day ? "true" : "false");
    }
    if (len < sizeof(next)) len += mg_snprintf(next + len, sizeof(next) - len, "]}");
    if (len >= sizeof(next)) return false;
    memcpy(g_message, next, len + 1);
    g_sources = g_batch_sources;
    save_cache();
    calendar_apply_sources(true);
    ipc_frontend_send(g_message);
    MG_INFO(("calendar: %d events", g_count));
    return true;
}

void calendar_abort(void) {
    g_next_seq = 0;
    g_count = 0;
}

static bool take(struct mg_str msg) {
    static const char *const keys[] = {"type", "seq", "last", "sources", "events"};
    double seq;
    bool last;
    int sources;
    if (!json_keys_in(msg, keys, 5) || !mg_json_get_num(msg, "$.seq", &seq) || !mg_json_get_bool(msg, "$.last", &last) ||
        !parse_sources(msg, &sources))
        return false;
    if (seq == 0) {  // 新的一批，沒收完的舊批作廢
        calendar_abort();
        g_batch_sources = sources;
    } else if (g_next_seq == 0 || seq != (double) g_next_seq || sources != g_batch_sources) {
        return false;
    }
    struct mg_str list = mg_json_get_tok(msg, "$.events"), k, item;
    if (list.len == 0 || list.buf[0] != '[') return false;
    for (size_t ofs = 0; (ofs = mg_json_next(list, ofs, &k, &item)) > 0;) {
        if (g_count == MAX_EVENTS || !parse_event(item, sources, &g_batch[g_count])) return false;
        g_count++;
    }
    if (!last) {
        g_next_seq = (long) seq + 1;
        return true;
    }
    bool ok = commit();
    calendar_abort();
    return ok;
}

bool calendar_on_frame(struct mg_str msg) {
    if (take(msg)) return true;
    calendar_abort();
    return false;
}

void calendar_snapshot(void) {
    if (g_message[0]) ipc_frontend_send(g_message);
}
