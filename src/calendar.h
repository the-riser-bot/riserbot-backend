// 日曆（plan.md F3）：行程由桌面端（CatToolbox）抓取後經 /ws/agent 分批推來，這裡驗證、組成完整清單、
// 存檔並推 calendar.events 給 UI。已連結的來源寫進設定 calendar.google / calendar.outlook / calendar.caldav。
#ifndef RISERBOT_BACKEND_CALENDAR_H_
#define RISERBOT_BACKEND_CALENDAR_H_

#include <stdbool.h>

#include "mongoose.h"

// 載入快取。config_init 之後呼叫一次；cache_path 會被複製。
void calendar_init(const char *cache_path);
// 處理桌面端的一個 calendar.events frame。合法回傳 true（last:true 時整批生效）；
// 不合法回傳 false，且這一批已收的 frame 全部丟棄，目前顯示的清單不動。
bool calendar_on_frame(struct mg_str msg);
// 丟棄收到一半的那一批（桌面端斷線或被取代時呼叫）。
void calendar_abort(void);
// UI 連上時送目前的 calendar.events；從沒收過就不送。
void calendar_snapshot(void);
// 把已連結的來源寫回設定；從沒收過就不動。notify = 值有變時推 config.changed 給 UI
// （config.reset 之後呼叫時傳 false，因為接著就會送整份 config.snapshot）。
void calendar_apply_sources(bool notify);

#endif  // RISERBOT_BACKEND_CALENDAR_H_
