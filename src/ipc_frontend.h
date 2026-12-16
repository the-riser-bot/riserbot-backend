// UI 通道伺服器（plan.md §3.2）：Unix socket + NDJSON（一行一個 JSON），同時只接一個 UI，
// UI 打招呼（hello）後會先收到完整狀態快照。監聽與連線的 fd 都交給 Mongoose 事件迴圈（mg_wrapfd）。
#ifndef RISERBOT_BACKEND_IPC_FRONTEND_H_
#define RISERBOT_BACKEND_IPC_FRONTEND_H_

#include <stdbool.h>

#include "mongoose.h"

// 呼叫端（main.c）提供的掛鉤：本模組只懂 hello 與 config.*，其餘訊息交給呼叫端。
typedef struct {
    // 處理非核心指令（如 pomodoro.*）。type 不認得時回傳 false，本模組會回 bad_type 錯誤。
    bool (*command)(const char *type, struct mg_str msg);
    // 送出各模組的快照訊息（用 ipc_frontend_send），時機在 config.snapshot 之後、sync.done 之前。
    void (*snapshot)(void);
    // config.reset 還原預設之後、送出 config.snapshot 之前呼叫，讓不歸使用者重設的值有機會寫回。
    void (*reset)(void);
    // UI 報的版本變了：hello 通過時是它報的版本（沒報或不合法是 ""），UI 斷線或被新連線取代時是 ""。
    // version 只在這次呼叫期間有效。
    void (*ui_version)(const char *version);
} ipc_hooks;

// 建立並開始監聽 path。失敗（路徑太長、無法 bind…）會記 log 並回傳 false。
bool ipc_frontend_listen(struct mg_mgr *mgr, const char *path, const ipc_hooks *hooks);
// 送一行 JSON（不含換行）給已連線且完成同步的 UI；沒有 UI 時直接丟棄。
void ipc_frontend_send(const char *json);
// 關閉連線與監聽並刪掉 socket 檔（程式結束時呼叫）。
void ipc_frontend_close(void);

#endif  // RISERBOT_BACKEND_IPC_FRONTEND_H_
