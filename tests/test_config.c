#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../src/config.h"

static bool set(const char *json, char *out, size_t n) { return config_set(mg_str(json), out, n); }

int main(void) {
    char path[] = "/tmp/rb_cfg_XXXXXX", out[1024], v[64];
    int fd = mkstemp(path);
    close(fd);
    unlink(path);

    config_init(path);
    assert(config_get_int("pomodoro.focus", 0) == 25 && config_get_bool("pomodoro.autoNext", false));
    assert(config_get_str("locale", v, sizeof(v)) && strcmp(v, "en") == 0);
    assert(config_snapshot(out, sizeof(out)) > 0 && strstr(out, "\"agent.tokenSet\":false"));
    assert(!strstr(out, "\"agent.token\"") && !strstr(out, "weather.apiKey"));

    assert(set("{\"pomodoro.focus\":30,\"locale\":\"en\"}", out, sizeof(out)));
    assert(strstr(out, "\"pomodoro.focus\":30") && strstr(out, "\"locale\":\"en\""));
    // atomic: one bad entry rejects the whole set
    assert(!set("{\"pomodoro.short\":7,\"pomodoro.focus\":0}", out, sizeof(out)));
    assert(config_get_int("pomodoro.short", 0) == 5 && config_get_int("pomodoro.focus", 0) == 30);
    assert(!set("{\"nope\":1}", out, sizeof(out)));
    assert(!set("{\"locale\":\"fr\"}", out, sizeof(out)));          // not in enum
    assert(set("{\"locale\":\"zh_CN\"}", out, sizeof(out)) && strstr(out, "\"locale\":\"zh_CN\""));
    assert(set("{\"locale\":\"en\"}", out, sizeof(out)));
    assert(set("{\"appearance.clockFont\":\"lcd\"}", out, sizeof(out)) && !set("{\"appearance.clockFont\":\"comic\"}", out, sizeof(out)));
    assert(set("{\"appearance.clockFont\":\"system\"}", out, sizeof(out)));
    assert(set("{\"home.panel\":\"todo\"}", out, sizeof(out)) && !set("{\"home.panel\":\"memo\"}", out, sizeof(out)));
    assert(set("{\"home.panel\":\"calendar\"}", out, sizeof(out)));
    assert(config_get_int("system.lockAfter", -1) == 60);           // lock screen: default 1 minute
    assert(set("{\"system.lockAfter\":0}", out, sizeof(out)) && config_get_int("system.lockAfter", -1) == 0);
    assert(!set("{\"system.lockAfter\":601}", out, sizeof(out)));
    assert(!set("{\"pomodoro.focus\":\"30\"}", out, sizeof(out)));   // wrong type
    assert(!set("{\"pomodoro.focus\":2.5}", out, sizeof(out)));      // int only
    assert(!set("{}", out, sizeof(out)));

    // agent.token: empty or 8-63 printable ASCII, a secret: accepted, never echoed
    assert(!set("{\"agent.token\":\"short\"}", out, sizeof(out)));
    assert(!set("{\"agent.token\":\"has space 1234\"}", out, sizeof(out)));
    assert(!set("{\"agent.token\":\"0123456789012345678901234567890123456789012345678901234567890123\"}", out, sizeof(out)));  // 64
    assert(set("{\"agent.token\":\"dev-token-1234\"}", out, sizeof(out)) && !strstr(out, "dev-token"));
    assert(strcmp(out, "{\"agent.tokenSet\":true}") == 0);          // config.changed tells the UI the flag, never the value
    assert(config_get_str("agent.token", v, sizeof(v)) && strcmp(v, "dev-token-1234") == 0);
    assert(config_snapshot(out, sizeof(out)) && strstr(out, "\"agent.tokenSet\":true") && !strstr(out, "dev-token"));
    char *flag = strstr(out, "\"agent.tokenSet\"");
    assert(!strstr(flag + 1, "\"agent.tokenSet\""));                  // one flag per secret, no duplicates
    assert(set("{\"agent.token\":\"\"}", out, sizeof(out)) && strcmp(out, "{\"agent.tokenSet\":false}") == 0);
    assert(config_snapshot(out, sizeof(out)) && strstr(out, "\"agent.tokenSet\":false"));
    assert(set("{\"agent.token\":\"dev-token-1234\"}", out, sizeof(out)));

    // persisted: reload from file
    config_init(path);
    assert(config_get_int("pomodoro.focus", 0) == 30 && config_get_str("locale", v, sizeof(v)) && strcmp(v, "en") == 0);
    assert(config_snapshot(out, sizeof(out)) && strstr(out, "\"agent.tokenSet\":true"));

    config_reset();  // defaults back, secret kept
    assert(config_get_int("pomodoro.focus", 0) == 25);
    assert(config_snapshot(out, sizeof(out)) && strstr(out, "\"agent.tokenSet\":true"));
    // a file written by the OpenWeather version still loads; its key is ignored
    FILE *f = fopen(path, "w");
    fputs("{\"weather.apiKey\":\"old\",\"pomodoro.focus\":40}", f);
    fclose(f);
    config_init(path);
    assert(config_get_int("pomodoro.focus", 0) == 40);
    assert(config_snapshot(out, sizeof(out)) && !strstr(out, "weather.apiKey") && !strstr(out, "old"));
    unlink(path);
    puts("config ok");
    return 0;
}
