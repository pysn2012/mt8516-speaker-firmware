#!/bin/sh
# Sync system clock (TLS/HTTPS needs correct time). Boot hooks run after network init.
for i in 1 2 3 4 5; do
    if ntpd -q -n -p ntp.aliyun.com -p pool.ntp.org >/dev/null 2>&1; then
        echo "time sync OK: $(date)"
        exit 0
    fi
    sleep 3
done
# Fallback: fixed base date so TLS still works even if NTP unreachable
date -s "2026-12-11 22:00:00" >/dev/null 2>&1 || busybox date -s "2026-12-11 22:00:00"
echo "NTP failed, fallback date set: $(date)"
