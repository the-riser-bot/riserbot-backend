// 設定存放區（plan.md §2 原則 3）。鍵名是扁平的點分隔字串（如 "pomodoro.focus"），
// 每個鍵有型別與合法範圍；改動會驗證，並以「寫暫存檔再 rename」的方式原子地存到
// JSON 檔（預設 /etc/riserbot/config.json，權限 0600）。
#ifndef RISERBOT_BACKEND_CONFIG_H_
#define RISERBOT_BACKEND_CONFIG_H_

#include <stdbool.h>
#include <stddef.h>

#include "mongoose.h"

// 載入預設值，再用檔案內容覆蓋。檔案中未知或不合法的項目會被忽略。
void config_init(const char *path);
// 還原預設值（保留機密）並存檔。
void config_reset(void);

// 驗證並一次套用 `values`（config.set 的 JSON 物件）：只要有一個鍵或值不合法，全部不生效。
// 成功時把「實際接受的非機密項目」寫成 JSON 物件放進 out（即 config.changed 的內容）並存檔。
// 參數不合法（或 out 太小）回傳 false。
bool config_set(struct mg_str values, char *out, size_t outlen);

// 所有設定的 JSON 物件；機密欄位不輸出內容，改輸出旗標 agent.tokenSet。
// 回傳長度；outlen 不夠時回傳 0。
size_t config_snapshot(char *out, size_t outlen);

// 讀單一設定；鍵不存在或型別不符時回傳 dflt（字串版回傳 false）。
long config_get_int(const char *key, long dflt);
double config_get_num(const char *key, double dflt);
bool config_get_bool(const char *key, bool dflt);
// 複製到 dst（最多 dstlen 位元組）；鍵不存在回傳 false。
bool config_get_str(const char *key, char *dst, size_t dstlen);

#endif  // RISERBOT_BACKEND_CONFIG_H_
