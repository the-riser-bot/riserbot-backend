// riserbotd: Pi-side hub (plan.md §3.2). M1 scope: UI IPC, config, pomodoro.
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "config.h"
#include "ipc_ui.h"
#include "pomodoro.h"

static volatile sig_atomic_t g_stop;
static pomodoro g_pm;

static void on_signal(int sig) { (void) sig; g_stop = 1; }

static pm_cfg load_pm_cfg(void) {
    pm_cfg c = {
        (int) config_get_int("pomodoro.focus", 25), (int) config_get_int("pomodoro.short", 5),
        (int) config_get_int("pomodoro.long", 15), (int) config_get_int("pomodoro.rounds", 4),
        config_get_bool("pomodoro.autoNext", true),
    };
    return c;
}

static void send_pomodoro(void) {
    char buf[200];
    mg_snprintf(buf, sizeof(buf),
                "{\"type\":\"pomodoro.state\",\"state\":\"%s\",\"remaining\":%d,\"total\":%d,\"round\":%d,\"today\":%d}",
                pm_state_name(g_pm.state), g_pm.remaining, g_pm.total, g_pm.round, g_pm.today);
    ipc_ui_send(buf);
}

static bool on_command(const char *type, struct mg_str msg) {
    (void) msg;
    pm_cfg c = load_pm_cfg();
    if (strcmp(type, "pomodoro.start") == 0) pm_start(&g_pm, &c);
    else if (strcmp(type, "pomodoro.pause") == 0) pm_pause(&g_pm);
    else if (strcmp(type, "pomodoro.resume") == 0) pm_resume(&g_pm);
    else if (strcmp(type, "pomodoro.stop") == 0) pm_stop(&g_pm);
    else return false;
    send_pomodoro();  // invalid commands are ignored, but the UI still gets the current state
    return true;
}

// Whole seconds from a monotonic clock, so a late timer does not slow the countdown.
static void on_timer(void *arg) {
    static uint64_t last_ms;
    static int last_yday = -1;
    (void) arg;
    uint64_t now = mg_millis();
    if (last_ms == 0) last_ms = now;
    int secs = (int) ((now - last_ms) / 1000);
    if (secs <= 0) return;
    last_ms += (uint64_t) secs * 1000;

    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    if (last_yday != -1 && tm.tm_yday != last_yday) pm_reset_today(&g_pm);
    last_yday = tm.tm_yday;

    pm_cfg c = load_pm_cfg();
    bool running = g_pm.state == PM_FOCUS || g_pm.state == PM_SHORT_BREAK || g_pm.state == PM_LONG_BREAK;
    pm_tick(&g_pm, &c, secs);
    if (running) send_pomodoro();  // every second while running, and on the phase change
}

int main(void) {
    const char *sock = getenv("RISERBOT_SOCK");
    const char *cfg = getenv("RISERBOT_CONFIG");
    mg_log_set(getenv("RISERBOT_DEBUG") ? MG_LL_DEBUG : MG_LL_INFO);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    config_init(cfg ? cfg : "/etc/riserbot/config.json");
    pm_init(&g_pm);

    struct mg_mgr mgr;
    mg_mgr_init(&mgr);
    ipc_hooks hooks = {on_command, send_pomodoro};
    if (!ipc_ui_listen(&mgr, sock ? sock : "/run/riserbot/ui.sock", &hooks)) {
        mg_mgr_free(&mgr);
        return 1;
    }
    mg_timer_add(&mgr, 200, MG_TIMER_REPEAT, on_timer, NULL);
    MG_INFO(("riserbotd up"));
    while (!g_stop) mg_mgr_poll(&mgr, 100);
    MG_INFO(("riserbotd stopping"));
    ipc_ui_close();
    mg_mgr_free(&mgr);
    return 0;
}
