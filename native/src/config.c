#define _POSIX_C_SOURCE 200809L
#include "api.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>


static void skip_ws(const char **p) { while (**p==' ' || **p=='\n' || **p=='\r' || **p=='\t') ++*p; }
static int parse_value(const char **p, int depth);
static int parse_string(const char **p) {
    if (*(*p)++ != '"') return 0;
    while (**p) {
        unsigned char c=(unsigned char)*(*p)++;
        if (c=='"') return 1;
        if (c < 0x20) return 0;
        if (c=='\\') {
            c=(unsigned char)*(*p)++;
            if (c=='"' || c=='\\' || c=='/' || c=='b' || c=='f' || c=='n' || c=='r' || c=='t') continue;
            if (c!='u') return 0;
            for (int i=0;i<4;i++) { c=(unsigned char)*(*p)++; if (!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F'))) return 0; }
        }
    }
    return 0;
}
static int parse_number(const char **p) {
    const char *s=*p; if (**p=='-') ++*p;
    if (**p=='0') ++*p;
    else { if (**p<'1'||**p>'9') return 0; while (**p>='0'&&**p<='9') ++*p; }
    if (**p=='.') { ++*p; if (**p<'0'||**p>'9') return 0; while (**p>='0'&&**p<='9') ++*p; }
    if (**p=='e'||**p=='E') { ++*p; if (**p=='+'||**p=='-') ++*p; if (**p<'0'||**p>'9') return 0; while (**p>='0'&&**p<='9') ++*p; }
    return *p != s;
}
static int parse_value(const char **p, int depth) {
    if (depth > 128) return 0;
    skip_ws(p);
    if (**p=='"') return parse_string(p);
    if (**p=='{') {
        ++*p; skip_ws(p); if (**p=='}') { ++*p; return 1; }
        for (;;) { skip_ws(p); if (**p!='"' || !parse_string(p)) return 0; skip_ws(p); if (*(*p)++!=':') return 0; if (!parse_value(p,depth+1)) return 0; skip_ws(p); if (**p=='}') { ++*p; return 1; } if (*(*p)++!=',') return 0; }
    }
    if (**p=='[') {
        ++*p; skip_ws(p); if (**p==']') { ++*p; return 1; }
        for (;;) { if (!parse_value(p,depth+1)) return 0; skip_ws(p); if (**p==']') { ++*p; return 1; } if (*(*p)++!=',') return 0; }
    }
    if (!strncmp(*p,"true",4)) { *p+=4; return 1; }
    if (!strncmp(*p,"false",5)) { *p+=5; return 1; }
    if (!strncmp(*p,"null",4)) { *p+=4; return 1; }
    return parse_number(p);
}
static int valid_json(const char *s) { const char *p=s; if (!parse_value(&p,0)) return 0; skip_ws(&p); return *p=='\0'; }

static const char *base_dir(void) {
    const char *p = getenv("OC_API_BASE_DIR");
    return p && *p ? p : "/usr/data/opencreator";
}
static const char *config_dir(void) {
    const char *p = getenv("OC_API_CONFIG_DIR");
    return p && *p ? p : "/usr/data/firmwareRes/config";
}

/* the same limit as in oc-switchscreen of OpenCreator */
int oc_small_memory(void) {
    const char *e = getenv("OC_MEM_KB"); char line[128]; long kb = 0; FILE *f;
    if (e && *e) kb = atol(e);
    else if ((f = fopen("/proc/meminfo", "r"))) {
        while (!kb && fgets(line, sizeof(line), f)) if (!strncmp(line, "MemTotal:", 9)) kb = atol(line + 9);
        fclose(f);
    }
    return kb > 0 && kb < 393216;
}
int oc_helix_installed(void) {
    char path[600];
    return snprintf(path, sizeof(path), "%s/../helixscreen", base_dir()) < (int)sizeof(path) && access(path, F_OK) == 0;
}

static int usb_is(const char *dir, const char *name, const char *file, const char *want) {
    char path[600], got[64]; FILE *f; size_t n;
    if (snprintf(path, sizeof(path), "%s/%s/%s", dir, name, file) >= (int)sizeof(path) || !(f = fopen(path, "r"))) return 0;
    n = fread(got, 1, sizeof(got) - 1, f); fclose(f);
    got[n] = '\0';
    got[strcspn(got, "\r\n")] = '\0';
    return !strcmp(got, want);
}
/* what c5-tunnel-gadget.sh of the SBC says of itself, the same that OpenCreator's oc_pair.py looks for */
int oc_usb_sbc(void) {
    const char *dir = getenv("OC_USB_DEVICES"); DIR *d; struct dirent *e; int found = 0;
    if (!dir || !*dir) dir = "/sys/bus/usb/devices";
    if (!(d = opendir(dir))) return -1;
    while (!found && (e = readdir(d)))
        found = e->d_name[0] != '.' && usb_is(dir, e->d_name, "idProduct", "0104") && usb_is(dir, e->d_name, "idVendor", "1d6b")
            && usb_is(dir, e->d_name, "manufacturer", "c5-tunnel");
    closedir(d);
    return found;
}

int oc_get_mode(char *out, size_t cap) {
    char path[512]; struct stat st;
    if (!out || cap < 4) return -1;
    if (snprintf(path, sizeof(path), "%s/tunneled/tunneled.sh", base_dir()) >= (int)sizeof(path)) return -1;
    if (stat(path, &st) != 0) return -1;
    snprintf(out, cap, "%s", (st.st_mode & 0111) ? "tunneled" : "soc");
    return 0;
}
int oc_get_screen(char *out, size_t cap) {
    char path[512]; FILE *f; size_t n;
    if (!out || cap < 2) return -1;
    if (snprintf(path, sizeof(path), "%s/screen", base_dir()) >= (int)sizeof(path)) return -1;
    f = fopen(path, "r"); if (!f) return -1;
    n = fread(out, 1, cap - 1, f); fclose(f); out[n] = '\0';
    while (n && (out[n-1] == '\n' || out[n-1] == '\r' || out[n-1] == ' ' || out[n-1] == '\t')) out[--n] = '\0';
    if (!n) return -1;
    return 0;
}
int oc_read_config(const char *name, char **data, size_t *len) {
    static const char *keys[] = {"general","total","print","time","extruder","filament","zoffset","test","recovery","recovery_flag"};
    static const char *files[] = {"general.json","total.json","print.json","time.json","extruder.json","filament.json","zoffset.json","test.json","recovery.json","recovery_flag.json"};
    char path[512]; FILE *f; long size; size_t i;
    if (!name || !data || !len) return -1;
    for (i=0; i<sizeof(keys)/sizeof(keys[0]); ++i) if (!strcmp(name, keys[i])) break;
    if (i == sizeof(keys)/sizeof(keys[0])) return -2;
    if (snprintf(path, sizeof(path), "%s/%s", config_dir(), files[i]) >= (int)sizeof(path)) return -1;
    f = fopen(path, "rb"); if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || size > 1048576 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }
    *data = malloc((size_t)size + 1); if (!*data) { fclose(f); return -1; }
    *len = fread(*data, 1, (size_t)size, f); fclose(f); (*data)[*len] = '\0';
    if (*len != (size_t)size) { free(*data); *data = NULL; return -1; }
    /* Match Python read_config(): remove C-style block comments, but not inside strings. */
    {
        size_t r=0, w=0; int in_string=0, escaped=0;
        while (r < *len) {
            if (in_string) {
                char c=(*data)[r++]; (*data)[w++]=c;
                if (escaped) escaped=0;
                else if (c=='\\') escaped=1;
                else if (c=='"') in_string=0;
            } else if ((*data)[r]=='"') {
                in_string=1; (*data)[w++]=(*data)[r++];
            } else if (r+1 < *len && (*data)[r]=='/' && (*data)[r+1]=='*') {
                r += 2;
                while (r+1 < *len && !((*data)[r]=='*' && (*data)[r+1]=='/')) r++;
                if (r+1 < *len) r += 2;
            } else {
                (*data)[w++]=(*data)[r++];
            }
        }
        *len=w; (*data)[w]='\0';
    }
    if (!valid_json(*data)) { free(*data); *data=NULL; *len=0; return -3; }
    return 0;
}


int oc_read_file(const char *path, char **data, size_t *len, size_t limit) {
    FILE *f; long size;
    if (!path || !data || !len) return -1;
    f = fopen(path, "rb"); if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || (unsigned long)size > limit || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }
    *data = malloc((size_t)size + 1); if (!*data) { fclose(f); return -1; }
    *len = fread(*data, 1, (size_t)size, f); fclose(f); (*data)[*len] = '\0';
    if (*len != (size_t)size) { free(*data); *data = NULL; return -1; }
    return 0;
}

int oc_set_screen(const char *screen) {
    char path[512], tmp[544];
    FILE *f;
    const char *base = base_dir();
    if (!screen || (strcmp(screen, "grumpy") && strcmp(screen, "helix") && strcmp(screen, "happy"))) return -1;
    if (snprintf(path, sizeof(path), "%s/screen", base) >= (int)sizeof(path)) return -1;
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) return -1;
    f = fopen(tmp, "w");
    if (!f) return -1;
    if (fprintf(f, "%s\n", screen) < 0 || fflush(f) != 0) { fclose(f); unlink(tmp); return -1; }
    if (fsync(fileno(f)) != 0) { fclose(f); unlink(tmp); return -1; }
    if (fclose(f) != 0) { unlink(tmp); return -1; }
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}


int oc_change_mode(const char *target, char *message, size_t message_cap) {
    char current[32], state[64], marker[512];
    struct stat st;
    int paused = 0;
#ifndef OC_API_TESTING
    pid_t child;
#endif
    if (!target || (strcmp(target, "soc") && strcmp(target, "tunneled"))) {
        snprintf(message, message_cap, "Invalid mode"); return -1;
    }
    if (oc_get_mode(current, sizeof(current)) != 0) {
        snprintf(message, message_cap, "Invalid mode marker state"); return -1;
    }
    if (!strcmp(current, target)) {
        snprintf(message, message_cap, "Already in requested mode"); return 1;
    }
    /* never to a tunnel that is not there: the printer would be left with nobody that drives it. Back to SoC always works */
    if (!strcmp(target, "tunneled") && oc_usb_sbc() == 0) {
        snprintf(message, message_cap, "Mode switch blocked: the SBC is not on the USB port of the printer. Is it on, and is the cable in?"); return -2;
    }
    /* an SBC that only runs plugins (a mini PC, an old notebook): in tunneled mode nobody would drive the printer */
    if (!strcmp(target, "tunneled")) {
        char *data = NULL; size_t len = 0; int status = 0, none;
        none = oc_bridge_data_get("sbc_klipper", &data, &len, &status) == 0 && status == 200 && data && strstr(data, "\"value\":\"0\"");
        if (none) { const char *age = strstr(data, "\"age_s\":"); none = age && atol(age + 8) < 600; } /* the Mode Monitor says it every minute */
        free(data);
        if (none) { snprintf(message, message_cap, "Mode switch blocked: there is no Klipper on the SBC, so nothing would drive the printer in tunneled mode"); return -2; }
    }
    int moonraker_rc = oc_moonraker_print_state_for_mode(current, state, sizeof(state), &paused);
    if (moonraker_rc == -2) {
        snprintf(message, message_cap, "Mode switch blocked: printer state response is invalid"); return -2;
    }
    /* A connection failure is not a printing state. Allow recovery mode changes
       when Moonraker is offline; a known unsafe or malformed state still blocks. */
    if (moonraker_rc == 0 && (paused || (strcmp(state,"idle") && strcmp(state,"complete") && strcmp(state,"cancelled") && strcmp(state,"standby") && strcmp(state,"error")))) {
        snprintf(message, message_cap, "Mode switch blocked: printer state is '%s'", paused ? "paused" : state); return -2;
    }
    /* oc-zsafe-home: move the saved-Z flag to the other side (best effort,
       never blocks the switch). Uses the CURRENT mode as source. */
    (void)oc_sync_zsafe(current);
    if (oc_sync_before_mode(target) != 0) {
        snprintf(message, message_cap, "Mode switch blocked: synchronization failed"); return -1;
    }
    if (snprintf(marker, sizeof(marker), "%s/tunneled/tunneled.sh", base_dir()) >= (int)sizeof(marker) || stat(marker, &st) != 0) {
        snprintf(message, message_cap, "Mode marker not found"); return -1;
    }
    if (chmod(marker, !strcmp(target,"tunneled") ? 0755 : 0644) != 0) {
        snprintf(message, message_cap, "Unable to update mode marker"); return -1;
    }
    if (oc_get_mode(current, sizeof(current)) != 0 || strcmp(current,target)) {
        snprintf(message, message_cap, "Mode reconciliation failed"); return -1;
    }
#ifndef OC_API_TESTING
    child = fork();
    if (child == 0) {
        (void)setsid(); sleep(5); execl("/sbin/reboot", "reboot", (char *)NULL); _exit(127);
    }
    if (child < 0) { snprintf(message,message_cap,"Mode changed, but reboot could not be scheduled"); return -1; }
#endif
    snprintf(message, message_cap, "Mode changed to %s; reboot scheduled", target);
    return 0;
}
