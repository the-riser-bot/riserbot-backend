// Wi-Fi 用的純函式（plan.md F9）：解析 `nmcli -t` 輸出、驗證 SSID 與密碼、把 nmcli 結果轉成協定錯誤碼。
// 不做 I/O；解析函式會原地改寫傳入的字串。
#ifndef RISERBOT_BACKEND_NET_PARSE_H_
#define RISERBOT_BACKEND_NET_PARSE_H_

#include <stdbool.h>
#include <stddef.h>

#define NET_SSID_MAX 32  // SSID 最多幾個位元組
#define NET_LIST_MAX 40  // 清單最多幾筆

typedef enum { NET_SEC_OPEN, NET_SEC_PSK, NET_SEC_UNSUPPORTED } net_sec;

// 掃描清單的一列。
typedef struct {
    char ssid[NET_SSID_MAX + 1];
    int signal;  // 0-100
    net_sec sec;
    bool saved, active;
} net_entry;

// 目前的網路狀態（network.status）。
typedef struct {
    bool connected, wired;
    char ssid[NET_SSID_MAX + 1];  // 有線或未連線時是空字串
    int signal;                   // 有線固定 100
} net_status;

// 原地切開 `nmcli -t` 的一行（以 ':' 分隔）並解開 `\:`、`\\` 跳脫；回傳欄位數，最多 max。
int net_split_terse(char *line, char **fields, int max);
// 解析欄位 IN-USE,SIGNAL,SECURITY,SSID 的清單。同名合併、不合法的 SSID 略過、目前連線排第一、
// 其餘依訊號排序，最多寫入 max 筆（不超過 NET_LIST_MAX）。回傳筆數；saved 一律是 false。
size_t net_parse_wifi_list(char *out, net_entry *list, size_t max);
// device_out 欄位 TYPE,STATE；wifi_out 同上面的清單。結果寫入 st。
void net_parse_status(char *device_out, char *wifi_out, net_status *st);
// 把 nmcli 的結束碼與 stdout+stderr 轉成協定的錯誤碼（固定字串，不需釋放）。
const char *net_error_code(int exit_status, const char *text);
// 1-32 位元組、合法 UTF-8、不含控制字元。
bool net_valid_ssid(const char *ssid);
// 8-63 個可列印 ASCII，或 64 個十六進位字元。
bool net_valid_password(const char *password);

#endif  // RISERBOT_BACKEND_NET_PARSE_H_
