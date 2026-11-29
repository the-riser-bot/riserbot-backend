// Wi-Fi 的工作管理（plan.md F9）：接 UI 的 network.* 指令、定期查網路狀態，且不阻塞事件迴圈。
// 呼叫端：net_init 一次 → 收到指令呼叫 net_command → 每 200ms 呼叫 net_tick → 結束時 net_close。
#ifndef RISERBOT_BACKEND_NET_H_
#define RISERBOT_BACKEND_NET_H_

#include <stdbool.h>
#include <stdint.h>

#include "mongoose.h"

// 送一行 JSON（不含換行）給 UI；字串只在呼叫期間有效。
typedef void (*net_send_fn)(const char *json);

// 設定送訊息的函式，狀態回到「未連線」。
void net_init(net_send_fn send);
// 處理 network.scan / connect / forget；其他 type 回傳 false。參數不合法時送出 error{bad_args} 並回傳 true。
bool net_command(const char *type, struct mg_str msg);
// 轉送工作子行程的輸出、回收結束的子行程、處理 45 秒逾時、每 5 秒查一次狀態。now_ms 用 mg_millis()。
void net_tick(uint64_t now_ms);
// 送出最近一次查到的 network.status。
void net_snapshot(void);
// 終止還在跑的子行程（程式結束時呼叫）。
void net_close(void);

#endif  // RISERBOT_BACKEND_NET_H_
