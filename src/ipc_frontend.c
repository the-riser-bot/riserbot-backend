// UI 通道：riserbotd 與本機 UI 之間的 Unix socket，一行一個 JSON（NDJSON）。
//
// 連線與訊息流程：
//
//   UI 連上 socket ──> 記為目前的 UI（舊的連線被踢掉），狀態 = 等 hello
//        |
//        v
//   UI 送 hello ──proto 不符──> 回 error(proto_mismatch) 並斷線
//        |       ──client 不對──> 回 error(bad_args) 並斷線
//        | 通過
//        v
//   依序回：hello.ack → config.snapshot → 各模組快照（hooks.snapshot）→ sync.done
//        |   狀態 = 已同步（SYNCED），把 UI 報的版本交給 hooks.ui_version
//        |   （目前的 UI 斷線或被新連線取代時，交出 ""）
//        v
//   之後每收到一行（on_read 切行 → on_line 解析）：
//     config.set   -> 驗證並寫入 -> 回 config.changed（失敗回 bad_args）
//     config.reset -> 還原預設   -> 回 config.snapshot
//     其他         -> 交給 hooks.command（番茄鐘等）；不認得回 bad_type
//   還沒同步就送指令 -> 回 not_ready；不是 JSON -> bad_json
//   一行超過 64KB -> 回 too_large 並斷線
//   riserbotd 主動推送：ipc_frontend_send（只送給已同步的 UI）
//
#include "ipc_frontend.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <stdio.h>
#include <time.h>
#include "config.h"
#include "rblog.h"
#include "riserbot_version.h"

#define MAX_LINE (64 * 1024)
#define PROTO 1
#define MAX_VERSION 32  // agent.schema.json ui.info 的 maxLength

static struct mg_connection *g_client;  // 目前的 UI 連線（沒有就是 NULL）
static struct mg_connection *g_listener;
static ipc_hooks g_hooks;
static char g_path[sizeof(((struct sockaddr_un *) 0)->sun_path)];

// 每條連線的進度存在 c->data[0]：等 hello → 正在送快照 → 已同步
enum { WAIT_HELLO, SNAPSHOT, SYNCED };

// IPC log（ipc-YYYY-MM-DD.log）：每行 "<時間> <-|-> <JSON>"，<- 是 UI 送來、-> 是送給 UI；機密欄位先遮罩。
static void ipc_log(const char *dir, const char *json, size_t len) {
    static char raw[MAX_LINE + 1], masked[MAX_LINE + 128];
    if (len > MAX_LINE) len = MAX_LINE;
    memcpy(raw, json, len);
    raw[len] = 0;
    char ts[24];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%S", &tm);
    int head = snprintf(masked, sizeof(masked), "%s %s ", ts, dir);
    rblog_mask(raw, masked + head, sizeof(masked) - (size_t) head);
    rblog_write("ipc", masked);
}

// 送一行：JSON 加換行。
static void send_line(struct mg_connection *c, const char *json) {
    ipc_log("->", json, strlen(json));
    mg_send(c, json, strlen(json));
    mg_send(c, "\n", 1);
}

// 回錯誤訊息，code 是協定定義的代碼（bad_json、bad_type、bad_args…）。
static void send_error(struct mg_connection *c, const char *code) {
    char buf[96];
    mg_snprintf(buf, sizeof(buf), "{\"type\":\"error\",\"code\":\"%s\"}", code);
    send_line(c, buf);
}

// 送完整設定快照（機密欄位只送旗標）。
static void send_config_snapshot(struct mg_connection *c) {
    char buf[4096], line[4200];
    if (config_snapshot(buf, sizeof(buf)) == 0) return;
    mg_snprintf(line, sizeof(line), "{\"type\":\"config.snapshot\",\"values\":%s}", buf);
    send_line(c, line);
}

void ipc_frontend_send(const char *json) {
    if (g_client && !g_client->is_closing && g_client->data[0] >= SNAPSHOT) send_line(g_client, json);
}

void ipc_frontend_close(void) {
    if (g_client) g_client->is_closing = 1;
    if (g_listener) g_listener->is_closing = 1;
    if (g_path[0]) unlink(g_path);
}

static void report_version(const char *version) {
    if (g_hooks.ui_version) g_hooks.ui_version(version);
}

// version 可以不帶；太長或含控制字元就當沒報。
static void report_hello_version(struct mg_str line) {
    char *v = mg_json_get_str(line, "$.version");
    bool ok = v && strlen(v) <= MAX_VERSION;
    for (const char *p = v; ok && *p; p++) ok = (unsigned char) *p >= 0x20 && *p != 0x7f;
    report_version(ok ? v : "");
    free(v);
}

// 處理 hello：檢查通訊協定版本與 client 名稱，通過才送快照並進入已同步。
static void on_hello(struct mg_connection *c, struct mg_str line) {
    char *client = mg_json_get_str(line, "$.client");
    long proto = mg_json_get_long(line, "$.proto", -1);
    bool ok = client && strcmp(client, "riserbot-frontend") == 0;
    free(client);
    if (proto != PROTO) {
        send_error(c, "proto_mismatch");
        c->is_draining = 1;
    } else if (!ok) {
        send_error(c, "bad_args");
        c->is_draining = 1;
    } else {
        c->data[0] = SNAPSHOT;
        send_line(c, "{\"type\":\"hello.ack\",\"proto\":1,\"version\":\"" RISERBOT_VERSION "\"}");
        send_config_snapshot(c);
        if (g_hooks.snapshot) g_hooks.snapshot();
        send_line(c, "{\"type\":\"sync.done\"}");
        c->data[0] = SYNCED;
        report_hello_version(line);
    }
}

// 處理一行完整的 JSON 訊息（見檔頭流程圖）。
static void on_line(struct mg_connection *c, struct mg_str line) {
    ipc_log("<-", line.buf, line.len);
    int toklen = 0;
    if (mg_json_get(line, "$", &toklen) < 0 || line.buf[0] != '{') return send_error(c, "bad_json");
    char *type = mg_json_get_str(line, "$.type");
    if (!type) return send_error(c, "bad_type");

    if (strcmp(type, "hello") == 0) {
        if (c->data[0] == WAIT_HELLO) on_hello(c, line);  // 重複的 hello 直接忽略
    } else if (c->data[0] != SYNCED) {
        send_error(c, "not_ready");
    } else if (strcmp(type, "config.set") == 0) {
        char out[2048], msg[2200];
        struct mg_str values = mg_json_get_tok(line, "$.values");
        if (values.len > 0 && config_set(values, out, sizeof(out))) {
            mg_snprintf(msg, sizeof(msg), "{\"type\":\"config.changed\",\"values\":%s}", out);
            send_line(c, msg);
        } else {
            send_error(c, "bad_args");
        }
    } else if (strcmp(type, "config.reset") == 0) {
        config_reset();
        if (g_hooks.reset) g_hooks.reset();
        send_config_snapshot(c);
    } else if (!g_hooks.command || !g_hooks.command(type, line)) {
        send_error(c, "bad_type");
    }
    free(type);
}

// 從接收緩衝區切出一行一行（以 \n 分隔）交給 on_line；不完整的行留在緩衝區等下次。
static void on_read(struct mg_connection *c) {
    size_t start = 0;
    for (;;) {
        const char *nl = memchr(c->recv.buf + start, '\n', c->recv.len - start);
        if (nl == NULL) break;
        size_t len = (size_t) (nl - (const char *) (c->recv.buf + start));
        if (len > MAX_LINE) goto too_large;
        if (len > 0) on_line(c, mg_str_n((const char *) c->recv.buf + start, len));
        start += len + 1;
        if (c->is_draining || c->is_closing) break;
    }
    if (c->recv.len - start > MAX_LINE) goto too_large;  // 還沒收到換行就已經太長
    mg_iobuf_del(&c->recv, 0, start);
    return;
too_large:
    send_error(c, "too_large");
    c->recv.len = 0;
    c->is_draining = 1;
}

// Mongoose 事件：連線進來 / 有資料 / 斷線。
static void handler(struct mg_connection *c, int ev, void *ev_data) {
    (void) ev_data;
    if (!c->is_accepted) return;  // events of the listener itself
    if (ev == MG_EV_ACCEPT) {
        if (g_client) {  // 新連線取代舊連線；它 hello 之前版本未知
            g_client->is_closing = 1;
            if (g_client->data[0] == SYNCED) report_version("");  // 還沒 hello 的本來就是 ""
        }
        g_client = c;
        c->data[0] = WAIT_HELLO;
        MG_INFO(("ui connected"));
    } else if (ev == MG_EV_READ) {
        if (c != g_client) c->is_closing = 1;  // 已被新連線取代，還在送資料的舊連線直接關掉
        else on_read(c);
    } else if (ev == MG_EV_CLOSE) {
        if (c == g_client) {  // 被取代的舊連線不會進來，不會清掉新 UI 的版本
            g_client = NULL;
            report_version("");
        }
        MG_INFO(("ui disconnected"));
    }
}

// 建立 socket 並開始監聽；權限 0660、群組 riserbot（開發機沒有該群組時略過）。
bool ipc_frontend_listen(struct mg_mgr *mgr, const char *path, const ipc_hooks *hooks) {
    struct sockaddr_un sa = {0};
    if (strlen(path) >= sizeof(sa.sun_path)) {
        MG_ERROR(("socket path too long: %s", path));
        return false;
    }
    g_hooks = *hooks;
    snprintf(g_path, sizeof(g_path), "%s", path);
    sa.sun_family = AF_UNIX;
    strcpy(sa.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        MG_ERROR(("socket: %s", strerror(errno)));
        return false;
    }
    unlink(path);  // 刪掉上次執行殘留的 socket 檔，否則 bind 會失敗
    if (bind(fd, (struct sockaddr *) &sa, sizeof(sa)) != 0 || listen(fd, 1) != 0) {
        MG_ERROR(("cannot listen on %s: %s", path, strerror(errno)));
        close(fd);
        return false;
    }
    chmod(path, 0660);
    struct group *gr = getgrnam("riserbot");  // plan.md：群組 riserbot；開發機上沒有
    if (gr) (void) !chown(path, (uid_t) -1, gr->gr_gid);
    g_listener = mg_wrapfd(mgr, fd, handler, NULL);
    if (!g_listener) {
        close(fd);
        return false;
    }
    g_listener->is_listening = 1;
    MG_INFO(("frontend socket %s", path));
    return true;
}
