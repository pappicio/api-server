/* bridge.c: canale generico SBC <-> Creator
 *
 *  Bacheca (data):  <bridge>/data/<chiave>   chiave = [a-z0-9_-]{1,32}, valore <= 4 KB
 *    POST   /api/data/<chiave>   body = valore (scrittura atomica)
 *    GET    /api/data/<chiave>   {"key","value","age_s"}
 *    DELETE /api/data/<chiave>
 *    GET    /api/data            elenco chiavi con eta'
 *
 *  Comandi (cmd):   <bridge>/cmd/<nome>   script eseguibile, NON scrivibile da group/other
 *    POST   /api/cmd/<nome>      body -> stdin, header X-OC-Timeout (s, 1..120, default 30)
 *                                {"success","rc","timeout","stdout","stderr"}
 *    GET    /api/cmd             elenco comandi disponibili
 *
 *  <bridge> = $OC_API_BRIDGE_DIR oppure /usr/data/opencreator/bridge
 */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "api.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DATA_MAX 4096
#define OUT_MAX 16384

static const char *bridge_dir(void) {
    const char *p = getenv("OC_API_BRIDGE_DIR");
    return p && *p ? p : "/usr/data/opencreator/bridge";
}

int oc_bridge_valid_name(const char *k) {
    size_t n = 0;
    if (!k || !*k) return 0;
    for (; k[n]; n++) {
        char c = k[n];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
        if (n >= 32) return 0;
    }
    return 1;
}

static int sub_dir(const char *sub, char *out, size_t cap) {
    char base[512];
    if (snprintf(base, sizeof(base), "%s", bridge_dir()) >= (int)sizeof(base)) return -1;
    (void)mkdir(base, 0755);
    if (snprintf(out, cap, "%s/%s", base, sub) >= (int)cap) return -1;
    if (mkdir(out, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

/* buffer JSON dinamico */
typedef struct { char *p; size_t n, cap; int err; } jbuf;
static void jb_put(jbuf *b, const char *s, size_t n) {
    if (b->err) return;
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 256;
        while (b->n + n + 1 > c) c *= 2;
        char *q = realloc(b->p, c);
        if (!q) { b->err = 1; return; }
        b->p = q; b->cap = c;
    }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void jb_str(jbuf *b, const char *s) { jb_put(b, s, strlen(s)); }
static void jb_fmt(jbuf *b, const char *fmt, long v) { char t[64]; int k = snprintf(t, sizeof(t), fmt, v); if (k > 0) jb_put(b, t, (size_t)k); }
static void jb_esc(jbuf *b, const char *s, size_t n) {
    jb_put(b, "\"", 1);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        char t[8];
        switch (c) {
        case '"': jb_put(b, "\\\"", 2); break;
        case '\\': jb_put(b, "\\\\", 2); break;
        case '\n': jb_put(b, "\\n", 2); break;
        case '\r': jb_put(b, "\\r", 2); break;
        case '\t': jb_put(b, "\\t", 2); break;
        default:
            if (c < 0x20) { snprintf(t, sizeof(t), "\\u%04x", c); jb_put(b, t, 6); }
            else jb_put(b, (const char *)&c, 1);
        }
    }
    jb_put(b, "\"", 1);
}
static int jb_done(jbuf *b, char **json, size_t *len) {
    if (b->err || !b->p) { free(b->p); return -1; }
    *json = b->p; *len = b->n; return 0;
}
static int simple(char **json, size_t *len, int *status, int code, const char *msg) {
    jbuf b = {0};
    *status = code;
    if (code == 200) jb_str(&b, "{\"success\":true}");
    else { jb_str(&b, "{\"success\":false,\"error\":"); jb_esc(&b, msg, strlen(msg)); jb_str(&b, "}"); }
    return jb_done(&b, json, len);
}

/* ------------------------------------------------------------ data */

/* Valori brevi (<= 64 byte, cioe' i numeri per Klipper): scrittura NELLO STESSO file.
 * temperature_host di Klipper apre il file una volta e lo rilegge col seek: con
 * tmp+rename resterebbe sul file vecchio. Il contenuto e' riempito di spazi fino
 * alla lunghezza attuale, cosi' il file non si accorcia mai e chi legge non vede
 * mai un file vuoto o meta' vecchio e meta' nuovo (float() ignora gli spazi).
 * Valori lunghi: tmp + rename atomico come prima. */
#define INPLACE_MAX 64
static int write_inplace(const char *path, const char *body, size_t n) {
    char buf[INPLACE_MAX + 2];
    struct stat st;
    int fd = open(path, O_RDWR | O_CREAT, 0644);
    if (fd < 0) return -1;
    if (fstat(fd, &st) || st.st_size > INPLACE_MAX + 1) { close(fd); return 1; } /* troppo grande: rename */
    size_t want = n + 1, size = (size_t)st.st_size > want ? (size_t)st.st_size : want;
    memcpy(buf, body, n);
    memset(buf + n, ' ', size - want);
    buf[size - 1] = '\n';
    ssize_t w = pwrite(fd, buf, size, 0);
    close(fd);
    return w == (ssize_t)size ? 0 : -1;
}

int oc_bridge_data_put(const char *key, const char *body, size_t n, char **json, size_t *len, int *status) {
    char dir[600], path[900], tmp[940];
    if (!oc_bridge_valid_name(key)) return simple(json, len, status, 400, "Invalid key");
    if (n > DATA_MAX) return simple(json, len, status, 413, "Value too large");
    if (sub_dir("data", dir, sizeof(dir))) return simple(json, len, status, 500, "Bridge dir unavailable");
    snprintf(path, sizeof(path), "%s/%s", dir, key);
    while (n > 0 && (body[n - 1] == '\n' || body[n - 1] == '\r')) n--;
    int rc = n <= INPLACE_MAX ? write_inplace(path, body, n) : 1;
    if (rc < 0) return simple(json, len, status, 500, "Write failed");
    if (rc > 0) {
        snprintf(tmp, sizeof(tmp), "%s.tmp%ld", path, (long)getpid());
        int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) return simple(json, len, status, 500, "Write failed");
        size_t off = 0;
        while (off < n) { ssize_t w = write(fd, body + off, n - off); if (w <= 0) { close(fd); unlink(tmp); return simple(json, len, status, 500, "Write failed"); } off += (size_t)w; }
        (void)!write(fd, "\n", 1);
        if (close(fd) || rename(tmp, path)) { unlink(tmp); return simple(json, len, status, 500, "Write failed"); }
    }
    jbuf b = {0};
    *status = 200;
    jb_str(&b, "{\"success\":true,\"key\":"); jb_esc(&b, key, strlen(key));
    jb_fmt(&b, ",\"bytes\":%ld}", (long)n);
    return jb_done(&b, json, len);
}

/* scorciatoia per chi scrive valori dal codice C (es. /api/pitemp) */
int oc_bridge_data_write(const char *key, const char *value) {
    char *j = NULL; size_t l = 0; int st = 0;
    int rc = oc_bridge_data_put(key, value, strlen(value), &j, &l, &st);
    free(j);
    return (rc == 0 && st == 200) ? 0 : -1;
}

int oc_bridge_data_get(const char *key, char **json, size_t *len, int *status) {
    char dir[600], path[900], buf[DATA_MAX + 2];
    struct stat st;
    if (!oc_bridge_valid_name(key)) return simple(json, len, status, 400, "Invalid key");
    if (sub_dir("data", dir, sizeof(dir))) return simple(json, len, status, 500, "Bridge dir unavailable");
    snprintf(path, sizeof(path), "%s/%s", dir, key);
    int fd = open(path, O_RDONLY);
    if (fd < 0 || fstat(fd, &st)) { if (fd >= 0) close(fd); return simple(json, len, status, 404, "Key not found"); }
    ssize_t n = read(fd, buf, DATA_MAX + 1);
    close(fd);
    if (n < 0) return simple(json, len, status, 500, "Read failed");
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) n--;
    jbuf b = {0};
    *status = 200;
    jb_str(&b, "{\"key\":"); jb_esc(&b, key, strlen(key));
    jb_str(&b, ",\"value\":"); jb_esc(&b, buf, (size_t)n);
    jb_fmt(&b, ",\"age_s\":%ld}", (long)(time(NULL) - st.st_mtime));
    return jb_done(&b, json, len);
}

int oc_bridge_data_delete(const char *key, char **json, size_t *len, int *status) {
    char dir[600], path[900];
    if (!oc_bridge_valid_name(key)) return simple(json, len, status, 400, "Invalid key");
    if (sub_dir("data", dir, sizeof(dir))) return simple(json, len, status, 500, "Bridge dir unavailable");
    snprintf(path, sizeof(path), "%s/%s", dir, key);
    if (unlink(path) && errno != ENOENT) return simple(json, len, status, 500, "Delete failed");
    return simple(json, len, status, 200, NULL);
}

static int list_dir(const char *sub, int want_exec, char **json, size_t *len, int *status) {
    char dir[600], path[900];
    struct stat st; DIR *d; struct dirent *e; int first = 1;
    if (sub_dir(sub, dir, sizeof(dir))) return simple(json, len, status, 500, "Bridge dir unavailable");
    d = opendir(dir);
    if (!d) return simple(json, len, status, 500, "Bridge dir unavailable");
    jbuf b = {0};
    *status = 200;
    jb_str(&b, want_exec ? "{\"commands\":[" : "{\"keys\":[");
    while ((e = readdir(d))) {
        if (!oc_bridge_valid_name(e->d_name)) continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (lstat(path, &st) || !S_ISREG(st.st_mode)) continue;
        if (want_exec && (!(st.st_mode & S_IXUSR) || (st.st_mode & (S_IWGRP | S_IWOTH)))) continue;
        if (!first) jb_str(&b, ",");
        first = 0;
        if (want_exec) jb_esc(&b, e->d_name, strlen(e->d_name));
        else { jb_str(&b, "{\"key\":"); jb_esc(&b, e->d_name, strlen(e->d_name)); jb_fmt(&b, ",\"age_s\":%ld}", (long)(time(NULL) - st.st_mtime)); }
    }
    closedir(d);
    jb_str(&b, "]}");
    return jb_done(&b, json, len);
}
int oc_bridge_data_list(char **json, size_t *len, int *status) { return list_dir("data", 0, json, len, status); }
int oc_bridge_cmd_list(char **json, size_t *len, int *status) { return list_dir("cmd", 1, json, len, status); }

/* ------------------------------------------------------------ cmd */

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + t.tv_nsec / 1e9; }

int oc_bridge_cmd_run(const char *name, const char *body, size_t n, int timeout_s, const char *peer, char **json, size_t *len, int *status) {
    char dir[600], path[900];
    struct stat st;
    int in[2] = {-1, -1}, out[2] = {-1, -1}, err[2] = {-1, -1};
    if (!oc_bridge_valid_name(name)) return simple(json, len, status, 400, "Invalid command name");
    if (sub_dir("cmd", dir, sizeof(dir))) return simple(json, len, status, 500, "Bridge dir unavailable");
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (lstat(path, &st) || !S_ISREG(st.st_mode) || !(st.st_mode & S_IXUSR))
        return simple(json, len, status, 404, "Command not found");
    if (st.st_mode & (S_IWGRP | S_IWOTH))
        return simple(json, len, status, 403, "Command is writable by group/others");
    if (timeout_s < 1) timeout_s = 30;
    if (timeout_s > 120) timeout_s = 120;
    if (pipe(in) || pipe(out) || pipe(err)) goto fail_pipes;

    pid_t pid = fork();
    if (pid < 0) goto fail_pipes;
    if (pid == 0) {
        dup2(in[0], 0); dup2(out[1], 1); dup2(err[1], 2);
        close(in[0]); close(in[1]); close(out[0]); close(out[1]); close(err[0]); close(err[1]);
        setpgid(0, 0);
        setenv("OC_BRIDGE_PEER", peer ? peer : "", 1);
        setenv("OC_BRIDGE_DIR", bridge_dir(), 1);
        execl(path, name, (char *)NULL);
        _exit(127);
    }
    close(in[0]); close(out[1]); close(err[1]);
    signal(SIGPIPE, SIG_IGN);
    if (n) { size_t off = 0; while (off < n) { ssize_t w = write(in[1], body + off, n - off); if (w <= 0) break; off += (size_t)w; } }
    close(in[1]);

    char *obuf = malloc(OUT_MAX + 1), *ebuf = malloc(OUT_MAX + 1);
    size_t on = 0, en = 0; int timed_out = 0, wst = 0;
    double deadline = now_s() + timeout_s;
    struct pollfd p[2] = {{out[0], POLLIN, 0}, {err[0], POLLIN, 0}};
    int open_fds = 2;
    while (open_fds > 0 && obuf && ebuf) {
        int ms = (int)((deadline - now_s()) * 1000);
        if (ms <= 0) { timed_out = 1; break; }
        if (poll(p, 2, ms) < 0) { if (errno == EINTR) continue; break; }
        for (int i = 0; i < 2; i++) {
            if (p[i].fd < 0 || !(p[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            char tmp[1024]; ssize_t r = read(p[i].fd, tmp, sizeof(tmp));
            if (r <= 0) { close(p[i].fd); p[i].fd = -1; open_fds--; continue; }
            char *dst = i ? ebuf : obuf; size_t *dn = i ? &en : &on;
            size_t room = OUT_MAX - *dn, take = (size_t)r < room ? (size_t)r : room;
            memcpy(dst + *dn, tmp, take); *dn += take;
        }
    }
    if (timed_out) { kill(-pid, SIGKILL); kill(pid, SIGKILL); }
    for (int i = 0; i < 2; i++) if (p[i].fd >= 0) close(p[i].fd);
    while (waitpid(pid, &wst, 0) < 0 && errno == EINTR) {}
    int rc = timed_out ? -1 : (WIFEXITED(wst) ? WEXITSTATUS(wst) : 128 + (WIFSIGNALED(wst) ? WTERMSIG(wst) : 0));

    jbuf b = {0};
    *status = 200;
    jb_str(&b, rc == 0 ? "{\"success\":true" : "{\"success\":false");
    jb_fmt(&b, ",\"rc\":%ld", (long)rc);
    jb_str(&b, timed_out ? ",\"timeout\":true" : ",\"timeout\":false");
    jb_str(&b, ",\"stdout\":"); jb_esc(&b, obuf ? obuf : "", obuf ? on : 0);
    jb_str(&b, ",\"stderr\":"); jb_esc(&b, ebuf ? ebuf : "", ebuf ? en : 0);
    jb_str(&b, "}");
    free(obuf); free(ebuf);
    return jb_done(&b, json, len);

fail_pipes:
    for (int i = 0; i < 2; i++) { if (in[i] >= 0) close(in[i]); if (out[i] >= 0) close(out[i]); if (err[i] >= 0) close(err[i]); }
    return simple(json, len, status, 500, "Unable to start command");
}
