#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "pc.h"

static bool parse(const char *json, pc_stats *st) { return pc_parse_status(mg_str(json), st); }

#define OK "{\"type\":\"status\",\"cpu\":35.5,\"gpu\":20,\"ramUsedGB\":24.5,\"ramTotalGB\":64,\"diskUsedGB\":1024,\"diskTotalGB\":4096,\"down\":1.5,\"up\":0.3,"

int main(void) {
    pc_stats st;
    char out[400];
    assert(parse(OK "\"cpuTemp\":52,\"gpuTemp\":null}", &st));
    assert(st.cpu == 35.5 && st.ram_total == 64 && st.has_cpu_temp && st.cpu_temp == 52 && !st.has_gpu_temp);
    assert(pc_stats_json(&st, out, sizeof(out)));
    assert(strstr(out, "\"type\":\"pc.stats\"") && strstr(out, "\"cpuTemp\":52") && strstr(out, "\"gpuTemp\":null"));
    assert(strstr(out, "\"cpu\":35.5") && strstr(out, "\"down\":1.500"));

    // 不合法：缺欄位、型別錯、超出範圍、負數、多餘欄位、溫度非整數、不是物件
    assert(!parse(OK "\"cpuTemp\":52}", &st));                                   // gpuTemp missing
    assert(!parse(OK "\"cpuTemp\":52,\"gpuTemp\":50,\"extra\":1}", &st));         // additionalProperties
    assert(!parse(OK "\"cpuTemp\":52.5,\"gpuTemp\":50}", &st));
    assert(!parse(OK "\"cpuTemp\":\"hot\",\"gpuTemp\":50}", &st));
    assert(!parse("{\"type\":\"status\",\"cpu\":101,\"gpu\":0,\"ramUsedGB\":0,\"ramTotalGB\":0,\"diskUsedGB\":0,"
                  "\"diskTotalGB\":0,\"down\":0,\"up\":0,\"cpuTemp\":null,\"gpuTemp\":null}", &st));
    assert(!parse("{\"type\":\"status\",\"cpu\":-1,\"gpu\":0,\"ramUsedGB\":0,\"ramTotalGB\":0,\"diskUsedGB\":0,"
                  "\"diskTotalGB\":0,\"down\":0,\"up\":0,\"cpuTemp\":null,\"gpuTemp\":null}", &st));
    assert(!parse("{\"type\":\"status\",\"cpu\":\"5\",\"gpu\":0,\"ramUsedGB\":0,\"ramTotalGB\":0,\"diskUsedGB\":0,"
                  "\"diskTotalGB\":0,\"down\":0,\"up\":0,\"cpuTemp\":null,\"gpuTemp\":null}", &st));
    assert(!parse("[1,2]", &st) && !parse("", &st));

    // cpuMHz：可省略；不存在或 null = 未知，推給 UI 時為 null
    assert(parse(OK "\"cpuTemp\":52,\"gpuTemp\":50,\"cpuMHz\":3600}", &st));
    assert(pc_stats_json(&st, out, sizeof(out)) && strstr(out, "\"cpuMHz\":3600"));
    assert(parse(OK "\"cpuTemp\":52,\"gpuTemp\":50,\"cpuMHz\":null}", &st));
    assert(pc_stats_json(&st, out, sizeof(out)) && strstr(out, "\"cpuMHz\":null"));
    assert(parse(OK "\"cpuTemp\":52,\"gpuTemp\":50}", &st));
    assert(pc_stats_json(&st, out, sizeof(out)) && strstr(out, "\"cpuMHz\":null"));
    assert(!parse(OK "\"cpuTemp\":52,\"gpuTemp\":50,\"cpuMHz\":-1}", &st));
    assert(!parse(OK "\"cpuTemp\":52,\"gpuTemp\":50,\"cpuMHz\":3600.5}", &st));
    assert(!parse(OK "\"cpuTemp\":52,\"gpuTemp\":50,\"cpuMHz\":\"fast\"}", &st));

    // 離線：全 0、溫度 null
    assert(pc_stats_json(NULL, out, sizeof(out)));
    assert(strstr(out, "\"cpu\":0.0") && strstr(out, "\"cpuTemp\":null") && strstr(out, "\"gpuTemp\":null"));
    assert(pc_stats_json(NULL, out, 10) == 0);                                  // buffer too small

    assert(pc_connection_json(true, out, sizeof(out)));
    assert(strcmp(out, "{\"type\":\"pc.connection\",\"online\":true,\"waking\":false}") == 0);
    assert(pc_connection_json(false, out, sizeof(out)) && strstr(out, "\"online\":false"));
    puts("pc ok");
    return 0;
}
