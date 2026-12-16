// 電腦控制（plan.md F2、F8，M2）：UI 的 pc.* / app.launch 指令轉成給桌面端的訊息（agent.schema.json），
// 桌面端回報的 levels / launcher.catalog / app.launch.result 檢查後轉成推給 UI 的訊息。
// 不碰 socket，可單元測試。桌面端傳來的字串一律重新組出再轉發，不原樣轉發（原文可能夾帶換行，破壞 UI 通道的 NDJSON）。
#ifndef RISERBOT_BACKEND_PC_CTL_H_
#define RISERBOT_BACKEND_PC_CTL_H_

#include <stdbool.h>
#include <stddef.h>

#include "mongoose.h"

typedef struct {
    int volume, brightness, mic;   // 0–100
    bool muted, mic_muted;
} pc_levels;

#define PC_MAX_APPS 24
typedef struct {
    int count;
    struct { char id[33], name[100], icon[33]; } app[PC_MAX_APPS];   // name 最多 24 個字元，UTF-8 最多 96 bytes
} pc_catalog;

// 電腦資訊（agent.schema.json 的 info）。空字串 = 桌面端讀不到。大小以 UTF-8 每字元最多 4 bytes 計。
typedef struct {
    char name[64 * 4 + 1];
    char cpu[120 * 4 + 1], gpu[120 * 4 + 1], os[120 * 4 + 1];
} pc_info;

typedef enum { PC_CMD_NONE = -1, PC_CMD_BAD = 0 } pc_cmd_result;

// UI 指令 → 桌面端訊息。回傳訊息長度（> 0）；type 不是桌面端指令回傳 PC_CMD_NONE；參數不合法回傳 PC_CMD_BAD。
// 處理：pc.shutdown/sleep/reboot/logout/lock、pc.volume/brightness/mic、pc.micMute、pc.macro、app.launch。
// （pc.wake 目前沒有實作，開機改走 PCIe，見 plan.md F2。）
int pc_ctl_to_agent(const char *type, struct mg_str msg, char *out, size_t outlen);

// 內建快捷鍵巨集（id 固定，名稱給 UI 當備用顯示）。回傳 pc.macros 訊息。
size_t pc_macros_json(char *out, size_t outlen);

bool pc_parse_levels(struct mg_str msg, pc_levels *out);
size_t pc_levels_json(const pc_levels *lv, char *out, size_t outlen);

bool pc_parse_catalog(struct mg_str msg, pc_catalog *out);
size_t pc_catalog_json(const pc_catalog *cat, char *out, size_t outlen);   // cat 為 NULL = 空清單

bool pc_parse_info(struct mg_str msg, pc_info *out);
size_t pc_info_json(const pc_info *info, char *out, size_t outlen);   // 產生 pc.info；緩衝區不夠回傳 0

// app.launch.result：檢查欄位後重組。不合法回傳 0。
size_t pc_launch_result_json(struct mg_str msg, char *out, size_t outlen);

#endif  // RISERBOT_BACKEND_PC_CTL_H_
