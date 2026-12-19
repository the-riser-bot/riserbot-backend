// 螢幕背光（plan.md §3.1）：把 system.brightness（0–100）換算成 sysfs 的原始值並寫入，
// 夜間時段（system.nightDim）再調暗一半。節點名稱不寫死，啟動時掃描 /sys/class/backlight/*。
#ifndef RISERBOT_BACKEND_BACKLIGHT_H_
#define RISERBOT_BACKEND_BACKLIGHT_H_

#include <stdbool.h>

// 背光下限（%）。實機驗證低於 30% 面板會變得更暗，所以夜間減半後也不會低於這個值。
#define BL_MIN_PERCENT 30

// 掃描 dir（通常是 /sys/class/backlight）下第一個有 max_brightness 與 brightness 的節點。
// 找不到回傳 false，之後 bl_update 什麼都不做（PC 開發、沒有背光的螢幕）。
bool bl_init(const char *dir);

// 純計算：百分比 → 原始值（0..max）。夜間（nightDim 且 hour 落在 [from, to)，from > to 時跨午夜）
// 先減半；結果不低於 BL_MIN_PERCENT（30%）的原始值，所以螢幕不會全黑，觸控螢幕也不會無法救回。from == to 視為沒有夜間時段。
int bl_raw(int percent, int max, bool night_dim, int from, int to, int hour);

// 鎖定畫面（F10）亮度（%）：與可設定的最低亮度（BL_MIN_PERCENT）一致，也不改動 system.brightness。
#define BL_LOCK_PERCENT BL_MIN_PERCENT

// 鎖定時的原始值：max 的 BL_LOCK_PERCENT%，至少 1（max > 0 時）。
int bl_lock_raw(int max);

// UI 回報鎖定畫面顯示中（true）或已離開／UI 斷線（false）；下一次 bl_update 起生效。回傳狀態是否改變。
bool bl_set_locked(bool locked);

// 依目前設定算出原始值，和上次寫入的不同才寫 sysfs。寫入失敗只記一次 log。回傳是否有寫入。
bool bl_update(int percent, bool night_dim, int from, int to, int hour);

#endif  // RISERBOT_BACKEND_BACKLIGHT_H_
