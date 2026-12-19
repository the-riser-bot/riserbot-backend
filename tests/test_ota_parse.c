// SWUpdate 進度訊息解碼與狀態機的單元測試。
//
//   組出 2416 位元組的假訊息 ──> ota_decode ──> 狀態與百分比 ──> ota_next 狀態轉換
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/ota_parse.h"

static void put32(unsigned char *m, size_t off, unsigned v) { memcpy(m + off, &v, sizeof(v)); }

// 依 swupdate API 2.0 的欄位位置組一則訊息（見 ota_parse.c）
static void msg(unsigned char *m, unsigned status, unsigned dwl, unsigned nsteps, unsigned step, unsigned cur) {
    memset(m, 0, OTA_MSG_SIZE);
    put32(m, 0, 2u << 16);
    put32(m, 4, status);
    put32(m, 8, dwl);
    put32(m, 24, nsteps);
    put32(m, 28, step);
    put32(m, 32, cur);
}

int main(void) {
    unsigned char m[OTA_MSG_SIZE], ack[OTA_ACK_SIZE] = {0};
    int st, pct;

    put32(ack, 0, 2u << 16);
    memcpy(ack + 4, "ACK", 4);
    assert(ota_check_ack(ack));
    put32(ack, 0, 1u << 16);
    assert(!ota_check_ack(ack));                      // API major differs
    put32(ack, 0, 2u << 16);
    ack[4] = 'N';
    assert(!ota_check_ack(ack));                      // bad magic

    msg(m, OTA_ST_DOWNLOAD, 40, 0, 0, 0);
    assert(ota_decode(m, &st, &pct) && st == OTA_ST_DOWNLOAD && pct == 40);   // no steps yet: download percent
    msg(m, OTA_ST_RUN, 100, 2, 1, 50);
    assert(ota_decode(m, &st, &pct) && pct == 25);    // step 1 of 2, half way
    msg(m, OTA_ST_RUN, 100, 2, 2, 100);
    assert(ota_decode(m, &st, &pct) && pct == 100);
    msg(m, OTA_ST_RUN, 0, 3, 2, 300);
    assert(ota_decode(m, &st, &pct) && pct == 66);    // a step percent over 100 is clamped
    msg(m, OTA_ST_START, 0, 0, 0, 0);
    assert(ota_decode(m, &st, &pct) && pct == 0);
    msg(m, 99, 0, 0, 0, 0);
    assert(!ota_decode(m, &st, &pct));                // unknown status
    msg(m, OTA_ST_RUN, 0, 0, 0, 0);
    put32(m, 0, 3u << 16);
    assert(!ota_decode(m, &st, &pct));                // API major differs

    // state machine
    assert(ota_next(OTA_IDLE, OTA_ST_START) == OTA_UPDATING);
    assert(ota_next(OTA_IDLE, OTA_ST_DOWNLOAD) == OTA_UPDATING);
    assert(ota_next(OTA_UPDATING, OTA_ST_RUN) == OTA_UPDATING);
    assert(ota_next(OTA_UPDATING, OTA_ST_SUCCESS) == OTA_DONE);
    assert(ota_next(OTA_DONE, OTA_ST_DONE) == OTA_DONE);            // DONE after SUCCESS keeps it
    assert(ota_next(OTA_DONE, OTA_ST_IDLE) == OTA_DONE);            // done stays until the reboot
    assert(ota_next(OTA_UPDATING, OTA_ST_FAILURE) == OTA_FAILED);
    assert(ota_next(OTA_FAILED, OTA_ST_DONE) == OTA_FAILED);        // DONE after FAILURE keeps it
    assert(ota_next(OTA_FAILED, OTA_ST_START) == OTA_UPDATING);     // a new update clears the failure
    assert(ota_next(OTA_UPDATING, OTA_ST_DONE) == OTA_DONE);
    assert(ota_next(OTA_UPDATING, OTA_ST_IDLE) == OTA_IDLE);        // cancelled
    assert(ota_next(OTA_IDLE, OTA_ST_SUBPROCESS) == OTA_IDLE);
    assert(strcmp(ota_state_name(OTA_UPDATING), "updating") == 0 && strcmp(ota_state_name(OTA_DONE), "done") == 0);
    assert(strcmp(ota_state_name(OTA_FAILED), "failed") == 0 && strcmp(ota_state_name(OTA_IDLE), "idle") == 0);
    puts("ota_parse ok");
    return 0;
}
