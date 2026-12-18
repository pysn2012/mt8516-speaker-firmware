// ledd - DingDong mini2 LED ring daemon
// Off after Wi-Fi connects; animates only during music/alarm playback or
// Xiaozhi conversation (state polled from local alarm HTTP :8080).
//
// Kernel LED protocol (/dev/leds_control):
//   12-byte header [delay(10ms), repeat(0=forever), nframes, mode(1=stop)]
//   followed by nframes * 36 bytes (12 LEDs x RGB).
// Enable gpio: /sys/bus/i2c/devices/1-003f/leds_en (1=on, 0=off).
#define _GNU_SOURCE
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>

#define LEDS_EN "/sys/bus/i2c/devices/1-003f/leds_en"
#define LED_DEV "/dev/leds_control"
#define API_HOST "127.0.0.1"
#define API_PORT 8080
#define LOGFILE "/data/opt/ledd.log"

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s) { (void)s; g_stop = 1; }

static void logmsg(const char *fmt, ...) {
    FILE *f = fopen(LOGFILE, "a");
    if (!f) return;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char ts[32];
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm);
    fprintf(f, "[%s] ", ts);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static int set_en(int v) {
    int fd = open(LEDS_EN, O_WRONLY);
    if (fd < 0) return -1;
    char c = v ? '1' : '0';
    ssize_t r = write(fd, &c, 1);
    close(fd);
    return r == 1 ? 0 : -1;
}

// Returns 0 on success. Kernel write handler returns 0 on success.
static int send_frames(int delay, int repeat, int nframes, int mode,
                       const unsigned char *data) {
    int len = 12 + nframes * 36;
    if (len > 0x2000 || delay <= 0 || nframes > 0xff) return -1;
    unsigned char *buf = calloc(1, len);
    if (!buf) return -1;
    buf[0] = (unsigned char)delay;
    buf[1] = (unsigned char)repeat;
    buf[2] = (unsigned char)nframes;
    buf[3] = (unsigned char)mode;
    if (nframes > 0 && data) memcpy(buf + 12, data, (size_t)nframes * 36);
    int fd = open(LED_DEV, O_WRONLY);
    if (fd < 0) { free(buf); return -1; }
    ssize_t w = write(fd, buf, (size_t)len);
    int e = errno;
    close(fd);
    free(buf);
    if (w < 0) { errno = e; return -1; }
    return 0;
}

static void leds_off(void) {
    unsigned char z[36];
    memset(z, 0, sizeof z);
    send_frames(35, 1, 1, 0, z); // one-shot black frame
    send_frames(1, 0, 0, 1, NULL); // stop timer
    set_en(0);
}

// Simple HTTP/1.0 GET to local alarm server; strips headers, body -> out.
static int http_get(const char *path, char *out, int outsz) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv;
    tv.tv_sec = 0; tv.tv_usec = 800000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(API_PORT);
    inet_pton(AF_INET, API_HOST, &sa.sin_addr);
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) { close(fd); return -1; }
    char req[256];
    int n = snprintf(req, sizeof req,
        "GET %s HTTP/1.0\r\nHost: " API_HOST "\r\nConnection: close\r\n\r\n", path);
    if (send(fd, req, (size_t)n, 0) != n) { close(fd); return -1; }
    int total = 0;
    while (total < outsz - 1) {
        ssize_t r = recv(fd, out + total, (size_t)(outsz - 1 - total), 0);
        if (r <= 0) break;
        total += (int)r;
    }
    close(fd);
    out[total] = 0;
    char *body = strstr(out, "\r\n\r\n");
    if (body) {
        body += 4;
        memmove(out, body, strlen(body) + 1);
    }
    return 0;
}

static int iface_has_ip(const char *name) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
    int ok = 0;
    if (ioctl(fd, SIOCGIFADDR, &ifr) == 0) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
        ok = sin->sin_addr.s_addr != 0;
    }
    close(fd);
    return ok;
}

enum {
    ST_OFF = 0,
    ST_MUSIC,
    ST_ALARM,
    ST_XZ_LISTEN,
    ST_XZ_THINK,
    ST_XZ_SPEAK,
    ST_XZ_CONNECT,
};

static int detect_state(void) {
    char buf[8192];
    int state = ST_OFF;
    if (http_get("/status", buf, sizeof buf) == 0) {
        int alarm = strstr(buf, "\"isAlarm\":true") != NULL;
        int playing = strstr(buf, "\"isStop\":false") != NULL &&
                      strstr(buf, "\"isPaused\":false") != NULL;
        if (alarm) state = ST_ALARM;
        else if (playing) state = ST_MUSIC;
    }
    if (http_get("/xiaozhi", buf, sizeof buf) == 0) {
        char *st = strstr(buf, "\"status\":{");
        if (st) {
            char *p = strstr(st, "\"state\":\"");
            if (p) {
                p += 9;
                char *e = strchr(p, '"');
                if (e) {
                    int len = (int)(e - p);
                    if (!(len == 4 && !strncmp(p, "idle", 4))) {
                        if (len == 9 && !strncmp(p, "listening", 9)) state = ST_XZ_LISTEN;
                        else if (len == 8 && !strncmp(p, "thinking", 8)) state = ST_XZ_THINK;
                        else if (len == 8 && !strncmp(p, "speaking", 8)) state = ST_XZ_SPEAK;
                        else state = ST_XZ_CONNECT;
                    }
                }
            }
        }
    }
    return state;
}

static const char *state_name(int s) {
    switch (s) {
    case ST_MUSIC: return "music";
    case ST_ALARM: return "alarm";
    case ST_XZ_LISTEN: return "xz-listening";
    case ST_XZ_THINK: return "xz-thinking";
    case ST_XZ_SPEAK: return "xz-speaking";
    case ST_XZ_CONNECT: return "xz-connecting";
    default: return "off";
    }
}

static unsigned char *comet(int nframes, int r, int g, int b, int tail, int dir) {
    static const int lv[6] = { 255, 150, 88, 48, 24, 10 };
    if (tail > 5) tail = 5;
    unsigned char *fr = calloc((size_t)nframes, 36);
    if (!fr) return NULL;
    for (int f = 0; f < nframes; f++) {
        unsigned char *px = fr + f * 36;
        int head = (dir > 0) ? (f % 12) : ((12 - (f % 12)) % 12);
        for (int t = 0; t <= tail; t++) {
            int idx = (head - t * dir + 120) % 12;
            int k = lv[t];
            px[idx * 3 + 0] = (unsigned char)((b * k) / 255); // hardware order BGR
            px[idx * 3 + 1] = (unsigned char)((g * k) / 255);
            px[idx * 3 + 2] = (unsigned char)((r * k) / 255);
        }
    }
    return fr;
}

static unsigned char *breathe(int nframes, int r, int g, int b, int minp, int maxp) {
    unsigned char *fr = calloc((size_t)nframes, 36);
    if (!fr) return NULL;
    for (int f = 0; f < nframes; f++) {
        int half = nframes / 2;
        int k = (f < half) ? f : (nframes - 1 - f);
        int lev = minp + ((maxp - minp) * k) / (half > 0 ? half : 1);
        unsigned char *px = fr + f * 36;
        for (int i = 0; i < 12; i++) {
            px[i * 3 + 0] = (unsigned char)((b * lev) / 255); // hardware order BGR
            px[i * 3 + 1] = (unsigned char)((g * lev) / 255);
            px[i * 3 + 2] = (unsigned char)((r * lev) / 255);
        }
    }
    return fr;
}

static unsigned char *blink(int nframes, int r, int g, int b, int on, int off) {
    unsigned char *fr = calloc((size_t)nframes, 36);
    if (!fr) return NULL;
    for (int f = 0; f < nframes; f++) {
        int lev = (f < nframes / 2) ? on : off;
        unsigned char *px = fr + f * 36;
        for (int i = 0; i < 12; i++) {
            px[i * 3 + 0] = (unsigned char)((b * lev) / 255); // hardware order BGR
            px[i * 3 + 1] = (unsigned char)((g * lev) / 255);
            px[i * 3 + 2] = (unsigned char)((r * lev) / 255);
        }
    }
    return fr;
}

static int apply_state(int state) {
    if (state == ST_OFF) {
        leds_off();
        return 0;
    }
    unsigned char *fr = NULL;
    int n = 0, delay = 10;
    switch (state) {
    case ST_MUSIC:
        n = 12; delay = 9;
        fr = comet(n, 255, 150, 30, 5, 1);
        break;
    case ST_ALARM:
        n = 12; delay = 5;
        fr = breathe(n, 255, 30, 20, 30, 255);
        break;
    case ST_XZ_LISTEN:
        n = 12; delay = 9;
        fr = comet(n, 0, 190, 255, 5, 1);
        break;
    case ST_XZ_THINK:
        n = 12; delay = 5;
        fr = comet(n, 150, 60, 255, 5, -1);
        break;
    case ST_XZ_SPEAK:
        n = 16; delay = 8;
        fr = breathe(n, 40, 230, 120, 25, 255);
        break;
    case ST_XZ_CONNECT:
        n = 8; delay = 12;
        fr = blink(n, 40, 90, 255, 200, 25);
        break;
    }
    if (!fr) return -1;
    set_en(1);
    int r = send_frames(delay, 0, n, 0, fr);
    free(fr);
    return r;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);

    // Start from dark: kills the kernel driver boot animation.
    leds_off();

    // Requirement: ring off once Wi-Fi is connected. Boot hook normally runs
    // after Wi-Fi init, but wait for wlan0 IP explicitly (max 60s).
    for (int i = 0; i < 120 && !g_stop; i++) {
        if (iface_has_ip("wlan0")) break;
        usleep(500000);
    }
    leds_off();

    int applied = -1;
    while (!g_stop) {
        int st = detect_state();
        if (st != applied) {
            if (apply_state(st) == 0) {
                applied = st;
                logmsg("state -> %s", state_name(st));
            }
        }
        usleep(250000);
    }
    leds_off();
    return 0;
}
