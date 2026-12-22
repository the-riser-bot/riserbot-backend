// 正在播放（media）的接收、驗證、快取與推送。格式見 riserbot-contracts 的 agent.schema.json（media.now、media.art、media.control）
// 與 media.schema.json（media.state、media.control）。
#ifndef RISERBOT_BACKEND_MEDIA_H_
#define RISERBOT_BACKEND_MEDIA_H_

#include <stdbool.h>
#include <stddef.h>

#include "mongoose.h"

// 桌面端的 media.now（一則）。合法回傳 true 並推 media.state；不合法回傳 false（呼叫端回 bad_args），目前的狀態不動。
bool media_on_now(struct mg_str msg);
// 桌面端的 media.art（封面的一個 frame）。合法回傳 true（last:true 且對得上目前的 artId 才生效並推 media.state）；
// 不合法或對不上回傳 false，這一批丟棄、舊封面不動。
bool media_on_art(struct mg_str msg);
// 丟棄收到一半的封面（桌面端斷線或被取代時呼叫）。
void media_abort(void);
// 桌面端離線：保留最後的狀態但標成 stale（顯示為暫停、進度停住），有狀態才推。
void media_agent_gone(void);
// UI 連上時送目前的 media.state；從沒收過就不送。
void media_snapshot(void);
// UI 的 media.control {action} → 給桌面端的訊息，寫進 out。回傳訊息長度（> 0）；action 不合法回傳 0。
int media_control_json(struct mg_str msg, char *out, size_t outlen);

#endif  // RISERBOT_BACKEND_MEDIA_H_
