#!/usr/bin/env python3
"""COM-only fast BROM locker: poll usbser COM ports at high frequency,
handshake + disable watchdog so the device stays parked in BROM mode.
(COM branch only - the heavy WinUSB/mtkclient branch in wait_brom.py
stars the 1-2s BROM window on this machine.)"""
import struct
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from wait_brom import BROM_VID, BROM_PIDS, handshake_com_port  # noqa: E402
from serial.tools import list_ports  # noqa: E402

deadline = time.monotonic() + 600
print("[lock] Polling COM ports (VID 0E8D) - plug cable with Vol+ & Vol- held...", flush=True)
while time.monotonic() < deadline:
    hits = [p for p in list_ports.comports() if p.vid == BROM_VID and p.pid in BROM_PIDS]
    if hits:
        port = hits[0].device
        print(f"[lock] BROM COM port detected: {port} - handshaking...", flush=True)
        try:
            info = handshake_com_port(port)
        except Exception as e:
            print(f"[lock] handshake error: {e}", flush=True)
            info = None
        if info and info.get("wdt_disabled"):
            print(f"[lock] SUCCESS - WDT DISABLED, device locked in BROM (hwcode=0x{info.get('hwcode'):04x})", flush=True)
            print("[lock] Now open Zadig calmly and switch VID_0E8D&PID_0003 to WinUSB.", flush=True)
            sys.exit(0)
        print("[lock] handshake did not lock (device left BROM) - keep waiting, try plugging again...", flush=True)
    time.sleep(0.02)
print("[lock] timeout 600s", flush=True)
sys.exit(1)
