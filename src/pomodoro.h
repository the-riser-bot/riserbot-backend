// Pomodoro state machine (plan.md F4). Pure logic: no I/O, no clock.
// The caller feeds whole seconds into pm_tick().
#pragma once
#include <stdbool.h>

typedef enum { PM_IDLE, PM_FOCUS, PM_PAUSED, PM_SHORT_BREAK, PM_LONG_BREAK } pm_state;

typedef struct {
    int focus_min, short_min, long_min;
    int rounds;       // focus sessions before a long break
    bool auto_next;   // false: next phase starts paused and waits for resume
} pm_cfg;

typedef struct {
    pm_state state;
    pm_state paused_from;  // valid while state == PM_PAUSED
    int remaining, total;  // seconds
    int round;             // 1-based
    int today;             // completed focus sessions today
} pomodoro;

void pm_init(pomodoro *p);
// Commands that are invalid for the current state are ignored; return true if the state changed.
bool pm_start(pomodoro *p, const pm_cfg *c);
bool pm_pause(pomodoro *p);
bool pm_resume(pomodoro *p);
bool pm_stop(pomodoro *p);
// Advance by `secs` seconds. Returns true if the state/phase changed.
bool pm_tick(pomodoro *p, const pm_cfg *c, int secs);
void pm_reset_today(pomodoro *p);
const char *pm_state_name(pm_state s);  // "idle" "focus" "paused" "short_break" "long_break"
