// UI IPC server (plan.md §3.2): Unix socket + NDJSON, one client, snapshot on hello.
// The listening fd and the client fds live in Mongoose's event loop (mg_wrapfd).
#pragma once
#include <stdbool.h>
#include "mongoose.h"

typedef struct {
    // Handle a non-core command (e.g. pomodoro.*). Return false for an unknown type.
    bool (*command)(const char *type, struct mg_str msg);
    // Send the module snapshot messages (via ipc_ui_send) between config.snapshot and sync.done.
    void (*snapshot)(void);
} ipc_hooks;

// Returns false (and logs) if the socket cannot be created.
bool ipc_ui_listen(struct mg_mgr *mgr, const char *path, const ipc_hooks *hooks);
// Send one JSON object (no trailing newline) to the connected, synced UI. No client = dropped.
void ipc_ui_send(const char *json);
// Close the client and the listener and remove the socket file (shutdown).
void ipc_ui_close(void);
