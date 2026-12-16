// 桌面端通道（plan.md §3.2）：HTTP 監聽 + /ws/agent WebSocket（協定見 agent.schema.json），
// 同一個埠也轉送 /api/*（rest_api.h）。收到的 status 轉成 pc.connection / pc.stats、info 轉成 pc.info 推給 UI。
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
void ws_agent_snapshot(void);   // pc.connection、pc.levels（在線時）、pc.macros、pc.info、pc.stats（後兩者在線時）
// UI 連上時的快照中，launcher.catalog 排在 calendar.events 之後，所以另外呼叫。
void ws_agent_snapshot_launcher(void);
// 送一則訊息給目前已驗證的桌面端。沒有桌面端在線回傳 false（指令直接丟棄）。
bool ws_agent_send(const char *json);

// 記下 UI 的版本（""＝沒有 UI 或沒報），有已驗證的桌面端就立刻送 ui.info；之後連上的桌面端在 hello.ack 後收到。
// version 會被複製，超過 32 bytes 的部分截掉。
void ws_agent_set_ui_version(const char *version);

#endif  // RISERBOT_BACKEND_WS_AGENT_H_
