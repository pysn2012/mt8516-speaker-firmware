#!/bin/sh
export ALSA_CONFIG_PATH=/data/opt/asound.conf
cd /data/opt
exec ./xiaozhi_linux_rs > /data/opt/xiaozhi.log 2>&1
