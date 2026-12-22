// riserbotd：樹莓派端的中樞程式（plan.md §3.2）。目前範圍：UI 通道、設定、番茄鐘、天氣、日曆、Wi-Fi（F9）、桌面端通道（/ws/agent、/api/config）、背光（含鎖定畫面亮度 F10）、系統更新進度（F12）。
//
// 啟動與執行流程：
//
//   main 開始
//     |
//     v
//   設定 log 等級、忽略 SIGPIPE、註冊 SIGINT/SIGTERM（收到就把 g_stop 設為 1）
//     |
//     v
//   config_init  讀設定檔（沒有就用預設值）
//     |
//     v
//   pm_init  番茄鐘回到 idle；bl_init  找背光節點；net_init  網路狀態先當作未連線
//     |
//     v
//   ipc_frontend_listen  開 Unix socket 等 UI 連線 ──失敗──> 結束（回傳 1）
//     |成功
//     v
//   ws_agent_listen  開 HTTP 埠（預設 8000）等桌面端：/ws/agent、/api/config（失敗只記 log）
//     |
//     v
//   每 200ms 觸發 on_timer ──────────────┐
//     |                                  |  on_timer：net_tick（讀 nmcli 結果、查網路狀態）
//     |                                  |            → ws_agent_tick（桌面端逾時、token 被改就斷線）
//     |                                  |            → 算經過幾秒 → 跨日就歸零今日完成數
//     v                                  |            → pm_tick 推進 → 倒數中就推 pomodoro.state 給 UI
//   迴圈 mg_mgr_poll（處理 socket 事件）<─┘
//     |  UI 送來 pomodoro.* ──> on_command ──> pm_start/pause/resume/stop ──> 推 pomodoro.state
//     |  UI 送來 network.*  ──> on_command ──> net_command（開工作子行程，不阻塞）
//     |  UI 送來 pc.* 控制、app.launch ──> on_command ──> pc_ctl_to_agent ──> ws_agent_send（轉給桌面端）
//     |  UI 送來 ui.lock ──> on_command ──> bl_set_locked ──> 背光降到 10%／恢復（UI 斷線也恢復）
//     |  SWUpdate 進度 socket ──> ota ──> 推 system.update 給 UI（紅條「系統更新中」）
//     |
//     v  g_stop == 1（Ctrl+C 或 systemd 停止）
//   net_close（停掉 nmcli）→ ipc_frontend_close（刪 socket 檔）→ 釋放 Mongoose → 結束
//
// 環境變數（除錯用）：RISERBOT_SOCK 改 socket 路徑、RISERBOT_CONFIG 改設定檔路徑、
// RISERBOT_AGENT_URL 改桌面端監聽位址（預設 http://0.0.0.0:8000）、RISERBOT_BACKLIGHT 改背光目錄（預設 /sys/class/backlight）、RISERBOT_OTA_SOCK 改 SWUpdate 進度 socket（預設 /tmp/swupdateprog，空字串 = 關閉）、RISERBOT_DEBUG=1 開啟詳細 log。

// riserbotd: Pi-side hub (plan.md §3.2). Scope so far: UI IPC, config, pomodoro, Wi-Fi, desktop agent channel, backlight.
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "backlight.h"
#include "calendar.h"
#include "todo.h"
#include "media.h"
#include "config.h"
#include "ipc_frontend.h"
#include "net.h"
#include "ota.h"
#include "pc_ctl.h"
#include "pomodoro.h"
#include "rblog.h"
#include "weather.h"
#include "ws_agent.h"

static volatile sig_atomic_t g_stop;  // 收到結束訊號後設為 1，主迴圈就會離開

static pomodoro g_pm;

// 訊號處理只做一件事：設旗標（在訊號處理函式裡不能做別的）。
static void on_signal(int sig) { (void) sig; g_stop = 1; }

// 每次都從 config 讀最新的番茄鐘設定，所以 UI 改設定後下一秒就生效。
static pm_cfg load_pm_cfg(void) {
    pm_cfg c = {
        (int) config_get_int("pomodoro.focus", 25), (int) config_get_int("pomodoro.short", 5),
        (int) config_get_int("pomodoro.long", 15), (int) config_get_int("pomodoro.rounds", 4),
        config_get_bool("pomodoro.autoNext", true),
    };
    return c;
}

// 把番茄鐘目前狀態包成 pomodoro.state 訊息推給 UI（UI 沒連線就丟棄）。
static void send_pomodoro(void) {
    char buf[200];
    mg_snprintf(buf, sizeof(buf),
                "{\"type\":\"pomodoro.state\",\"state\":\"%s\",\"remaining\":%d,\"total\":%d,\"round\":%d,\"today\":%d}",
                pm_state_name(g_pm.state), g_pm.remaining, g_pm.total, g_pm.round, g_pm.today);
    ipc_frontend_send(buf);
}

// UI 連上時的快照：順序依 ipc.schema.json。
static void send_snapshot(void) {
    net_snapshot();
    ws_agent_snapshot();  // pc.connection（在線時接 pc.stats），順序依 ipc.schema.json
    send_pomodoro();
    weather_snapshot();
    calendar_snapshot();
    todo_snapshot();
    media_snapshot();  // media.state 在 todo.list 之後、launcher.catalog 之前
    ws_agent_snapshot_launcher();  // launcher.catalog 在 todo.list 之後
    ota_snapshot();                // system.update 在 launcher.catalog 之後
}

// config.reset 之後：已連結的日曆來源由桌面端決定，不跟著還原。
static void after_reset(void) { calendar_apply_sources(false); }

// 依設定與目前時間寫一次背光（鎖定狀態改變時立刻生效，不等每秒的計時器）。
static void apply_backlight(void) {
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    bl_update((int) config_get_int("system.brightness", 80), config_get_bool("system.nightDim", true),
              (int) config_get_int("system.nightFrom", 22), (int) config_get_int("system.nightTo", 7), tm.tm_hour);
}

// UI 報的版本變了：交給 ws_agent。UI 斷線或被取代時版本是 ""，鎖定畫面也跟著消失，亮度要恢復。
static void on_ui_version(const char *version) {
    ws_agent_set_ui_version(version);
    if (version[0] == 0 && bl_set_locked(false)) apply_backlight();
}

// 收到 UI 的 network.* 或 pomodoro.* 指令：執行對應動作。回傳 false 表示不認得這個指令。
static bool on_command(const char *type, struct mg_str msg) {
    if (net_command(type, msg)) return true;
    if (weather_command(type)) return true;
    if (strcmp(type, "ui.lock") == 0) {  // 鎖定畫面顯示中／離開：背光降到 10% 或恢復
        bool locked;
        if (!mg_json_get_bool(msg, "$.locked", &locked)) {
            ipc_frontend_send("{\"type\":\"error\",\"code\":\"bad_args\"}");
        } else if (bl_set_locked(locked)) {
            apply_backlight();
        }
        return true;
    }
    char fwd[200];
    if (strcmp(type, "media.control") == 0) {  // 上一首／播放暫停／下一首：轉給桌面端，沒有桌面端就丟棄
        if (media_control_json(msg, fwd, sizeof(fwd)) > 0) ws_agent_send(fwd);
        else ipc_frontend_send("{\"type\":\"error\",\"code\":\"bad_args\"}");
        return true;
    }
    int n = pc_ctl_to_agent(type, msg, fwd, sizeof(fwd));  // pc.* 控制與 app.launch：轉給桌面端，沒有桌面端就丟棄
    if (n != PC_CMD_NONE) {
        if (n == PC_CMD_BAD) ipc_frontend_send("{\"type\":\"error\",\"code\":\"bad_args\"}");
        else ws_agent_send(fwd);
        return true;
    }
    pm_cfg c = load_pm_cfg();
    if (strcmp(type, "pomodoro.start") == 0) pm_start(&g_pm, &c);
    else if (strcmp(type, "pomodoro.pause") == 0) pm_pause(&g_pm);
    else if (strcmp(type, "pomodoro.resume") == 0) pm_resume(&g_pm);
    else if (strcmp(type, "pomodoro.stop") == 0) pm_stop(&g_pm);
    else return false;
    send_pomodoro();  // invalid commands are ignored, but the UI still gets the current state
    return true;
}

// 時區：設定改變時套用到本程式（TZ + tzset），並在 riserbot-os 映像上更新 /etc/localtime，
// 讓 UI 與系統其他程式一致。/etc/riserbot-version 只存在於映像上，避免在開發機上改到系統時區。
static void tz_sync(void) {
    static char cur[64];
    char z[64] = "";
    config_get_str("system.timezone", z, sizeof(z));
    if (z[0] == 0 || strcmp(z, cur) == 0) return;
    snprintf(cur, sizeof(cur), "%s", z);
    setenv("TZ", z, 1);
    tzset();
    if (access("/etc/riserbot-version", F_OK) != 0) return;
    char path[128];
    snprintf(path, sizeof(path), "/usr/share/zoneinfo/%s", z);
    if (access(path, R_OK) != 0) return;
    unlink("/etc/localtime.new");
    if (symlink(path, "/etc/localtime.new") == 0) rename("/etc/localtime.new", "/etc/localtime");
}

// 每 200ms 呼叫一次。用單調時鐘算「整秒」，即使計時器晚到，倒數也不會變慢。
static void on_timer(void *arg) {
    static uint64_t last_ms;
    static int last_yday = -1;
    (void) arg;
    uint64_t now = mg_millis();
    net_tick(now);
    ws_agent_tick(now);
    weather_tick(now);
    ota_tick(now);
    if (last_ms == 0) last_ms = now;
    int secs = (int) ((now - last_ms) / 1000);
    if (secs <= 0) return;
    last_ms += (uint64_t) secs * 1000;

    tz_sync();
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    if (last_yday != -1 && tm.tm_yday != last_yday) pm_reset_today(&g_pm);
    last_yday = tm.tm_yday;

    bl_update((int) config_get_int("system.brightness", 80), config_get_bool("system.nightDim", true),
              (int) config_get_int("system.nightFrom", 22), (int) config_get_int("system.nightTo", 7), tm.tm_hour);

    pm_cfg c = load_pm_cfg();
    bool running = g_pm.state == PM_FOCUS || g_pm.state == PM_SHORT_BREAK || g_pm.state == PM_LONG_BREAK;
    pm_tick(&g_pm, &c, secs);
    if (running) send_pomodoro();  // 倒數中每秒推一次；階段切換那一次也會推
}

// Mongoose logs one character at a time: collect a line, then hand it to the dated riserbotd log.
static void log_char(char ch, void *arg) {
    static char line[1024];
    static size_t n;
    (void) arg;
    if (ch == '\n') {
        line[n] = 0;
        if (rblog_write("riserbotd", line) != 0) fprintf(stderr, "%s\n", line);  // log dir unusable (e.g. dev run): keep it visible
        n = 0;
    } else if (n < sizeof(line) - 1) {
        line[n++] = ch;
    }
}

int main(void) {
    const char *sock = getenv("RISERBOT_SOCK");
    const char *cfg = getenv("RISERBOT_CONFIG");
    setvbuf(stdout, NULL, _IOLBF, 0);  // Mongoose logs to stdout; redirected to a file it is fully buffered and the log stays empty
    rblog_init(getenv("RISERBOT_LOG_DIR"));  // dated files under /data/log (fallback /var/log); stdout/stderr keep only crash output
    mg_log_set_fn(log_char, NULL);
    mg_log_set(getenv("RISERBOT_DEBUG") ? MG_LL_DEBUG : MG_LL_INFO);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    config_init(cfg ? cfg : "/etc/riserbot/config.json");
    pm_init(&g_pm);
    const char *bl = getenv("RISERBOT_BACKLIGHT");
    if (!bl_init(bl ? bl : "/sys/class/backlight")) MG_INFO(("no backlight found, brightness setting has no effect"));

    net_init(ipc_frontend_send);
    struct mg_mgr mgr;
    mg_mgr_init(&mgr);
    ipc_hooks hooks = {on_command, send_snapshot, after_reset, on_ui_version};
    if (!ipc_frontend_listen(&mgr, sock ? sock : "/run/riserbot/frontend.sock", &hooks)) {
        mg_mgr_free(&mgr);
        return 1;
    }
    const char *agent_url = getenv("RISERBOT_AGENT_URL");
    ws_agent_listen(&mgr, agent_url ? agent_url : "http://0.0.0.0:8000");  // 失敗只記 log，UI 通道照常
    // 天氣：快取檔預設放在設定檔旁邊
    const char *weather_url = getenv("RISERBOT_WEATHER_URL");
    const char *weather_cache = getenv("RISERBOT_WEATHER_CACHE");
    char cache_path[300];
    const char *cfg_path = cfg ? cfg : "/etc/riserbot/config.json", *slash = strrchr(cfg_path, '/');
    snprintf(cache_path, sizeof(cache_path), "%.*sweather-cache.json", slash ? (int) (slash - cfg_path + 1) : 0, cfg_path);
    const char *weather_ca = getenv("RISERBOT_WEATHER_CA");
    const char *air_url = getenv("RISERBOT_AIR_URL");
    weather_init(&mgr, weather_url ? weather_url : "https://api.open-meteo.com",
                 air_url ? air_url : "https://air-quality-api.open-meteo.com",
                 weather_cache ? weather_cache : cache_path, weather_ca ? weather_ca : "/etc/ssl/certs/ca-certificates.crt");
    // 日曆：桌面端推來的行程，快取也放在設定檔旁邊
    char calendar_path[300];
    snprintf(calendar_path, sizeof(calendar_path), "%.*scalendar-cache.json", slash ? (int) (slash - cfg_path + 1) : 0, cfg_path);
    calendar_init(calendar_path);
    // 系統更新：跟著 SWUpdate 的進度 socket（riserbot-os 預設 /tmp/swupdateprog；RISERBOT_OTA_SOCK 可改，空字串 = 關閉）
    const char *ota_sock = getenv("RISERBOT_OTA_SOCK");
    ota_init(&mgr, ota_sock ? ota_sock : "/tmp/swupdateprog");
    mg_timer_add(&mgr, 200, MG_TIMER_REPEAT, on_timer, NULL);
    MG_INFO(("riserbotd up"));
    while (!g_stop) mg_mgr_poll(&mgr, 100);
    MG_INFO(("riserbotd stopping"));
    net_close();
    ota_close();
    ipc_frontend_close();
    mg_mgr_free(&mgr);
    return 0;
}
