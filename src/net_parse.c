// Wi-Fi 的純函式：把 nmcli 印出的文字變成程式用的資料。
//
// 掃描清單的處理流程（net_parse_wifi_list）：
//
//   取一行 ──> 依 ':' 切欄位、解跳脫
//     |
//     v
//   SSID 合法？ ──否──> 略過
//     |是
//     v
//   清單裡有同名？ ──是──> 合併（訊號取強的；目前連線取 OR）
//     |否
//     v
//   加入清單
//     |
//     v  全部處理完
//   排序（目前連線 → 訊號強到弱）──> 只留前 max 筆
//
#include "net_parse.h"
#include <stdlib.h>
#include <string.h>

#define SCAN_MAX 256  // 合併前最多收幾個不同的 SSID

int net_split_terse(char *line, char **fields, int max) {
    if (max <= 0) return 0;
    int n = 0;
    char *w = line;  // 解跳脫後只會變短，所以直接寫回原字串
    fields[n++] = w;
    for (char *r = line; *r; r++) {
        if (*r == '\\' && r[1]) {
            *w++ = *++r;
        } else if (*r == ':' && n < max) {
            *w++ = '\0';
            fields[n++] = w;
        } else {
            *w++ = *r;
        }
    }
    *w = '\0';
    return n;
}

// 檢查整個字串是合法 UTF-8（拒絕過長編碼、代理區與超過 U+10FFFF）。
static bool valid_utf8(const unsigned char *s) {
    while (*s) {
        unsigned c = *s++, min;
        int extra;
        if (c < 0x80) continue;
        if ((c & 0xE0) == 0xC0) extra = 1, min = 0x80, c &= 0x1F;
        else if ((c & 0xF0) == 0xE0) extra = 2, min = 0x800, c &= 0x0F;
        else if ((c & 0xF8) == 0xF0) extra = 3, min = 0x10000, c &= 0x07;
        else return false;
        while (extra--) {
            if ((*s & 0xC0) != 0x80) return false;
            c = (c << 6) | (*s++ & 0x3F);
        }
        if (c < min || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) return false;
    }
    return true;
}

bool net_valid_ssid(const char *ssid) {
    size_t len = strlen(ssid);
    if (len < 1 || len > NET_SSID_MAX) return false;
    for (size_t i = 0; i < len; i++) {
        if ((unsigned char) ssid[i] < 0x20) return false;  // 控制字元無法安全放進 JSON
    }
    return valid_utf8((const unsigned char *) ssid);
}

bool net_valid_password(const char *password) {
    size_t len = strlen(password);
    if (len == 64) return strspn(password, "0123456789abcdefABCDEF") == 64;
    if (len < 8 || len > 63) return false;
    for (size_t i = 0; i < len; i++) {
        if (password[i] < 0x20 || password[i] > 0x7E) return false;
    }
    return true;
}

// nmcli 的 SECURITY 欄：空的是開放網路；個人版 WPA 支援；企業版、WEP 等不支援。
static net_sec parse_security(const char *s) {
    if (!s[0] || strcmp(s, "--") == 0) return NET_SEC_OPEN;
    if (strstr(s, "802.1X")) return NET_SEC_UNSUPPORTED;
    return strstr(s, "WPA") ? NET_SEC_PSK : NET_SEC_UNSUPPORTED;
}

// 排序：目前連線在前，其餘訊號強到弱，同訊號照名稱（結果才穩定）。
static int by_rank(const void *a, const void *b) {
    const net_entry *x = a, *y = b;
    if (x->active != y->active) return y->active - x->active;
    if (x->signal != y->signal) return y->signal - x->signal;
    return strcmp(x->ssid, y->ssid);
}

size_t net_parse_wifi_list(char *out, net_entry *list, size_t max) {
    net_entry all[SCAN_MAX];
    size_t n = 0;
    char *save = NULL;
    for (char *line = strtok_r(out, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *f[4];
        if (net_split_terse(line, f, 4) != 4 || !net_valid_ssid(f[3])) continue;
        net_entry e = {.signal = atoi(f[1]), .sec = parse_security(f[2]), .active = strcmp(f[0], "*") == 0};
        if (e.signal < 0) e.signal = 0;
        if (e.signal > 100) e.signal = 100;
        strcpy(e.ssid, f[3]);
        size_t i = 0;
        while (i < n && strcmp(all[i].ssid, e.ssid) != 0) i++;
        if (i == n) {
            if (n < SCAN_MAX) all[n++] = e;
            continue;
        }
        if (e.signal > all[i].signal) all[i].signal = e.signal, all[i].sec = e.sec;
        all[i].active = all[i].active || e.active;
    }
    qsort(all, n, sizeof(all[0]), by_rank);
    if (n > max) n = max;
    memcpy(list, all, n * sizeof(all[0]));
    return n;
}

void net_parse_status(char *device_out, char *wifi_out, net_status *st) {
    memset(st, 0, sizeof(*st));
    char *save = NULL;
    for (char *line = strtok_r(device_out, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *f[2];
        // 狀態可能是 "connected (externally)" 之類，所以只比開頭
        if (net_split_terse(line, f, 2) == 2 && strcmp(f[0], "ethernet") == 0 &&
            strncmp(f[1], "connected", 9) == 0)
            st->wired = true;
    }
    if (st->wired) {
        st->connected = true;
        st->signal = 100;
        return;
    }
    net_entry first;
    if (net_parse_wifi_list(wifi_out, &first, 1) == 1 && first.active) {
        st->connected = true;
        st->signal = first.signal;
        strcpy(st->ssid, first.ssid);
    }
}

const char *net_error_code(int exit_status, const char *text) {
    if (exit_status == 0) return "ok";
    if (exit_status == 127 || exit_status == 8) return "unavailable";  // 沒有 nmcli / NetworkManager 沒在跑
    // 要在結束碼 3 之前判斷：密碼錯時 nmcli --ask 會再要一次密碼，然後等到 --wait 到期
    if (strstr(text, "Secrets were required") || strstr(text, "Passwords or encryption keys are required"))
        return "auth_failed";
    if (exit_status == 3) return "timeout";
    if (strstr(text, "IP configuration")) return "dhcp_failed";
    if (exit_status == 10 || strstr(text, "No network with SSID")) return "not_found";
    return "failed";
}
