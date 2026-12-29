/*
 * oc-midi-play: a MIDI file on the Creator 5's buzzer in tunneled mode, for oc-tunneled-midi, the OC MIDI of the SBC.
 *
 * Command of the bridge (POST /api/cmd/oc-midi-play): install.sh copies it to bridge/cmd/. It starts when a song is asked, and ends
 * with the song: nothing stays in memory. In SoC mode it refuses: there OpenCreator's [creator5_midi] plays, in Klipper.
 *
 * stdin:   play PORT FILE SPEED LEVEL TRANSPOSE CHANNEL    the song, taken from http://<who asks>:PORT/api/file?file=FILE
 *          stop
 *          state                                           "playing FILE", "idle" or "error ..."
 *
 * The reader of MIDI files, the mixer and the driver are those of oc-midi (src/oc_midi.c): keep them equal. The mixer and its timing
 * come from klippy/chelper/c5_buzzer.c of OpenCreator's Kalico (thanks to its authors).
 *
 * Build: mips-xburst2-linux-gnu-gcc -Os -Wall -Wextra -EL -mabi=32 -march=mips32r2 -mhard-float -mnan=2008 -static \
 *            -o bridge/oc-midi-play native/midi/oc_midi_play.c -lm
 *
 * This file may be distributed under the terms of the GNU GPLv3 license.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define TUNNEL_MARK "/usr/data/opencreator/tunneled/tunneled.sh"
#define MAX_MIDI    (1024 * 1024)

static volatile sig_atomic_t g_stop;
static char g_state[300], g_ready[300], g_lock[300];
static int g_lockfd = -1;

static double mono(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

/* ---- MIDI files ------------------------------------------------------------------------ */

static uint32_t be(const uint8_t *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | *p++; return v; }
static int varlen(const uint8_t *d, size_t end, size_t *p, uint32_t *v)
{
    int i;
    for (*v = 0, i = 0; i < 4 && *p < end; i++) {
        uint8_t b = d[(*p)++];
        *v = *v << 7 | (b & 0x7f);
        if (!(b & 0x80))
            return 0;
    }
    return -1;
}
enum { EV_NOTE_OFF, EV_NOTE_ON, EV_VOLUME, EV_ALL_OFF, EV_TEMPO };
typedef struct { uint32_t at, order; uint8_t kind, channel, note; uint32_t value; } ev_t;    /* at: ticks, then ms */

/* Same tick: tempo and volume first, then note-offs, then note-ons */
static int cmp_ev(const void *a, const void *b)
{
    static const uint8_t RANK[] = { 1, 2, 0, 1, 0 };
    const ev_t *x = a, *y = b;
    if (x->at != y->at)
        return x->at < y->at ? -1 : 1;
    if (RANK[x->kind] != RANK[y->kind])
        return RANK[x->kind] - RANK[y->kind];
    return x->order < y->order ? -1 : x->order > y->order;
}

/* Reads a file: number of notes (or -1 with a message), length in ms and, if out isn't NULL, the events in ms
 * without the leading silence (channel 0: all) */
static int midi_read(const uint8_t *d, size_t n, double speed, int only, ev_t **out, int *count, double *ms, char *err,
                     size_t esz)
{
    ev_t *t = NULL, *w;
    size_t p, end;
    int notes = 0, nt = 0, cap = 0, tracks, div, i, k;
    uint32_t v, last = 0;
    double now = 0, first = -1, us = 500000;

    if (n < 14 || memcmp(d, "MThd", 4)) {
        snprintf(err, esz, "not a MIDI file");
        return -1;
    }
    tracks = (int)be(d + 10, 2);
    div = (int)be(d + 12, 2);
    if (be(d + 8, 2) > 1 || div & 0x8000 || !div) {
        snprintf(err, esz, be(d + 8, 2) > 1 ? "MIDI format 2 not supported" : "SMPTE time not supported");
        return -1;
    }
    if (be(d + 4, 4) > n - 8)
        goto bad;
    for (p = 8 + be(d + 4, 4); tracks > 0; tracks--, p = end) {
        uint32_t tick = 0;
        int status = 0;
        if (p + 8 > n || memcmp(d + p, "MTrk", 4) || be(d + p + 4, 4) > n - p - 8)
            goto bad;
        end = p + 8 + be(d + p + 4, 4);
        p += 8;
        while (p < end) {
            ev_t e = { 0 };
            int use = 0;
            if (varlen(d, end, &p, &v) || p >= end)
                goto bad;
            tick += v;
            if (d[p] == 0xff) {
                int kind;
                if (p + 2 > end)
                    goto bad;
                kind = d[p + 1];
                p += 2;
                if (varlen(d, end, &p, &v) || v > end - p)
                    goto bad;
                if (kind == 0x51 && v == 3) {
                    e.kind = EV_TEMPO;
                    e.value = be(d + p, 3);
                    use = 1;
                }
                p += v;
                if (kind == 0x2f)
                    break;
            } else if (d[p] == 0xf0 || d[p] == 0xf7) {
                p++;
                if (varlen(d, end, &p, &v) || v > end - p)
                    goto bad;
                p += v;
            } else {
                if (d[p] & 0x80)
                    status = d[p++];
                else if (!status)
                    goto bad;
                k = status & 0xf0;
                if (k == 0xc0 || k == 0xd0) {
                    p++;
                    continue;
                }
                if (p + 2 > end)
                    goto bad;
                e.channel = status & 0x0f;
                e.note = d[p] & 0x7f;
                e.value = d[p + 1] & 0x7f;
                p += 2;
                use = !only || e.channel == only - 1;
                if (k == 0x90 && e.value)
                    e.kind = EV_NOTE_ON;
                else if (k == 0x80 || k == 0x90)
                    e.kind = EV_NOTE_OFF;
                else if (k == 0xb0 && e.note == 7)
                    e.kind = EV_VOLUME;
                else if (k == 0xb0 && (e.note == 120 || e.note == 123))
                    e.kind = EV_ALL_OFF;
                else
                    use = 0;
            }
            if (!use)
                continue;
            if (nt == cap) {
                cap = cap ? cap * 2 : 256;
                if (!(w = realloc(t, (size_t)cap * sizeof *t)))
                    abort();
                t = w;
            }
            e.at = tick;
            e.order = (uint32_t)nt;
            t[nt++] = e;
        }
    }
    if (nt)
        qsort(t, (size_t)nt, sizeof *t, cmp_ev);
    for (i = k = 0; i < nt; i++) {
        now += (double)(t[i].at - last) * us / div / 1e3 / speed;
        last = t[i].at;
        if (t[i].kind == EV_TEMPO) {
            us = t[i].value;
            continue;
        }
        if (t[i].kind == EV_NOTE_ON) {
            notes++;
            if (first < 0)
                first = now;
        }
        t[k] = t[i];
        /* before the first note: marked, moved to 0 below */
        t[k++].at = first < 0 ? 0 : (uint32_t)(now - first);
    }
    if (!notes) {
        snprintf(err, esz, "no notes in this file");
        free(t);
        return -1;
    }
    *ms = now - first;
    if (out) {
        *out = t;
        *count = k;
    } else
        free(t);
    return notes;
bad:
    snprintf(err, esz, "damaged MIDI file");
    free(t);
    return -1;
}

/* ---- buzzer ------------------------------------------------------------------------------ */

#define SAMPLE_RATE 16000
#define SAMPLES_PER_MS (SAMPLE_RATE / 1000)
#define PWM_CHANNEL "pc12"
#define PWM_PERIOD 1000             /* counts: a 64 kHz carrier */
#define PWM_MARGIN 20
#define DUTY_STEP 4
#define PWM_REQUEST 0x8001500B      /* /dev/jz_pwm */
#define PWM_SET_WC 0xC004502D
#define PWM_RETRIES 20
#define SPIN_S 20e-6
#define RESYNC_S 0.005
#define RT_PRIORITY 20
#define AUDIO_CPU 1
#define VOICES 24
#define DRUMS 4
#define DRUM_CHANNEL 9
#define GAIN 0.6f
#define HELD_FLOOR 0.35f
#define HELD_FADE 0.0015f

static struct { uint32_t phase, step; float amp, env; uint8_t channel, note, on; } voices[VOICES];
static struct { float env, fade, amp, value; int hold, count; } drums[DRUMS];
static float ch_volume[16];
static uint32_t noise = 0xace1;
static int pwm_fd = -1, pwm_index, next_drum;
static FILE *pwm_dump;              /* tests: the duty values go to a file, at full speed */

static void run_event(const ev_t *e, int transpose)
{
    int i, v = -1;
    switch (e->kind) {
    case EV_NOTE_ON:
        if (e->channel == DRUM_CHANNEL) {
            int k = e->note == 35 || e->note == 36, sn = e->note == 38 || e->note == 40;
            i = next_drum;
            next_drum = (next_drum + 1) % DRUMS;
            drums[i].env = 1.f;
            drums[i].count = 0;
            drums[i].hold = k ? 8 : 1;
            drums[i].fade = k ? 0.992f : sn ? 0.996f : 0.985f;
            drums[i].amp = (float)e->value / 127.f * (k ? 1.2f : sn ? 1.f : 0.5f);
            break;
        }
        for (i = 0; i < VOICES && v < 0; i++)
            if (!voices[i].on)
                v = i;
        if (v < 0)
            for (v = 0, i = 1; i < VOICES; i++)
                if (voices[i].env < voices[v].env)
                    v = i;
        voices[v].step = (uint32_t)(int64_t)fmin(440. * pow(2, (e->note + transpose - 69) / 12.) * 4294967296. / SAMPLE_RATE,
                                                 2147483647.);
        voices[v].amp = (float)e->value / 127.f;
        voices[v].env = 1.f;
        voices[v].channel = e->channel;
        voices[v].note = e->note;
        voices[v].on = 1;
        break;
    case EV_NOTE_OFF:
        for (i = 0; i < VOICES; i++)
            if (voices[i].on && voices[i].channel == e->channel && voices[i].note == e->note) {
                voices[i].on = 0;
                break;
            }
        break;
    case EV_VOLUME:
        ch_volume[e->channel] = (float)e->value / 127.f;
        break;
    case EV_ALL_OFF:
        for (i = 0; i < VOICES; i++)
            if (voices[i].channel == e->channel)
                voices[i].on = 0;
        break;
    }
}
static void mix_block(float *out, float gain)
{
    int i, s;
    memset(out, 0, SAMPLES_PER_MS * sizeof *out);
    for (i = 0; i < VOICES; i++) {
        float level;
        if (!voices[i].on)
            continue;
        level = voices[i].amp * voices[i].env * ch_volume[voices[i].channel];
        for (s = 0; s < SAMPLES_PER_MS; s++) {
            voices[i].phase += voices[i].step;
            out[s] += voices[i].phase & 0x80000000u ? level : -level;
        }
        if (voices[i].env > HELD_FLOOR)
            voices[i].env -= voices[i].env * HELD_FADE;
    }
    for (i = 0; i < DRUMS; i++) {
        if (drums[i].env < 0.01f)
            continue;
        for (s = 0; s < SAMPLES_PER_MS; s++) {
            if (drums[i].count-- <= 0) {
                drums[i].count = drums[i].hold - 1;
                noise = noise * 1664525u + 1013904223u;
                drums[i].value = noise & 0x80000000u ? 1.f : -1.f;
            }
            out[s] += drums[i].value * drums[i].amp * drums[i].env * ch_volume[DRUM_CHANNEL];
            drums[i].env *= drums[i].fade;
        }
    }
    for (s = 0; s < SAMPLES_PER_MS; s++)
        out[s] = fmaxf(-1.f, fminf(1.f, out[s] * gain));
}
static int write_wc(int high, int low)
{
    uint32_t arg[2] = { (uint32_t)pwm_index, (uint32_t)high << 16 | (uint32_t)low };
    int i;
    for (i = 0; i < PWM_RETRIES; i++)
        if (ioctl(pwm_fd, PWM_SET_WC, arg) == 0)
            return 1;
    return 0;
}
static void sleep_until(double when)
{
    double wait = when - mono();
    if (wait > 0) {
        struct timespec ts = { (time_t)wait, (long)(fmod(wait, 1) * 1e9) };
        nanosleep(&ts, NULL);
    }
}
static void sound(const ev_t *ev, int count, uint32_t length, int transpose, int level)
{
    const double step = 1.0 / SAMPLE_RATE;
    const int swing = PWM_PERIOD / 2 - PWM_MARGIN;
    struct sched_param rt = { .sched_priority = RT_PRIORITY };
    float mix[SAMPLES_PER_MS];
    double start;
    uint32_t t;
    int last = -1, next = 0, i, s;
    cpu_set_t cpus;
    for (i = 0; i < 16; i++)
        ch_volume[i] = 100 / 127.f;
    if (!pwm_dump) {
        CPU_ZERO(&cpus);
        CPU_SET(AUDIO_CPU, &cpus);
        sched_setaffinity(0, sizeof cpus, &cpus);
        sched_setscheduler(0, SCHED_FIFO, &rt);
    }
    start = mono();
    for (t = 0; t < length && !g_stop; t++) {
        if (!pwm_dump)
            sleep_until(start - step);
        while (next < count && ev[next].at <= t)
            run_event(&ev[next++], transpose);
        mix_block(mix, GAIN * (float)level / 100.f);
        for (s = 0; s < SAMPLES_PER_MS; s++) {
            int high = (PWM_PERIOD / 2 + (int)(mix[s] * swing)) & ~(DUTY_STEP - 1);
            if (pwm_dump) {
                fwrite(&(int16_t){ (int16_t)high }, 2, 1, pwm_dump);
                continue;
            }
            if (high == last)
                continue;
            sleep_until(start + s * step - SPIN_S);
            while (mono() < start + s * step)
                ;
            if (write_wc(high, PWM_PERIOD - high))
                last = high;
        }
        start += SAMPLES_PER_MS * step;
        if (mono() - start > RESYNC_S)
            start = mono();
    }
    if (pwm_dump) {
        fclose(pwm_dump);
        while (!g_stop && getenv("OC_MIDI_PWM_WAIT"))
            usleep(20000);
    } else
        write_wc(1, 0);
}

/* One cmd_pwm command (the vendor's PWM tool). Killed after 3 s. 0 = done. */
static int cmd_pwm(const char *a, const char *b, const char *c, const char *d, const char *e, const char *f)
{
    pid_t pid = fork();
    int st, i;
    if (pid < 0)
        return -1;
    if (!pid) {
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0);
        dup2(nul, 1);
        dup2(nul, 2);
        signal(SIGTERM, SIG_DFL);
        execlp("cmd_pwm", "cmd_pwm", a, b, c, d, e, f, (char *)NULL);
        _exit(127);
    }
    for (i = 0; i < 300; i++) {
        if (waitpid(pid, &st, WNOHANG) == pid)
            return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        usleep(10000);
    }
    kill(pid, SIGKILL);
    waitpid(pid, &st, WNOHANG);
    return -1;
}

static void write_off(void)
{
    cmd_pwm("set_wc", PWM_CHANNEL, "1", "0", NULL, NULL);
    cmd_pwm("disable_channels", PWM_CHANNEL, NULL, NULL, NULL, NULL);
}

static int fail(const char *msg)
{
    fprintf(stderr, "%s\n", msg);
    return 1;
}
static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "we");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}
static size_t get(const char *path, char *out, size_t sz)
{
    FILE *f = fopen(path, "re");
    size_t n = f ? fread(out, 1, sz - 1, f) : 0;
    out[n] = 0;
    if (f)
        fclose(f);
    return n;
}

/* The channel is set up once for each start of the printer: the kernel refuses it (harmlessly) when it is already working, and
 * asking again and again can hang the driver. */
static int buzzer_ready(void)
{
    char boot[64], was[64];
    int rc;
    get("/proc/sys/kernel/random/boot_id", boot, sizeof boot);
    get(g_ready, was, sizeof was);
    if (*boot && !strcmp(boot, was))
        return 0;
    rc = cmd_pwm("config", PWM_CHANNEL, "freq=50000000", "max_level=300", "active_level=1", "accuracy_priority=freq");
    if (rc == 127 || rc < 0)
        return fail(rc == 127 ? "cmd_pwm not found on this printer" : "the buzzer driver does not answer");
    cmd_pwm("set_level", PWM_CHANNEL, "100", NULL, NULL, NULL);
    cmd_pwm("set_prescale", PWM_CHANNEL, "6", NULL, NULL, NULL);
    put(g_ready, boot);
    return 0;
}

/* The state file: "<pid of the one that plays> <file>", or "0 <error>" */
static int read_state(int *pid, char *what, size_t sz)
{
    char t[300], path[64], cmd[256];
    size_t n;
    get(g_state, t, sizeof t);
    *pid = 0;
    *what = 0;
    if (sscanf(t, "%d %250[^\n]", pid, t) != 2)
        return 0;
    snprintf(what, sz, "%s", t);
    if (*pid > 1) {
        snprintf(path, sizeof path, "/proc/%d/cmdline", *pid);
        for (n = get(path, cmd, sizeof cmd); n; n--)      /* the words are divided by zeros */
            if (!cmd[n - 1])
                cmd[n - 1] = ' ';
        if (strstr(cmd, "oc-midi-play"))
            return 1;
        *what = 0;      /* it was killed */
    }
    *pid = 0;
    return 0;
}

static void stop_playing(void)
{
    char what[260];
    int pid, i;
    if (!read_state(&pid, what, sizeof what))
        return;
    kill(pid, SIGTERM);
    for (i = 0; i < 200 && !kill(pid, 0); i++) {
        if (i == 150)
            kill(pid, SIGKILL);
        usleep(10000);
    }
    if (i > 150)
        write_off();
}

/* GET from the machine that asked. The body (allocated), or NULL */
static char *fetch(const char *ip, int port, const char *path, size_t max, size_t *len, int wait)
{
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((unsigned short)port) };
    struct timeval tv = { wait, 0 };
    char rq[400], *d = NULL, *e, *b;
    size_t n = 0, cap = 0;
    ssize_t r;
    double end = mono() + 3 * wait;
    int code = 0, fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return NULL;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    snprintf(rq, sizeof rq, "GET %s HTTP/1.0\r\nHost: %s:%d\r\nConnection: close\r\n\r\n", path, ip, port);
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1 || connect(fd, (struct sockaddr *)&a, sizeof a) ||
        send(fd, rq, strlen(rq), MSG_NOSIGNAL) != (ssize_t)strlen(rq))
        goto out;
    for (;;) {
        if (n + 8193 > cap) {
            cap = cap ? cap * 2 : 32768;
            if (cap > max + 65536 || !(b = realloc(d, cap)))
                goto out;
            d = b;
        }
        r = recv(fd, d + n, 8192, 0);
        if (r < 0 || mono() > end)
            goto out;
        if (!r)
            break;
        n += (size_t)r;
        d[n] = 0;
    }
    if (!d || !(e = strstr(d, "\r\n\r\n")) || sscanf(d, "HTTP/%*s %d", &code) != 1 || code != 200)
        goto out;
    e += 4;
    n -= (size_t)(e - d);
    b = strcasestr(d, "\r\ncontent-length:");
    if (n > max || (b && b < e && strtoul(b + 17, NULL, 10) != n))      /* cut on the way */
        goto out;
    memmove(d, e, n + 1);
    *len = n;
    close(fd);
    return d;
out:
    close(fd);
    free(d);
    return NULL;
}

/* A print on the machine that asked? It has Klipper and Moonraker: this board then carries the printer's serial ports. */
static int printing(const char *ip)
{
    const char *p = getenv("OC_MIDI_MOON_PORT");
    size_t n;
    char *d = fetch(ip, p ? atoi(p) : 7125, "/printer/objects/query?print_stats=state", 65536, &n, 3);
    int yes = d && (strstr(d, "\"printing\"") || strstr(d, "\"paused\""));
    free(d);
    return yes;
}

/* Names that are safe in an address and in a macro */
static int valid_file(const char *f)
{
    size_t n = strlen(f), i;
    if (n < 5 || n > 90 || !isalnum((unsigned char)*f) || (strcasecmp(f + n - 4, ".mid") && (n < 6 || strcasecmp(f + n - 5, ".midi"))))
        return 0;
    for (i = 0; i < n; i++)
        if (!isalnum((unsigned char)f[i]) && !strchr("._-", f[i]))
            return 0;
    return 1;
}

static void on_signal(int sig) { (void)sig; g_stop = 1; }

/* Goes on after the answer: one process plays, this one waits for its end and looks at the print */
static void go_on(const char *ip, const char *file, ev_t *ev, int count, double ms, int transpose, int level)
{
    struct sigaction sa;
    char text[300];
    double looked = mono();
    int nul = open("/dev/null", O_RDWR), st = 0, told = 0;
    pid_t child, me;

    if (g_lockfd >= 0)
        close(g_lockfd);        /* a song must not keep the others waiting */
    setsid();
    dup2(nul, 0);
    dup2(nul, 1);
    dup2(nul, 2);
    if (nul > 2)
        close(nul);
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    me = getpid();
    child = fork();
    if (!child) {
        const char *dump = getenv("OC_MIDI_PWM_DUMP");
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != me)
            _exit(0);
        if (dump)
            pwm_dump = fopen(dump, "wb");
        else {
            pwm_fd = open("/dev/jz_pwm", O_RDWR | O_CLOEXEC);
            pwm_index = pwm_fd < 0 ? -1 : ioctl(pwm_fd, PWM_REQUEST, PWM_CHANNEL);
            if (pwm_index < 0)
                _exit(1);
        }
        sound(ev, count, (uint32_t)ms + 1, transpose, level);
        _exit(0);
    }
    free(ev);
    while (child > 0 && waitpid(child, &st, WNOHANG) == 0) {
        if (g_stop && !told++)
            kill(child, SIGTERM);
        if (!g_stop && mono() - looked > 2) {
            if (printing(ip))
                g_stop = 1;
            looked = mono();
        }
        usleep(g_stop ? 5000 : 100000);
    }
    write_off();
    if (child < 0 || !WIFEXITED(st) || WEXITSTATUS(st))
        put(g_state, "0 can't open the PWM driver\n");
    else {
        /* only if it is still ours: another song may have started */
        snprintf(text, sizeof text, "%d %s\n", (int)me, file);
        char now[300];
        get(g_state, now, sizeof now);
        if (!strcmp(now, text))
            unlink(g_state);
    }
}

static int play(char *line)
{
    const char *ip = getenv("OC_BRIDGE_PEER"), *mark = getenv("OC_MIDI_TUNNEL_MARK");
    char file[100], path[160], err[200] = "", text[300], *d;
    int port, level, transpose, channel, count = 0, i;
    double speed, ms = 0;
    ev_t *ev = NULL;
    size_t len;
    pid_t pid;

    if (sscanf(line, "play %d %99s %lf %d %d %d", &port, file, &speed, &level, &transpose, &channel) != 6 || port < 1 ||
        port > 65535 || !valid_file(file) || !(speed >= 0.1 && speed <= 10) || level < 1 || level > 100 || transpose < -48 ||
        transpose > 48 || channel < 0 || channel > 16)
        return fail("bad request");
    if (access(mark ? mark : TUNNEL_MARK, X_OK))
        return fail("the printer is in SoC mode: Klipper plays");
    if (!ip || !*ip)
        return fail("who is asking?");
    if (printing(ip))
        return fail("Not while printing");
    snprintf(path, sizeof path, "/api/file?file=%s", file);
    if (!(d = fetch(ip, port, path, MAX_MIDI, &len, 5)))
        return fail("the song cannot be read from the SBC");
    i = midi_read((uint8_t *)d, len, speed, channel, &ev, &count, &ms, err, sizeof err);
    free(d);
    if (i < 0)
        return fail(err);
    stop_playing();
    if (buzzer_ready()) {
        free(ev);
        return 1;
    }
    cmd_pwm("set_wc", PWM_CHANNEL, "1", "0", NULL, NULL);
    cmd_pwm("enable_channels", PWM_CHANNEL, NULL, NULL, NULL, NULL);
    pid = fork();
    if (pid < 0)
        return fail("cannot start the player");
    if (!pid) {
        /* the state is written by the parent first */
        for (i = 0; i < 200; i++) {
            int p;
            char w[260];
            read_state(&p, w, sizeof w);
            if (p == getpid())
                break;
            usleep(5000);
        }
        go_on(ip, file, ev, count, ms, transpose, level);
        _exit(0);
    }
    free(ev);
    snprintf(text, sizeof text, "%d %s\n", (int)pid, file);
    put(g_state, text);
    printf("playing %s %.1f\n", file, ms / 1000);
    return 0;
}

int main(void)
{
    const char *tmp = getenv("OC_MIDI_TMP"), *env = getenv("PATH");
    char line[300] = "", what[260], path[1024];
    ssize_t n;
    size_t have = 0;
    int pid, rc = 0;

    snprintf(path, sizeof path, "%s:/usr/bin:/usr/sbin:/bin:/sbin:/usr/local/bin:/usr/prog/bin", env ? env : "");
    setenv("PATH", path, 1);        /* cmd_pwm */
    if (!tmp)
        tmp = "/tmp";
    snprintf(g_state, sizeof g_state, "%s/.oc-midi-play", tmp);
    snprintf(g_ready, sizeof g_ready, "%s/.oc-midi-play.ready", tmp);
    snprintf(g_lock, sizeof g_lock, "%s/.oc-midi-play.lock", tmp);
    while (have < sizeof line - 1 && (n = read(0, line + have, sizeof line - 1 - have)) > 0)
        have += (size_t)n;
    line[have] = 0;
    if (!strncmp(line, "state", 5)) {
        if (read_state(&pid, what, sizeof what))
            printf("playing %s\n", what);
        else
            printf(*what ? "error %s\n" : "idle\n", what);
        return 0;
    }
    /* one at a time: two songs asked together must not both open the driver */
    g_lockfd = open(g_lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (g_lockfd >= 0)
        flock(g_lockfd, LOCK_EX);
    if (!strncmp(line, "play ", 5))
        rc = play(line);
    else if (!strncmp(line, "stop", 4)) {
        stop_playing();
        unlink(g_state);
        puts("stopped");
    } else
        rc = fail("play, stop or state");
    fflush(stdout);
    return rc;
}
