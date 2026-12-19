#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../src/backlight.h"

static void put(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    assert(f);
    fputs(text, f);
    fclose(f);
}
static int get(const char *path) {
    int v = -1;
    FILE *f = fopen(path, "r");
    assert(f && fscanf(f, "%d", &v) == 1);
    fclose(f);
    return v;
}

int main(void) {
    // bl_raw：換算、最小值、夜間減半（含跨午夜與 from==to）
    assert(bl_raw(100, 255, false, 22, 7, 12) == 255);
    assert(bl_raw(50, 255, false, 22, 7, 12) == 128);
    assert(bl_raw(0, 255, false, 22, 7, 12) == 77);          // floor 30%
    assert(bl_raw(30, 255, false, 22, 7, 12) == 77);
    assert(bl_raw(40, 255, true, 22, 7, 23) == 77);          // night halving also stops at the floor
    assert(bl_raw(0, 1, false, 0, 0, 0) == 1);               // tiny max: at least 1
    assert(bl_raw(80, 255, true, 22, 7, 23) == 102);         // night, wraps midnight (halved, above the floor)
    assert(bl_raw(80, 255, true, 22, 7, 3) == 102);
    assert(bl_raw(80, 255, true, 22, 7, 7) == 204);          // `to` is exclusive
    assert(bl_raw(80, 255, true, 22, 7, 12) == 204);
    assert(bl_raw(80, 255, false, 22, 7, 23) == 204);        // nightDim off
    assert(bl_raw(80, 255, true, 1, 5, 2) == 102 && bl_raw(80, 255, true, 1, 5, 5) == 204);  // no wrap
    assert(bl_raw(80, 255, true, 6, 6, 6) == 204);           // from == to: no night window
    assert(bl_raw(150, 255, false, 0, 0, 0) == 255);

    // bl_init / bl_update 對假的 sysfs 目錄
    char dir[] = "/tmp/rb_bl_XXXXXX";
    assert(mkdtemp(dir));
    assert(!bl_init(dir) && !bl_update(80, false, 22, 7, 12));     // empty dir: no backlight, no-op
    char node[300], p[400], br[400];
    snprintf(node, sizeof(node), "%s/0-0045", dir);
    assert(mkdir(node, 0700) == 0);
    snprintf(p, sizeof(p), "%s/max_brightness", node);
    put(p, "255\n");
    snprintf(br, sizeof(br), "%s/brightness", node);
    put(br, "255\n");
    assert(bl_init(dir));
    assert(bl_update(80, false, 22, 7, 12) && get(br) == 204);
    assert(!bl_update(80, false, 22, 7, 12));                       // unchanged: not written again
    assert(bl_update(80, true, 22, 7, 23) && get(br) == 102);      // night
    assert(bl_update(100, false, 22, 7, 12) && get(br) == 255);

    // 鎖定畫面：10%（不受 30% 下限限制），離開或 UI 斷線後恢復；不改 system.brightness
    assert(bl_lock_raw(255) == 77 && bl_lock_raw(1) == 1 && bl_lock_raw(0) == 0);
    assert(bl_set_locked(true) && !bl_set_locked(true));
    assert(bl_update(100, false, 22, 7, 12) && get(br) == 77);
    assert(!bl_update(100, false, 22, 7, 12));                       // unchanged while locked
    assert(bl_set_locked(false) && bl_update(100, false, 22, 7, 12) && get(br) == 255);

    unlink(br);
    unlink(p);
    rmdir(node);
    rmdir(dir);
    puts("backlight ok");
    return 0;
}
