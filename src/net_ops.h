// Wi-Fi 操作（plan.md F9）：掃描、連接、忘記、查狀態。實際工作交給 `nmcli`（NetworkManager）。
// 這些函式會阻塞到 nmcli 結束，所以只能在工作子行程裡呼叫（見 net.c）。
// 結果以協定訊息寫到 to：一行一個 JSON，每行寫完就 flush。
// nmcli 的路徑可用環境變數 RISERBOT_NMCLI 覆寫（測試用）。
#ifndef RISERBOT_BACKEND_NET_OPS_H_
#define RISERBOT_BACKEND_NET_OPS_H_

#include <stdio.h>

// 寫一行 network.status；查不到時回報未連線。
void net_op_status(FILE *to);
// 重新掃描。成功寫 network.result 與 network.list；失敗只寫 network.result。
void net_op_scan(FILE *to);
// 連接 ssid；password 可為 NULL（開放網路或沿用已儲存的設定）。寫 network.result 與 network.list。
void net_op_connect(FILE *to, const char *ssid, const char *password);
// 刪除所有 SSID 相符的已儲存設定。寫 network.result 與 network.list。
void net_op_forget(FILE *to, const char *ssid);

#endif  // RISERBOT_BACKEND_NET_OPS_H_
