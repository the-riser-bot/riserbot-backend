// REST /api/config。流程：
//
//   請求 ──> 非 /api/config ──> 404
//     |
//     v  標頭 Bearer token 與 agent.token 不符（或 token 未設定）──> 401
//     |
//     |-- GET  ──> 200 {"values":設定快照}
//     |-- POST ──> body 太大 ──> 413
//     |            values 含 agent.token 或 config_set 驗證失敗 ──> 400
//     |            成功 ──> 200 {"values":已接受項目}；同時推 config.changed 給 UI
//     `-- 其他方法 ──> 405
#include "rest_api.h"

#include <stdio.h>
#include <string.h>

#include "config.h"
#include "ipc_frontend.h"

#define JSON_HDR "Content-Type: application/json\r\n"
#define MAX_BODY 4096

// 比較兩個字串，時間不隨第一個不同的位置改變（避免用回應時間猜 token）。
static bool same_token(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    unsigned char diff = (unsigned char) (la != lb);
    for (size_t i = 0; i < la; i++) diff |= (unsigned char) (a[i] ^ b[i % (lb ? lb : 1)]);
    return diff == 0;
}

static bool authorized(struct mg_http_message *hm) {
    char tok[64];
    if (!config_get_str("agent.token", tok, sizeof(tok)) || tok[0] == 0) return false;  // 未設定 = 一律拒絕
    struct mg_str *h = mg_http_get_header(hm, "Authorization");
    if (!h || h->len < 8 || h->len > 7 + 63 || mg_strcasecmp(mg_str_n(h->buf, 7), mg_str("Bearer ")) != 0) return false;
    char given[64];
    memcpy(given, h->buf + 7, h->len - 7);
    given[h->len - 7] = 0;
    return same_token(tok, given);
}

static void reply_error(struct mg_connection *c, int status, const char *code) {
    mg_http_reply(c, status, JSON_HDR, "{\"error\":\"%s\"}\n", code);
}

// 想改 agent.token 的請求直接拒絕：token 只能在 Pi 上設定（plan.md §4）。
static bool touches_token(struct mg_str values) {
    struct mg_str k, v;
    for (size_t ofs = 0; (ofs = mg_json_next(values, ofs, &k, &v)) > 0;)
        if (k.len == strlen("agent.token") + 2 && memcmp(k.buf + 1, "agent.token", k.len - 2) == 0) return true;
    return false;
}

void rest_api_handle(struct mg_connection *c, struct mg_http_message *hm) {
    if (!mg_match(hm->uri, mg_str("/api/config"), NULL)) return reply_error(c, 404, "not_found");
    if (!authorized(hm)) return reply_error(c, 401, "unauthorized");
    char buf[4096], out[2048];
    if (mg_strcasecmp(hm->method, mg_str("GET")) == 0) {
        if (config_snapshot(buf, sizeof(buf)) == 0) return reply_error(c, 500, "internal");
        mg_http_reply(c, 200, JSON_HDR, "{\"values\":%s}\n", buf);
    } else if (mg_strcasecmp(hm->method, mg_str("POST")) == 0) {
        if (hm->body.len > MAX_BODY) return reply_error(c, 413, "too_large");
        struct mg_str values = mg_json_get_tok(hm->body, "$.values");
        if (values.len == 0 || touches_token(values) || !config_set(values, out, sizeof(out)))
            return reply_error(c, 400, "bad_args");
        mg_snprintf(buf, sizeof(buf), "{\"type\":\"config.changed\",\"values\":%s}", out);
        ipc_frontend_send(buf);  // 讓 UI 知道設定被桌面端改了
        mg_http_reply(c, 200, JSON_HDR, "{\"values\":%s}\n", out);
    } else {
        reply_error(c, 405, "method_not_allowed");
    }
}
