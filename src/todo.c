// 待辦的接收、驗證、快取與推送。格式見 agent.schema.json 的 todo.list。
//
//   todo_on_frame(frame)
//     |  欄位不對、seq 不連續、項目不合法、超過 50 筆（整批合計）──> 丟棄整批，回 false
//     v
//   seq 0 開新的一批；項目累積在 g_batch（不排序，保持收到的順序）
//     |  last:false ──> 等下一個 frame（斷線則 todo_abort）
//     v  last:true
//   組成 UI 訊息 ──> 取代 g_message（只在記憶體，不寫檔）──> 推 todo.list
//
// 待辦標題是私人資料：不寫進 log（連被拒絕的 frame 也不寫）。
#include "todo.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ipc_frontend.h"
#include "json_util.h"

#define MAX_TODOS 50
#define MAX_MESSAGE (64 * 1024)  // UI 端一行的上限

struct todo {
    char title[JSON_TITLE_MAX_BYTES + 1];
    const char *priority;  // 指向下方的固定字串
    const char *status;
    bool has_due;
    long long due_ms;
};

static const char *const PRIORITIES[] = {"low", "normal", "high", "urgent"};
static const char *const STATUSES[] = {"todo", "inProgress"};

// 收到一半的那一批。g_next_seq == 0 表示目前沒有。
static struct todo g_batch[MAX_TODOS];
static int g_count;
static long g_next_seq;

// 目前生效的清單：完整的 IPC 訊息（空字串 = 從沒收過）。
static char g_message[MAX_MESSAGE];

// 回傳 tok（含引號的 JSON 字串）對應的 names 項目；不符合回 NULL。
static const char *enum_name(struct mg_str tok, const char *const *names, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char quoted[32];
        snprintf(quoted, sizeof(quoted), "\"%s\"", names[i]);
        if (mg_strcmp(tok, mg_str(quoted)) == 0) return names[i];
    }
    return NULL;
}

static bool parse_ms(struct mg_str item, const char *path, long long *out) {
    double d;
    if (!mg_json_get_num(item, path, &d)) return false;
    if (d < 0 || d > 9007199254740991.0 || d != (double) (long long) d) return false;
    *out = (long long) d;
    return true;
}

static bool parse_todo(struct mg_str item, struct todo *t) {
    static const char *const keys[] = {"title", "priority", "status", "dueMs"};
    if (item.len == 0 || item.buf[0] != '{' || !json_keys_in(item, keys, 4)) return false;
    if (!json_get_title(item, t->title)) return false;
    t->priority = enum_name(mg_json_get_tok(item, "$.priority"), PRIORITIES, sizeof(PRIORITIES) / sizeof(PRIORITIES[0]));
    t->status = enum_name(mg_json_get_tok(item, "$.status"), STATUSES, sizeof(STATUSES) / sizeof(STATUSES[0]));
    if (!t->priority || !t->status) return false;
    t->has_due = mg_json_get_tok(item, "$.dueMs").len > 0;  // 沒有 dueMs 欄位 = 沒有截止時間
    return !t->has_due || parse_ms(item, "$.dueMs", &t->due_ms);
}

// 把 fmt 接在 buf[*len] 後面；放不下就回 false 且不改 *len（不寫超出範圍的部分）。
static bool append(char *buf, size_t size, size_t *len, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    size_t n = mg_vsnprintf(buf + *len, size - *len, fmt, &ap);
    va_end(ap);
    if (*len + n >= size) return false;
    *len += n;
    return true;
}

// g_batch 組成 IPC 訊息並讓它生效；放不下回 false，舊清單保留。
static bool commit(void) {
    static char next[MAX_MESSAGE];
    size_t len = 0;
    bool ok = append(next, sizeof(next), &len, "{\"type\":\"todo.list\",\"todos\":[");
    for (int i = 0; ok && i < g_count; i++) {
        const struct todo *t = &g_batch[i];
        ok = append(next, sizeof(next), &len, "%s{\"title\":%m,\"priority\":\"%s\",\"status\":\"%s\"", i ? "," : "",
                    MG_ESC(t->title), t->priority, t->status) &&
             (!t->has_due || append(next, sizeof(next), &len, ",\"dueMs\":%lld", t->due_ms)) &&
             append(next, sizeof(next), &len, "}");
    }
    ok = ok && append(next, sizeof(next), &len, "]}");
    if (!ok) {
        MG_ERROR(("todo: list does not fit, keeping the previous one"));
        return false;
    }
    memcpy(g_message, next, len + 1);
    ipc_frontend_send(g_message);
    MG_INFO(("todo: %d items", g_count));
    return true;
}

void todo_abort(void) {
    g_next_seq = 0;
    g_count = 0;
}

static bool take(struct mg_str msg) {
    static const char *const keys[] = {"type", "seq", "last", "todos"};
    double seq;
    bool last;
    if (!json_keys_in(msg, keys, 4) || !mg_json_get_num(msg, "$.seq", &seq) || !mg_json_get_bool(msg, "$.last", &last))
        return false;
    if (seq == 0) {  // 新的一批，沒收完的舊批作廢
        todo_abort();
    } else if (g_next_seq == 0 || seq != (double) g_next_seq) {
        return false;
    }
    struct mg_str list = mg_json_get_tok(msg, "$.todos"), k, item;
    if (list.len == 0 || list.buf[0] != '[') return false;
    for (size_t ofs = 0; (ofs = mg_json_next(list, ofs, &k, &item)) > 0;) {
        if (g_count == MAX_TODOS || !parse_todo(item, &g_batch[g_count])) return false;
        g_count++;
    }
    if (!last) {
        g_next_seq = (long) seq + 1;
        return true;
    }
    bool ok = commit();
    todo_abort();
    return ok;
}

bool todo_on_frame(struct mg_str msg) {
    if (take(msg)) return true;
    MG_INFO(("todo: frame rejected (bad_args)"));  // 不印內容：內容含標題
    todo_abort();
    return false;
}

void todo_snapshot(void) {
    if (g_message[0]) ipc_frontend_send(g_message);
}
