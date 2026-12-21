// 待辦（todo）的接收、驗證、快取與推送。格式見 riserbot-contracts 的 agent.schema.json（todo.list）與 todo.schema.json。
#ifndef RISERBOT_BACKEND_TODO_H_
#define RISERBOT_BACKEND_TODO_H_

#include <stdbool.h>

#include "mongoose.h"

// 處理桌面端的一個 todo.list frame。合法回傳 true（last:true 時整批生效）；
// 不合法回傳 false，且這一批已收的 frame 全部丟棄，目前顯示的清單不動（呼叫端回 bad_args）。
bool todo_on_frame(struct mg_str msg);
// 丟棄收到一半的那一批（桌面端斷線或被取代時呼叫）。
void todo_abort(void);
// UI 連上時送目前的 todo.list；從沒收過就不送（空清單也算收過）。
void todo_snapshot(void);

#endif  // RISERBOT_BACKEND_TODO_H_
