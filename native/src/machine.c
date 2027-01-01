/* The page "Creator + SBC" on the touchscreen: how the two machines are, the switch between SoC and tunneled mode, and their
 * restart. happypage.c is the way there. The machines are looked at only while somebody asks. */
#define _GNU_SOURCE
#include "api.h"
#include "happypage.h"
#include "util.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define ASKED 8.0       /* s without questions: nobody is looking */
#define EVERY 3         /* s between two looks */

typedef struct {
    int known;          /* it answered */
    double cpu;         /* %, -1 unknown */
    double temp;        /* C, 0 unknown */
    long used, total;   /* MB */
    long up;            /* s */
    char ip[64];
} Machine;

static pthread_mutex_t M = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static Machine creator, sbc;
static int has_sbc, looked;     /* one is set; the first look is done */
static double asked_at = -99;
static char data_dir[600];

static double mono(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static const char *setting(const char *name, const char *def)
{
    const char *v = getenv(name);
    return v && *v ? v : def;
}

static const char *root(void) { return setting("OC_API_BASE_DIR", "/usr/data/opencreator"); }

/* ------------------------------------------------------------ the two machines */

static void look_here(Machine *m)
{
    static unsigned long long before_all, before_idle;
    unsigned long long v[8] = {0}, all = 0, idle;
    char line[200];
    long total = 0, available = 0;
    double up = 0, temp = 0;
    int k;
    FILE *f = fopen("/proc/stat", "r");
    memset(m, 0, sizeof(*m));
    m->known = 1;
    m->cpu = -1;
    if (f) {
        if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) >= 4) {
            for (k = 0; k < 8; k++) all += v[k];
            idle = v[3] + v[4];
            if (before_all && all > before_all) m->cpu = 100.0 * (1.0 - (double)(idle - before_idle) / (double)(all - before_all));
            before_all = all;
            before_idle = idle;
        }
        fclose(f);
    }
    if ((f = fopen("/proc/meminfo", "r"))) {
        while (fgets(line, sizeof(line), f)) {
            sscanf(line, "MemTotal: %ld", &total);
            sscanf(line, "MemAvailable: %ld", &available);
        }
        fclose(f);
    }
    m->total = total / 1024;
    m->used = (total - available) / 1024;
    if ((f = fopen("/proc/uptime", "r"))) {
        if (fscanf(f, "%lf", &up) == 1) m->up = (long)up;
        fclose(f);
    }
    if ((f = fopen(setting("OC_API_CPU_TEMP", "/sys/class/thermal/thermal_zone0/temp"), "r"))) {
        if (fscanf(f, "%lf", &temp) == 1) m->temp = temp > 1000 ? temp / 1000 : temp;
        fclose(f);
    }
    if (first_local_ipv4(m->ip, sizeof(m->ip)) != 0) m->ip[0] = '\0';
}

/* The Moonraker of the SBC: it is always on, in both modes. 0 ok */
static int sbc_url(char *ip, size_t isz, char *url, size_t sz, const char *path)
{
    char host[256];
    if (oc_get_remote_host(host, sizeof(host)) != 0 || oc_resolve_ipv4_host(host, ip, isz) != 0) return -1;
    snprintf(url, sz, "http://%s:%s%s", ip, setting("OC_SBC_MOONRAKER_PORT", "7125"), path);
    return 0;
}

static double number(const Json *obj, const char *key, double def)
{
    const Json *v = jget(obj, key);
    return v && v->t == J_INT ? (double)v->i : v && v->t == J_DBL ? v->d : def;
}

static int look_there(Machine *m)
{
    char url[400];
    HttpResp r;
    Json *j;
    const Json *got, *mem;
    memset(m, 0, sizeof(*m));
    m->cpu = -1;
    if (sbc_url(m->ip, sizeof(m->ip), url, sizeof(url), "/machine/proc_stats") != 0) {
        char host[256];
        m->ip[0] = '\0';
        return oc_get_remote_host(host, sizeof(host)) == 0;
    }
    if (http_request("GET", url, NULL, NULL, 0, 3, 256 * 1024, &r) != 0) return 1;
    j = json_parse(r.body, r.len, NULL, 0);
    http_resp_free(&r);
    got = jget(j, "result");
    if (got && got->t == J_OBJ) {
        m->known = 1;
        mem = jget(got, "system_memory");
        m->total = (long)(number(mem, "total", 0) / 1024);
        m->used = m->total - (long)(number(mem, "available", 0) / 1024);
        m->cpu = number(jget(got, "system_cpu_usage"), "cpu", -1);
        m->temp = number(got, "cpu_temp", 0);
        m->up = (long)number(got, "system_uptime", 0);
    }
    json_free(j);
    return 1;
}

static void *look_thread(void *arg)
{
    (void)arg;
    for (;;) {
        Machine a, b;
        int set;
        pthread_mutex_lock(&M);
        while (mono() - asked_at > ASKED) {
            looked = 0;
            pthread_cond_wait(&wake, &M);
        }
        pthread_mutex_unlock(&M);
        look_here(&a);
        set = look_there(&b);
        pthread_mutex_lock(&M);
        creator = a;
        sbc = b;
        has_sbc = set;
        looked = 1;
        pthread_mutex_unlock(&M);
        sleep(EVERY);
    }
    return NULL;
}

/* ------------------------------------------------------------ the page */

static Json *graph(void)
{
    Json *g = hp_part("cpu", "graph", "Graph: CPU of the two", NULL, NULL), *series = jarr();
    static const char *const names[2][2] = {{"Creator CPU", "accent"}, {"SBC CPU", "success"}};
    int k;
    for (k = 0; k < 2; k++) {
        Json *s = jobj();
        jset(s, "name", jstr(names[k][0]));
        jset(s, "colour", jstr(names[k][1]));
        jset(s, "format", jstr("%.0f%%"));
        jpush(series, s);
    }
    jset(g, "series", series);
    jset(g, "min", jint(0));
    jset(g, "max", jint(100));
    jset(g, "span", jint(300));
    jset(g, "height", jint(80));
    return g;
}

static Json *parts(void)
{
    Json *a = jarr();
    jpush(a, hp_part("creator", "text", "Creator: CPU, RAM, temperature, IP", NULL, NULL));
    jpush(a, hp_part("sbc", "text", "SBC: on or off, CPU, RAM, temperature, IP", NULL, NULL));
    jpush(a, graph());
    jpush(a, hp_part("mode", "button", "Switch SoC / tunneled", "accent", "Tap again: the Creator restarts in the other mode"));
    jpush(a, hp_part("reboot_sbc", "button", "Restart the SBC", NULL, "Tap again to restart the SBC"));
    jpush(a, hp_part("reboot_creator", "button", "Restart the Creator", "danger", "Tap again to restart the Creator"));
    return a;
}

static void describe(const char *name, const Machine *m, char *t, size_t sz)
{
    size_t n = (size_t)snprintf(t, sz, "%s", name);
#define MORE(...) do { if (n < sz) n += (size_t)snprintf(t + n, sz - n, __VA_ARGS__); } while (0)
    if (m->ip[0]) MORE("  %s", m->ip);
    MORE("\n");
    if (m->cpu >= 0) MORE("CPU %.0f%%   ", m->cpu);
    if (m->total) MORE("RAM %ld / %ld MB   ", m->used, m->total);
    if (m->temp > 0) MORE("%.0f \302\260C   ", m->temp);
    if (m->up >= 86400) MORE("up %ld d %ld h", m->up / 86400, m->up / 3600 % 24);
    else if (m->up > 0) MORE("up %ld h %02ld min", m->up / 3600, m->up / 60 % 60);
#undef MORE
}

static int is_tunneled(void)
{
    char mode[32];
    return oc_get_mode(mode, sizeof(mode)) == 0 && !strcmp(mode, "tunneled");
}

static Json *values(void)
{
    Json *j = jobj(), *cpu = jarr();
    char t[400];
    pthread_mutex_lock(&M);
    asked_at = mono();
    pthread_cond_signal(&wake);
    if (looked) {
        describe("Creator", &creator, t, sizeof(t));
        jset(j, "creator", jstr(t));
        if (sbc.known) describe("SBC", &sbc, t, sizeof(t));
        else if (!has_sbc) snprintf(t, sizeof(t), "SBC: none is set");
        else snprintf(t, sizeof(t), "SBC%s%s: off, or not connected", sbc.ip[0] ? "  " : "", sbc.ip);
        jset(j, "sbc", jstr(t));
        jpush(cpu, creator.cpu >= 0 ? jdbl(creator.cpu) : jbool(0));
        jpush(cpu, sbc.known && sbc.cpu >= 0 ? jdbl(sbc.cpu) : jbool(0));
        jset(j, "cpu", cpu);
    } else json_free(cpu);
    pthread_mutex_unlock(&M);
    jset(j, "mode", jstr(is_tunneled() ? "Go to SoC mode" : "Go to tunneled mode"));
    return j;
}

static Json *hidden(void)
{
    Json *a = jarr();
    pthread_mutex_lock(&M);
    if (looked && !sbc.known) jpush(a, jstr("reboot_sbc"));
    if (!is_tunneled() && ((looked && !has_sbc) || !oc_usb_sbc())) jpush(a, jstr("mode"));
    pthread_mutex_unlock(&M);
    return a;
}

static void line(char *t, size_t sz, const char **colour)
{
    int off;
    char mode[32];
    if (oc_get_mode(mode, sizeof(mode)) != 0) { snprintf(t, sz, "The mode is unknown"); *colour = "danger"; return; }
    pthread_mutex_lock(&M);
    off = looked && !sbc.known;
    pthread_mutex_unlock(&M);
    if (!strcmp(mode, "tunneled")) {
        snprintf(t, sz, "Tunneled mode: Klipper is on the SBC%s", off ? ", which is off!" : "");
        *colour = off ? "danger" : "accent";
    } else { snprintf(t, sz, "SoC mode: Klipper is on the Creator"); *colour = "success"; }
}

/* 0, or -1 and why nothing can be restarted now */
static int may_restart(int both, char *err, size_t esz)
{
    char mode[32];
    int busy;
    if (oc_job_running()) { snprintf(err, esz, "Not now: a plugin is being installed"); return -1; }
    if (oc_get_mode(mode, sizeof(mode)) != 0) { snprintf(err, esz, "The mode is unknown"); return -1; }
    if (!both && strcmp(mode, "tunneled")) return 0;        /* the SBC has no part in this print */
    busy = oc_moonraker_busy_for_mode(mode);
    if (busy < 0) { snprintf(err, esz, "Not now: the print state cannot be read"); return -1; }
    if (busy) { snprintf(err, esz, busy == 1 ? "Not during a print" : "Not now: the printer is working"); return -1; }
    return 0;
}

static void work(const char *what, char *t, size_t sz, const char **colour)
{
    char err[256] = "";
    *colour = "danger";
    if (!strcmp(what, "mode")) {
        const char *target = is_tunneled() ? "soc" : "tunneled";
        int rc = oc_change_mode(target, err, sizeof(err));
        if (rc < 0) { snprintf(t, sz, "%s", err); return; }
        snprintf(t, sz, "The Creator restarts in %s mode", !strcmp(target, "soc") ? "SoC" : target);
    } else if (!strcmp(what, "reboot_sbc")) {
        char ip[64], url[400];
        HttpResp r;
        int sent;
        if (may_restart(0, err, sizeof(err)) != 0) { snprintf(t, sz, "%s", err); return; }
        if (sbc_url(ip, sizeof(ip), url, sizeof(url), "/machine/reboot") != 0) { snprintf(t, sz, "The SBC was not found"); return; }
        sent = http_request("POST", url, "Content-Type: application/json\r\n", "{}", 2, 10, 64 * 1024, &r) == 0;
        if (sent && r.status != 200) {
            snprintf(t, sz, "The SBC refused to restart (HTTP %d)", r.status);
            http_resp_free(&r);
            return;
        }
        if (sent) http_resp_free(&r);
        snprintf(t, sz, sent ? "The SBC is restarting" : "No answer: look if the SBC is restarting");
        *colour = "warning";
        return;
    } else {
        pid_t child;
        if (may_restart(1, err, sizeof(err)) != 0) { snprintf(t, sz, "%s", err); return; }
#ifndef OC_API_TESTING
        child = fork();
        if (child == 0) {
            (void)setsid();
            sleep(3);
            execl("/sbin/reboot", "reboot", (char *)NULL);
            _exit(127);
        }
#else
        child = 1;
#endif
        if (child < 0) { snprintf(t, sz, "The restart could not be started"); return; }
        snprintf(t, sz, "The Creator is restarting");
    }
    *colour = "warning";
}

static int tap(const char *id, int on, char *err, size_t esz)
{
    (void)on;
    if (!strcmp(id, "mode")) {
        int there;
        pthread_mutex_lock(&M);
        there = sbc.known;
        pthread_mutex_unlock(&M);
        if (!there && !is_tunneled()) {
            snprintf(err, esz, "The SBC is off or does not answer: turn it on first");
            return -1;
        }
        if (oc_job_running()) { snprintf(err, esz, "Not now: a plugin is being installed"); return -1; }
    }
    hp_later(!strcmp(id, "mode") ? "Switching..." : "Restarting...", work, id, 512 * 1024);
    return 0;
}

static int in_use(char *url, size_t sz)
{
    char ip[64];
    if (is_tunneled()) return sbc_url(ip, sizeof(ip), url, sz, "");
    snprintf(url, sz, "http://127.0.0.1:%s", setting("OC_MOONRAKER_PORT", "7125"));
    return 0;
}

static void say(const char *text) { printf("[API Server] %s\n", text); fflush(stdout); }

/* ------------------------------------------------------------ for the server */

char *oc_machine_choice(const char *body, int *status)
{
    char err[200] = "bad json", *text;
    Json *data = NULL, *r;
    size_t n;
    if (!body) r = hp_shown();
    else {
        data = json_parse(body, strlen(body), NULL, 0);
        mkdir_p(data_dir, 0755);
        r = data && data->t == J_OBJ ? hp_set(data, err, sizeof(err)) : NULL;
    }
    json_free(data);
    if (!r) {
        *status = 400;
        r = jobj();
        jset(r, "error", jstr(err));
    }
    text = json_dump(r, -1, 0, &n);
    json_free(r);
    return text;
}

void oc_machine_start(void)
{
    static const HpConf page = {parts, NULL, values, hidden, line, tap};
    static HsConf hs;
    pthread_t t;
    snprintf(data_dir, sizeof(data_dir), "%s/api-server-data", root());
    hs.page = "api-server";
    hs.key = "api-server-screen";
    hs.agent = "oc_machines";
    hs.version = "1.0.0";
    hs.data = data_dir;
    hs.root = root();
    hs.moonraker = in_use;
    hs.log = say;
    hp_start(&hs, &page);
    if (pthread_create(&t, NULL, look_thread, NULL) == 0) pthread_detach(t);
}
