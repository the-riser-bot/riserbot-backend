// 桌面端回報的電腦狀態（plan.md §4）：檢查 agent.schema.json 的 status，保存最後一筆，
// 並產生推給 UI 的 pc.connection / pc.stats（pc.schema.json）。不碰 socket，可單元測試。
#ifndef RISERBOT_BACKEND_PC_H_
#define RISERBOT_BACKEND_PC_H_

#include <stdbool.h>
#include <stddef.h>

#include "mongoose.h"

typedef struct {
    double cpu, gpu;                      // %
    double ram_used, ram_total;           // GB
    double disk_used, disk_total;         // GB
    double down, up;                      // MB/s
    bool has_cpu_temp, has_gpu_temp;      // false = null
    int cpu_temp, gpu_temp;               // °C
    bool has_cpu_mhz;                     // false = 沒帶或 null
    int cpu_mhz;                          // MHz
} pc_stats;

// 解析並驗證 status 訊息（欄位齊全、型別與範圍正確、沒有多餘欄位、不是 NaN）。不合法回傳 false。
bool pc_parse_status(struct mg_str msg, pc_stats *out);

// 產生 pc.stats；st 為 NULL 表示離線（全 0、溫度與時脈 null）。回傳長度，緩衝區不夠回傳 0。
size_t pc_stats_json(const pc_stats *st, char *out, size_t outlen);
// 產生 pc.connection。
size_t pc_connection_json(bool online, char *out, size_t outlen);

#endif  // RISERBOT_BACKEND_PC_H_
