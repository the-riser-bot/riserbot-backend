#include "pomodoro.h"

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
    default:  // long break ends the cycle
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
