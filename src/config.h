// Settings store (plan.md §2 principle 3). Flat dotted keys, typed, validated,
// persisted atomically to a JSON file (default /etc/riserbot/config.json, mode 0600).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "mongoose.h"

// Load defaults, then overlay the file if present. Unknown/invalid entries in the file are ignored.
void config_init(const char *path);
// Restore defaults (keeps the secret) and save.
void config_reset(void);

// Validate and apply a `values` JSON object (the config.set payload) atomically:
// if any key/value is invalid nothing changes. On success writes the JSON object of the
// accepted non-secret entries into `out` (what config.changed carries) and saves.
// Returns false on bad args (out untouched, nothing changed).
bool config_set(struct mg_str values, char *out, size_t outlen);

// JSON object with all values. The secret is replaced by its flag (weather.apiKeySet).
// Returns the length, or 0 if outlen is too small.
size_t config_snapshot(char *out, size_t outlen);

long config_get_int(const char *key, long dflt);
bool config_get_bool(const char *key, bool dflt);
// Copies into dst; returns false for unknown keys.
bool config_get_str(const char *key, char *dst, size_t dstlen);
