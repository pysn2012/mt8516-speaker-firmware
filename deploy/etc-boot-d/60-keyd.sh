#!/bin/sh
# Physical button daemon: Vol+/Vol- -> /volp /volm, Mic -> Xiaozhi start/stop,
# Power -> play/pause, Bluetooth -> next track / Xiaozhi. Logs to /data/opt/keyd.log.
if [ -x /data/opt/keyd ] && ! pidof keyd >/dev/null 2>&1; then
    nohup /data/opt/keyd >/dev/null 2>&1 &
fi
