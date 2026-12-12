#!/bin/sh
# Auto-start workdayAlarmClock (nohup: survives adbd session teardown)
#
# v2 (2026-12-12): prepend /data/opt to PATH - alarm (Go) forks "aplay" via
# PATH lookup; rootfs (/usr/bin/aplay, factory ELF) is read-only 100% full so
# it cannot be replaced there. With /data/opt first, alarm resolves to our
# v3 wrapper (ALSA_CONFIG_PATH + softvol route) -> web volume control works.
if ! pidof alarm >/dev/null 2>&1; then
    cd /data/opt
    PATH=/data/opt:$PATH nohup ./alarm > /data/opt/alarm.log 2>&1 &
fi
