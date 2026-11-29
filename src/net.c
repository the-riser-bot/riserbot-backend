// Wi-Fi 工作管理：每個操作 fork 一個工作子行程去呼叫 nmcli，父行程只讀它寫回來的訊息。
//
// 兩個工作槽，各自最多一個子行程：「使用者操作」與「狀態查詢」。
//
//   net_command ──使用者槽忙碌──> result(busy)
//     |空著
//     v
//   fork：子行程跑 net_op_*，訊息寫進 pipe 後結束
//     |
//     v  每 200ms net_tick
//   讀 pipe ──> 完整的一行才處理
//     |            使用者槽：直接轉送給 UI
//     |            狀態槽：跟上次不同才送
//     v
//   子行程結束？ ──> 使用者槽沒收到 result 就補 failed，並立刻再查一次狀態
//   超過 45 秒？ ──> 殺掉整個行程群組，補 timeout
//
#include "net.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "net_ops.h"
#include "net_parse.h"

#define STATUS_PERIOD_MS 5000
#define TIMEOUT_MS 45000
#define BUF_MAX 16384  // 最長的一行是 40 筆的 network.list，遠小於此

// 一個工作子行程。pid == 0 代表空著。
typedef struct {
    pid_t pid;
    int fd;  // pipe 讀端（非阻塞）
    uint64_t deadline;
    size_t len;
    char buf[BUF_MAX];
    bool user, got_result;
    char op[8];
    char ssid[NET_SSID_MAX + 1];  // scan 時是空字串
} job;

// 子行程要做的事。
typedef struct {
    const char *op, *ssid, *password;
} request;

static net_send_fn g_send;
static job g_user, g_status;
static char g_last_status[256];
static uint64_t g_status_at;  // 下次查狀態的時間；0 = 馬上

// 父行程自己產生的失敗結果（busy、failed、timeout）。
static void send_result(const char *op, const char *ssid, const char *code) {
    char buf[256];
    if (ssid && ssid[0]) {
        mg_snprintf(buf, sizeof(buf), "{\"type\":\"network.result\",\"op\":\"%s\",\"ssid\":%m,\"ok\":false,\"code\":\"%s\"}",
                    op, MG_ESC(ssid), code);
    } else {
        mg_snprintf(buf, sizeof(buf), "{\"type\":\"network.result\",\"op\":\"%s\",\"ok\":false,\"code\":\"%s\"}", op, code);
    }
    g_send(buf);
}

// 子行程本體：不回到呼叫端。
static void work(const request *r, int out) {
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    long max = sysconf(_SC_OPEN_MAX);
    if (max < 0 || max > 1024) max = 1024;
    for (int fd = 3; fd < max; fd++) {
        if (fd != out) close(fd);  // 不能抓著 UI 的 socket，否則父行程關了對方也收不到 EOF
    }
    FILE *to = fdopen(out, "w");
    if (!to) _exit(1);
    if (strcmp(r->op, "status") == 0) net_op_status(to);
    else if (strcmp(r->op, "scan") == 0) net_op_scan(to);
    else if (strcmp(r->op, "connect") == 0) net_op_connect(to, r->ssid, r->password);
    else net_op_forget(to, r->ssid);
    fflush(to);
    _exit(0);
}

// 開一個工作子行程；失敗回傳 false，j 維持空著。
static bool start(job *j, const request *r) {
    int p[2];
    if (pipe(p) != 0) return false;
    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    fcntl(p[1], F_SETFD, FD_CLOEXEC);  // nmcli 不需要繼承
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        work(r, p[1]);
    }
    close(p[1]);
    if (pid < 0) {
        close(p[0]);
        return false;
    }
    setpgid(pid, pid);  // 父子都設一次，之後 kill(-pid) 才一定找得到
    j->pid = pid;
    j->fd = p[0];
    j->deadline = mg_millis() + TIMEOUT_MS;
    j->len = 0;
    j->got_result = false;
    snprintf(j->op, sizeof(j->op), "%s", r->op);
    snprintf(j->ssid, sizeof(j->ssid), "%s", r->ssid ? r->ssid : "");
    return true;
}

// 子行程寫來的一行：使用者結果直接轉送，狀態只在有變化時送。
static void on_job_line(job *j, const char *line) {
    if (j->user) {
        if (strncmp(line, "{\"type\":\"network.result\"", 24) == 0) j->got_result = true;
        g_send(line);
    } else if (strcmp(line, g_last_status) != 0 && strlen(line) < sizeof(g_last_status)) {
        strcpy(g_last_status, line);
        g_send(line);
    }
}

// 把 pipe 裡現有的資料讀完，完整的行交給 on_job_line。
static void drain(job *j) {
    for (;;) {
        ssize_t n = read(j->fd, j->buf + j->len, sizeof(j->buf) - j->len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        j->len += (size_t) n;
        char *nl;
        while ((nl = memchr(j->buf, '\n', j->len)) != NULL) {
            *nl = '\0';
            on_job_line(j, j->buf);
            size_t used = (size_t) (nl - j->buf) + 1;
            memmove(j->buf, j->buf + used, j->len - used);
            j->len -= used;
        }
        if (j->len == sizeof(j->buf)) j->len = 0;  // 不應該發生：丟掉過長的行
    }
}

// 收尾已結束的子行程；使用者操作沒回結果時用 missing_code 補一個。
static void finish(job *j, const char *missing_code) {
    drain(j);
    close(j->fd);
    j->pid = 0;
    if (!j->user) return;
    if (!j->got_result) send_result(j->op, j->ssid, missing_code);
    g_status_at = 0;  // 網路可能變了，馬上再查
}

// 殺掉整個行程群組（含正在跑的 nmcli）並回收。
static void kill_job(job *j) {
    kill(-j->pid, SIGKILL);
    while (waitpid(j->pid, NULL, 0) < 0 && errno == EINTR) continue;
}

// 讀輸出、檢查是否結束或逾時。
static void poll_job(job *j, uint64_t now) {
    if (j->pid == 0) return;
    drain(j);
    if (waitpid(j->pid, NULL, WNOHANG) != 0) {
        finish(j, "failed");
    } else if (now >= j->deadline) {
        kill_job(j);
        finish(j, "timeout");
    }
}

void net_init(net_send_fn send) {
    g_send = send;
    g_user.user = true;
    g_status_at = 0;
    strcpy(g_last_status, "{\"type\":\"network.status\",\"connected\":false,\"wired\":false,\"ssid\":null,\"signal\":0}");
}

bool net_command(const char *type, struct mg_str msg) {
    const char *op;
    if (strcmp(type, "network.scan") == 0) op = "scan";
    else if (strcmp(type, "network.connect") == 0) op = "connect";
    else if (strcmp(type, "network.forget") == 0) op = "forget";
    else return false;

    bool scan = strcmp(op, "scan") == 0;
    bool has_password = strcmp(op, "connect") == 0 && mg_json_get_tok(msg, "$.password").len > 0;
    char *ssid = scan ? NULL : mg_json_get_str(msg, "$.ssid");
    char *password = has_password ? mg_json_get_str(msg, "$.password") : NULL;
    if ((!scan && (!ssid || !net_valid_ssid(ssid))) ||
        (has_password && (!password || !net_valid_password(password)))) {
        g_send("{\"type\":\"error\",\"code\":\"bad_args\"}");
    } else if (g_user.pid != 0) {
        send_result(op, ssid, "busy");
    } else {
        request r = {op, ssid, password};
        if (!start(&g_user, &r)) send_result(op, ssid, "failed");
    }
    if (password) mg_bzero((unsigned char *) password, strlen(password));
    free(password);
    free(ssid);
    return true;
}

void net_tick(uint64_t now_ms) {
    poll_job(&g_user, now_ms);
    poll_job(&g_status, now_ms);
    if (g_status.pid == 0 && now_ms >= g_status_at) {
        request r = {"status", NULL, NULL};
        start(&g_status, &r);
        g_status_at = now_ms + STATUS_PERIOD_MS;
    }
}

void net_snapshot(void) { g_send(g_last_status); }

void net_close(void) {
    job *jobs[] = {&g_user, &g_status};
    for (int i = 0; i < 2; i++) {
        if (jobs[i]->pid == 0) continue;
        kill_job(jobs[i]);
        close(jobs[i]->fd);
        jobs[i]->pid = 0;
    }
}
