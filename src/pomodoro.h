// 番茄鐘狀態機（plan.md F4）。純邏輯：不讀時鐘、不做 I/O，由呼叫端每秒餵入秒數給 pm_tick()。
// 呼叫端可以做的事：pm_init 建立 → pm_start / pm_pause / pm_resume / pm_stop 下指令 → pm_tick 推進時間。
#ifndef RISERBOT_BACKEND_POMODORO_H_
#define RISERBOT_BACKEND_POMODORO_H_

#include <stdbool.h>

typedef enum { PM_IDLE, PM_FOCUS, PM_PAUSED, PM_SHORT_BREAK, PM_LONG_BREAK } pm_state;

// 設定（單位：分鐘）。由呼叫端從 config 讀出後傳入，狀態機本身不存設定。
typedef struct {
    int focus_min, short_min, long_min;
    int rounds;       // 幾輪專注後進入長休息
    bool auto_next;   // false：下一階段先暫停，等 resume 才開始
} pm_cfg;

// 狀態機的目前狀態。
typedef struct {
    pm_state state;
    pm_state paused_from;  // 只有 state == PM_PAUSED 時有意義：暫停前是哪個階段
    int remaining, total;  // 剩餘 / 總秒數
    int round;             // 目前第幾輪，從 1 開始
    int today;             // 今天完成的專注次數
} pomodoro;

// 回到初始狀態（idle、round = 1、today = 0）。
void pm_init(pomodoro *p);
// 以下四個指令：目前狀態不允許時會被忽略；狀態有改變回傳 true，否則 false。
bool pm_start(pomodoro *p, const pm_cfg *c);
bool pm_pause(pomodoro *p);
bool pm_resume(pomodoro *p);
bool pm_stop(pomodoro *p);
// 時間前進 secs 秒。階段有切換（專注結束、休息結束…）回傳 true，否則 false。
bool pm_tick(pomodoro *p, const pm_cfg *c, int secs);
// 今日完成數歸零（跨日時由呼叫端呼叫）。
void pm_reset_today(pomodoro *p);
// 狀態的代碼字串，給協定用："idle" "focus" "paused" "short_break" "long_break"。
const char *pm_state_name(pm_state s);

#endif  // RISERBOT_BACKEND_POMODORO_H_
