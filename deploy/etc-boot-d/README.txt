Drop executable *.sh scripts here to run automatically at boot
after ADB, Dropbear SSH, ZRAM, expanded storage (/data/opt, /data/models),
USB RNDIS, and Wi-Fi initialization.

Scripts run SERIALLY in filename order: any daemon started here must
background itself (nohup ... & or self-daemonize) and return immediately.

Current hooks (see docs/05-led-keys-timesync-v1.md):
  00-time-sync.sh      sync clock via HTTP Date header (+ bounded NTP fallback)
  10-audio-path.sh     speaker/amp ALSA mixer path init
  20-alarm.sh          start alarm with logfilter pipe + PATH/ALSA_CONFIG_PATH
  30-softvol-sync.sh   sync numid=41 (Master Volume) -> numid=86 (Amp Soft Volume);
                       self-backgrounds with --daemon
  50-ledd.sh           start LED ring daemon /data/opt/ledd
  60-keyd.sh           start physical key daemon /data/opt/keyd
