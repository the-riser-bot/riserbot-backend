#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "pc_ctl.h"

static int cmd(const char *type, const char *json, char *out) { return pc_ctl_to_agent(type, mg_str(json), out, 200); }

int main(void) {
    char out[3000];

    // UI 指令 → 桌面端訊息
    assert(cmd("pc.shutdown", "{\"type\":\"pc.shutdown\"}", out) > 0 && !strcmp(out, "{\"type\":\"power\",\"action\":\"shutdown\"}"));
    assert(cmd("pc.lock", "{\"type\":\"pc.lock\"}", out) > 0 && strstr(out, "\"lock\""));
    assert(cmd("pc.volume", "{\"type\":\"pc.volume\",\"value\":35}", out) > 0 && !strcmp(out, "{\"type\":\"volume\",\"value\":35}"));
    assert(cmd("pc.brightness", "{\"type\":\"pc.brightness\",\"value\":0}", out) > 0 && !strcmp(out, "{\"type\":\"brightness\",\"value\":0}"));
    assert(cmd("pc.mic", "{\"type\":\"pc.mic\",\"value\":100}", out) > 0 && !strcmp(out, "{\"type\":\"mic\",\"value\":100}"));
    assert(cmd("pc.micMute", "{\"type\":\"pc.micMute\",\"muted\":true}", out) > 0 && !strcmp(out, "{\"type\":\"micMute\",\"muted\":true}"));
    assert(cmd("pc.macro", "{\"type\":\"pc.macro\",\"id\":\"mute\"}", out) > 0 && !strcmp(out, "{\"type\":\"keys\",\"keys\":\"volumemute\"}"));
    assert(cmd("pc.macro", "{\"type\":\"pc.macro\",\"id\":\"lock\"}", out) > 0 && !strcmp(out, "{\"type\":\"power\",\"action\":\"lock\"}"));
    assert(cmd("app.launch", "{\"type\":\"app.launch\",\"id\":\"calc\"}", out) > 0 && !strcmp(out, "{\"type\":\"app.launch\",\"id\":\"calc\"}"));

    // 不合法的參數
    assert(cmd("pc.volume", "{\"type\":\"pc.volume\",\"value\":101}", out) == PC_CMD_BAD);
    assert(cmd("pc.volume", "{\"type\":\"pc.volume\",\"value\":-1}", out) == PC_CMD_BAD);
    assert(cmd("pc.volume", "{\"type\":\"pc.volume\",\"value\":5.5}", out) == PC_CMD_BAD);
    assert(cmd("pc.volume", "{\"type\":\"pc.volume\"}", out) == PC_CMD_BAD);
    assert(cmd("pc.volume", "{\"type\":\"pc.volume\",\"value\":\"5\"}", out) == PC_CMD_BAD);
    assert(cmd("pc.micMute", "{\"type\":\"pc.micMute\",\"muted\":1}", out) == PC_CMD_BAD);
    assert(cmd("pc.macro", "{\"type\":\"pc.macro\",\"id\":\"nope\"}", out) == PC_CMD_BAD);   // 只接受內建巨集 id
    assert(cmd("pc.macro", "{\"type\":\"pc.macro\"}", out) == PC_CMD_BAD);
    assert(cmd("app.launch", "{\"type\":\"app.launch\",\"id\":\"C:\\\\x.exe\"}", out) == PC_CMD_BAD);   // id 不是路徑
    assert(cmd("app.launch", "{\"type\":\"app.launch\",\"id\":\"A b\"}", out) == PC_CMD_BAD);

    // 不屬於這裡的指令
    assert(cmd("pc.wake", "{\"type\":\"pc.wake\"}", out) == PC_CMD_NONE);
    assert(cmd("pomodoro.start", "{\"type\":\"pomodoro.start\"}", out) == PC_CMD_NONE);

    // pc.macros
    assert(pc_macros_json(out, sizeof(out)) && strstr(out, "\"id\":\"mute\"") && strstr(out, "\"id\":\"lock\""));

    // levels
    pc_levels lv;
    assert(pc_parse_levels(mg_str("{\"type\":\"levels\",\"volume\":40,\"brightness\":70,\"muted\":false,\"mic\":0,\"micMuted\":true}"), &lv));
    assert(lv.volume == 40 && lv.brightness == 70 && !lv.muted && lv.mic == 0 && lv.mic_muted);
    assert(pc_levels_json(&lv, out, sizeof(out)) &&
           !strcmp(out, "{\"type\":\"pc.levels\",\"volume\":40,\"brightness\":70,\"muted\":false,\"mic\":0,\"micMuted\":true}"));
    assert(!pc_parse_levels(mg_str("{\"type\":\"levels\",\"volume\":140,\"brightness\":70,\"muted\":false,\"mic\":0,\"micMuted\":true}"), &lv));
    assert(!pc_parse_levels(mg_str("{\"type\":\"levels\",\"volume\":4,\"brightness\":70,\"muted\":false,\"mic\":0}"), &lv));
    assert(!pc_parse_levels(mg_str("{\"type\":\"levels\",\"volume\":4,\"brightness\":7,\"muted\":false,\"mic\":0,\"micMuted\":true,\"x\":1}"), &lv));

    // launcher.catalog：重組時名稱要正確跳脫，且不留換行
    pc_catalog cat;
    assert(pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\",\"apps\":[{\"id\":\"calc\",\"name\":\"計算機\",\"icon\":\"calc\"},"
                                   "{\"id\":\"steam\",\"name\":\"Ste\\\"am\",\"icon\":\"gamepad\"}]}"), &cat));
    assert(cat.count == 2 && !strcmp(cat.app[0].name, "計算機"));
    assert(pc_catalog_json(&cat, out, sizeof(out)));
    assert(strstr(out, "\"name\":\"計算機\"") && strstr(out, "\"name\":\"Ste\\\"am\"") && !strchr(out, '\n'));
    assert(pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\",\"apps\":[]}"), &cat) && cat.count == 0);
    assert(pc_catalog_json(&cat, out, sizeof(out)) && !strcmp(out, "{\"type\":\"launcher.catalog\",\"apps\":[]}"));
    assert(!pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\"}"), &cat));                                  // apps 必填
    assert(!pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\",\"apps\":[{\"id\":\"A\",\"name\":\"x\",\"icon\":\"calc\"}]}"), &cat));
    assert(!pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\",\"apps\":[{\"id\":\"a\",\"name\":\"\",\"icon\":\"calc\"}]}"), &cat));
    assert(!pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\",\"apps\":[{\"id\":\"a\",\"name\":\"x\\ny\",\"icon\":\"calc\"}]}"), &cat));
    assert(!pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\",\"apps\":[{\"id\":\"a\",\"name\":\"x\",\"icon\":\"calc\",\"path\":\"C:\\\\x\"}]}"), &cat));
    assert(!pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\",\"apps\":[{\"id\":\"a\",\"name\":\"abcdefghijklmnopqrstuvwxy\",\"icon\":\"calc\"}]}"), &cat));   // 25 字元
    // 壞的 UTF-8：\u00e9 會被 Mongoose 解成單一位元組 0xE9，不能轉給 UI
    assert(!pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\",\"apps\":[{\"id\":\"a\",\"name\":\"caf\\u00e9\",\"icon\":\"calc\"}]}"), &cat));
    assert(!pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\",\"apps\":[{\"id\":\"a\",\"name\":\"\xC0\x80\",\"icon\":\"calc\"}]}"), &cat));   // 過長編碼
    assert(!pc_parse_catalog(mg_str("{\"type\":\"launcher.catalog\",\"apps\":[{\"id\":\"a\",\"name\":\"\xE4\xBD\",\"icon\":\"calc\"}]}"), &cat));   // 截斷
    {   // 最大的合法清單（24 個、32 字元 id 與圖示、24 個中文字名稱）重組後要放得進 5000 bytes
        char big[5000] = "{\"type\":\"launcher.catalog\",\"apps\":[", back[5000];
        for (int i = 0; i < 24; i++) {
            char one[300], id[40];
            snprintf(id, sizeof(id), "a%031d", i);
            snprintf(one, sizeof(one), "%s{\"id\":\"%s\",\"name\":\"一二三四五六七八九十一二三四五六七八九十一二三四\",\"icon\":\"%s\"}", i ? "," : "", id, id);
            strcat(big, one);
        }
        strcat(big, "]}");
        assert(strlen(big) <= 4096 && pc_parse_catalog(mg_str(big), &cat) && cat.count == 24);
        assert(pc_catalog_json(&cat, back, sizeof(back)));
    }
    {   // 超過 24 個
        char big[3000] = "{\"type\":\"launcher.catalog\",\"apps\":[";
        for (int i = 0; i < 25; i++) {
            char one[80];
            snprintf(one, sizeof(one), "%s{\"id\":\"a%d\",\"name\":\"x\",\"icon\":\"calc\"}", i ? "," : "", i);
            strcat(big, one);
        }
        strcat(big, "]}");
        assert(!pc_parse_catalog(mg_str(big), &cat));
    }

    // app.launch.result
    assert(pc_launch_result_json(mg_str("{\"type\":\"app.launch.result\",\"id\":\"calc\",\"ok\":true}"), out, sizeof(out)) &&
           !strcmp(out, "{\"type\":\"app.launch.result\",\"id\":\"calc\",\"ok\":true}"));
    assert(pc_launch_result_json(mg_str("{\"type\":\"app.launch.result\",\"id\":\"calc\",\"ok\":false,\"error\":\"not_found\"}"), out, sizeof(out)) &&
           strstr(out, "\"error\":\"not_found\""));
    assert(!pc_launch_result_json(mg_str("{\"type\":\"app.launch.result\",\"id\":\"calc\",\"ok\":false,\"error\":\"boom\"}"), out, sizeof(out)));
    assert(!pc_launch_result_json(mg_str("{\"type\":\"app.launch.result\",\"id\":\"C:\\\\\",\"ok\":true}"), out, sizeof(out)));
    assert(!pc_launch_result_json(mg_str("{\"type\":\"app.launch.result\",\"id\":\"calc\"}"), out, sizeof(out)));

    // info：桌面端的電腦資訊 → pc.info
    pc_info info;
    char ij[2400];
    assert(pc_parse_info(mg_str("{\"type\":\"info\",\"name\":\"PC\",\"cpu\":\"AMD \\\"X\\\"\",\"gpu\":\"\",\"os\":\"Windows 11 Pro 23H2\"}"), &info));
    assert(pc_info_json(&info, ij, sizeof(ij)));
    assert(strcmp(ij, "{\"type\":\"pc.info\",\"name\":\"PC\",\"cpu\":\"AMD \\\"X\\\"\",\"gpu\":\"\",\"os\":\"Windows 11 Pro 23H2\"}") == 0);
    assert(pc_info_json(&info, ij, 20) == 0);                                                              // buffer too small
    assert(!pc_parse_info(mg_str("{\"type\":\"info\",\"name\":\"PC\",\"cpu\":\"c\",\"gpu\":\"g\"}"), &info));            // os missing
    assert(!pc_parse_info(mg_str("{\"type\":\"info\",\"name\":\"PC\",\"cpu\":\"c\",\"gpu\":\"g\",\"os\":\"o\",\"x\":1}"), &info));   // extra field
    assert(!pc_parse_info(mg_str("{\"type\":\"info\",\"name\":1,\"cpu\":\"c\",\"gpu\":\"g\",\"os\":\"o\"}"), &info));      // not a string
    assert(!pc_parse_info(mg_str("{\"type\":\"info\",\"name\":\"a\nb\",\"cpu\":\"c\",\"gpu\":\"g\",\"os\":\"o\"}"), &info));  // control character
    assert(!pc_parse_info(mg_str("{\"type\":\"info\",\"name\":\"12345678901234567890123456789012345678901234567890123456789012345\","
                                 "\"cpu\":\"c\",\"gpu\":\"g\",\"os\":\"o\"}"), &info));                                // name: 65 characters
    puts("pc_ctl ok");
    return 0;
}
