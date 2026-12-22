// 桌面端 WebSocket 通道。一條連線的生命週期：
//
//   HTTP 請求 ──/ws/agent──> mg_ws_upgrade ──> 狀態 = 等 hello（5 秒內沒有合法 hello 就斷線）
//        |      ──/api/*──> rest_api_handle        ──其他路徑──> 404
//        v
//   hello ──不是 JSON／沒有 type──> bad_json／bad_type（保留連線）
//        |  proto≠1 ──> proto_mismatch ┐
//        |  client 或欄位不對 ──> bad_args ├─ 回完即斷線
//        |  token 不符或未設定 ──> auth_failed ┘
//        v 通過：踢掉舊的桌面端（沒通過的不影響舊的）→ 回 hello.ack → ui.info（UI 版本，之後有變再送）→ 狀態 = 已驗證
//   status（每秒一筆，也是心跳）
//        |  不合法 ──> bad_args，丟棄，不更新逾時
//        v  合法：第一筆時先推 pc.connection online，之後每筆推 pc.stats（用解析值重組，不原樣轉發）
//   info（握手後一次）：檢查後保存並推 pc.info；還沒 online 就等第一筆 status，接在 pc.connection 後面推
//   media.now / media.art：檢查後存下（封面依 artId 與 seq 組好），推 media.state 給 UI（media.h）
//   levels / launcher.catalog / app.launch.result：檢查後重組，推 pc.levels / launcher.catalog / app.launch.result（不合法回 bad_args）
//   ws_agent_send：UI 的控制指令（pc_ctl.h 轉好的訊息）送給目前已驗證的桌面端
//   斷線或 5 秒沒 status ──> 推全 0 的 pc.stats，再推 pc.connection offline
//   agent.token 在執行中被改 ──> 斷線，讓桌面端用新 token 重連
//
// 連線進入 is_draining／is_closing 後，Mongoose 仍可能把緩衝區裡剩下的框交給 handler，一律忽略。
#include "ws_agent.h"

#include <string.h>

#include "calendar.h"
#include "todo.h"
#include "media.h"
#include "config.h"
#include "ipc_frontend.h"
#include "json_util.h"
#include "pc.h"
#include "pc_ctl.h"
#include "rest_api.h"
#include "riserbot_version.h"

#define PROTO 1
#define MAX_FRAME 4096
#define MAX_RECV 16384          // 未處理的接收緩衝區上限，避免未驗證的對方灌資料
#define TIMEOUT_MS 5000
#define CATALOG_JSON_MAX 5000   // 重組後的 launcher.catalog；進來的框最多 4096 bytes，名稱跳脫後會稍微變長
#define INFO_JSON_MAX 3600      // 重組後的 pc.info；四個字串全部跳脫的最壞情況

enum { PENDING, AUTHED };       // c->data[0]
// c->data + 8：連線建立時間（uint64 ms）

static struct mg_mgr *g_http_mgr;
static struct mg_connection *g_agent;   // 目前已驗證的桌面端
static char g_agent_token[64];          // 該連線驗證時用的 token，用來偵測設定被改
static uint64_t g_last_status_ms;
static bool g_online;                   // 已推給 UI 的狀態
static bool g_has_stats;
static pc_stats g_stats;
static bool g_has_levels, g_has_catalog, g_has_info;
static pc_info g_info;
static pc_levels g_levels;
static pc_catalog g_catalog;
static char g_ui_version[33];           // UI 報的版本；"" = 沒有 UI 或沒報

static void push_stats(const pc_stats *st) {
    char buf[400];
    if (pc_stats_json(st, buf, sizeof(buf))) ipc_frontend_send(buf);
}
static void push_online(bool online) {
    char buf[96];
    g_online = online;
    if (pc_connection_json(online, buf, sizeof(buf))) ipc_frontend_send(buf);
}

static void push_levels_catalog(void) {  // 已快取的 pc.levels / launcher.catalog（上線瞬間補推給 UI）
    char buf[CATALOG_JSON_MAX];
    if (g_has_levels && pc_levels_json(&g_levels, buf, sizeof(buf))) ipc_frontend_send(buf);
    if (g_has_catalog && pc_catalog_json(&g_catalog, buf, sizeof(buf))) ipc_frontend_send(buf);
}

static void push_info(void) {
    char buf[INFO_JSON_MAX];
    if (g_has_info && pc_info_json(&g_info, buf, sizeof(buf))) ipc_frontend_send(buf);
}

// 目前的桌面端離線：全 0 的 pc.stats，再 pc.connection offline。
static void agent_gone(void) {
    g_agent = NULL;
    calendar_abort();  // 收到一半的行程不能由下一條連線接著送完
    todo_abort();      // 待辦同理
    media_agent_gone();  // 封面收一半就丟；最後的狀態保留但標成 stale
    g_has_stats = g_has_levels = g_has_catalog = g_has_info = false;
    if (g_online) {
        push_stats(NULL);
        push_online(false);
    }
}

static void send_text(struct mg_connection *c, const char *json) { mg_ws_send(c, json, strlen(json), WEBSOCKET_OP_TEXT); }
static void send_error(struct mg_connection *c, const char *code) {
    char buf[96];
    mg_snprintf(buf, sizeof(buf), "{\"type\":\"error\",\"code\":\"%s\"}", code);
    send_text(c, buf);
}
static void reject(struct mg_connection *c, const char *code) {  // 回錯誤並在送完後斷線
    send_error(c, code);
    c->is_draining = 1;
}

static void send_ui_info(void) {
    char buf[256];  // 32 bytes 全部跳脫也放得下
    mg_snprintf(buf, sizeof(buf), "{%m:%m,%m:%m}", MG_ESC("type"), MG_ESC("ui.info"), MG_ESC("version"), MG_ESC(g_ui_version));
    ws_agent_send(buf);
}

void ws_agent_set_ui_version(const char *version) {
    snprintf(g_ui_version, sizeof(g_ui_version), "%s", version);
    send_ui_info();
}

// hello 只允許這些欄位（additionalProperties: false）。
static bool hello_keys_ok(struct mg_str msg) {
    static const char *const known[] = {"type", "proto", "client", "token", "version"};
    return json_keys_in(msg, known, sizeof(known) / sizeof(known[0]));
}

static bool token_equal(const char *a, const char *b) {  // 時間不隨第一個不同的位置改變
    size_t la = strlen(a), lb = strlen(b);
    unsigned char diff = (unsigned char) (la != lb);
    for (size_t i = 0; i < la; i++) diff |= (unsigned char) (a[i] ^ b[i % (lb ? lb : 1)]);
    return diff == 0;
}

static void on_hello(struct mg_connection *c, struct mg_str msg) {
    long proto = mg_json_get_long(msg, "$.proto", -1);
    if (proto != PROTO) return reject(c, "proto_mismatch");
    char *client = mg_json_get_str(msg, "$.client");
    char *tok = mg_json_get_str(msg, "$.token");
    bool ok = hello_keys_ok(msg) && client && strcmp(client, "riserbot-desktop") == 0 && tok;
    for (const char *p = tok; ok && *p; p++) ok = *p >= '!' && *p <= '~';
    ok = ok && tok && strlen(tok) >= 8 && strlen(tok) <= 63;
    free(client);
    if (!ok) { free(tok); return reject(c, "bad_args"); }
    char want[64];
    if (!config_get_str("agent.token", want, sizeof(want)) || want[0] == 0) {
        MG_INFO(("agent: agent.token is not set, rejecting every desktop agent"));
        free(tok);
        return reject(c, "auth_failed");
    }
    bool match = token_equal(want, tok);
    free(tok);
    if (!match) {
        MG_INFO(("agent: auth failed"));
        return reject(c, "auth_failed");
    }
    if (g_agent && g_agent != c) g_agent->is_closing = 1;  // 通過驗證的新連線才取代舊的
    g_agent = c;
    calendar_abort();
    todo_abort();
    media_abort();
    g_has_info = false;  // 換了桌面端，舊的電腦資訊不再算數
    snprintf(g_agent_token, sizeof(g_agent_token), "%s", want);
    g_last_status_ms = mg_millis();
    c->data[0] = AUTHED;
    send_text(c, "{\"type\":\"hello.ack\",\"proto\":1,\"version\":\"" RISERBOT_VERSION "\"}");
    send_ui_info();
    MG_INFO(("agent: desktop connected"));
}

static void bad_frame(struct mg_connection *c, const char *type, struct mg_str msg) {  // log why a frame was rejected, then answer bad_args
    MG_INFO(("agent: rejected %s frame (bad_args): %.*s", type, (int) (msg.len > 200 ? 200 : msg.len), msg.buf));
    send_error(c, "bad_args");
}

static void on_status(struct mg_connection *c, struct mg_str msg) {
    pc_stats st;
    if (!pc_parse_status(msg, &st)) return bad_frame(c, "status", msg);
    g_last_status_ms = mg_millis();
    g_stats = st;
    g_has_stats = true;
    if (!g_online) {
        push_online(true);
        push_levels_catalog();  // 第一個 status 之前連上的 UI，快照因 g_online=false 沒帶到這兩個
        push_info();
    }
    push_stats(&st);
}

static void on_info(struct mg_connection *c, struct mg_str msg) {
    pc_info info;
    if (!pc_parse_info(msg, &info)) return bad_frame(c, "info", msg);
    g_info = info;
    g_has_info = true;
    if (g_online) push_info();
}

static void on_levels(struct mg_connection *c, struct mg_str msg) {
    pc_levels lv;
    char buf[200];
    if (!pc_parse_levels(msg, &lv)) return bad_frame(c, "levels", msg);
    g_levels = lv;
    g_has_levels = true;
    if (pc_levels_json(&lv, buf, sizeof(buf))) ipc_frontend_send(buf);
}

static void on_catalog(struct mg_connection *c, struct mg_str msg) {
    pc_catalog cat;
    char buf[CATALOG_JSON_MAX];
    if (!pc_parse_catalog(msg, &cat)) return bad_frame(c, "launcher.catalog", msg);
    g_catalog = cat;
    g_has_catalog = true;
    MG_INFO(("agent: launcher.catalog received, %d apps", cat.count));
    if (pc_catalog_json(&cat, buf, sizeof(buf))) ipc_frontend_send(buf);
}

static void on_launch_result(struct mg_connection *c, struct mg_str msg) {
    char buf[200];
    if (!pc_launch_result_json(msg, buf, sizeof(buf))) return bad_frame(c, "app.launch.result", msg);
    ipc_frontend_send(buf);
}

static void on_ws_msg(struct mg_connection *c, struct mg_ws_message *wm) {
    if (c->is_draining || c->is_closing) return;
    if (wm->data.len > MAX_FRAME) return reject(c, "too_large");
    struct mg_str msg = wm->data;
    if ((wm->flags & 0x0f) != WEBSOCKET_OP_TEXT || msg.len == 0 || msg.buf[0] != '{' || mg_json_get(msg, "$", NULL) < 0)
        return send_error(c, "bad_json");
    char *type = mg_json_get_str(msg, "$.type");
    if (!type) return send_error(c, "bad_type");
    if (strcmp(type, "hello") == 0) {
        if (c->data[0] == PENDING) on_hello(c, msg);  // 已驗證後再送 hello：忽略
    } else if (strcmp(type, "status") != 0 && strcmp(type, "levels") != 0 && strcmp(type, "launcher.catalog") != 0 &&
               strcmp(type, "app.launch.result") != 0 && strcmp(type, "info") != 0 &&
               strcmp(type, "calendar.events") != 0 && strcmp(type, "todo.list") != 0 &&
               strcmp(type, "media.now") != 0 && strcmp(type, "media.art") != 0) {
        send_error(c, "bad_type");
    } else if (c->data[0] != AUTHED || c != g_agent) {
        send_error(c, "not_ready");
    } else if (strcmp(type, "status") == 0) {
        on_status(c, msg);
    } else if (strcmp(type, "info") == 0) {
        on_info(c, msg);
    } else if (strcmp(type, "calendar.events") == 0) {
        if (!calendar_on_frame(msg)) bad_frame(c, "calendar.events", msg);
    } else if (strcmp(type, "todo.list") == 0) {
        if (!todo_on_frame(msg)) send_error(c, "bad_args");  // 不用 bad_frame：它會把內容寫進 log，待辦標題不能進 log
    } else if (strcmp(type, "media.now") == 0 || strcmp(type, "media.art") == 0) {
        bool ok = type[6] == 'n' ? media_on_now(msg) : media_on_art(msg);
        if (!ok) send_error(c, "bad_args");  // 不用 bad_frame：它會把內容寫進 log，曲名不能進 log
    } else if (strcmp(type, "levels") == 0) {
        on_levels(c, msg);
    } else if (strcmp(type, "launcher.catalog") == 0) {
        on_catalog(c, msg);
    } else {
        on_launch_result(c, msg);
    }
    free(type);
}

static void handler(struct mg_connection *c, int ev, void *ev_data) {
    if (!c->is_accepted) return;  // 監聽連線本身的事件
    if (ev == MG_EV_ACCEPT) {
        c->data[0] = PENDING;
        uint64_t now = mg_millis();
        memcpy(c->data + 8, &now, sizeof(now));
    } else if (ev == MG_EV_READ) {
        if (c->is_websocket && c->recv.len > MAX_RECV && !c->is_draining) {
            c->recv.len = 0;
            reject(c, "too_large");
        }
    } else if (ev == MG_EV_HTTP_MSG) {
        struct mg_http_message *hm = ev_data;
        if (mg_match(hm->uri, mg_str("/ws/agent"), NULL)) mg_ws_upgrade(c, hm, NULL);
        else if (mg_match(hm->uri, mg_str("/api/#"), NULL)) rest_api_handle(c, hm);
        else mg_http_reply(c, 404, "", "not found\n");
    } else if (ev == MG_EV_WS_MSG) {
        on_ws_msg(c, ev_data);
    } else if (ev == MG_EV_CLOSE) {
        if (c == g_agent) {
            MG_INFO(("agent: desktop disconnected"));
            agent_gone();
        }
    }
}

bool ws_agent_listen(struct mg_mgr *mgr, const char *url) {
    g_http_mgr = mgr;
    if (!mg_http_listen(mgr, url, handler, NULL)) {
        MG_ERROR(("agent: cannot listen on %s (desktop agent channel disabled)", url));
        return false;
    }
    MG_INFO(("agent: listening on %s", url));
    return true;
}

void ws_agent_tick(uint64_t now_ms) {
    if (!g_http_mgr) return;
    for (struct mg_connection *c = g_http_mgr->conns; c != NULL; c = c->next) {
        if (!c->is_accepted || c->is_closing || c->is_draining) continue;
        if (c->data[0] == PENDING && c->is_websocket) {  // 5 秒內沒有合法 hello
            uint64_t t0;
            memcpy(&t0, c->data + 8, sizeof(t0));
            if (now_ms - t0 > TIMEOUT_MS) c->is_closing = 1;
        }
    }
    if (g_agent && !g_agent->is_closing) {
        char tok[64];
        bool token_changed = !config_get_str("agent.token", tok, sizeof(tok)) || strcmp(tok, g_agent_token) != 0;
        if (token_changed || now_ms - g_last_status_ms > TIMEOUT_MS) {
            MG_INFO(("agent: %s", token_changed ? "token changed, dropping the desktop" : "no status for 5 s, dropping the desktop"));
            g_agent->is_closing = 1;
            agent_gone();
        }
    }
}

void ws_agent_snapshot(void) {
    char buf[400];
    if (pc_connection_json(g_online, buf, sizeof(buf))) ipc_frontend_send(buf);
    if (g_online && g_has_levels && pc_levels_json(&g_levels, buf, sizeof(buf))) ipc_frontend_send(buf);
    if (pc_macros_json(buf, sizeof(buf))) ipc_frontend_send(buf);
    if (g_online) push_info();
    if (g_online && g_has_stats) push_stats(&g_stats);
}

void ws_agent_snapshot_launcher(void) {
    char buf[CATALOG_JSON_MAX];
    if (g_online && g_has_catalog && pc_catalog_json(&g_catalog, buf, sizeof(buf))) ipc_frontend_send(buf);
}

bool ws_agent_send(const char *json) {
    if (!g_agent || g_agent->is_closing || g_agent->is_draining || g_agent->data[0] != AUTHED) return false;
    send_text(g_agent, json);
    return true;
}
