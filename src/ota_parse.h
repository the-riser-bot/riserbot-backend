// SWUpdate 進度訊息的解碼與狀態轉換（純函式，不碰 socket）。對應 swupdate 2024.12 的 progress_ipc.h（API 2.0）：
// 連線後先收到 8 位元組的 ack（apiversion + "ACK"），之後每則訊息是固定 2416 位元組的 struct progress_msg。
#ifndef RISERBOT_BACKEND_OTA_PARSE_H_
#define RISERBOT_BACKEND_OTA_PARSE_H_

#include <stdbool.h>
#include <stddef.h>

#define OTA_ACK_SIZE 8
#define OTA_MSG_SIZE 2416  // sizeof(struct progress_msg)；欄位位置見 ota_parse.c

typedef enum { OTA_IDLE, OTA_UPDATING, OTA_DONE, OTA_FAILED } ota_state;

// swupdate 的 RECOVERY_STATUS 數值
enum { OTA_ST_IDLE, OTA_ST_START, OTA_ST_RUN, OTA_ST_SUCCESS, OTA_ST_FAILURE, OTA_ST_DOWNLOAD, OTA_ST_DONE, OTA_ST_SUBPROCESS, OTA_ST_PROGRESS };

// 連線後的第一則（OTA_ACK_SIZE 位元組）：magic 為 "ACK" 且 API 主版本相同才回傳 true。
bool ota_check_ack(const unsigned char *buf);

// 解一則進度訊息（OTA_MSG_SIZE 位元組）：取出 status 與整體百分比（0–100）。
// API 主版本不符、status 超出範圍時回傳 false。百分比：有 nsteps 時是 ((step-1)*100 + 該步百分比) / nsteps，
// 下載中（還沒有步驟）用下載百分比；與 SWUpdate 網頁相同的算法。
bool ota_decode(const unsigned char *buf, int *status, int *percent);

// 狀態機：START／RUN／DOWNLOAD／PROGRESS → updating；SUCCESS → done（重開機前一直保持）；FAILURE → failed；
// DONE 只把還在 updating 的收尾成 done；IDLE 只把還在 updating 的放回 idle（中途被取消）；其他不變。
ota_state ota_next(ota_state cur, int status);

const char *ota_state_name(ota_state s);

#endif  // RISERBOT_BACKEND_OTA_PARSE_H_
