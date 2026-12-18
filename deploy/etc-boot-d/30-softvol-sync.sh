#!/bin/sh
# Sync fake 'Master Volume' (numid=41, written by alarm web UI) to real
# ALSA softvol 'Amp Soft Volume' (numid=86) every 0.5s.
# NOTE: must use numid=86 - writing by name triggers a TLV read error (EPERM).
#
# v3 (rebuild 2026-12-12 after USRDATA reflash):
# 1. Backgrounds itself: custom-boot.sh runs boot.d/*.sh SERIALLY, a
#    foreground while-loop here blocks 40-xiaozhi.sh from ever running.
# 2. Boot default volume 20% (full-volume startup is scary / PMIC risk).
# 3. Retry logic: if cset fails (control locked while a stream is open),
#    don't update last so it retries next round.

DEFAULT_VOL=70
export ALSA_CONFIG_PATH=/data/opt/asound.conf

# Re-launch self in background once, then return to the boot chain
if [ "$1" != "--daemon" ]; then
    nohup "$0" --daemon >/dev/null 2>&1 &
    exit 0
fi

# Boot default: 70% on both the fake control and the real softvol.
# numid=86 only exists in the kernel ctl list after the softvol PCM has been
# opened once; leave last empty so the loop keeps retrying until it succeeds.
amixer -c 0 cset numid=41 $DEFAULT_VOL >/dev/null 2>&1
amixer -c 0 cset numid=86 $DEFAULT_VOL >/dev/null 2>&1
last=

while true; do
    v=$(amixer -c 0 cget numid=41 2>/dev/null | grep ': values=' | grep -oE '[0-9]+$')
    if [ -n "$v" ] && [ "$v" != "$last" ]; then
        if amixer -c 0 cset numid=86 $v >/dev/null 2>&1; then
            last=$v
        fi
    fi
    sleep 0.5
done
