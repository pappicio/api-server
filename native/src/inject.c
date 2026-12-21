/* Mainsail and Fluidd integration: puts integration/opencreator-inject.js next to each web UI's
 * index.html and a <script> for it in index.html. A web UI update replaces both, so this runs at
 * start and then every 30 s, and only writes when something is missing or out of date. */
#define _POSIX_C_SOURCE 200809L
#include "api.h"
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define INJECT_NAME "opencreator-inject.js"
#define INJECT_MARK "<!-- opencreator-inject -->"
#define INJECT_TAG  INJECT_MARK "<script src=\"" INJECT_NAME "\" defer></script>"
#define FILE_MAX (4 * 1024 * 1024)

static const char *source_js(void) {
    const char *p = getenv("OC_API_INJECT_JS");
    return p && *p ? p : "/usr/data/opencreator/plugins/api-server/integration/" INJECT_NAME;
}
/* colon-separated web UI folders */
static const char *webui_dirs(void) {
    const char *p = getenv("OC_API_WEBUI_DIRS");
    return p && *p ? p : "/usr/data/mainsail:/usr/data/fluidd";
}

static char *read_all(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    char *buf; long n;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) < 0 || n > FILE_MAX || fseek(f, 0, SEEK_SET)) { fclose(f); return NULL; }
    buf = malloc((size_t)n + 1);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); buf = NULL; }
    fclose(f);
    if (buf) { buf[n] = 0; *len = (size_t)n; }
    return buf;
}

/* temp file + rename, same mode as the file it replaces (0644 for a new one) */
static int write_all(const char *path, const char *a, size_t an, const char *b, size_t bn, const char *c, size_t cn) {
    char tmp[600];
    struct stat st;
    mode_t mode = stat(path, &st) == 0 ? (st.st_mode & 0777) : 0644;
    int fd, ok;
    if (snprintf(tmp, sizeof(tmp), "%s.oc-tmp", path) >= (int)sizeof(tmp)) return -1;
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) return -1;
    ok = (!an || write(fd, a, an) == (ssize_t)an) && (!bn || write(fd, b, bn) == (ssize_t)bn) &&
         (!cn || write(fd, c, cn) == (ssize_t)cn);
    if (fchmod(fd, mode)) ok = 0;
    if (close(fd)) ok = 0;
    if (!ok || rename(tmp, path)) { unlink(tmp); return -1; }
    return 0;
}

static void inject_dir(const char *dir, const char *js, size_t jslen) {
    char index[512], target[512];
    char *html, *cur, *head;
    size_t hlen = 0, clen = 0;
    if (snprintf(index, sizeof(index), "%s/index.html", dir) >= (int)sizeof(index) ||
        snprintf(target, sizeof(target), "%s/" INJECT_NAME, dir) >= (int)sizeof(target)) return;
    html = read_all(index, &hlen);
    if (!html) return; /* this web UI isn't installed */
    cur = read_all(target, &clen);
    if (!cur || clen != jslen || memcmp(cur, js, jslen)) {
        if (write_all(target, js, jslen, NULL, 0, NULL, 0) == 0)
            printf("[API Server] %s: %s updated.\n", dir, INJECT_NAME);
    }
    free(cur);
    if (!strstr(html, INJECT_MARK) && (head = strstr(html, "</head>")) != NULL) {
        size_t pre = (size_t)(head - html);
        if (write_all(index, html, pre, INJECT_TAG, strlen(INJECT_TAG), head, hlen - pre) == 0)
            printf("[API Server] %s: OpenCreator integration added to index.html.\n", dir);
    }
    free(html);
}

void oc_inject_webuis(void) {
    size_t jslen = 0;
    char *js = read_all(source_js(), &jslen);
    char list[1024], *save = NULL, *d;
    if (!js) return;
    snprintf(list, sizeof(list), "%s", webui_dirs());
    for (d = strtok_r(list, ":", &save); d; d = strtok_r(NULL, ":", &save))
        if (*d) inject_dir(d, js, jslen);
    free(js);
    fflush(stdout);
}

static void *inject_loop(void *arg) {
    (void)arg;
    for (;;) { oc_inject_webuis(); sleep(30); }
    return NULL;
}

void oc_inject_start(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, inject_loop, NULL) == 0) pthread_detach(t);
}
