#include "rblog.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

#define DEFAULT_DIR "/data/log"
#define FALLBACK_DIR "/var/log"
#define DEFAULT_CAP ((size_t) 20 * 1024 * 1024)

static char g_dir[256] = DEFAULT_DIR;
static time_t (*g_clock)(void);
static size_t g_cap = DEFAULT_CAP;
static char g_truncated[400];  // the day file that already got its "truncated" marker

// ---- masking ----

static const char *const kSecretKeys[] = {"token", "password", "psk", "secret", "apikey"};

// key[0..n) contains one of kSecretKeys, ignoring case?
static int is_secret_key(const char *key, size_t n) {
    for (size_t k = 0; k < sizeof(kSecretKeys) / sizeof(kSecretKeys[0]); k++) {
        size_t m = strlen(kSecretKeys[k]);
        for (size_t i = 0; i + m <= n; i++) {
            size_t j = 0;
            while (j < m && tolower((unsigned char) key[i + j]) == kSecretKeys[k][j]) j++;
            if (j == m) return 1;
        }
    }
    return 0;
}

// p points just after an opening quote; returns the index of the closing quote (honoring \ escapes) or n if none.
static size_t string_end(const char *s, size_t i, size_t n) {
    while (i < n && s[i] != '"') i += (s[i] == '\\' && i + 1 < n) ? 2 : 1;
    return i;
}

size_t rblog_mask(const char *in, char *out, size_t cap) {
    if (cap == 0) return 0;
    size_t n = strlen(in), o = 0, i = 0;
#define PUT(ptr, len)                                   \
    do {                                                \
        size_t l_ = (len);                              \
        if (l_ > cap - 1 - o) l_ = cap - 1 - o;         \
        memcpy(out + o, (ptr), l_);                     \
        o += l_;                                        \
    } while (0)
    while (i < n) {
        if (in[i] != '"') {
            PUT(in + i, 1);
            i++;
            continue;
        }
        size_t kend = string_end(in, i + 1, n);  // a string: key or ordinary value
        if (kend >= n) {
            PUT(in + i, n - i);
            break;
        }
        size_t after = kend + 1;
        PUT(in + i, after - i);
        size_t j = after;
        while (j < n && isspace((unsigned char) in[j])) j++;
        if (j < n && in[j] == ':' && is_secret_key(in + i + 1, kend - i - 1)) {  // it was a key
            size_t v = j + 1;
            while (v < n && isspace((unsigned char) in[v])) v++;
            if (v < n && in[v] == '"') {
                size_t vend = string_end(in, v + 1, n);
                PUT(in + after, v - after);
                PUT("\"***\"", 5);
                i = (vend < n) ? vend + 1 : n;
                continue;
            }
        }
        i = after;
    }
#undef PUT
    out[o] = 0;
    return o;
}

// ---- files ----

void rblog_set_clock(time_t (*fn)(void)) { g_clock = fn; }
void rblog_set_cap(size_t bytes) { g_cap = bytes ? bytes : DEFAULT_CAP; }

static int writable_dir(const char *dir) {
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
        // parent may be missing; try one level up
        char parent[256];
        snprintf(parent, sizeof(parent), "%s", dir);
        char *slash = strrchr(parent, '/');
        if (slash && slash != parent) {
            *slash = 0;
            mkdir(parent, 0755);
            mkdir(dir, 0755);
        }
    }
    return access(dir, W_OK) == 0;
}

void rblog_init(const char *dir) {
    snprintf(g_dir, sizeof(g_dir), "%s", (dir && *dir) ? dir : DEFAULT_DIR);
    if (!writable_dir(g_dir)) {
        fprintf(stderr, "rblog: %s is not writable, using %s\n", g_dir, FALLBACK_DIR);
        snprintf(g_dir, sizeof(g_dir), "%s", FALLBACK_DIR);
    }
}

int rblog_write(const char *stream, const char *line) {
    time_t now = g_clock ? g_clock() : time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char path[400];
    snprintf(path, sizeof(path), "%s/%s-%04d-%02d-%02d.log", g_dir, stream, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0640);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) == 0) {
        size_t len = strlen(line) + 1;
        if (strcmp(g_truncated, path) == 0) {
            // already truncated for today: drop
        } else if ((size_t) st.st_size + len > g_cap) {
            static const char msg[] = "[log truncated: 20 MiB cap]\n";
            ssize_t r = write(fd, msg, sizeof(msg) - 1);
            (void) r;
            snprintf(g_truncated, sizeof(g_truncated), "%s", path);
        } else {
            struct iovec iov[2] = {{(void *) line, len - 1}, {(void *) "\n", 1}};
            ssize_t r = writev(fd, iov, 2);  // one syscall: the line and its newline stay together under O_APPEND
            (void) r;
        }
    }
    close(fd);
    return 0;
}
