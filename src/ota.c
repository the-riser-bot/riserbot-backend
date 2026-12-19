// 系統更新狀態：riserbotd 當 SWUpdate 進度 socket 的用戶端。
//
//   ota_tick ──沒連線且超過 2 秒──> 連 /tmp/swupdateprog ──失敗──> 等下次（開發機沒有 swupdate 就一直 idle）
//     |成功：fd 交給 Mongoose（mg_wrapfd），讀到的位元組累積在 c->recv
//     v
//   先收 8 位元組 ack（ota_check_ack，不符就斷線）→ 之後每 2416 位元組一則進度（ota_decode）
//     |  ota_next 換算狀態 ──(狀態或百分比變了)──> 推 system.update 給 UI
//     |  FAILURE 之後 10 秒自動回到 idle（UI 的紅條才會收起來）；SUCCESS 之後保持 done 直到重開機
//     v
//   斷線（swupdate 重啟、更新後重開機）──> 若還在 updating 就回 idle，之後重連
#include "ota.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "ipc_frontend.h"
#include "ota_parse.h"

#define RETRY_MS 2000
#define FAILED_SHOW_MS 10000

static struct mg_mgr *g_ota_mgr;
static char g_path[sizeof(((struct sockaddr_un *) 0)->sun_path)];
static struct mg_connection *g_conn;
static bool g_got_ack;
static uint64_t g_next_try, g_failed_at;
static ota_state g_state = OTA_IDLE;
static int g_percent;

static void send_state(void) {
    char buf[96];
    mg_snprintf(buf, sizeof(buf), "{\"type\":\"system.update\",\"state\":\"%s\",\"percent\":%d}", ota_state_name(g_state),
                g_state == OTA_UPDATING ? g_percent : g_state == OTA_DONE ? 100 : 0);
    ipc_frontend_send(buf);
}

static void set_state(ota_state s, int percent) {
    if (s == g_state && percent == g_percent) return;
    if (s != g_state) MG_INFO(("ota: %s -> %s", ota_state_name(g_state), ota_state_name(s)));
    if (s == OTA_FAILED) g_failed_at = mg_millis();
    g_state = s;
    g_percent = percent;
    send_state();
}

// 處理收到的位元組：先 ack，再一則一則進度訊息。
static void on_read(struct mg_connection *c) {
    for (;;) {
        if (!g_got_ack) {
            if (c->recv.len < OTA_ACK_SIZE) return;
            if (!ota_check_ack(c->recv.buf)) {
                MG_ERROR(("ota: unexpected SWUpdate progress API, giving up this connection"));
                c->is_closing = 1;
                return;
            }
            g_got_ack = true;
            mg_iobuf_del(&c->recv, 0, OTA_ACK_SIZE);
            continue;
        }
        if (c->recv.len < OTA_MSG_SIZE) return;
        int status, percent;
        if (!ota_decode(c->recv.buf, &status, &percent)) {
            MG_ERROR(("ota: bad progress message, closing"));
            c->is_closing = 1;
            return;
        }
        mg_iobuf_del(&c->recv, 0, OTA_MSG_SIZE);
        ota_state next = ota_next(g_state, status);
        set_state(next, next == OTA_UPDATING ? percent : 0);
    }
}

static void handler(struct mg_connection *c, int ev, void *ev_data) {
    (void) ev_data;
    if (ev == MG_EV_READ) {
        on_read(c);
    } else if (ev == MG_EV_CLOSE && c == g_conn) {
        g_conn = NULL;
        g_got_ack = false;
        MG_INFO(("ota: SWUpdate progress socket closed"));
        if (g_state == OTA_UPDATING) set_state(OTA_IDLE, 0);  // swupdate 中途消失：不要讓紅條卡住
    }
}

static void connect_now(void) {
    struct sockaddr_un sa = {0};
    sa.sun_family = AF_UNIX;
    strcpy(sa.sun_path, g_path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return;
    if (connect(fd, (struct sockaddr *) &sa, sizeof(sa)) != 0) {  // 沒有 swupdate（開發機）或還沒啟動：安靜地等下次
        close(fd);
        return;
    }
    g_conn = mg_wrapfd(g_ota_mgr, fd, handler, NULL);
    if (!g_conn) {
        close(fd);
        return;
    }
    g_got_ack = false;
    MG_INFO(("ota: following SWUpdate progress at %s", g_path));
}

void ota_init(struct mg_mgr *mgr, const char *path) {
    g_ota_mgr = mgr;
    g_path[0] = 0;
    g_conn = NULL;
    g_state = OTA_IDLE;
    g_percent = 0;
    if (!path || !path[0] || strlen(path) >= sizeof(g_path)) return;
    strcpy(g_path, path);
}

void ota_tick(uint64_t now) {
    if (!g_path[0]) return;
    if (g_state == OTA_FAILED && now - g_failed_at >= FAILED_SHOW_MS) set_state(OTA_IDLE, 0);
    if (g_conn || now < g_next_try) return;
    g_next_try = now + RETRY_MS;
    connect_now();
}

void ota_snapshot(void) { send_state(); }

void ota_close(void) {
    if (g_conn) g_conn->is_closing = 1;
}
