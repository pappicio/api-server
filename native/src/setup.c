/* POST /api/oc-setup: scripts/oc_setup.py answers. The SBC asks there to install or update a plugin on this machine,
   signed with the key of "oc-plugin link": no SSH, no password. Without a link nothing is even started. */
#define _GNU_SOURCE
#include "api.h"
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ANSWER_MAX (256 * 1024)
#define SECONDS 40

static const char *setting(const char *name, const char *def) { const char *p = getenv(name); return p && *p ? p : def; }

static long now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long)t.tv_sec; }

int oc_setup_request(const char *body, char **json, size_t *len) {
    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;
    const char *plugins = setting("OC_API_PLUGIN_DIR", "/usr/data/opencreator/plugins");
    const char *python = setting("OC_API_PYTHON", "/usr/data/python-hf/bin/python3");
    char script[600], link[600], *out; size_t n = 0, z = strlen(body), off = 0; struct stat st; int s[2], status = 0; pid_t pid;
    long end = now() + SECONDS;
    snprintf(link, sizeof(link), "%s/.link.json", plugins);
    snprintf(script, sizeof(script), "%s/api-server/scripts/oc_setup.py", plugins);
    if (stat(link, &st)) { *json = strdup("{\"error\":\"the two machines are not linked (oc-plugin link)\"}"); *len = *json ? strlen(*json) : 0; return *json ? 0 : -1; }
    if (!(out = malloc(ANSWER_MAX + 1))) return -1;
    pthread_mutex_lock(&one); /* one Python at a time */
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s)) { pthread_mutex_unlock(&one); free(out); return -1; }
    pid = fork();
    if (pid == 0) {
        dup2(s[1], 0); dup2(s[1], 1);
        signal(SIGINT, SIG_DFL); signal(SIGTERM, SIG_DFL);
        for (int fd = 3; fd < 1024; fd++) close(fd);
        execl(python, python, "-I", script, "serve", (char *)NULL);
        _exit(127);
    }
    close(s[1]);
    if (pid > 0) {
        while (off < z) { ssize_t k = send(s[0], body + off, z - off, MSG_NOSIGNAL); if (k < 0 && errno == EINTR) continue; if (k <= 0) break; off += (size_t)k; }
        shutdown(s[0], SHUT_WR);
        while (n < ANSWER_MAX) {
            struct pollfd p = {s[0], POLLIN, 0}; long left = end - now(); int r; ssize_t k;
            if (left <= 0) { kill(pid, SIGKILL); break; }
            r = poll(&p, 1, (int)left * 1000);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) { kill(pid, SIGKILL); break; }
            k = read(s[0], out + n, ANSWER_MAX - n);
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) break;
            n += (size_t)k;
        }
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
    close(s[0]);
    pthread_mutex_unlock(&one);
    if (pid < 0 || !n || !WIFEXITED(status) || WEXITSTATUS(status)) { free(out); return -1; }
    out[n] = 0; *json = out; *len = n; return 0;
}
