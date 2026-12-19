// SWUpdate 進度訊息解碼。struct progress_msg 的欄位位置（x86_64 與 aarch64 相同，已用 progress_ipc.h 核對，共 2416 位元組）：
//
//   0 apiversion(u32)  4 status(int)  8 dwl_percent(u32)  16 dwl_bytes(u64)  24 nsteps(u32)  28 cur_step(u32)  32 cur_percent(u32)
//   36 cur_image[256]  292 hnd_name[64]  356 source  360 infolen  364 info[2048]
//
// 本模組只讀前面的數字欄位；API 主版本（apiversion 的高 16 位元）不同就拒絕，避免版本不合時讀到亂值。
#include "ota_parse.h"

#include <string.h>

#define API_MAJOR 2

static unsigned u32(const unsigned char *p) {
    unsigned v;
    memcpy(&v, p, sizeof(v));  // swupdate 與 riserbotd 在同一台機器上，位元組順序相同
    return v;
}

bool ota_check_ack(const unsigned char *buf) {
    return (u32(buf) >> 16) == API_MAJOR && memcmp(buf + 4, "ACK", 4) == 0;
}

bool ota_decode(const unsigned char *buf, int *status, int *percent) {
    if ((u32(buf) >> 16) != API_MAJOR) return false;
    unsigned st = u32(buf + 4);
    if (st > OTA_ST_PROGRESS) return false;
    unsigned dwl = u32(buf + 8), nsteps = u32(buf + 24), step = u32(buf + 28), cur = u32(buf + 32);
    unsigned p;
    if (nsteps > 0 && step > 0) p = ((step - 1) * 100 + (cur > 100 ? 100 : cur)) / nsteps;
    else p = dwl;
    *status = (int) st;
    *percent = p > 100 ? 100 : (int) p;
    return true;
}

ota_state ota_next(ota_state cur, int status) {
    switch (status) {
    case OTA_ST_START:
    case OTA_ST_RUN:
    case OTA_ST_DOWNLOAD:
    case OTA_ST_PROGRESS: return OTA_UPDATING;
    case OTA_ST_SUCCESS: return OTA_DONE;
    case OTA_ST_FAILURE: return OTA_FAILED;
    case OTA_ST_DONE: return cur == OTA_UPDATING ? OTA_DONE : cur;
    case OTA_ST_IDLE: return cur == OTA_UPDATING ? OTA_IDLE : cur;
    default: return cur;
    }
}

const char *ota_state_name(ota_state s) {
    switch (s) {
    case OTA_UPDATING: return "updating";
    case OTA_DONE: return "done";
    case OTA_FAILED: return "failed";
    default: return "idle";
    }
}
