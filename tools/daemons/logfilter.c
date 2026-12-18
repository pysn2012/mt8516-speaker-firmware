// logfilter - drop high-frequency GIN access-log lines for the polled endpoints
// (/status and /xiaozhi) from alarm's combined stdout/stderr before writing to
// alarm.log. All application logs and other GIN lines (errors, /ai, /volp...) pass.
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <signal.h>

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    char buf[4096];
    while (fgets(buf, sizeof buf, stdin)) {
        if (strstr(buf, "[GIN]") && strstr(buf, "GET") &&
            (strstr(buf, "\"/status\"") || strstr(buf, "\"/xiaozhi\""))) {
            continue;
        }
        fputs(buf, stdout);
        fflush(stdout);
    }
    return 0;
}
