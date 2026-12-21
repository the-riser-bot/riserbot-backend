// JSON 物件欄位檢查與標題驗證（用途見 json_util.h）。
#include "json_util.h"

#include <stdlib.h>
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

bool json_get_title(struct mg_str item, char *out) {
    struct mg_str tok = mg_json_get_tok(item, "$.title");
    if (tok.len < 2 || tok.buf[0] != '"') return false;
    for (size_t i = 0; i + 1 < tok.len; i++) {
        if (tok.buf[i] != '\\') continue;
        if (tok.buf[i + 1] == 'u') {
            // Mongoose 解不了 \u0080 以上的跳脫（有的會默默截斷），明確拒絕比顯示半個標題好
            MG_INFO(("title contains \\u escapes; the sender must write raw UTF-8"));
            return false;
        }
        i++;
    }
    char *s = mg_json_get_str(item, "$.title");
    if (!s) return false;
    int units = 0;
    bool ok = s[0] != 0;
    for (const unsigned char *p = (const unsigned char *) s; ok && *p; p++) {
        if (*p < 0x20 || *p == 0x7f) ok = false;                  // 控制字元
        else if ((*p & 0xc0) != 0x80) units += *p >= 0xf0 ? 2 : 1;  // 4-byte 字元是 surrogate pair
    }
    ok = ok && units <= JSON_TITLE_MAX_UNITS && strlen(s) <= JSON_TITLE_MAX_BYTES;
    if (ok) strcpy(out, s);
    free(s);
    return ok;
}
