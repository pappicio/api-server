/* OpenCreator's own scripts in startup/commands, as buttons of the dashboards.
     GET  /api/oc-commands       what can be run, with descriptions and parameters
     POST /api/oc-commands/run   {"name":"...","args":"...","force":"1"}: runs one as a job (jobs.c)
   The folder is read every time, so a script OpenCreator adds shows up by itself. One this file
   does not know runs only when api-server.json allows it: "enabled_commands": ["name.sh"].
   oc-switchscreen is left out: the screens have their own buttons (and Display Manager). */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "api.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define MAX_SCRIPTS 64
#define NAME_CAP 80
#define ARGS_CAP 200

typedef struct {
    const char *name, *title, *text;
    int soc_only;           /* needs Klipper or the updater on the Creator */
    int idle;               /* never while printing */
    const char *params;     /* JSON array of choices */
    const char *free_text;  /* hint of the free parameter field, NULL for none */
} known_script;

/* Not a script of OpenCreator: this machine's own restart */
#define REBOOT "restart-creator"
#define REBOOT_TITLE "Restart Creator"
#define REBOOT_TEXT "Restarts the printer (the Linux of the Creator, the screen too), in the mode it is in now."

/* In tunneled mode the updater does not run: OpenCreator has another command for that, with its own options */
#define UPDATE "oc-update"
#define TUNNELED_UPDATE "tunneled/oc-tunneled"
#define TUNNELED_TEXT "Updates OpenCreator on a tunneled printer (oc-tunneled): its files, the bridge to the SBC and HappyScreen. " \
    "New firmware of the boards is installed at the next power-on."
#define TUNNELED_PARAMS "[{\"value\":\"\",\"label\":\"Normal\",\"danger\":false}," \
    "{\"value\":\"--no-mcu\",\"label\":\"Without the firmware of the boards\",\"danger\":false}]"

static const known_script known[] = {
    {"restart-gui.sh", "Restart screen", "Restarts the touchscreen interface.", 0, 0, "[]", NULL},
    {"restart-klipper.sh", "Restart Klipper", "Restarts the Klipper process on the Creator.", 1, 1, "[]", NULL},
    {"restart-wifi.sh", "Restart Wi-Fi", "Asks the router for a new Wi-Fi address. This page can disconnect, "
        "and the address can change.", 0, 0, "[]", NULL},
    {"support-zip.sh", "Support zip", "Puts recent logs, configs and system details in support.zip, in the "
        "config folder (Mainsail or Fluidd: Machine). Better not while printing.", 1, 0, "[]", NULL},
    {"oc-update", "OpenCreator update", "Installs the OpenCreator update Moonraker has downloaded. "
        "The result is reported in the Klipper console.", 1, 1,
        "[{\"value\":\"\",\"label\":\"Normal: keep my config changes\",\"danger\":false},"
        "{\"value\":\"all\",\"label\":\"all: reset EVERY config to its template\",\"danger\":true}]",
        "commits whose config files are overwritten, separated by spaces"},
};

static const char *base_dir(void) { const char *p = getenv("OC_API_BASE_DIR"); return p && *p ? p : "/usr/data/opencreator"; }
static void commands_dir(char *out, size_t cap) { snprintf(out, cap, "%s/startup/commands", base_dir()); }

static int safe_name(const char *s) {
    if (!*s || *s == '.' || *s == '-' || strlen(s) >= NAME_CAP) return 0;
    for (; *s; s++) if (!isalnum((unsigned char)*s) && !strchr("._-", *s)) return 0;
    return 1;
}
static int hidden(const char *name) { return !strcmp(name, "oc-switchscreen"); }
static const known_script *find_known(const char *name) {
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) if (!strcmp(known[i].name, name)) return &known[i];
    return NULL;
}
/* regular file in the folder itself, no links */
static int script_path(const char *name, char *out, size_t cap) {
    char dir[512]; struct stat st;
    if (!safe_name(name) || hidden(name)) return -1;
    commands_dir(dir, sizeof(dir));
    if (snprintf(out, cap, "%s/%s", dir, name) >= (int)cap) return -1;
    return lstat(out, &st) == 0 && S_ISREG(st.st_mode) ? 0 : -1;
}

/* is name in "enabled_commands" of api-server.json? */
static int allowed_in_config(const char *name) {
    char path[512], quoted[NAME_CAP + 3], *d = NULL, *k, *end; size_t n = 0; int yes = 0;
    snprintf(path, sizeof(path), "%s/api-server.json", base_dir());
    if (oc_read_file(path, &d, &n, 65536)) return 0;
    snprintf(quoted, sizeof(quoted), "\"%s\"", name);
    if ((k = strstr(d, "\"enabled_commands\"")) && (k = strchr(k, '[')) && (end = strchr(k, ']'))) {
        *end = 0;
        yes = strstr(k, quoted) != NULL;
    }
    free(d);
    return yes;
}

typedef struct { char *p; size_t n, cap; } buf;
static void put(buf *b, const char *s) {
    size_t z = strlen(s);
    if (!b->p) return;
    if (b->n + z + 1 > b->cap) {
        size_t cap = (b->n + z + 1) * 2; char *q = realloc(b->p, cap);
        if (!q) { free(b->p); b->p = NULL; return; }
        b->p = q; b->cap = cap;
    }
    memcpy(b->p + b->n, s, z + 1); b->n += z;
}
static void put_str(buf *b, const char *s) {
    char t[3] = {0};
    put(b, "\"");
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { t[0] = '\\'; t[1] = (char)c; }
        else { t[0] = c < 0x20 ? ' ' : (char)c; t[1] = 0; }
        put(b, t);
    }
    put(b, "\"");
}

static char *find_usage(char *s) { for (; *s; s++) if (!strncasecmp(s, "usage:", 6)) return s; return NULL; }

/* From an unknown script: its first comment lines, its "usage:" line and how it is started. */
static void read_header(const char *path, char *text, size_t tcap, char *usage, size_t ucap, char *interp, size_t icap) {
    char line[512]; int no = 0, comments = 1; size_t n = 0;
    FILE *f = fopen(path, "r");
    text[0] = usage[0] = interp[0] = 0;
    if (!f) return;
    while (fgets(line, sizeof(line), f) && no < 400) {
        char *s = line, *u;
        line[strcspn(line, "\r\n")] = 0;
        if (no++ == 0) {
            if (!strncmp(line, "\x7f" "ELF", 4)) { snprintf(interp, icap, "ELF"); break; }
            if (!strncmp(line, "#!", 2)) { snprintf(interp, icap, "%s", line + 2 + strspn(line + 2, " ")); continue; }
        }
        if (comments && *s == '#') {
            s += strspn(s, "# ");
            if (*s && n + strlen(s) + 2 < tcap) n += (size_t)snprintf(text + n, tcap - n, "%s%s", n ? " " : "", s);
        } else comments = 0;
        if (!usage[0] && (u = find_usage(line))) {
            u += 6; u += strspn(u, " ");
            u[strcspn(u, "\"'")] = 0;
            snprintf(usage, ucap, "%.*s", (int)ucap - 1, u);
        }
    }
    fclose(f);
}

/* the updater of tunneled mode, if it is there */
static int tunneled_update(char *out, size_t cap) {
    struct stat st;
    return snprintf(out, cap, "%s/" TUNNELED_UPDATE, base_dir()) < (int)cap && stat(out, &st) == 0 && S_ISREG(st.st_mode) ? 0 : -1;
}

static int by_name(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

int oc_commands_list(char **json, size_t *len) {
    char dir[512], path[640], mode[32], (*names)[NAME_CAP]; size_t count = 0;
    DIR *d; struct dirent *e;
    buf b = {malloc(4096), 0, 4096};
    if (!b.p || !(names = malloc(MAX_SCRIPTS * sizeof(*names)))) { free(b.p); return -1; }
    b.p[0] = 0;
    if (oc_get_mode(mode, sizeof(mode))) strcpy(mode, "unknown");
    commands_dir(dir, sizeof(dir));
    if ((d = opendir(dir))) {
        while (count < MAX_SCRIPTS && (e = readdir(d)))
            if (!script_path(e->d_name, path, sizeof(path))) snprintf(names[count++], NAME_CAP, "%.*s", NAME_CAP - 1, e->d_name);
        closedir(d);
    }
    qsort(names, count, sizeof(*names), by_name);
    put(&b, "{\"success\":true,\"mode\":"); put_str(&b, mode); put(&b, ",\"commands\":[");
    for (size_t i = 0; i < count; i++) {
        const known_script *k = find_known(names[i]);
        if (!strcmp(names[i], UPDATE) && !strcmp(mode, "tunneled") && !tunneled_update(path, sizeof(path))) {
            put(&b, i ? ",{\"name\":\"" : "{\"name\":\"");
            put(&b, UPDATE "\",\"title\":"); put_str(&b, k->title); put(&b, ",\"description\":\"" TUNNELED_TEXT "\",\"usage\":\"\",\"known\":true,"
                "\"enabled\":true,\"available\":true,\"params\":" TUNNELED_PARAMS ",\"free\":null}");
            continue;
        }
        char text[600] = "", usage[200] = "", interp[128];
        script_path(names[i], path, sizeof(path));
        if (!k) read_header(path, text, sizeof(text), usage, sizeof(usage), interp, sizeof(interp));
        put(&b, i ? ",{\"name\":" : "{\"name\":"); put_str(&b, names[i]);
        put(&b, ",\"title\":"); put_str(&b, k ? k->title : names[i]);
        put(&b, ",\"description\":"); put_str(&b, k ? k->text : text);
        put(&b, ",\"usage\":"); put_str(&b, usage);
        put(&b, k ? ",\"known\":true" : ",\"known\":false");
        put(&b, k || allowed_in_config(names[i]) ? ",\"enabled\":true" : ",\"enabled\":false");
        put(&b, k && k->soc_only && strcmp(mode, "soc") ? ",\"available\":false" : ",\"available\":true");
        put(&b, ",\"params\":"); put(&b, k ? k->params : "[]");
        put(&b, ",\"free\":");
        if (!k) put_str(&b, "parameters, separated by spaces (optional)");
        else if (k->free_text) put_str(&b, k->free_text);
        else put(&b, "null");
        put(&b, "}");
    }
    put(&b, count ? "," : "");
    put(&b, "{\"name\":\"" REBOOT "\",\"title\":\"" REBOOT_TITLE "\",\"description\":\"" REBOOT_TEXT "\",\"usage\":\"\",\"known\":true,"
        "\"enabled\":true,\"available\":true,\"params\":[],\"free\":null}");
    put(&b, "]}");
    free(names);
    if (!b.p) return -1;
    *json = b.p; *len = b.n;
    return 0;
}

static int answer(char **json, size_t *len, int *status, int code, const char *text) {
    *status = code; *json = strdup(text); *len = *json ? strlen(*json) : 0; return 0;
}
#define FAIL(code, text) return answer(json, len, status, code, "{\"success\":false,\"error\":\"" text "\"}")

int oc_commands_run(const char *body, char **json, size_t *len, int *status) {
    char name[NAME_CAP] = "", args[ARGS_CAP] = "", force[8] = "", path[640], mode[32];
    char text[600], usage[200], interp[128], cmd[2600], meta[128];
    static const known_script reboot_creator = {REBOOT, REBOOT_TITLE, REBOOT_TEXT, 0, 1, "[]", NULL};
    const known_script *k; size_t n; int busy, reboot, tunneled;

    if (oc_job_field(body, "name", name, sizeof(name))) FAIL(404, "Command not found");
    reboot = !strcmp(name, REBOOT);
    if (!reboot && script_path(name, path, sizeof(path))) FAIL(404, "Command not found");
    if (strstr(body, "\"args\"") && oc_job_field(body, "args", args, sizeof(args))) FAIL(400, "Parameters too long or not valid");
    oc_job_field(body, "force", force, sizeof(force));
    k = reboot ? &reboot_creator : find_known(name);
    if (!k && !allowed_in_config(name)) FAIL(403, "Command not enabled: add it to enabled_commands in api-server.json");
    if (oc_get_mode(mode, sizeof(mode))) FAIL(409, "Printer mode is unknown");
    tunneled = !strcmp(mode, "tunneled") && !strcmp(name, UPDATE) && tunneled_update(path, sizeof(path)) == 0;
    if (k && k->soc_only && strcmp(mode, "soc") && !tunneled) FAIL(409, "Not available in Tunneled mode");
    if (tunneled && args[strspn(args, " ")] && strcmp(args, "--no-mcu")) FAIL(400, "Unknown parameter");
    /* no quotes, $, ;, |, &, <, >, wildcards...: each word goes in '...' below */
    for (const char *p = args; *p; p++)
        if (!isalnum((unsigned char)*p) && !strchr(" ._:/=@+,%-", *p)) FAIL(400, "Characters not allowed in the parameters");
    if (k && !k->free_text && args[strspn(args, " ")]) FAIL(400, "This command takes no parameters");
    if (oc_job_running()) FAIL(409, "Another job is still running");
    /* what an unknown script does is not known: treated like the ones that stop Klipper */
    if ((!k || k->idle) && strcmp(force, "1")) {
        busy = oc_moonraker_busy_for_mode(mode);
        if (busy < 0)
            return answer(json, len, status, 200, "{\"success\":false,\"need_force\":true,\"error\":\"The print state cannot be read\"}");
        if (busy == 1) FAIL(409, "The printer is printing: try again when it is idle");
        /* restarting Klipper is also the way out of a macro that hangs */
        if (busy == 2 && strcmp(name, "restart-klipper.sh")) FAIL(409, "Klipper is busy (calibration, homing or a macro): try again when it is idle");
    }

    if (reboot) {
#ifdef OC_API_TESTING
        const char *line = "echo 'The Creator restarts in 3 seconds...'";
#else
        const char *line = "echo 'The Creator restarts in 3 seconds...'; sync; sleep 3; /sbin/reboot";
#endif
        if (oc_job_run(line, "command " REBOOT "\n")) FAIL(500, "Cannot start the command");
        return answer(json, len, status, 200, "{\"success\":true}");
    }
    read_header(path, text, sizeof(text), usage, sizeof(usage), interp, sizeof(interp));
    n = strlen(interp);
    if (!strcmp(interp, "ELF")) interp[0] = 0;
    else if (!n || (n >= 2 && !strcmp(interp + n - 2, "sh"))) strcpy(interp, "sh ");
    else {
        for (const char *p = interp; *p; p++)
            if (!isalnum((unsigned char)*p) && !strchr(" ._/-", *p)) FAIL(400, "Unknown interpreter in the script");
        if (n + 2 > sizeof(interp)) FAIL(400, "Unknown interpreter in the script");
        strcat(interp, " ");
    }
    n = (size_t)snprintf(cmd, sizeof(cmd), "echo '$ %s %s'; %s'%s'", name, args, interp, path);
    for (const char *p = args; *p;) {
        size_t z;
        p += strspn(p, " ");
        z = strcspn(p, " ");
        if (z && n + z + 4 < sizeof(cmd)) n += (size_t)snprintf(cmd + n, sizeof(cmd) - n, " '%.*s'", (int)z, p);
        p += z;
    }
    snprintf(meta, sizeof(meta), "command %s\n", name);
    if (oc_job_run(cmd, meta)) FAIL(500, "Cannot start the command");
    return answer(json, len, status, 200, "{\"success\":true}");
}
