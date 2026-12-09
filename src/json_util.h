// 小工具：JSON 物件欄位檢查。
#ifndef RISERBOT_BACKEND_JSON_UTIL_H_
#define RISERBOT_BACKEND_JSON_UTIL_H_

#include <stdbool.h>
#include <stddef.h>

#include "mongoose.h"

// obj 是 JSON 物件，且每個欄位名稱都在 known[0..n) 之內（對應 schema 的 additionalProperties: false）才回傳 true。
bool json_keys_in(struct mg_str obj, const char *const *known, size_t n);

#endif  // RISERBOT_BACKEND_JSON_UTIL_H_
