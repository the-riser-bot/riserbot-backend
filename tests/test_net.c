// net_parse 與 net_ops 的單元測試。nmcli 由 tests/fake_nmcli.sh 扮演。
//
//   test_parse / test_validate：純函式
//   test_job_*：net.c 的工作管理（時間由測試傳給 net_tick）
//   其餘：reset() 重建假資料 ──> 執行 net_op_* ──> 檢查輸出的訊息與假 nmcli 收到的引數
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "mongoose.h"
#include "net.h"
#include "net_ops.h"
#include "net_parse.h"

static void test_parse(void) {
    char line[] = "a\\:b:c\\\\d:";
    char *f[4];
    assert(net_split_terse(line, f, 4) == 3 && !strcmp(f[0], "a:b") && !strcmp(f[1], "c\\d") && !f[2][0]);

    char out[] = " :40:WPA2:Home\n*:72:WPA2 WPA3:Home\n :90::Guest\n :55:WPA2 802.1X:Corp\n"
                 " :20:WEP:Old\n :80:WPA2:\n :60:WPA2:\xff\xfe\n :30:WPA3:\xe5\xae\xb6\\:2\n";
    net_entry l[NET_LIST_MAX];
    size_t n = net_parse_wifi_list(out, l, NET_LIST_MAX);
    assert(n == 5);  // 同名合併；空白與非 UTF-8 不列
    assert(!strcmp(l[0].ssid, "Home") && l[0].active && l[0].signal == 72 && l[0].sec == NET_SEC_PSK);
    assert(!strcmp(l[1].ssid, "Guest") && l[1].sec == NET_SEC_OPEN);  // 其餘依訊號排序
    assert(l[2].sec == NET_SEC_UNSUPPORTED && l[4].sec == NET_SEC_UNSUPPORTED);
    assert(!strcmp(l[3].ssid, "\xe5\xae\xb6:2"));

    net_status st;
    char d1[] = "ethernet:connected\nwifi:connected\n", w1[] = "*:72:WPA2:Home\n";
    net_parse_status(d1, w1, &st);
    assert(st.connected && st.wired && st.signal == 100 && !st.ssid[0]);
    char d2[] = "ethernet:unavailable\nwifi:connected\n", w2[] = "*:72:WPA2:Home\n";
    net_parse_status(d2, w2, &st);
    assert(st.connected && !st.wired && st.signal == 72 && !strcmp(st.ssid, "Home"));
    char d3[] = "wifi:disconnected\n", w3[] = "";
    net_parse_status(d3, w3, &st);
    assert(!st.connected && st.signal == 0);
}

// 超過上限時留下訊號最強的 40 筆（含目前連線）。
static void test_list_limit(void) {
    char out[4096];
    size_t len = 0;
    for (int i = 0; i < 60; i++) len += (size_t) snprintf(out + len, sizeof(out) - len, " :%d::n%d\n", i, i);
    snprintf(out + len, sizeof(out) - len, "*:1::mine\n");
    net_entry l[NET_LIST_MAX];
    assert(net_parse_wifi_list(out, l, NET_LIST_MAX) == NET_LIST_MAX);
    assert(!strcmp(l[0].ssid, "mine") && l[1].signal == 59 && l[NET_LIST_MAX - 1].signal == 21);
}

static void test_validate(void) {
    assert(!strcmp(net_error_code(0, ""), "ok"));
    assert(!strcmp(net_error_code(3, ""), "timeout"));
    assert(!strcmp(net_error_code(8, ""), "unavailable"));
    assert(!strcmp(net_error_code(127, ""), "unavailable"));  // 找不到 nmcli
    assert(!strcmp(net_error_code(10, "No network with SSID 'x' found."), "not_found"));
    assert(!strcmp(net_error_code(4, "Secrets were required, but not provided."), "auth_failed"));
    // 密碼錯：nmcli --ask 又要一次密碼，之後等到 --wait 到期
    assert(!strcmp(net_error_code(3, "Passwords or encryption keys are required to access the wireless network 'x'.\n"
                                     "Error: Timeout 30 sec expired."), "auth_failed"));
    assert(!strcmp(net_error_code(4, "IP configuration could not be reserved"), "dhcp_failed"));
    assert(!strcmp(net_error_code(1, "?"), "failed"));
    assert(net_valid_ssid("-x \"y\"") && !net_valid_ssid("") && !net_valid_ssid("123456789012345678901234567890123"));
    assert(!net_valid_ssid("a\nb") && !net_valid_ssid("\xc0\xaf") && net_valid_ssid("\xf0\x9f\x93\xb6"));
    assert(net_valid_password("-p \\\"w\\ ord") && !net_valid_password("1234567") && !net_valid_password("abc\ndefgh"));
    char hex[66];
    memset(hex, 'a', 64);
    hex[64] = 0;
    assert(net_valid_password(hex));
    hex[0] = 'z';
    assert(!net_valid_password(hex));
}

static char g_dir[] = "/tmp/rbnet-XXXXXX";
static char g_out[16384];  // 最近一次操作輸出的訊息

static void put(const char *name, const char *text) {
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    FILE *f = fopen(path, "w");
    assert(f);
    fputs(text, f);
    fclose(f);
}

static const char *get(const char *name) {
    static char buf[4][4096];
    static int i;
    char path[256], *b = buf[i++ % 4];
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(b, 1, sizeof(buf[0]) - 1, f) : 0;
    if (f) fclose(f);
    b[n] = '\0';
    return b;
}

static bool has(const char *hay, const char *needle) { return strstr(hay, needle) != NULL; }

// 假資料：Home 已儲存（設定檔 U1，名稱與 SSID 無關），Cafe 加密未儲存，Guest 開放。
static void reset(void) {
    static const char *names[] = {"argv.log", "stdin.log", "connect_exit", "connect_msg", "ssid_NEW", "ssid_U2"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char path[256];
        snprintf(path, sizeof(path), "%s/%s", g_dir, names[i]);
        unlink(path);
    }
    put("device", "ethernet:unavailable\nwifi:connected\n");
    put("wifi", "*:72:WPA2:Home\n :48:WPA2:Cafe\n :30::Guest\n");
    put("profiles", "U1:802-11-wireless\nE1:802-3-ethernet\n");
    put("ssid_U1", "Home\n");
}

#define RUN(call)                                   \
    do {                                            \
        FILE *to = tmpfile();                       \
        assert(to);                                 \
        call;                                       \
        rewind(to);                                 \
        size_t n_ = fread(g_out, 1, sizeof(g_out) - 1, to); \
        g_out[n_] = '\0';                           \
        fclose(to);                                 \
    } while (0)

static void scan_marks_saved(void) {
    reset();
    RUN(net_op_scan(to));
    assert(has(g_out, "\"op\":\"scan\",\"ok\":true,\"code\":\"ok\"}\n"));
    assert(has(g_out, "{\"ssid\":\"Home\",\"signal\":72,\"security\":\"psk\",\"saved\":true,\"active\":true}"));
    assert(has(g_out, "{\"ssid\":\"Cafe\",\"signal\":48,\"security\":\"psk\",\"saved\":false,\"active\":false}"));
    assert(has(g_out, "\"scanning\":false"));
    assert(has(get("argv.log"), "--rescan yes"));
}

static void status_reports_wifi(void) {
    reset();
    RUN(net_op_status(to));
    assert(!strcmp(g_out, "{\"type\":\"network.status\",\"connected\":true,\"wired\":false,"
                          "\"ssid\":\"Home\",\"signal\":72}\n"));
    assert(has(get("argv.log"), "--rescan no"));
}

static void connect_new_psk(void) {
    reset();
    RUN(net_op_connect(to, "Cafe", "-p \"q\\ w"));
    assert(has(get("argv.log"), "--ask device wifi connect Cafe"));
    assert(!has(get("argv.log"), "q\\ w"));
    assert(!strcmp(get("stdin.log"), "-p \"q\\ w\n"));
    assert(has(g_out, "\"op\":\"connect\",\"ssid\":\"Cafe\",\"ok\":true,\"code\":\"ok\""));
    assert(has(g_out, "\"type\":\"network.list\"") && !has(get("argv.log"), "--rescan yes"));
}

static void connect_open(void) {
    reset();
    RUN(net_op_connect(to, "Guest", NULL));
    assert(has(get("argv.log"), "device wifi connect Guest") && !has(get("argv.log"), "--ask"));
}

static void connect_psk_without_password(void) {
    reset();
    RUN(net_op_connect(to, "Cafe", NULL));
    assert(has(g_out, "\"code\":\"auth_failed\""));
    assert(!has(get("argv.log"), "device wifi connect"));
}

static void connect_saved(void) {
    reset();
    RUN(net_op_connect(to, "Home", NULL));
    assert(has(get("argv.log"), "connection up uuid U1") && !has(get("argv.log"), "delete"));
    assert(has(g_out, "\"ok\":true"));
}

static void connect_saved_new_password(void) {
    reset();
    RUN(net_op_connect(to, "Home", "password9"));
    const char *log = get("argv.log");
    const char *del = strstr(log, "delete uuid U1"), *con = strstr(log, "--ask device wifi connect Home");
    assert(del && con && del < con);
}

static void connect_fail_cleans_new_profile(void) {
    reset();
    put("connect_exit", "4\n");
    put("connect_msg", "Error: Connection activation failed: Secrets were required, but not provided.\n");
    RUN(net_op_connect(to, "Cafe", "wrongpass"));
    assert(has(g_out, "\"ok\":false,\"code\":\"auth_failed\""));
    assert(has(get("argv.log"), "delete uuid NEW") && !has(get("profiles"), "NEW"));
    assert(has(get("profiles"), "U1"));
}

static void connect_saved_fail_keeps_profile(void) {
    reset();
    put("connect_exit", "4\n");
    put("connect_msg", "IP configuration could not be reserved\n");
    RUN(net_op_connect(to, "Home", NULL));
    assert(has(g_out, "\"code\":\"dhcp_failed\""));
    assert(has(get("profiles"), "U1") && !has(get("argv.log"), "delete"));
}

static void forget_deletes_all_matching(void) {
    reset();
    put("profiles", "U1:802-11-wireless\nU2:802-11-wireless\nE1:802-3-ethernet\n");
    put("ssid_U2", "Home\n");
    RUN(net_op_forget(to, "Home"));
    assert(!strcmp(get("profiles"), "E1:802-3-ethernet\n"));
    assert(has(g_out, "\"op\":\"forget\",\"ssid\":\"Home\",\"ok\":true"));
    assert(has(g_out, "\"saved\":false"));
}

static void forget_unknown(void) {
    reset();
    RUN(net_op_forget(to, "Cafe"));
    assert(has(g_out, "\"ok\":false,\"code\":\"not_found\""));
}

static void ssid_is_json_escaped(void) {
    reset();
    put("wifi", " :50::a\"b\\\\c\n");  // nmcli 會把反斜線印成兩個
    RUN(net_op_scan(to));
    assert(has(g_out, "\"ssid\":\"a\\\"b\\\\c\""));
}

static void no_nmcli(void) {
    reset();
    setenv("RISERBOT_NMCLI", "/nonexistent", 1);
    RUN(net_op_scan(to));
    assert(has(g_out, "\"code\":\"unavailable\"") && !has(g_out, "network.list"));
    RUN(net_op_connect(to, "Home", NULL));
    assert(has(g_out, "\"code\":\"unavailable\""));
    RUN(net_op_status(to));
    assert(has(g_out, "\"connected\":false,\"wired\":false,\"ssid\":null,\"signal\":0"));
}

static void no_wifi_device(void) {
    reset();
    put("device", "ethernet:connected\n");
    RUN(net_op_scan(to));
    assert(has(g_out, "\"code\":\"unavailable\""));
}

static char g_sent[16384];  // net.c 送出的訊息

static void capture(const char *json) {
    strcat(g_sent, json);
    strcat(g_sent, "\n");
}

// 一直 tick 到收到 needle，或超過 3 秒。offset 讓測試假裝時間已經過了很久。
static bool tick_until(const char *needle, uint64_t offset) {
    uint64_t end = mg_millis() + 3000;
    while (!has(g_sent, needle) && mg_millis() < end) {
        net_tick(mg_millis() + offset);
        usleep(10000);
    }
    return has(g_sent, needle);
}

static void test_job_timeout(void) {
    reset();
    put("sleep", "30");
    g_sent[0] = '\0';
    net_init(capture);
    assert(net_command("network.connect", mg_str("{\"type\":\"network.connect\",\"ssid\":\"Home\"}")));
    net_tick(mg_millis() + 44000);
    assert(!has(g_sent, "timeout"));
    assert(tick_until("\"op\":\"connect\",\"ssid\":\"Home\",\"ok\":false,\"code\":\"timeout\"", 46000));
    // 逾時之後可以接下一個操作
    g_sent[0] = '\0';
    assert(net_command("network.scan", mg_str("{\"type\":\"network.scan\"}")));
    assert(tick_until("network.list", 0) && !has(g_sent, "busy"));
    net_close();
    char path[256];
    snprintf(path, sizeof(path), "%s/sleep", g_dir);
    unlink(path);
}

static void test_job_ignores_other_types(void) {
    assert(!net_command("pomodoro.start", mg_str("{}")));
}

static void test_ops(const char *fake) {
    assert(mkdtemp(g_dir));
    setenv("FAKE_NM_DIR", g_dir, 1);
    setenv("RISERBOT_NMCLI", fake, 1);
    scan_marks_saved();
    status_reports_wifi();
    connect_new_psk();
    connect_open();
    connect_psk_without_password();
    connect_saved();
    connect_saved_new_password();
    connect_fail_cleans_new_profile();
    connect_saved_fail_keeps_profile();
    forget_deletes_all_matching();
    forget_unknown();
    ssid_is_json_escaped();
    no_wifi_device();
    no_nmcli();
    setenv("RISERBOT_NMCLI", fake, 1);
    test_job_ignores_other_types();
    test_job_timeout();
}

int main(int argc, char **argv) {
    assert(argc == 2);
    test_ops(argv[1]);
    test_parse();
    test_list_limit();
    test_validate();
    puts("net ok");
    return 0;
}
