// net_parse 與 net_ops 的單元測試。nmcli 由 tests/fake_nmcli.sh 扮演。
//
//   test_parse / test_validate：純函式
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

int main(void) {
    test_parse();
    test_list_limit();
    test_validate();
    puts("net ok");
    return 0;
}
