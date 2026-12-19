#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "../src/rblog.h"

static time_t g_now;
static time_t fake_clock(void) { return g_now; }

static time_t at(int y, int m, int d, int hh, int mm) {
    struct tm t = {0};
    t.tm_year = y - 1900; t.tm_mon = m - 1; t.tm_mday = d; t.tm_hour = hh; t.tm_min = mm; t.tm_isdst = -1;
    return mktime(&t);
}

static char *slurp(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    char *buf = calloc(1, 1 << 16);
    size_t n = fread(buf, 1, (1 << 16) - 1, f);
    buf[n] = 0;
    fclose(f);
    return buf;
}

int main(void) {
    char out[1024];

    // --- masking ---
    rblog_mask("{\"type\":\"config.set\",\"values\":{\"agent.token\":\"abc123\",\"locale\":\"en\"}}", out, sizeof(out));
    assert(strstr(out, "\"agent.token\":\"***\"") && strstr(out, "\"locale\":\"en\"") && !strstr(out, "abc123"));

    rblog_mask("{\"Wifi_Password\":\"p1\",\"PSK\":\"p2\",\"weather.apiKey\":\"p3\",\"clientSecret\":\"p4\"}", out, sizeof(out));
    assert(!strstr(out, "p1") && !strstr(out, "p2") && !strstr(out, "p3") && !strstr(out, "p4"));
    assert(strstr(out, "\"Wifi_Password\":\"***\"") && strstr(out, "\"PSK\":\"***\""));

    rblog_mask("{\"agent.token\":\"ab\\\"cd\",\"x\":1}", out, sizeof(out));  // escaped quote in the value
    assert(!strstr(out, "cd") && strstr(out, "\"x\":1"));

    rblog_mask("{\"tokenSet\":true,\"password\":null}", out, sizeof(out));   // only string values are masked
    assert(strstr(out, "\"tokenSet\":true") && strstr(out, "\"password\":null"));

    char small[8];
    size_t n = rblog_mask("{\"locale\":\"en\",\"other\":\"value\"}", small, sizeof(small));
    assert(n == strlen(small) && n < sizeof(small));

    // --- dated files, midnight rollover ---
    char dir[] = "/tmp/rb_log_XXXXXX";
    assert(mkdtemp(dir));
    rblog_set_clock(fake_clock);
    rblog_init(dir);
    char p1[256], p2[256];
    snprintf(p1, sizeof(p1), "%s/ipc-2026-12-19.log", dir);
    snprintf(p2, sizeof(p2), "%s/ipc-2026-12-20.log", dir);

    g_now = at(2026, 12, 19, 23, 59);
    rblog_write("ipc", "one");
    rblog_write("ipc", "two");
    char *c = slurp(p1);
    assert(c && strstr(c, "one\n") && strstr(c, "two\n"));
    free(c);
    assert(access(p2, F_OK) != 0);
    g_now = at(2026, 12, 20, 0, 1);
    rblog_write("ipc", "three");
    c = slurp(p2);
    assert(c && strstr(c, "three\n") && !strstr(c, "one"));
    free(c);

    // --- cap ---
    rblog_set_cap(1024);
    g_now = at(2026, 12, 21, 10, 0);
    char line[101];
    memset(line, 'x', 100);
    line[100] = 0;
    for (int i = 0; i < 30; i++) rblog_write("capt", line);
    char p3[256];
    snprintf(p3, sizeof(p3), "%s/capt-2026-12-21.log", dir);
    c = slurp(p3);
    assert(c);
    char *first = strstr(c, "[log truncated:");
    assert(first && !strstr(first + 1, "[log truncated:"));
    assert(strlen(c) < 1024 + 128);
    free(c);

    // --- unusable directory must not crash ---
    rblog_init("/proc/nonexistent/x");
    (void) rblog_write("ipc", "still alive");  // -1 if /var/log is not writable for this user

    rblog_set_clock(NULL);
    puts("rblog ok");
    return 0;
}
