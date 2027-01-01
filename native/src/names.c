/* names.c: opencreatorsoc.local, only while "local-names" is on (a tick in the Dashboard, the same on both machines).
 * The value on the board is "1 7" or "0 8": on or off, and how many times it was changed. The Mode Monitor keeps the two boards equal.
 * On: this answers whoever asks the local network for the name of the printer (mDNS), with the address of the network the question
 * came from, and the Mainsail menu uses the names. Off: nothing is open, and everything goes by IP. No Avahi needed; with one
 * running both answer, with the same address. */
#define _GNU_SOURCE
#include "api.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NAME "opencreatorsoc"
#define GROUP 0xE00000FBu /* 224.0.0.251 */

int oc_names_on(void) {
    const char *b = getenv("OC_API_BRIDGE_DIR");
    char path[600], c = 0;
    int fd;
    snprintf(path, sizeof(path), "%s/data/local-names", b && *b ? b : "/usr/data/opencreator/bridge");
    if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0) return 0;
    if (read(fd, &c, 1) != 1) c = 0;
    close(fd);
    return c == '1';
}

static int port(void) { const char *p = getenv("OC_MDNS_PORT"); return p && *p ? atoi(p) : 5353; }

static int listen_open(void) {
    int one = 1, ttl = 255, s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in a = {0};
    if (s < 0) return -1;
    a.sin_family = AF_INET; a.sin_port = htons((unsigned short)port()); a.sin_addr.s_addr = htonl(INADDR_ANY);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)); /* beside Avahi, if there is one */
    setsockopt(s, IPPROTO_IP, IP_PKTINFO, &one, sizeof(one));
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    setsockopt(s, IPPROTO_IP, IP_TTL, &ttl, sizeof(ttl));
    if (bind(s, (struct sockaddr *)&a, sizeof(a))) { close(s); return -1; }
    return s;
}

/* every network card, again and again: one may come later. Already joined: an error that does not matter */
static void join_all(int s) {
    struct if_nameindex *all = if_nameindex(), *i;
    for (i = all; i && i->if_index; i++) {
        struct ip_mreqn m = {0};
        if (!strcmp(i->if_name, "lo")) continue;
        m.imr_multiaddr.s_addr = htonl(GROUP); m.imr_ifindex = (int)i->if_index;
        setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof(m));
    }
    if (all) if_freenameindex(all);
}

static size_t put(unsigned char *o, size_t n, const void *p, size_t z) { memcpy(o + n, p, z); return n + z; }

/* the answer to a question of n bytes, 0 = nothing to say. legacy: a program without mDNS of its own, that wants its question back */
static size_t reply(const unsigned char *q, size_t n, struct in_addr me, int legacy, unsigned char *o) {
    static const unsigned char name[] = "\x0e" NAME "\x05" "local"; /* its last byte is the 0 that ends it */
    size_t at = 12, z = 0;
    int count, a = 0, other = 0;
    if (n < 12 || (q[2] & 0xF8)) return 0; /* an answer, or not a plain question */
    for (count = q[4] << 8 | q[5]; count > 0 && count < 64; count--) {
        size_t start = at;
        int type, pointer = 0;
        while (at < n && q[at] && !pointer) { if (q[at] >= 0xC0) pointer = 1; at += pointer ? 2 : (size_t)q[at] + 1; }
        if (!pointer) at++;
        if (at + 4 > n) break;
        type = q[at] << 8 | q[at + 1];
        at += 4;
        if (at - 4 - start != sizeof(name) || strncasecmp((const char *)q + start, (const char *)name, sizeof(name))) continue;
        if (type == 1 || type == 255) a = 1; else other = 1;
    }
    if (!a && !other) return 0;
    memset(o, 0, 12);
    if (legacy) { o[0] = q[0]; o[1] = q[1]; o[5] = 1; }
    o[2] = 0x84;
    o[7] = 1;
    z = 12;
    if (legacy) { z = put(o, z, name, sizeof(name)); z = put(o, z, a ? "\0\1\0\1" : "\0\x1c\0\1", 4); }
    if (a) { z = put(o, z, name, sizeof(name)); z = put(o, z, legacy ? "\0\1\0\1\0\0\0\x0a\0\4" : "\0\1\0\1\0\0\0\x3c\0\4", 10); z = put(o, z, &me, 4); }
    /* NSEC: there is only an IPv4. Without it the browser waits seconds for an IPv6 */
    z = put(o, z, name, sizeof(name)); z = put(o, z, legacy ? "\0\x2f\0\1\0\0\0\x0a\0" : "\0\x2f\0\1\0\0\0\x3c\0", 9);
    o[z++] = sizeof(name) + 3;
    z = put(o, z, name, sizeof(name)); z = put(o, z, "\0\1\x40", 3);
    if (a) o[11] = 1; /* there it is an additional record */
    return z;
}

static void answer(int s) {
    unsigned char q[1500], o[256];
    union { char b[CMSG_SPACE(sizeof(struct in_pktinfo))]; struct cmsghdr h; } c;
    struct sockaddr_in from;
    struct iovec v = {q, sizeof(q)};
    struct msghdr m = {0};
    struct cmsghdr *h;
    struct in_pktinfo *info = NULL;
    ssize_t n;
    size_t z;
    int legacy;
    m.msg_name = &from; m.msg_namelen = sizeof(from); m.msg_iov = &v; m.msg_iovlen = 1; m.msg_control = c.b; m.msg_controllen = sizeof(c.b);
    if ((n = recvmsg(s, &m, MSG_DONTWAIT)) <= 0) return;
    for (h = CMSG_FIRSTHDR(&m); h; h = CMSG_NXTHDR(&m, h))
        if (h->cmsg_level == IPPROTO_IP && h->cmsg_type == IP_PKTINFO) info = (struct in_pktinfo *)CMSG_DATA(h);
    /* only what was asked to the whole local network */
    if (!info || info->ipi_addr.s_addr != htonl(GROUP) || !info->ipi_spec_dst.s_addr || info->ipi_spec_dst.s_addr == htonl(GROUP)) return;
    legacy = ntohs(from.sin_port) != port();
    if (!(z = reply(q, (size_t)n, info->ipi_spec_dst, legacy, o))) return;
    if (!legacy) from.sin_addr.s_addr = htonl(GROUP);
    info->ipi_addr.s_addr = 0; /* out of the same card, with that address */
    v.iov_base = o; v.iov_len = z;
    m.msg_namelen = sizeof(from);
    (void)!sendmsg(s, &m, MSG_DONTWAIT);
}

static const char *plugin_dir(void) { const char *p = getenv("OC_API_PLUGIN_DIR"); return p && *p ? p : "/usr/data/opencreator/plugins"; }

/* the links of the Mainsail menu: names or IP, as the tick says */
static pid_t menu(const char *what, const char *how) {
    const char *python = getenv("OC_API_PYTHON");
    char script[600];
    pid_t p;
    if (!python || !*python) python = "/usr/data/python-hf/bin/python3";
    snprintf(script, sizeof(script), "%s/api-server/scripts/oc_navi.py", plugin_dir());
    if (access(script, R_OK) || access(python, X_OK)) return 0;
    if ((p = fork()) == 0) { execl(python, python, "-I", script, what, how, (char *)NULL); _exit(127); }
    return p > 0 ? p : 0;
}

static time_t wait_gone(void) { const char *p = getenv("OC_USB_WAIT"); return p && *p ? atoi(p) : 120; }

static void *names_loop(void *arg) {
    const char *navi = getenv("NAVI");
    int s = -1, was = oc_names_on(), now;
    pid_t child = 0;
    int entry = -1, usb;
    char mode[16];
    time_t gone = 0, seen = 0, looked = 0, joined = 0, t;
    struct timespec c;
    (void)arg;
    if (!navi || !*navi) navi = "/usr/data/opencreator/klipper/config/.theme/navi.json";
    for (;;) {
        struct pollfd p = {s, POLLIN, 0};
        if (s < 0) sleep(3);
        else if (poll(&p, 1, 3000) > 0) {
            if (p.revents & POLLIN) answer(s);
            else { close(s); s = -1; }
        }
        clock_gettime(CLOCK_MONOTONIC, &c);
        t = c.tv_sec;
        if (t - looked < 3) continue; /* a busy network must not make this read the files all the time */
        looked = t;
        if (child && waitpid(child, NULL, WNOHANG) != 0) child = 0;
        now = oc_names_on();
        if (now && s < 0 && (s = listen_open()) >= 0) joined = 0;
        if (!now && s >= 0) { close(s); s = -1; }
        if (s >= 0 && (!joined || t - joined >= 30)) { join_all(s); joined = t; }
        if (!child) {
            struct stat st;
            time_t when = stat(navi, &st) == 0 ? st.st_mtime : 0;
            /* changed here, or the menu was written by a plugin, which puts the IP */
            /* "Tunneled Mode" in the menu only with the SBC on the USB cable. It may be restarting: two minutes before it goes */
            usb = oc_usb_sbc() != 0;
            if (usb) gone = 0; else if (!gone) gone = t;
            if (usb != entry && (usb || t - gone >= wait_gone()) && !oc_get_mode(mode, sizeof(mode)) && !strcmp(mode, "soc")) {
                child = menu("tunneled", usb ? "on" : "off"); entry = usb;
            }
            else if (now != was || (now && when != seen)) { child = menu("refresh", NULL); was = now; seen = when; }
        }
    }
    return NULL;
}

void oc_names_start(void) {
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 128 * 1024);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    (void)!pthread_create(&t, &a, names_loop, NULL);
    pthread_attr_destroy(&a);
}
