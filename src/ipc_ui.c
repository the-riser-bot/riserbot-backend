#include "ipc_ui.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include "config.h"

#define MAX_LINE (64 * 1024)
#define PROTO 1
#define VERSION "0.1.0"

static struct mg_connection *g_client;  // current UI connection (or NULL)
static struct mg_connection *g_listener;
static ipc_hooks g_hooks;
static char g_path[sizeof(((struct sockaddr_un *) 0)->sun_path)];

// c->data[0]: 0 = waiting for hello, 1 = in snapshot, 2 = synced
enum { WAIT_HELLO, SNAPSHOT, SYNCED };

static void send_line(struct mg_connection *c, const char *json) {
    mg_send(c, json, strlen(json));
    mg_send(c, "\n", 1);
}

static void send_error(struct mg_connection *c, const char *code) {
    char buf[96];
    mg_snprintf(buf, sizeof(buf), "{\"type\":\"error\",\"code\":\"%s\"}", code);
    send_line(c, buf);
}

static void send_config_snapshot(struct mg_connection *c) {
    char buf[4096], line[4200];
    if (config_snapshot(buf, sizeof(buf)) == 0) return;
    mg_snprintf(line, sizeof(line), "{\"type\":\"config.snapshot\",\"values\":%s}", buf);
    send_line(c, line);
}

void ipc_ui_send(const char *json) {
    if (g_client && !g_client->is_closing && g_client->data[0] >= SNAPSHOT) send_line(g_client, json);
}

void ipc_ui_close(void) {
    if (g_client) g_client->is_closing = 1;
    if (g_listener) g_listener->is_closing = 1;
    if (g_path[0]) unlink(g_path);
}

static void on_hello(struct mg_connection *c, struct mg_str line) {
    char *client = mg_json_get_str(line, "$.client");
    long proto = mg_json_get_long(line, "$.proto", -1);
    bool ok = client && strcmp(client, "riserbot-ui") == 0;
    free(client);
    if (proto != PROTO) {
        send_error(c, "proto_mismatch");
        c->is_draining = 1;
    } else if (!ok) {
        send_error(c, "bad_args");
        c->is_draining = 1;
    } else {
        c->data[0] = SNAPSHOT;
        send_line(c, "{\"type\":\"hello.ack\",\"proto\":1,\"version\":\"" VERSION "\"}");
        send_config_snapshot(c);
        if (g_hooks.snapshot) g_hooks.snapshot();
        send_line(c, "{\"type\":\"sync.done\"}");
        c->data[0] = SYNCED;
    }
}

static void on_line(struct mg_connection *c, struct mg_str line) {
    int toklen = 0;
    if (mg_json_get(line, "$", &toklen) < 0 || line.buf[0] != '{') return send_error(c, "bad_json");
    char *type = mg_json_get_str(line, "$.type");
    if (!type) return send_error(c, "bad_type");

    if (strcmp(type, "hello") == 0) {
        if (c->data[0] == WAIT_HELLO) on_hello(c, line);  // repeated hello is ignored
    } else if (c->data[0] != SYNCED) {
        send_error(c, "not_ready");
    } else if (strcmp(type, "config.set") == 0) {
        char out[2048], msg[2200];
        struct mg_str values = mg_json_get_tok(line, "$.values");
        if (values.len > 0 && config_set(values, out, sizeof(out))) {
            mg_snprintf(msg, sizeof(msg), "{\"type\":\"config.changed\",\"values\":%s}", out);
            send_line(c, msg);
        } else {
            send_error(c, "bad_args");
        }
    } else if (strcmp(type, "config.reset") == 0) {
        config_reset();
        send_config_snapshot(c);
    } else if (!g_hooks.command || !g_hooks.command(type, line)) {
        send_error(c, "bad_type");
    }
    free(type);
}

static void on_read(struct mg_connection *c) {
    size_t start = 0;
    for (;;) {
        const char *nl = memchr(c->recv.buf + start, '\n', c->recv.len - start);
        if (nl == NULL) break;
        size_t len = (size_t) (nl - (const char *) (c->recv.buf + start));
        if (len > MAX_LINE) goto too_large;
        if (len > 0) on_line(c, mg_str_n((const char *) c->recv.buf + start, len));
        start += len + 1;
        if (c->is_draining || c->is_closing) break;
    }
    if (c->recv.len - start > MAX_LINE) goto too_large;  // no newline yet, already too long
    mg_iobuf_del(&c->recv, 0, start);
    return;
too_large:
    send_error(c, "too_large");
    c->recv.len = 0;
    c->is_draining = 1;
}

static void handler(struct mg_connection *c, int ev, void *ev_data) {
    (void) ev_data;
    if (!c->is_accepted) return;  // events of the listener itself
    if (ev == MG_EV_ACCEPT) {
        if (g_client) g_client->is_closing = 1;  // a new connection replaces the old one
        g_client = c;
        c->data[0] = WAIT_HELLO;
        MG_INFO(("ui connected"));
    } else if (ev == MG_EV_READ) {
        if (c != g_client) c->is_closing = 1;  // replaced while data was pending
        else on_read(c);
    } else if (ev == MG_EV_CLOSE) {
        if (c == g_client) g_client = NULL;
        MG_INFO(("ui disconnected"));
    }
}

bool ipc_ui_listen(struct mg_mgr *mgr, const char *path, const ipc_hooks *hooks) {
    struct sockaddr_un sa = {0};
    if (strlen(path) >= sizeof(sa.sun_path)) {
        MG_ERROR(("socket path too long: %s", path));
        return false;
    }
    g_hooks = *hooks;
    snprintf(g_path, sizeof(g_path), "%s", path);
    sa.sun_family = AF_UNIX;
    strcpy(sa.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        MG_ERROR(("socket: %s", strerror(errno)));
        return false;
    }
    unlink(path);  // stale socket from a previous run
    if (bind(fd, (struct sockaddr *) &sa, sizeof(sa)) != 0 || listen(fd, 1) != 0) {
        MG_ERROR(("cannot listen on %s: %s", path, strerror(errno)));
        close(fd);
        return false;
    }
    chmod(path, 0660);
    struct group *gr = getgrnam("riserbot");  // plan.md: group riserbot; absent on dev machines
    if (gr) (void) !chown(path, (uid_t) -1, gr->gr_gid);
    g_listener = mg_wrapfd(mgr, fd, handler, NULL);
    if (!g_listener) {
        close(fd);
        return false;
    }
    g_listener->is_listening = 1;
    MG_INFO(("ui socket %s", path));
    return true;
}
