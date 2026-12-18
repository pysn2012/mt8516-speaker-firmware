// keyd - DingDong mini2 physical button daemon
// Reads /dev/input/event* and drives alarm HTTP API on 127.0.0.1:8080:
//   Vol+ / Vol-          -> /volp / /volm (app adjusts numid=41, 30-softvol-sync
//                           mirrors to real softvol numid=86)
//   Mic mute / Mute key  -> Xiaozhi start/stop (/ai when idle, else /aistop)
//   Power key            -> music play/pause (/pause <-> /resume)
//   Bluetooth key        -> next track while playing, else Xiaozhi start/stop
// All key events are logged to /data/opt/keyd.log for mapping diagnosis.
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
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <linux/input.h>

#define API_HOST "127.0.0.1"
#define API_PORT 8080
#define LOGFILE "/data/opt/keyd.log"

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s) { (void)s; g_stop = 1; }

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void logmsg(const char *fmt, ...) {
    struct stat st;
    if (stat(LOGFILE, &st) == 0 && st.st_size > 65536) {
        rename(LOGFILE, LOGFILE ".old");
    }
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

// GET path; body copied to out (optional). Returns 0 on HTTP 200-ish success.
static int http_get(const char *path, char *out, int outsz) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv;
    tv.tv_sec = 1; tv.tv_usec = 0;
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
    if (out && outsz > 0) {
        while (total < outsz - 1) {
            ssize_t r = recv(fd, out + total, (size_t)(outsz - 1 - total), 0);
            if (r <= 0) break;
            total += (int)r;
        }
        out[total] = 0;
        char *body = strstr(out, "\r\n\r\n");
        if (body) {
            body += 4;
            memmove(out, body, strlen(body) + 1);
        }
    } else {
        char tmp[256];
        while (recv(fd, tmp, sizeof tmp, 0) > 0) {}
    }
    close(fd);
    return 0;
}

static int xiaozhi_state(char *state, int statesz) {
    char buf[8192];
    state[0] = 0;
    if (http_get("/xiaozhi", buf, sizeof buf) != 0) return -1;
    char *st = strstr(buf, "\"status\":{");
    if (!st) return -1;
    char *p = strstr(st, "\"state\":\"");
    if (!p) return -1;
    p += 9;
    char *e = strchr(p, '"');
    if (!e) return -1;
    int len = (int)(e - p);
    if (len >= statesz) len = statesz - 1;
    memcpy(state, p, (size_t)len);
    state[len] = 0;
    return 0;
}

static void xiaozhi_toggle(const char *why) {
    char st[32];
    if (xiaozhi_state(st, sizeof st) == 0 && strcmp(st, "idle") != 0) {
        logmsg("%s -> xiaozhi stop (was %s) /aistop", why, st);
        http_get("/aistop", NULL, 0);
    } else {
        logmsg("%s -> xiaozhi start (state %s) /ai", why, st);
        http_get("/ai", NULL, 0);
    }
}

static void music_toggle(const char *why) {
    char buf[4096];
    if (http_get("/status", buf, sizeof buf) != 0) {
        logmsg("%s -> /pause (status unreachable)", why);
        http_get("/pause", NULL, 0);
        return;
    }
    int playing = strstr(buf, "\"isStop\":false") != NULL &&
                  strstr(buf, "\"isPaused\":false") != NULL;
    if (playing) {
        logmsg("%s -> /pause", why);
        http_get("/pause", NULL, 0);
    } else {
        logmsg("%s -> /resume", why);
        http_get("/resume", NULL, 0);
    }
}

// Physical key codes observed on this unit (keyd.log, 2026-12-18):
//   event0 115 KEY_VOLUMEUP  : Vol+ button
//   event0 113 KEY_MUTE      : Vol- button (mtk-kpd gives KEY_MUTE for Vol-)
//   event1 237 Bluetooth gpio: "O" (circle icon) button
//   event1 249 gpio-keys     : moon icon button (DT label powerkey, not KEY_POWER)
#define KEY_MOON_BTN 249
#define KEY_CIRCLE_BTN 237

static void handle_key(int code, const char *dev) {
    char why[64];
    snprintf(why, sizeof why, "%s key %d", dev, code);
    switch (code) {
    case KEY_VOLUMEUP:
        logmsg("%s -> /volp", why);
        http_get("/volp", NULL, 0);
        break;
    case KEY_VOLUMEDOWN:
    case KEY_MUTE:
        logmsg("%s -> /volm", why);
        http_get("/volm", NULL, 0);
        break;
    case KEY_MICMUTE:
    case KEY_CIRCLE_BTN:
        xiaozhi_toggle(why);
        break;
    case KEY_MOON_BTN:
        music_toggle(why);
        break;
    default:
        logmsg("%s (unmapped)", why);
        break;
    }
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);

    struct pollfd pfds[8];
    const char *names[8];
    int nfds = 0;
    for (int i = 0; i < 8; i++) {
        char path[32];
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        pfds[nfds].fd = fd;
        pfds[nfds].events = POLLIN;
        static char namebuf[8][16];
        snprintf(namebuf[nfds], 16, "event%d", i);
        names[nfds] = namebuf[nfds];
        nfds++;
    }
    if (nfds == 0) {
        logmsg("no input devices found");
        return 1;
    }
    logmsg("started, %d input devices", nfds);

    long long last_ms[KEY_CNT];
    memset(last_ms, 0, sizeof last_ms);

    while (!g_stop) {
        int r = poll(pfds, (nfds_t)nfds, 500);
        if (r <= 0) continue;
        for (int i = 0; i < nfds; i++) {
            if (!(pfds[i].revents & POLLIN)) continue;
            struct input_event ev[16];
            ssize_t n = read(pfds[i].fd, ev, sizeof ev);
            if (n <= 0) continue;
            int cnt = (int)(n / (ssize_t)sizeof(struct input_event));
            for (int k = 0; k < cnt; k++) {
                if (ev[k].type != EV_KEY) continue;
                int code = ev[k].code;
                int val = ev[k].value;
                if (val == 0) continue; // key release
                logmsg("%s EV_KEY code=%d value=%d", names[i], code, val);
                if (val == 2) continue; // autorepeat
                long long t = now_ms();
                if (code >= 0 && code < KEY_CNT) {
                    if (t - last_ms[code] < 100) continue; // cross-device dedup
                    last_ms[code] = t;
                }
                handle_key(code, names[i]);
            }
        }
    }
    return 0;
}
