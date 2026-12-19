// rblog：寫到按日期分檔的 log（<dir>/<stream>-YYYY-MM-DD.log），並提供機密欄位遮罩。
//   rblog_init       記住目錄（NULL/空字串 = /data/log）；建不起來或不能寫就退回 /var/log，永不失敗
//   rblog_write      附加一行到 <stream> 今天的檔；單檔上限 20 MiB，超過只留一行 [log truncated: ...]
//   rblog_mask       複製 JSON 並把「key 含 token/password/psk/secret/apikey」的字串值換成 "***"
//   rblog_set_clock / rblog_set_cap  測試用
#pragma once
#include <stddef.h>
#include <time.h>

void rblog_init(const char *dir);
int rblog_write(const char *stream, const char *line);  // 0 = written (or dropped by the cap), -1 = could not open the file
size_t rblog_mask(const char *in, char *out, size_t cap);
void rblog_set_clock(time_t (*fn)(void));
void rblog_set_cap(size_t bytes);
