// 背光寫入。流程：
//
//   bl_init  掃描目錄 ──沒有節點──> 之後 bl_update 直接回傳
//     |找到：記下 <節點>/brightness 路徑與 max_brightness
//     v
//   bl_update（main 每秒呼叫一次）
//     |  bl_raw 算出原始值 ──與上次相同──> 不寫
//     v
//   寫入 <節點>/brightness（失敗只記一次 log，之後仍會重試）
#include "backlight.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "mongoose.h"

static char g_path[300];   // <節點>/brightness；空字串 = 沒有背光
static int g_max;
static int g_last = -1;    // 上次寫入的原始值；-1 = 還沒寫過
static bool g_warned;
static bool g_locked;      // 鎖定畫面顯示中：改用 BL_LOCK_PERCENT

static bool read_int(const char *path, int *out) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    int ok = fscanf(f, "%d", out) == 1;
    fclose(f);
    return ok;
}

bool bl_init(const char *dir) {
    g_path[0] = 0;
    g_max = 0;
    g_last = -1;
    g_warned = false;
    g_locked = false;
    DIR *d = opendir(dir);
    if (!d) return false;
    struct dirent *e;
    bool found = false;
    while (!found && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char max_path[300], br_path[300];
        int mx;
        snprintf(max_path, sizeof(max_path), "%s/%s/max_brightness", dir, e->d_name);
        snprintf(br_path, sizeof(br_path), "%s/%s/brightness", dir, e->d_name);
        if (read_int(max_path, &mx) && mx > 0 && access(br_path, F_OK) == 0) {
            snprintf(g_path, sizeof(g_path), "%s", br_path);
            g_max = mx;
            found = true;
            MG_INFO(("backlight: %s (max %d)", br_path, mx));
        }
    }
    closedir(d);
    return found;
}

int bl_raw(int percent, int max, bool night_dim, int from, int to, int hour) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    bool night = false;
    if (night_dim && from != to) night = from < to ? (hour >= from && hour < to) : (hour >= from || hour < to);
    int raw = (percent * max + 50) / 100;
    if (night) raw = (percent * max + 100) / 200;
    int min_raw = (BL_MIN_PERCENT * max + 50) / 100;   // 實機：低於 30% 面板會明顯變暗
    if (min_raw < 1 && max > 0) min_raw = 1;
    if (raw < min_raw) raw = min_raw;
    return raw > max ? max : raw;
}

int bl_lock_raw(int max) {
    int raw = (BL_LOCK_PERCENT * max + 50) / 100;
    return raw < 1 && max > 0 ? 1 : raw;
}

bool bl_set_locked(bool locked) {
    if (locked == g_locked) return false;
    g_locked = locked;
    return true;
}

bool bl_update(int percent, bool night_dim, int from, int to, int hour) {
    if (!g_path[0]) return false;
    int raw = g_locked ? bl_lock_raw(g_max) : bl_raw(percent, g_max, night_dim, from, to, hour);
    if (raw == g_last) return false;
    FILE *f = fopen(g_path, "w");
    int ok = f && fprintf(f, "%d\n", raw) > 0;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok) {
        if (!g_warned) MG_ERROR(("backlight: cannot write %s (udev rule / riserbot group?)", g_path));
        g_warned = true;
        return false;
    }
    g_warned = false;
    g_last = raw;
    return true;
}
