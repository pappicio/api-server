#define _POSIX_C_SOURCE 200112L
#include "api.h"
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define RESPONSE_LIMIT 65536

static int find_json_string(const char *json, const char *key, char *out, size_t cap) {
    char needle[96];
    const char *p, *end;
    size_t n;
    if (snprintf(needle, sizeof(needle), "\"%s\"", key) >= (int)sizeof(needle)) return -1;
    p = strstr(json, needle);
    if (!p) return -1;
    p = strchr(p + strlen(needle), ':');
    if (!p) return -1;
    do { ++p; } while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n');
    if (*p++ != '"') return -1;
    end = p;
    while (*end && (*end != '"' || (end > p && end[-1] == '\\'))) ++end;
    if (!*end) return -1;
    n = (size_t)(end - p);
    if (!n || n >= cap) return -1;
    memcpy(out, p, n); out[n] = '\0';
    return 0;
}

static char *find_json_object(const char *json,const char *key){char needle[96];if(snprintf(needle,sizeof(needle),"\"%s\"",key)>=(int)sizeof(needle))return NULL;const char*p=strstr(json,needle);if(!p||(p=strchr(p+strlen(needle),':'))==NULL)return NULL;while(*++p&&(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')){}if(*p!='{')return NULL;const char*start=p;int depth=0,in=0,esc=0;for(;*p;p++){char c=*p;if(in){if(esc)esc=0;else if(c=='\\')esc=1;else if(c=='\"')in=0;}else if(c=='\"')in=1;else if(c=='{')depth++;else if(c=='}'&&--depth==0){size_t n=(size_t)(p-start+1);char*out=malloc(n+1);if(!out)return NULL;memcpy(out,start,n);out[n]=0;return out;}}return NULL;}
static int find_json_true(const char *json, const char *key) {
    char needle[96]; const char *p;
    if (snprintf(needle, sizeof(needle), "\"%s\"", key) >= (int)sizeof(needle)) return 0;
    p = strstr(json, needle); if (!p) return 0;
    p = strchr(p + strlen(needle), ':'); if (!p) return 0;
    ++p; while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    return !strncmp(p, "true", 4);
}

static int query_state(const char *mode, char *state, size_t state_cap, int *paused, int *busy) {
    const char *host;
    const char *port = getenv("OC_MOONRAKER_PORT");
    struct addrinfo hints, *list = NULL, *it;
    char request[512], *response;
    size_t used = 0;
    int fd = -1, rc = -1;
    struct timeval tv = {2, 0};
    if (mode && !strcmp(mode, "tunneled")) {
        static char configured_host[256];
        if (oc_get_remote_host(configured_host, sizeof(configured_host)) != 0) return -1;
        host = configured_host;
    } else {
        host = getenv("OC_MOONRAKER_HOST");
        if (!host || !*host) host = "127.0.0.1";
    }
    if (!port || !*port) port = "7125";
    char resolved_host[64];
    if (mode && !strcmp(mode, "tunneled")) {
        if (oc_resolve_ipv4_host(host, resolved_host, sizeof(resolved_host)) != 0) return -1;
        host = resolved_host;
    }
    if (!state || state_cap < 2 || !paused) return -2;
    memset(&hints, 0, sizeof(hints)); hints.ai_socktype = SOCK_STREAM; hints.ai_family = AF_UNSPEC;
    if (getaddrinfo(host, port, &hints, &list) != 0) return -1;
    for (it = list; it; it = it->ai_next) {
        fd = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (fd < 0) continue;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, it->ai_addr, it->ai_addrlen) == 0) break;
        close(fd); fd = -1;
    }
    freeaddrinfo(list);
    if (fd < 0) return -1;
    snprintf(request, sizeof(request), "GET /printer/objects/query?print_stats&pause_resume&idle_timeout&manual_probe HTTP/1.0\r\nHost: %s\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n", host);
    if (write(fd, request, strlen(request)) != (ssize_t)strlen(request)) goto done;
    response = malloc(RESPONSE_LIMIT + 1); if (!response) goto done;
    while (used < RESPONSE_LIMIT) {
        ssize_t n = read(fd, response + used, RESPONSE_LIMIT - used);
        if (n <= 0) break;
        used += (size_t)n;
    }
    response[used] = '\0';
    {
        char *body = strstr(response, "\r\n\r\n");
        if (!strstr(response, " 200 ")) { free(response); goto done; }
        rc = -2;
        if (!body) { free(response); goto done; }
        body += 4;
        char *print_stats=find_json_object(body,"print_stats");char *pause_resume=find_json_object(body,"pause_resume");
        if (!print_stats || find_json_string(print_stats, "state", state, state_cap) != 0) { free(print_stats);free(pause_resume);free(response); goto done; }
        *paused = pause_resume ? find_json_true(pause_resume, "is_paused") : 0;
        free(print_stats);free(pause_resume);
        if (busy) {
            /* idle_timeout says "Printing" while Klipper runs any G-code (homing, calibrations, macros...);
               manual_probe is waiting for the user in a Z calibration */
            char *idle = find_json_object(body, "idle_timeout"), *probe = find_json_object(body, "manual_probe"), what[32];
            *busy = (idle && !find_json_string(idle, "state", what, sizeof(what)) && !strcmp(what, "Printing")) ||
                    (probe && find_json_true(probe, "is_active"));
            free(idle); free(probe);
        }
        if (*paused) snprintf(state, state_cap, "paused");
        else {
            size_t i; for (i=0; state[i]; ++i) if (state[i]>='A' && state[i]<='Z') state[i]=(char)(state[i]-'A'+'a');
        }
    }
    free(response); rc = 0;
done:
    close(fd); return rc;
}

int oc_moonraker_print_state_for_mode(const char *mode, char *state, size_t state_cap, int *paused) {
    return query_state(mode, state, state_cap, paused, NULL);
}

/* May Klipper or Moonraker be restarted now? 0 yes, 1 a print is running or paused, 2 Klipper is doing
   something else (calibration, homing, a macro), -1 it cannot be read. */
int oc_moonraker_busy_for_mode(const char *mode) {
    char state[64]; int paused = 0, busy = 0;
    if (query_state(mode, state, sizeof(state), &paused, &busy) != 0) return -1;
    if (paused || !strcmp(state, "printing") || !strcmp(state, "paused")) return 1;
    return busy ? 2 : 0;
}

int oc_moonraker_print_state(char *state, size_t state_cap, int *paused) {
    return oc_moonraker_print_state_for_mode("soc", state, state_cap, paused);
}

/* Run a short G-code on the Moonraker of the given mode (best effort).
   Used before a mode switch to release the motors (M84), so Klipper
   writes state that depends on motor off (oc-zsafe-home). */
int oc_moonraker_gcode_for_mode(const char *mode, const char *script) {
    const char *host;
    const char *port = getenv("OC_MOONRAKER_PORT");
    struct addrinfo hints, *list = NULL, *it;
    char request[768], response[2048], resolved_host[64], enc[256];
    size_t used = 0, e = 0;
    int fd = -1, rc = -1;
    struct timeval tv = {8, 0};
    const char *s;
    if (!script || !*script) return -1;
    for (s = script; *s && e + 4 < sizeof(enc); ++s) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-') enc[e++] = (char)c;
        else { snprintf(enc + e, sizeof(enc) - e, "%%%02X", c); e += 3; }
    }
    if (*s) return -1;
    enc[e] = '\0';
    if (mode && !strcmp(mode, "tunneled")) {
        static char configured_host[256];
        if (oc_get_remote_host(configured_host, sizeof(configured_host)) != 0) return -1;
        if (oc_resolve_ipv4_host(configured_host, resolved_host, sizeof(resolved_host)) != 0) return -1;
        host = resolved_host;
    } else {
        host = getenv("OC_MOONRAKER_HOST");
        if (!host || !*host) host = "127.0.0.1";
    }
    if (!port || !*port) port = "7125";
    memset(&hints, 0, sizeof(hints)); hints.ai_socktype = SOCK_STREAM; hints.ai_family = AF_UNSPEC;
    if (getaddrinfo(host, port, &hints, &list) != 0) return -1;
    for (it = list; it; it = it->ai_next) {
        fd = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (fd < 0) continue;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, it->ai_addr, it->ai_addrlen) == 0) break;
        close(fd); fd = -1;
    }
    freeaddrinfo(list);
    if (fd < 0) return -1;
    snprintf(request, sizeof(request), "POST /printer/gcode/script?script=%s HTTP/1.0\r\nHost: %s\r\nCache-Control: no-cache\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", enc, host);
    if (write(fd, request, strlen(request)) != (ssize_t)strlen(request)) goto done;
    while (used + 1 < sizeof(response)) {
        ssize_t n = read(fd, response + used, sizeof(response) - 1 - used);
        if (n <= 0) break;
        used += (size_t)n;
    }
    response[used] = '\0';
    if (strstr(response, " 200 ")) rc = 0;
done:
    close(fd); return rc;
}
