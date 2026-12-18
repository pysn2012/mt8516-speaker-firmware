#!/usr/bin/env python3
"""Read-only Xiaozhi device-side MCP handshake probe.

Connects to the official Xiaozhi cloud using the speaker's own OTA-issued
credentials (same identity the firmware uses), performs the WebSocket hello,
answers the gateway's MCP handshake (initialize / server/discover / tools/list
/ ping) and reports whether the cloud actually discovers device-side tools.

This probe:
  * does NOT send audio and does NOT trigger a conversation;
  * does NOT call or execute any player/alarm tool on the device;
  * does NOT modify device configuration or print the channel token.

Requirements:
  * Python 3.8+ and `pip install websockets`
  * Run from a host on the same LAN as the speaker (for the /xiaozhi query).

Usage:
  python tools/xiaozhi-mcp/probe.py --device 192.168.31.24

Run it while Xiaozhi is idle and not in a conversation. The probe answers
tools/list with a diagnostic catalog (60 s gateway cache TTL); wait about a
minute (or reconnect Xiaozhi) before running voice acceptance tests.
"""

import argparse
import asyncio
import inspect
import json
import sys
import time
import urllib.error
import urllib.request

DEFAULT_OTA_URL = "https://api.tenclass.net/xiaozhi/ota/"
SERVER_NAME = "workday-alarm-clock-probe"
SERVER_VERSION = "0.1"
CACHE_TTL_MS = 60000

# Concise diagnostic copies of the schemas exposed by alarm v60.0's built-in
# device MCP (self.player.command / self.get_device_status). Calls received by
# this probe are answered with isError=true and never reach the speaker.
PROBE_TOOLS = [
    {
        "name": "self.player.command",
        "description": "probe only: built-in player/alarm command (not executed)",
        "inputSchema": {
            "type": "object",
            "properties": {
                "command": {
                    "type": "string",
                    "description": "e.g. vol 30, next, pause, search <keyword>",
                }
            },
            "required": ["command"],
        },
    },
    {
        "name": "self.get_device_status",
        "description": "probe only: built-in device status query (not executed)",
        "inputSchema": {"type": "object", "properties": {}},
    },
]


def http_json(url, data=None, headers=None, timeout=10.0):
    req = urllib.request.Request(url, data=data, headers=headers or {})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        raw = resp.read().decode("utf-8", errors="replace")
    return json.loads(raw)


def local_device_info(device, timeout):
    base = "http://%s:8080" % device.rstrip("/")
    xz = http_json(base + "/xiaozhi", timeout=timeout)
    cfg = xz.get("cfg") or {}
    sysinfo = {}
    try:
        sysinfo = http_json(base + "/sysinfo", timeout=timeout)
    except Exception:
        pass
    return {
        "mac": cfg.get("deviceMac") or "",
        "client_id": cfg.get("clientId") or "",
        "version": str(sysinfo.get("version") or "0.0.0"),
        "xiaozhi": xz,
    }


def ota_lookup(ota_url, mac, client_id, app_version, timeout):
    body = {
        "version": 2,
        "language": "zh-CN",
        "mac_address": mac,
        "uuid": client_id,
        "application": {"name": "xiaozhi", "version": app_version},
        "board": {
            "type": "generic",
            "name": "generic",
            "manufacturer": "",
            "mac": mac,
        },
        "protocol": {"features": {"mcp": True, "mcp_20260728": True}},
    }
    headers = {
        "Content-Type": "application/json",
        "Accept-Language": "zh-CN",
        "Device-Id": mac,
        "Client-Id": client_id,
        "Activation-Version": "1",
        "User-Agent": "generic/%s" % app_version,
    }
    data = json.dumps(body, ensure_ascii=False).encode("utf-8")
    return http_json(ota_url, data=data, headers=headers, timeout=timeout)


def is_modern(params):
    if not isinstance(params, dict):
        return False
    meta = params.get("_meta")
    if not isinstance(meta, dict):
        return False
    return meta.get("io.modelcontextprotocol/protocolVersion") == "2026-07-28"


def mcp_result(method, modern):
    if method == "server/discover":
        return {
            "supportedVersions": ["2026-07-28", "2024-11-05"],
            "capabilities": {"tools": {}},
            "ttlMs": CACHE_TTL_MS,
            "cacheScope": "private",
        }
    if method == "initialize":
        return {
            "protocolVersion": "2024-11-05",
            "capabilities": {"tools": {}},
            "serverInfo": {"name": SERVER_NAME, "version": SERVER_VERSION},
        }
    if method == "tools/list":
        result = {"tools": PROBE_TOOLS}
        if modern:
            result["ttlMs"] = CACHE_TTL_MS
            result["cacheScope"] = "private"
        return result
    if method == "tools/call":
        return {
            "content": [
                {
                    "type": "text",
                    "text": "probe: diagnostic only, device tool not executed",
                }
            ],
            "isError": True,
        }
    if method == "ping":
        return {}
    return None


async def send_mcp(ws, session_id, req_id, result, modern):
    if modern:
        result["resultType"] = "complete"
        result["_meta"] = {
            "io.modelcontextprotocol/serverInfo": {
                "name": SERVER_NAME,
                "version": SERVER_VERSION,
            }
        }
    msg = {
        "session_id": session_id,
        "type": "mcp",
        "payload": {"jsonrpc": "2.0", "id": req_id, "result": result},
    }
    await ws.send(json.dumps(msg, ensure_ascii=False))


async def send_mcp_error(ws, session_id, req_id, code, message):
    msg = {
        "session_id": session_id,
        "type": "mcp",
        "payload": {
            "jsonrpc": "2.0",
            "id": req_id,
            "error": {"code": code, "message": message},
        },
    }
    await ws.send(json.dumps(msg, ensure_ascii=False))


async def probe(args):
    try:
        import websockets
    except ImportError:
        print(
            "缺少依赖 websockets，请先执行: python -m pip install websockets",
            file=sys.stderr,
        )
        return 2

    info = local_device_info(args.device, args.timeout)
    mac = args.mac or info["mac"]
    client_id = args.client_id or info["client_id"]
    if not mac or not client_id:
        print("无法从 /xiaozhi 读取 deviceMac/clientId，请用 --mac/--client-id 指定", file=sys.stderr)
        return 2
    state = (info["xiaozhi"].get("status") or {}).get("state")
    print("[device] xiaozhi state=%s alarm=%s mac=%s" % (state, info["version"], mac), flush=True)
    if state and state != "idle":
        print("[warn] 小智当前不在 idle，建议等待其回到 idle 后再探测", flush=True)

    ota = ota_lookup(args.ota_url, mac, client_id, info["version"], args.timeout)
    activation = ota.get("activation")
    ws_cfg = ota.get("websocket") or {}
    if isinstance(activation, dict) and activation.get("code"):
        print(
            "[ota] 设备未绑定：收到配对码 %s（请先在 xiaozhi.me 绑定，本探测不会用 test-token 连接）"
            % activation.get("code"),
            flush=True,
        )
        return 2
    ws_url = ws_cfg.get("url") or ""
    token = ws_cfg.get("token") or ""
    if not ws_url or not token:
        print("[ota] 未返回 websocket 地址或 token，中止", file=sys.stderr)
        return 2
    print(
        "[ota] ws=%s token_len=%d (token 不显示)" % (ws_url, len(token)),
        flush=True,
    )

    headers = {
        "Authorization": "Bearer " + token,
        "Protocol-Version": "1",
        "Device-Id": mac,
        "Client-Id": client_id,
    }
    connect_kwargs = dict(open_timeout=args.timeout, close_timeout=2, max_size=4 * 1024 * 1024)
    if "additional_headers" in inspect.signature(websockets.connect).parameters:
        connect_kwargs["additional_headers"] = headers
    else:
        connect_kwargs["extra_headers"] = headers

    hello = {
        "type": "hello",
        "version": 1,
        "transport": "websocket",
        "audio_params": {
            "format": "opus",
            "sample_rate": 16000,
            "channels": 1,
            "frame_duration": 60,
        },
        "features": {"mcp": True, "mcp_20260728": True},
    }

    methods = []
    hello_seen = False
    done_at = None
    try:
        async with websockets.connect(ws_url, **connect_kwargs) as ws:
            print("[ws] connected", flush=True)
            await ws.send(json.dumps(hello, ensure_ascii=False))
            print("[ws] hello sent (features: mcp, mcp_20260728; no audio)", flush=True)

            deadline = time.monotonic() + args.timeout
            while True:
                now = time.monotonic()
                limit = deadline if done_at is None else min(deadline, done_at)
                if now >= limit:
                    break
                try:
                    raw = await asyncio.wait_for(ws.recv(), timeout=min(0.5, limit - now))
                except asyncio.TimeoutError:
                    continue
                if isinstance(raw, (bytes, bytearray)):
                    print("[ws] binary frame %d bytes (ignored)" % len(raw), flush=True)
                    continue
                try:
                    msg = json.loads(raw)
                except Exception:
                    print("[ws] non-JSON text ignored: %r" % raw[:120], flush=True)
                    continue
                typ = msg.get("type")
                session_id = msg.get("session_id", "")
                if typ == "hello":
                    hello_seen = True
                    print(
                        "[ws] hello: session_id=%s transport=%s"
                        % (session_id, msg.get("transport")),
                        flush=True,
                    )
                    continue
                if typ != "mcp":
                    print("[ws] type=%s ignored" % typ, flush=True)
                    continue

                payload = msg.get("payload") or {}
                method = payload.get("method")
                req_id = payload.get("id")
                params = payload.get("params")
                if method is None:
                    # Response to something the probe never sends; ignore.
                    continue
                if str(method).startswith("notifications/"):
                    print("[mcp] <- %s (no reply)" % method, flush=True)
                    methods.append(method)
                    continue

                modern = is_modern(params)
                keys = sorted(params.keys()) if isinstance(params, dict) else []
                print(
                    "[mcp] <- %s id=%r modern=%s params=%s"
                    % (method, req_id, modern, keys),
                    flush=True,
                )
                methods.append(method)

                if method == "tools/call":
                    call_params = params if isinstance(params, dict) else {}
                    print(
                        "[mcp]    tools/call name=%s (not executed)"
                        % call_params.get("name"),
                        flush=True,
                    )

                result = mcp_result(method, modern)
                if result is None:
                    await send_mcp_error(
                        ws, session_id, req_id, -32601, "Method not found: %s" % method
                    )
                else:
                    wrap_modern = (modern or method == "server/discover") and method != "initialize"
                    await send_mcp(ws, session_id, req_id, result, wrap_modern)
                    print("[mcp] -> %s result sent" % method, flush=True)
                    if method == "tools/list":
                        done_at = time.monotonic() + 0.5
    except Exception as exc:
        print("[ws] error: %s: %s" % (type(exc).__name__, exc), file=sys.stderr)
        ok = False
        discovered = any(m in methods for m in ("initialize", "server/discover"))
        if hello_seen and discovered and "tools/list" in methods:
            ok = True
    else:
        ok = False
        discovered = any(m in methods for m in ("initialize", "server/discover"))
        if hello_seen and discovered and "tools/list" in methods:
            ok = True

    print("[summary] methods=%s" % ",".join(methods), flush=True)
    if ok:
        print(
            "[result] PASS: cloud completed MCP handshake and requested tools/list "
            "(device-side tools are discoverable)",
            flush=True,
        )
        return 0
    if not hello_seen:
        print("[result] FAIL: no hello from cloud (ws or credentials problem)", file=sys.stderr)
    elif not discovered:
        print("[result] FAIL: cloud did not start MCP handshake", file=sys.stderr)
    else:
        print("[result] FAIL: cloud did not request tools/list", file=sys.stderr)
    return 1


def main():
    parser = argparse.ArgumentParser(
        description="小智设备端 MCP 只读握手探测（不执行任何设备工具、不发送音频）"
    )
    parser.add_argument(
        "--device",
        default="192.168.31.24",
        help="音箱局域网 IP（默认 192.168.31.24，读取 /xiaozhi 身份并查询 /sysinfo）",
    )
    parser.add_argument(
        "--ota-url",
        default=DEFAULT_OTA_URL,
        help="官方 OTA 地址（默认 %s）" % DEFAULT_OTA_URL,
    )
    parser.add_argument("--mac", default="", help="覆盖 Device-Id（默认取自 /xiaozhi）")
    parser.add_argument(
        "--client-id", default="", help="覆盖 Client-Id（默认取自 /xiaozhi）"
    )
    parser.add_argument(
        "--timeout", type=float, default=10.0, help="连接/等待秒数（默认 10）"
    )
    args = parser.parse_args()
    try:
        raise SystemExit(asyncio.run(probe(args)))
    except KeyboardInterrupt:
        raise SystemExit(130)


if __name__ == "__main__":
    main()
