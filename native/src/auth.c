/* Who may install or remove plugins: an administrator account (uid 0) of the Creator,
   with its SSH password, checked against /etc/shadow. Nothing is stored or logged. */
#define _GNU_SOURCE
#include "api.h"
#include <arpa/inet.h>
#include <crypt.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include <sys/stat.h>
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

/* ---- other networks that may use this server, besides the one the printer is on: a VPN, another VLAN. One "address/bits" per line in
   api-server-networks.txt, set in the Dashboard with the password. Read when a request comes from elsewhere: no restart needed. */
#define NETS_MAX 16
typedef struct { uint32_t ip; int bits; } network;

static void nets_path(char *out, size_t cap) {
    const char *b = getenv("OC_API_BASE_DIR");
    snprintf(out, cap, "%s/api-server-networks.txt", b && *b ? b : "/usr/data/opencreator");
}
static uint32_t mask_of(int bits) { return bits ? 0xffffffffu << (32 - bits) : 0; }
static int inside(uint32_t ip, int bits, uint32_t net, int net_bits) { return bits >= net_bits && (ip & mask_of(net_bits)) == net; }

/* NULL if right. Private networks and 100.64.0.0/10 (Tailscale) whole; of the others, at most 256 addresses */
static const char *parse_net(const char *s, network *out) {
    char ip[32]; const char *slash = strchr(s, '/'); size_t n = slash ? (size_t)(slash - s) : strlen(s); struct in_addr a; char *end; long bits = 32;
    if (!n || n >= sizeof(ip)) return "is not an IPv4 network like 10.8.0.0/24";
    memcpy(ip, s, n); ip[n] = 0;
    if (inet_pton(AF_INET, ip, &a) != 1) return "is not an IPv4 network like 10.8.0.0/24";
    if (slash) { bits = strtol(slash + 1, &end, 10); if (slash[1] < '0' || slash[1] > '9' || *end || bits < 0 || bits > 32) return "is not an IPv4 network like 10.8.0.0/24"; }
    out->bits = (int)bits; out->ip = ntohl(a.s_addr) & mask_of((int)bits);
    if (inside(out->ip, (int)bits, 0x0a000000u, 8) || inside(out->ip, (int)bits, 0xac100000u, 12) || inside(out->ip, (int)bits, 0xc0a80000u, 16) ||
        inside(out->ip, (int)bits, 0x64400000u, 10)) return NULL;
    return bits >= 24 && (out->ip >> 24) != 0 && (out->ip >> 24) != 127 && (out->ip >> 28) < 0xe ? NULL : "is too wide: that would open the printer to the Internet";
}
static int read_nets(network *nets) {
    char path[512], line[64]; int n = 0; FILE *f;
    nets_path(path, sizeof(path));
    if (!(f = fopen(path, "r"))) return 0;
    while (n < NETS_MAX && fgets(line, sizeof(line), f)) { line[strcspn(line, " \t\r\n#")] = 0; if (*line && !parse_net(line, &nets[n])) n++; }
    fclose(f); return n;
}
static size_t show_net(const network *net, char *out, size_t cap) {
    return (size_t)snprintf(out, cap, "%u.%u.%u.%u/%d", net->ip >> 24, net->ip >> 16 & 255, net->ip >> 8 & 255, net->ip & 255, net->bits);
}
int oc_network_allowed(const char *address) {
    network nets[NETS_MAX]; struct in_addr a; int i, n;
    if (inet_pton(AF_INET, address, &a) != 1) return 0;
    for (i = 0, n = read_nets(nets); i < n; i++) if ((ntohl(a.s_addr) & mask_of(nets[i].bits)) == nets[i].ip) return 1;
    return 0;
}
/* {"networks":[...],"you":"address of who asks"} */
int oc_networks_get(const char *peer, char **json, size_t *len) {
    network nets[NETS_MAX]; char one[32]; int i, n = read_nets(nets); size_t cap = 128 + NETS_MAX * 24, used; char *out = malloc(cap);
    if (!out) return -1;
    used = (size_t)snprintf(out, cap, "{\"success\":true,\"you\":\"%s\",\"networks\":[", peer);
    for (i = 0; i < n; i++) { show_net(&nets[i], one, sizeof(one)); used += (size_t)snprintf(out + used, cap - used, "%s\"%s\"", i ? "," : "", one); }
    used += (size_t)snprintf(out + used, cap - used, "]}");
    *json = out; *len = used; return 0;
}
/* body: user, password, networks ("a/b c/d": all of them, "" for none) */
int oc_networks_set(const char *body, const char *peer, char **json, size_t *len, int *status) {
    char user[80] = "", password[256] = "", text[1024] = "", path[512], tmp[540], one[32], why[160] = "", *save = NULL, *p; const char *error; network nets[NETS_MAX]; int n = 0, i; FILE *f;
    oc_job_field(body, "user", user, sizeof(user)); oc_job_field(body, "password", password, sizeof(password));
    error = !*password ? "Password required" : oc_check_login(user, password);
    memset(password, 0, sizeof(password));
    *status = 403;
    if (!error) {
        *status = 400;
        if (oc_job_field(body, "networks", text, sizeof(text))) error = "The list of networks is missing or too long";
        for (p = error ? NULL : strtok_r(text, " ,;\t\r\n", &save); p && !error; p = strtok_r(NULL, " ,;\t\r\n", &save)) {
            char *c; const char *bad;
            if (n == NETS_MAX) { error = "At most 16 networks"; break; }
            if ((bad = parse_net(p, &nets[n]))) { for (c = p; *c; c++) if (!strchr("0123456789abcdefABCDEF.:/", *c)) *c = '?'; snprintf(why, sizeof(why), "%.40s %s", p, bad); error = why; break; }
            for (i = 0; i < n && (nets[i].ip != nets[n].ip || nets[i].bits != nets[n].bits); i++) {}
            if (i == n) n++;
        }
    }
    if (!error) {
        nets_path(path, sizeof(path)); snprintf(tmp, sizeof(tmp), "%s.tmp", path);
        if (!(f = fopen(tmp, "w"))) error = "Unable to save";
        else {
            for (i = 0; i < n; i++) { show_net(&nets[i], one, sizeof(one)); fprintf(f, "%s\n", one); }
            i = ferror(f) || fflush(f) || fsync(fileno(f)); if (fclose(f)) i = 1;
            if (i || chmod(tmp, 0600) || rename(tmp, path)) { unlink(tmp); error = "Unable to save"; }
        }
        if (error) *status = 500;
    }
    if (!error) { *status = 200; return oc_networks_get(peer, json, len); }
    if (!(*json = malloc(400))) return -1;
    *len = (size_t)snprintf(*json, 400, "{\"success\":false,\"error\":\"%s\"}", error); return 0;
}
