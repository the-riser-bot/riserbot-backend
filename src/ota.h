// 系統更新狀態（F12 的後端）：跟著 SWUpdate 的進度 socket，把進度轉成 system.update 推給 UI。
// 網頁上傳與 CatToolbox 上傳都是同一個 swupdate 行程，所以兩種流程都看得到。
#ifndef RISERBOT_BACKEND_OTA_H_
#define RISERBOT_BACKEND_OTA_H_

#include <stdint.h>

#include "mongoose.h"

// path 是 SWUpdate 的進度 socket（riserbot-os 上是 /tmp/swupdateprog）；NULL 或空字串 = 不啟用。
// 連不上（開發機沒有 swupdate、或還沒啟動）就每 2 秒重試，狀態維持 idle。
void ota_init(struct mg_mgr *mgr, const char *path);
// 每次 on_timer 呼叫：重連、失敗狀態過 10 秒回到 idle。
void ota_tick(uint64_t now_ms);
// 連線快照（launcher.catalog 之後）：送一次目前的 system.update。
void ota_snapshot(void);
// 關閉連線（程式結束時）。
void ota_close(void);

#endif  // RISERBOT_BACKEND_OTA_H_
