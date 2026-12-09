// JSON 物件欄位檢查（用途見 json_util.h）。
#include "json_util.h"

#include <string.h>

bool json_keys_in(struct mg_str obj, const char *const *known, size_t n) {
    struct mg_str k, v;
    if (obj.len == 0 || obj.buf[0] != '{') return false;
    for (size_t ofs = 0; (ofs = mg_json_next(obj, ofs, &k, &v)) > 0;) {
        bool ok = false;
        for (size_t i = 0; i < n && !ok; i++) ok = k.len == strlen(known[i]) + 2 && memcmp(k.buf + 1, known[i], k.len - 2) == 0;
        if (!ok) return false;
    }
    return true;
}
