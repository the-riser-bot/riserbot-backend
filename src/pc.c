// status 驗證與 pc.* 訊息產生。status 欄位與單位見 agent.schema.json：
// 百分比 0–100、GB（1 GB = 1073741824 bytes）、MB/s（1 MB = 1048576 bytes）、溫度整數或 null。
#include "pc.h"
#include "json_util.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// 必填的數字欄位：名稱、寫入位置、上限（-1 = 無上限）。
static bool num(struct mg_str msg, const char *path, double *out, double max) {
    double d;
    if (!mg_json_get_num(msg, path, &d) || isnan(d) || isinf(d) || d < 0 || (max >= 0 && d > max)) return false;
    *out = d;
    return true;
}

// 溫度：整數或 null；欄位不存在、型別錯誤回傳 false。
static bool temp(struct mg_str msg, const char *path, bool *has, int *out) {
    int len = 0;
    int ofs = mg_json_get(msg, path, &len);
    if (ofs < 0) return false;
    if (len == 4 && memcmp(msg.buf + ofs, "null", 4) == 0) { *has = false; *out = 0; return true; }
    double d;
    if (!mg_json_get_num(msg, path, &d) || d != (double) (long) d || d < -100 || d > 300) return false;
    *has = true;
    *out = (int) d;
    return true;
}

// 時脈：選填；不存在或 null = 未知，否則必須是非負整數。
static bool clock_mhz(struct mg_str msg, const char *path, bool *has, int *out) {
    int len = 0;
    int ofs = mg_json_get(msg, path, &len);
    if (ofs == MG_JSON_NOT_FOUND || (ofs >= 0 && len == 4 && memcmp(msg.buf + ofs, "null", 4) == 0)) return true;
    double d;
    if (!mg_json_get_num(msg, path, &d) || !(d >= 0 && d <= 1000000) || d != (double) (int) d) return false;
    *has = true;
    *out = (int) d;
    return true;
}

bool pc_parse_status(struct mg_str msg, pc_stats *out) {
    static const char *const known[] = {"type", "cpu", "gpu", "ramUsedGB", "ramTotalGB", "diskUsedGB",
                                        "diskTotalGB", "down", "up", "cpuTemp", "gpuTemp", "cpuMHz"};
    if (!json_keys_in(msg, known, sizeof(known) / sizeof(known[0]))) return false;   // additionalProperties: false
    pc_stats s;
    memset(&s, 0, sizeof(s));
    bool ok = num(msg, "$.cpu", &s.cpu, 100) && num(msg, "$.gpu", &s.gpu, 100) &&
              num(msg, "$.ramUsedGB", &s.ram_used, -1) && num(msg, "$.ramTotalGB", &s.ram_total, -1) &&
              num(msg, "$.diskUsedGB", &s.disk_used, -1) && num(msg, "$.diskTotalGB", &s.disk_total, -1) &&
              num(msg, "$.down", &s.down, -1) && num(msg, "$.up", &s.up, -1) &&
              temp(msg, "$.cpuTemp", &s.has_cpu_temp, &s.cpu_temp) && temp(msg, "$.gpuTemp", &s.has_gpu_temp, &s.gpu_temp) &&
              clock_mhz(msg, "$.cpuMHz", &s.has_cpu_mhz, &s.cpu_mhz);
    if (ok) *out = s;
    return ok;
}

size_t pc_stats_json(const pc_stats *st, char *out, size_t outlen) {
    pc_stats z;
    memset(&z, 0, sizeof(z));
    if (!st) st = &z;
    char ct[16] = "null", gt[16] = "null", mhz[16] = "null";
    if (st->has_cpu_mhz) snprintf(mhz, sizeof(mhz), "%d", st->cpu_mhz);
    if (st->has_cpu_temp) snprintf(ct, sizeof(ct), "%d", st->cpu_temp);
    if (st->has_gpu_temp) snprintf(gt, sizeof(gt), "%d", st->gpu_temp);
    int n = snprintf(out, outlen,
                     "{\"type\":\"pc.stats\",\"cpu\":%.1f,\"gpu\":%.1f,\"ramUsedGB\":%.2f,\"ramTotalGB\":%.2f,"
                     "\"diskUsedGB\":%.2f,\"diskTotalGB\":%.2f,\"cpuTemp\":%s,\"gpuTemp\":%s,\"cpuMHz\":%s,\"down\":%.3f,\"up\":%.3f}",
                     st->cpu, st->gpu, st->ram_used, st->ram_total, st->disk_used, st->disk_total, ct, gt, mhz, st->down, st->up);
    return n > 0 && (size_t) n < outlen ? (size_t) n : 0;
}

size_t pc_connection_json(bool online, char *out, size_t outlen) {
    int n = snprintf(out, outlen, "{\"type\":\"pc.connection\",\"online\":%s,\"waking\":false}", online ? "true" : "false");
    return n > 0 && (size_t) n < outlen ? (size_t) n : 0;
}
