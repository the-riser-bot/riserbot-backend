// 正在播放的接收、驗證、快取與推送。格式見 agent.schema.json 的 media.now / media.art。
//
//   media.now ──欄位不對、字串不合法、position > duration──> 丟棄，回 false（狀態不動）
//        |  active:false ──> 清空全部（含封面），推 {media.state, active:false}
//        v  active:true
//   存文字與 artId；artId 沒變就沿用封面，變了就先清掉舊封面（不能顯示上一首的）──> 推 media.state
//   media.art（seq 從 0 連續、artId 要等於目前的 artId；每個 frame 的 base64 自成一段，接起來就是整張 JPEG 的 base64）
//        |  對不上／seq 跳號／不是 base64／不是 JPEG／超過 24000 字元 ──> 丟棄這一批，回 false
//        v  last:true ──> 封面生效（只在記憶體）──> 推 media.state（內嵌 art）
//   桌面端斷線 ──> stale:true、進度停住（保留最後的內容）；下一則 media.now 清掉 stale
//   進度：riserbotd 記下 positionMs 與收到的時間，playing 且不是 stale 時，每次推出去前往後算（不超過 durationMs）
//
// 曲名、歌手、專輯是個人資料：不寫進 log（連被拒絕的 frame 也不寫）。
#include "media.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ipc_frontend.h"
#include "json_util.h"

#define MAX_ART_B64 24000  // 16 KB 的 JPEG 轉 base64 約 21.9K 字元
#define MAX_ART_FRAME_B64 3600
#define MAX_MESSAGE (MAX_ART_B64 + 4096)

static struct {
    bool received;  // 收過 media.now（含 active:false）
    bool active;
    bool stale;
    char app[40 * 3 + 1], title[100 * 3 + 1], artist[80 * 3 + 1], album[80 * 3 + 1];
    bool playing;
    long long duration_ms;  // 0 = 未知／直播
    long long position_ms;  // 在 pos_at_ms 那一刻的位置
    unsigned long long pos_at_ms;
    bool has_art_id;
    long long art_id;
} g;

static char g_art[MAX_ART_B64 + 1];
static char g_pending[MAX_ART_B64 + 1];  // 收到一半的封面
static size_t g_pending_len;
static long g_next_seq;  // 0 = 目前沒有收到一半的封面
static long long g_pending_id;

static bool parse_ll(struct mg_str msg, const char *path, long long min, long long *out) {
    double d;
    if (!mg_json_get_num(msg, path, &d)) return false;
    if (d < (double) min || d > 9007199254740991.0 || d != (double) (long long) d) return false;
    *out = (long long) d;
    return true;
}

static long long position_now(void) {
    long long pos = g.position_ms;
    if (g.playing && !g.stale) pos += (long long) (mg_millis() - g.pos_at_ms);
    if (g.duration_ms > 0 && pos > g.duration_ms) pos = g.duration_ms;
    return pos;
}

static void push(void) {
    static char out[MAX_MESSAGE];
    if (!g.active) {
        ipc_frontend_send("{\"type\":\"media.state\",\"active\":false}");
        return;
    }
    size_t n = mg_snprintf(out, sizeof(out), "{\"type\":\"media.state\",\"active\":true%s", g.stale ? ",\"stale\":true" : "");
    if (g.app[0]) n += mg_snprintf(out + n, sizeof(out) - n, ",\"app\":%m", MG_ESC(g.app));
    n += mg_snprintf(out + n, sizeof(out) - n, ",\"title\":%m", MG_ESC(g.title));
    if (g.artist[0]) n += mg_snprintf(out + n, sizeof(out) - n, ",\"artist\":%m", MG_ESC(g.artist));
    if (g.album[0]) n += mg_snprintf(out + n, sizeof(out) - n, ",\"album\":%m", MG_ESC(g.album));
    n += mg_snprintf(out + n, sizeof(out) - n, ",\"playing\":%s", g.playing ? "true" : "false");
    if (g.duration_ms > 0) n += mg_snprintf(out + n, sizeof(out) - n, ",\"durationMs\":%lld,\"positionMs\":%lld", g.duration_ms, position_now());
    if (g_art[0]) n += mg_snprintf(out + n, sizeof(out) - n, ",\"art\":\"%s\"", g_art);  // base64 沒有需要跳脫的字元
    mg_snprintf(out + n, sizeof(out) - n, "}");
    ipc_frontend_send(out);
}

void media_abort(void) {
    g_next_seq = 0;
    g_pending_len = 0;
}

// 可選的字串欄位：沒有這個欄位 = 空字串；有的話要合法。
static bool optional_text(struct mg_str msg, const char *path, int max_units, char *out, size_t out_size) {
    out[0] = 0;
    if (mg_json_get_tok(msg, path).len == 0) return true;
    return json_get_text(msg, path, 0, max_units, out, out_size);
}

bool media_on_now(struct mg_str msg) {
    static const char *const keys[] = {"type", "active", "app", "title", "artist", "album",
                                       "playing", "durationMs", "positionMs", "artId"};
    bool active;
    if (!json_keys_in(msg, keys, sizeof(keys) / sizeof(keys[0])) || !mg_json_get_bool(msg, "$.active", &active)) return false;
    if (!active) {  // active:false 只允許 type 與 active
        if (!json_keys_in(msg, keys, 2)) return false;  // keys 的前兩個就是 type、active
        memset(&g, 0, sizeof(g));
        g.received = true;
        g_art[0] = 0;
        media_abort();
        push();
        return true;
    }
    char app[sizeof(g.app)], title[sizeof(g.title)], artist[sizeof(g.artist)], album[sizeof(g.album)];
    bool playing;
    long long duration = 0, position = 0, art_id = 0;
    bool has_art = mg_json_get_tok(msg, "$.artId").len > 0;
    if (!optional_text(msg, "$.app", 40, app, sizeof(app)) || !json_get_text(msg, "$.title", 1, 100, title, sizeof(title)) ||
        !optional_text(msg, "$.artist", 80, artist, sizeof(artist)) || !optional_text(msg, "$.album", 80, album, sizeof(album)) ||
        !mg_json_get_bool(msg, "$.playing", &playing))
        return false;
    bool has_duration = mg_json_get_tok(msg, "$.durationMs").len > 0, has_position = mg_json_get_tok(msg, "$.positionMs").len > 0;
    if ((has_duration && !parse_ll(msg, "$.durationMs", 1, &duration)) || (has_position && !parse_ll(msg, "$.positionMs", 0, &position)) ||
        (has_art && !parse_ll(msg, "$.artId", -9007199254740991LL, &art_id)))
        return false;
    if (duration > 0 && position > duration) return false;

    bool same_cover = has_art && g.has_art_id && g.art_id == art_id;
    g.received = g.active = true;
    g.stale = false;
    snprintf(g.app, sizeof(g.app), "%s", app);
    snprintf(g.title, sizeof(g.title), "%s", title);
    snprintf(g.artist, sizeof(g.artist), "%s", artist);
    snprintf(g.album, sizeof(g.album), "%s", album);
    g.playing = playing;
    g.duration_ms = duration;
    g.position_ms = position;
    g.pos_at_ms = mg_millis();
    if (!same_cover) {  // 換了封面（或沒有封面）：上一首的封面不能繼續顯示，等新的到齊
        g_art[0] = 0;
        media_abort();
    }
    g.has_art_id = has_art;
    g.art_id = art_id;
    push();
    return true;
}

static bool b64_chunk_ok(const char *s, size_t n, bool last) {
    if (n == 0 || n > MAX_ART_FRAME_B64) return false;
    if (!last && n % 4 != 0) return false;  // 中間的 frame 是 3 的倍數 bytes，base64 不帶 '='
    size_t pad = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '=') {
            if (!last || i + 2 < n) return false;
            pad++;
        } else if (pad || !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/')) {
            return false;
        }
    }
    return !last || n % 4 == 0;
}

static bool take_art(struct mg_str msg) {
    static const char *const keys[] = {"type", "artId", "seq", "last", "data"};
    long long art_id, seq;
    bool last;
    if (!json_keys_in(msg, keys, sizeof(keys) / sizeof(keys[0])) || !parse_ll(msg, "$.artId", -9007199254740991LL, &art_id) ||
        !parse_ll(msg, "$.seq", 0, &seq) || !mg_json_get_bool(msg, "$.last", &last))
        return false;
    if (!g.active || !g.has_art_id || art_id != g.art_id) return false;  // 對不上目前的歌（太晚到，或 media.now 還沒到）
    if (seq == 0) {
        media_abort();
        g_pending_id = art_id;
    } else if (g_next_seq == 0 || seq != g_next_seq || art_id != g_pending_id) {
        return false;
    }
    struct mg_str tok = mg_json_get_tok(msg, "$.data");
    if (tok.len < 2 || tok.buf[0] != '"') return false;
    const char *data = tok.buf + 1;
    size_t n = tok.len - 2;
    if (memchr(data, '\\', n) || !b64_chunk_ok(data, n, last) || g_pending_len + n > MAX_ART_B64) return false;
    memcpy(g_pending + g_pending_len, data, n);
    g_pending_len += n;
    if (!last) {
        g_next_seq = (long) seq + 1;
        return true;
    }
    g_pending[g_pending_len] = 0;
    bool jpeg = g_pending_len >= 4 && memcmp(g_pending, "/9j/", 4) == 0;  // FF D8 FF 的 base64
    if (jpeg) {
        memcpy(g_art, g_pending, g_pending_len + 1);
        push();
    }
    media_abort();
    return jpeg;
}

bool media_on_art(struct mg_str msg) {
    if (take_art(msg)) return true;
    media_abort();
    return false;
}

void media_agent_gone(void) {
    media_abort();
    if (!g.active || g.stale) return;
    g.position_ms = position_now();  // 先把進度結算到斷線那一刻，再停住
    g.pos_at_ms = mg_millis();
    g.stale = true;
    push();
}

void media_snapshot(void) {
    if (g.received) push();
}

int media_control_json(struct mg_str msg, char *out, size_t outlen) {
    static const char *const actions[] = {"previous", "playPause", "next"};
    static const char *const keys[] = {"type", "action"};
    if (!json_keys_in(msg, keys, 2)) return 0;
    char *action = mg_json_get_str(msg, "$.action");
    int n = 0;
    for (size_t i = 0; action && i < sizeof(actions) / sizeof(actions[0]); i++)
        if (strcmp(action, actions[i]) == 0) n = (int) mg_snprintf(out, outlen, "{\"type\":\"media.control\",\"action\":\"%s\"}", actions[i]);
    free(action);
    return n;
}
