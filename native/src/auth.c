/* Who may install or remove plugins: an administrator account (uid 0) of the Creator,
   with its SSH password, checked against /etc/shadow. Nothing is stored or logged. */
#define _GNU_SOURCE
#include "api.h"
#include <crypt.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_FAILURES 5 /* a minute, all clients */

#ifdef OC_API_TESTING
static const char *file_of(const char *name, const char *def) { const char *p = getenv(name); return p && *p ? p : def; }
#else
#define file_of(name, def) (def)
#endif

/* field n (from 0) of the user's line in a passwd-like file; -1 if there is none */
static int account_field(const char *path, const char *user, int n, char *out, size_t cap) {
    char line[1024]; size_t z = strlen(user); int rc = -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    while (rc && fgets(line, sizeof(line), f)) {
        char *p = line; int i = n;
        if (strncmp(line, user, z) || line[z] != ':') continue;
        while (i-- > 0 && p) { p = strchr(p, ':'); if (p) p++; }
        if (!p) break;
        p[strcspn(p, ":\r\n")] = 0;
        if (snprintf(out, cap, "%s", p) >= (int)cap) break;
        rc = 0;
    }
    memset(line, 0, sizeof(line));
    fclose(f);
    return rc;
}

static int same(const char *a, const char *b) {
    size_t n = strlen(a), i; unsigned char d = 0;
    if (n != strlen(b)) return 0;
    for (i = 0; i < n; i++) d |= (unsigned char)(a[i] ^ b[i]);
    return !d;
}

/* 0 wrong, 1 right, -1 right but not an administrator */
static int password_ok(const char *user, const char *password) {
    const char *passwd = file_of("OC_API_PASSWD_FILE", "/etc/passwd"), *shadow = file_of("OC_API_SHADOW_FILE", "/etc/shadow");
    char uid[32], shell[256], hash[512]; struct crypt_data *cd; char *r; int ok = 0;
    if (!*user || strlen(user) > 64 || strpbrk(user, ":\r\n") || !*password) return 0;
    if (account_field(passwd, user, 2, uid, sizeof(uid))) return 0;
    if (!account_field(passwd, user, 6, shell, sizeof(shell)) && (strstr(shell, "nologin") || strstr(shell, "/false"))) return 0;
    if (account_field(shadow, user, 1, hash, sizeof(hash)) && account_field(passwd, user, 1, hash, sizeof(hash))) return 0;
    if (!hash[0] || strchr("!*x", hash[0])) return 0;
    if (!(cd = calloc(1, sizeof(*cd)))) return 0;
    r = crypt_r(password, hash, cd);
    ok = r && r[0] != '*' && same(r, hash);
    memset(cd, 0, sizeof(*cd)); free(cd);
    memset(hash, 0, sizeof(hash));
    return ok && strcmp(uid, "0") ? -1 : ok;
}

/* NULL when it is right, else what to answer */
const char *oc_check_login(const char *user, const char *password) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    static time_t failed[MAX_FAILURES]; static int next;
    const char *error = NULL; int ok; struct timespec now, second = {1, 0};
    pthread_mutex_lock(&mu); /* one try at a time */
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (failed[next] && now.tv_sec + 1 - failed[next] < 60) error = "Too many wrong passwords: wait one minute";
    else if ((ok = password_ok(user, password)) < 0) error = "This user is not an administrator of the Creator (uid 0): use another one";
    else if (!ok) {
        failed[next] = now.tv_sec + 1; next = (next + 1) % MAX_FAILURES;
        nanosleep(&second, NULL);
        error = "Wrong user or password";
    }
    pthread_mutex_unlock(&mu);
    return error;
}
