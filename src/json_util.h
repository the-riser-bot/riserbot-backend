// 小工具：JSON 物件欄位檢查，以及行程／待辦共用的標題驗證。
#ifndef RISERBOT_BACKEND_JSON_UTIL_H_
#define RISERBOT_BACKEND_JSON_UTIL_H_

#include <stdbool.h>
#include <stddef.h>

#include "mongoose.h"

#define JSON_TITLE_MAX_UNITS 80                          // UTF-16 code unit
#define JSON_TITLE_MAX_BYTES (JSON_TITLE_MAX_UNITS * 3)  // 對應的 UTF-8 上限

// obj 是 JSON 物件，且每個欄位名稱都在 known[0..n) 之內（對應 schema 的 additionalProperties: false）才回傳 true。
bool json_keys_in(struct mg_str obj, const char *const *known, size_t n);

// item.title 合法（非空、≤ 80 UTF-16 units、無控制字元、raw UTF-8）才回傳 true，並複製到 out（至少 JSON_TITLE_MAX_BYTES + 1 bytes）。
// 含 \u 跳脫的標題會被拒絕（log 只說明原因，不含標題）。
bool json_get_title(struct mg_str item, char *out);

#endif  // RISERBOT_BACKEND_JSON_UTIL_H_
