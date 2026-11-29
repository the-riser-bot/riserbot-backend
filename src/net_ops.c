// Wi-Fi 操作：一步步呼叫 nmcli，把結果寫成協定訊息。
//
// 連接（net_op_connect）的流程：
//
//   有 Wi-Fi 介面？ ──否──> result(unavailable)
//     |是
//     v
//   已儲存且沒帶密碼？ ──是──> connection up uuid <U> ──────────┐
//     |否                                                      |
//     v                                                        |
//   沒帶密碼但網路有加密？ ──是──> result(auth_failed)         |
//     |否                                                      |
//     v                                                        |
//   已儲存（帶了新密碼）就先刪舊設定                           |
//     |                                                        |
//     v                                                        |
//   device wifi connect <ssid>（密碼走標準輸入）               |
//     |失敗：刪掉這次才建立的設定檔                            |
//     v                                                        v
//   寫出 network.result，再寫出最新的 network.list <───────────┘
//
#include "net_ops.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "mongoose.h"
#include "net_parse.h"

#define OUT_MAX 32768
#define PROFILE_MAX 64
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

// 一筆已儲存的 Wi-Fi 設定檔。
typedef struct {
    char uuid[40];
    char ssid[NET_SSID_MAX + 1];
} profile;

typedef struct {
    profile item[PROFILE_MAX];
    size_t n;
} profiles;

static char g_out[OUT_MAX];  // 最近一次 nmcli 的輸出

// 執行 nmcli（不經 shell）並等它結束；回傳結束碼（執行不了是 127），輸出放在 g_out。
// input 非 NULL 時寫進它的標準輸入；with_stderr 為 false 時丟掉 stderr，避免警告混進要解析的資料。
static int run(const char *const *args, const char *input, bool with_stderr) {
    const char *exe = getenv("RISERBOT_NMCLI");
    if (!exe || !exe[0]) exe = "nmcli";
    const char *argv[16] = {exe};
    for (size_t i = 0; args[i] && i + 2 < COUNT(argv); i++) argv[i + 1] = args[i];

    int in[2], out[2];
    g_out[0] = '\0';
    if (pipe(in) != 0) return 1;
    if (pipe(out) != 0) {
        close(in[0]), close(in[1]);
        return 1;
    }
    pid_t pid = fork();
    if (pid == 0) {
        signal(SIGPIPE, SIG_DFL);
        dup2(in[0], 0);
        dup2(out[1], 1);
        int err = with_stderr ? out[1] : open("/dev/null", O_WRONLY);
        dup2(err, 2);
        close(in[0]), close(in[1]), close(out[0]), close(out[1]);
        setenv("LC_ALL", "C.UTF-8", 1);  // 訊息固定英文，中文 SSID 仍照 UTF-8 印出
        execvp(exe, (char *const *) argv);
        _exit(127);
    }
    close(in[0]), close(out[1]);
    if (pid < 0) {
        close(in[1]), close(out[0]);
        return 1;
    }
    if (input) (void) !write(in[1], input, strlen(input));
    close(in[1]);

    size_t len = 0;
    char chunk[1024];
    for (;;) {
        ssize_t n = read(out[0], chunk, sizeof(chunk));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        size_t room = sizeof(g_out) - 1 - len, take = (size_t) n < room ? (size_t) n : room;
        memcpy(g_out + len, chunk, take);  // 超過上限的部分讀掉丟棄
        len += take;
    }
    g_out[len] = '\0';
    close(out[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return 1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

// mg_xprintf 的輸出函式：寫到 FILE。
static void out_file(char c, void *arg) { fputc(c, (FILE *) arg); }

// 寫一行 network.result；ssid 為 NULL 時省略（掃描）。
static void send_result(FILE *to, const char *op, const char *ssid, const char *code) {
    mg_xprintf(out_file, to, "{\"type\":\"network.result\",\"op\":\"%s\",", op);
    if (ssid) mg_xprintf(out_file, to, "\"ssid\":%m,", MG_ESC(ssid));
    mg_xprintf(out_file, to, "\"ok\":%s,\"code\":\"%s\"}\n", strcmp(code, "ok") == 0 ? "true" : "false", code);
    fflush(to);
}

// 列出 SSID 清單（rescan："yes" 或 "no"）；回傳 nmcli 結束碼。
static int list_wifi(const char *rescan) {
    const char *args[] = {"-t",   "-f",   "IN-USE,SIGNAL,SECURITY,SSID", "device", "wifi",
                          "list", "--rescan", rescan, NULL};
    return run(args, NULL, false);
}

// 確認 NetworkManager 可用且有無線介面；回傳 "ok" 或錯誤碼。
static const char *check_wifi(void) {
    const char *args[] = {"-t", "-f", "TYPE,STATE", "device", "status", NULL};
    int rc = run(args, NULL, false);
    if (rc != 0) return net_error_code(rc, g_out);
    return strncmp(g_out, "wifi:", 5) == 0 || strstr(g_out, "\nwifi:") ? "ok" : "unavailable";
}

// 讀出所有已儲存的 Wi-Fi 設定檔（以設定檔裡的 SSID 為準，設定檔名稱可能不同）。
static const char *load_profiles(profiles *p) {
    const char *args[] = {"-t", "-f", "UUID,TYPE", "connection", "show", NULL};
    p->n = 0;
    int rc = run(args, NULL, false);
    if (rc != 0) return net_error_code(rc, g_out);
    char *save = NULL;
    for (char *line = strtok_r(g_out, "\n", &save); line && p->n < PROFILE_MAX; line = strtok_r(NULL, "\n", &save)) {
        char *f[2];
        if (net_split_terse(line, f, 2) != 2 || strcmp(f[1], "802-11-wireless") != 0) continue;
        if (strlen(f[0]) >= sizeof(p->item[0].uuid)) continue;
        strcpy(p->item[p->n++].uuid, f[0]);
    }
    for (size_t i = 0; i < p->n; i++) {  // 上面的迴圈用完 g_out 了才能再呼叫 run
        const char *q[] = {"--escape", "no", "-g", "802-11-wireless.ssid", "connection", "show", "uuid",
                           p->item[i].uuid, NULL};
        p->item[i].ssid[0] = '\0';
        if (run(q, NULL, false) != 0) continue;
        g_out[strcspn(g_out, "\n")] = '\0';
        if (net_valid_ssid(g_out)) strcpy(p->item[i].ssid, g_out);
    }
    return "ok";
}

// 第一個 SSID 相符的設定檔，沒有回傳 NULL。
static const profile *find_profile(const profiles *p, const char *ssid) {
    for (size_t i = 0; i < p->n; i++) {
        if (strcmp(p->item[i].ssid, ssid) == 0) return &p->item[i];
    }
    return NULL;
}

// 刪除一筆設定檔；回傳錯誤碼。
static const char *delete_profile(const char *uuid) {
    const char *args[] = {"connection", "delete", "uuid", uuid, NULL};
    int rc = run(args, NULL, true);
    return net_error_code(rc, g_out);
}

// 把清單文字（g_out）解析後加上「已儲存」標記，寫成 network.list。
static void send_list(FILE *to) {
    static const char *sec_name[] = {"open", "psk", "unsupported"};
    net_entry list[NET_LIST_MAX];
    size_t n = net_parse_wifi_list(g_out, list, NET_LIST_MAX);
    profiles p;
    load_profiles(&p);
    mg_xprintf(out_file, to, "{\"type\":\"network.list\",\"scanning\":false,\"networks\":[");
    for (size_t i = 0; i < n; i++) {
        mg_xprintf(out_file, to, "%s{\"ssid\":%m,\"signal\":%d,\"security\":\"%s\",\"saved\":%s,\"active\":%s}",
                   i ? "," : "", MG_ESC(list[i].ssid), list[i].signal, sec_name[list[i].sec],
                   find_profile(&p, list[i].ssid) ? "true" : "false", list[i].active ? "true" : "false");
    }
    mg_xprintf(out_file, to, "]}\n");
    fflush(to);
}

// 連接或忘記之後：先回結果，再附上最新清單（不重新掃描）。
static void finish(FILE *to, const char *op, const char *ssid, const char *code) {
    send_result(to, op, ssid, code);
    if (list_wifi("no") == 0) send_list(to);
}

void net_op_status(FILE *to) {
    const char *args[] = {"-t", "-f", "TYPE,STATE", "device", "status", NULL};
    static char device[OUT_MAX];
    net_status st;
    if (run(args, NULL, false) != 0) g_out[0] = '\0';
    strcpy(device, g_out);
    if (list_wifi("no") != 0) g_out[0] = '\0';
    net_parse_status(device, g_out, &st);
    mg_xprintf(out_file, to, "{\"type\":\"network.status\",\"connected\":%s,\"wired\":%s,\"ssid\":",
               st.connected ? "true" : "false", st.wired ? "true" : "false");
    if (st.ssid[0]) mg_xprintf(out_file, to, "%m", MG_ESC(st.ssid));
    else mg_xprintf(out_file, to, "null");
    mg_xprintf(out_file, to, ",\"signal\":%d}\n", st.signal);
    fflush(to);
}

void net_op_scan(FILE *to) {
    const char *code = check_wifi();
    if (strcmp(code, "ok") == 0) {
        int rc = list_wifi("yes");
        code = net_error_code(rc, g_out);
    }
    if (strcmp(code, "ok") != 0) return send_result(to, "scan", NULL, code);
    send_result(to, "scan", NULL, "ok");  // 不會動到 g_out，清單文字還在
    send_list(to);
}

// 掃描清單裡 ssid 是否需要密碼。
static bool needs_password(const char *ssid) {
    if (list_wifi("no") != 0) return false;
    net_entry list[NET_LIST_MAX];
    size_t n = net_parse_wifi_list(g_out, list, NET_LIST_MAX);
    for (size_t i = 0; i < n; i++) {
        if (strcmp(list[i].ssid, ssid) == 0) return list[i].sec == NET_SEC_PSK;
    }
    return false;  // 清單上沒有：讓 nmcli 回報找不到
}

// 建立新設定檔並連線；失敗時把這次多出來的同名設定檔刪掉。
static const char *connect_new(const char *ssid, const char *password) {
    profiles before, after;
    const char *code = load_profiles(&before);
    if (strcmp(code, "ok") != 0) return code;

    const char *with_pw[] = {"--wait", "30", "--ask", "device", "wifi", "connect", ssid, NULL};
    const char *open_net[] = {"--wait", "30", "device", "wifi", "connect", ssid, NULL};
    char input[80] = "";
    if (password) mg_snprintf(input, sizeof(input), "%s\n", password);  // 密碼不放引數（ps 看得到）
    int rc = run(password ? with_pw : open_net, password ? input : NULL, true);
    mg_bzero((unsigned char *) input, sizeof(input));
    code = net_error_code(rc, g_out);

    if (strcmp(code, "ok") != 0 && strcmp(load_profiles(&after), "ok") == 0) {
        for (size_t i = 0; i < after.n; i++) {
            bool old = false;
            for (size_t j = 0; j < before.n; j++) old = old || strcmp(before.item[j].uuid, after.item[i].uuid) == 0;
            if (!old && strcmp(after.item[i].ssid, ssid) == 0) delete_profile(after.item[i].uuid);
        }
    }
    return code;
}

void net_op_connect(FILE *to, const char *ssid, const char *password) {
    const char *code = check_wifi();
    profiles p;
    if (strcmp(code, "ok") == 0) code = load_profiles(&p);
    if (strcmp(code, "ok") != 0) return finish(to, "connect", ssid, code);

    const profile *saved = find_profile(&p, ssid);
    if (saved && !password) {
        const char *args[] = {"--wait", "30", "connection", "up", "uuid", saved->uuid, NULL};
        int rc = run(args, NULL, true);
        code = net_error_code(rc, g_out);
    } else if (!password && needs_password(ssid)) {
        code = "auth_failed";
    } else {
        for (size_t i = 0; i < p.n && strcmp(code, "ok") == 0; i++) {
            if (strcmp(p.item[i].ssid, ssid) == 0) code = delete_profile(p.item[i].uuid);
        }
        if (strcmp(code, "ok") == 0) code = connect_new(ssid, password);
    }
    finish(to, "connect", ssid, code);
}

void net_op_forget(FILE *to, const char *ssid) {
    profiles p;
    const char *code = load_profiles(&p);
    if (strcmp(code, "ok") == 0 && !find_profile(&p, ssid)) code = "not_found";
    for (size_t i = 0; i < p.n && strcmp(code, "ok") == 0; i++) {
        if (strcmp(p.item[i].ssid, ssid) == 0) code = delete_profile(p.item[i].uuid);
    }
    finish(to, "forget", ssid, code);
}
