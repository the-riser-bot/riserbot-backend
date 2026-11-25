// 番茄鐘狀態機：只做「現在是哪個階段、還剩幾秒」的運算，不碰時鐘與網路。
//
// 狀態流程（每輪：專注 → 短休息；第 rounds 輪專注後改長休息）：
//
//   [idle] --start--> [專注 focus] --時間到--> 第 rounds 輪嗎？
//                          ^                     |否            |是
//                          |                     v              v
//                          |             [短休息 short]     [長休息 long]
//                          |                     |時間到         |時間到
//                          +---- round+1 --------+               v
//                                                              [idle]
//
//   專注 / 休息中 pause --> [暫停 paused] --resume--> 回到原本階段
//   任何時候 stop --> [idle]（round 回到 1）
//   auto_next = false 時，每次換階段後先進 [暫停]，等 resume 才開始倒數

#include "pomodoro.h"

// 進入新階段：設好時間；run=false 時先暫停，等使用者 resume 才開始倒數。
static void enter(pomodoro *p, pm_state s, int minutes, bool run) {
    p->total = p->remaining = minutes * 60;
    if (run) {
        p->state = s;
    } else {
        p->state = PM_PAUSED;
        p->paused_from = s;
    }
}

void pm_init(pomodoro *p) {
    p->state = PM_IDLE;
    p->paused_from = PM_IDLE;
    p->remaining = p->total = 0;
    p->round = 1;
    p->today = 0;
}

// 只有 idle 才能開始；從第 1 輪的專注開始。
bool pm_start(pomodoro *p, const pm_cfg *c) {
    if (p->state != PM_IDLE) return false;
    p->round = 1;
    enter(p, PM_FOCUS, c->focus_min, true);
    return true;
}

bool pm_pause(pomodoro *p) {
    if (p->state != PM_FOCUS && p->state != PM_SHORT_BREAK && p->state != PM_LONG_BREAK) return false;
    p->paused_from = p->state;
    p->state = PM_PAUSED;
    return true;
}

bool pm_resume(pomodoro *p) {
    if (p->state != PM_PAUSED) return false;
    p->state = p->paused_from;
    return true;
}

bool pm_stop(pomodoro *p) {
    if (p->state == PM_IDLE) return false;
    p->state = PM_IDLE;
    p->remaining = p->total = 0;
    p->round = 1;
    return true;
}

// 倒數 secs 秒；剩餘 <= 0 時依上面的流程圖切換到下一階段。
bool pm_tick(pomodoro *p, const pm_cfg *c, int secs) {
    if (secs <= 0 || (p->state != PM_FOCUS && p->state != PM_SHORT_BREAK && p->state != PM_LONG_BREAK))
        return false;
    p->remaining -= secs;
    if (p->remaining > 0) return false;
    switch (p->state) {
    case PM_FOCUS:
        p->today++;
        if (p->round >= c->rounds) enter(p, PM_LONG_BREAK, c->long_min, c->auto_next);
        else enter(p, PM_SHORT_BREAK, c->short_min, c->auto_next);
        break;
    case PM_SHORT_BREAK:
        p->round++;
        enter(p, PM_FOCUS, c->focus_min, c->auto_next);
        break;
    default:  // 長休息結束 = 整個循環結束，回 idle
        pm_stop(p);
        break;
    }
    return true;
}

void pm_reset_today(pomodoro *p) { p->today = 0; }

const char *pm_state_name(pm_state s) {
    switch (s) {
    case PM_FOCUS: return "focus";
    case PM_PAUSED: return "paused";
    case PM_SHORT_BREAK: return "short_break";
    case PM_LONG_BREAK: return "long_break";
    default: return "idle";
    }
}
