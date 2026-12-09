// REST（plan.md §3.2，給桌面端）：目前只有 /api/config。與 ws_agent 共用同一個 HTTP 埠，
// 由 ws_agent 的 HTTP 事件把 /api/* 轉進來。
#ifndef RISERBOT_BACKEND_REST_API_H_
#define RISERBOT_BACKEND_REST_API_H_

#include "mongoose.h"

// 處理一個 /api/* 請求並回應。驗證：標頭 `Authorization: Bearer <agent.token>`，token 未設定一律 401。
//   GET  /api/config  -> 200 {"values":{全部設定，機密只有 <鍵>Set 旗標}}
//   POST /api/config  <- {"values":{...}}  -> 200 {"values":{實際接受的非機密項目}}，並推 config.changed 給 UI
//                       不合法（含想改 agent.token）-> 400 {"error":"bad_args"}
void rest_api_handle(struct mg_connection *c, struct mg_http_message *hm);

#endif  // RISERBOT_BACKEND_REST_API_H_
