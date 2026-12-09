// 桌面端通道（plan.md §3.2）：HTTP 監聽 + /ws/agent WebSocket（協定見 agent.schema.json），
// 同一個埠也轉送 /api/*（rest_api.h）。收到的 status 轉成 pc.connection / pc.stats 推給 UI。
#ifndef RISERBOT_BACKEND_WS_AGENT_H_
#define RISERBOT_BACKEND_WS_AGENT_H_

#include <stdbool.h>
#include <stdint.h>

#include "mongoose.h"

// 開始監聽 url（例如 "http://0.0.0.0:8000"）。失敗記 log 並回傳 false；UI 通道不受影響。
bool ws_agent_listen(struct mg_mgr *mgr, const char *url);
// 每 200ms 呼叫：5 秒內沒有合法 hello／status 就斷線、agent.token 被改掉就斷線。now_ms 用 mg_millis()。
void ws_agent_tick(uint64_t now_ms);
// UI 連上時的快照：pc.connection，在線時接最後一筆 pc.stats。
void ws_agent_snapshot(void);

#endif  // RISERBOT_BACKEND_WS_AGENT_H_
