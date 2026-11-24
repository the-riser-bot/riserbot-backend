#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/pomodoro.h"

int main(void) {
    pm_cfg c = {1, 1, 2, 2, true};  // 1 min focus/short, 2 min long, 2 rounds
    pomodoro p;
    pm_init(&p);
    assert(!pm_pause(&p) && !pm_resume(&p) && !pm_stop(&p));  // invalid when idle
    assert(pm_start(&p, &c) && p.state == PM_FOCUS && p.remaining == 60 && p.total == 60);
    assert(!pm_start(&p, &c));
    assert(!pm_tick(&p, &c, 30) && p.remaining == 30);
    assert(pm_pause(&p) && p.state == PM_PAUSED);
    assert(!pm_tick(&p, &c, 100) && p.remaining == 30);  // paused: no progress
    assert(pm_resume(&p) && p.state == PM_FOCUS);
    assert(pm_tick(&p, &c, 30) && p.state == PM_SHORT_BREAK && p.today == 1 && p.round == 1);
    assert(pm_tick(&p, &c, 60) && p.state == PM_FOCUS && p.round == 2);
    assert(pm_tick(&p, &c, 60) && p.state == PM_LONG_BREAK && p.today == 2 && p.total == 120);
    assert(pm_tick(&p, &c, 120) && p.state == PM_IDLE && p.round == 1 && p.today == 2 && p.total == 0);
    // auto_next off: next phase waits paused
    c.auto_next = false;
    assert(pm_start(&p, &c) && pm_tick(&p, &c, 60));
    assert(p.state == PM_PAUSED && p.paused_from == PM_SHORT_BREAK && p.remaining == 60);
    assert(pm_resume(&p) && p.state == PM_SHORT_BREAK);
    assert(pm_stop(&p) && p.state == PM_IDLE);
    assert(strcmp(pm_state_name(PM_LONG_BREAK), "long_break") == 0);
    puts("pomodoro ok");
    return 0;
}
