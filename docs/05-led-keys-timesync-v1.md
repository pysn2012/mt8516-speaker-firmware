# 05 - 时间同步、灯环驱动与物理按键（用户态 daemon v1）

> 适用设备：京东叮咚 mini2（`LS-TOP2` / MT8516，aarch64，Yocto Linux 4.4.22，alarm v58.0+ 内置小智）
> 更新日期：2026-12-18
> 状态：**已上机实测通过** —— 时间同步、小智联网对话、音量加减、4 个物理按键、灯环各状态灯效均确认正常
> 安全边界：本方案所有改动都只落在可写的 `/data`（`/data/etc/boot.d` 与 `/data/opt`），**不刷写、不修改任何签名分区**（ROOTFS / BOOTIMG / TEE / UBOOT / NVRAM 等）。

---

## 1. 功能一览与文件清单

| 仓库路径 | 设备路径 | 作用 |
| :--- | :--- | :--- |
| `deploy/etc-boot-d/00-time-sync.sh` | `/data/etc/boot.d/00-time-sync.sh` | 开机校时 v3：HTTP `Date` 响应头 + 有界 NTP 兜底（修复“连不上网”） |
| `deploy/etc-boot-d/10-audio-path.sh` | `/data/etc/boot.d/10-audio-path.sh` | 音频通路初始化（已有，alarm/小智发声依赖） |
| `deploy/etc-boot-d/20-alarm.sh` | `/data/etc/boot.d/20-alarm.sh` | 启动 alarm v3：经 `logfilter` 输出日志、设置 `PATH` 与 `ALSA_CONFIG_PATH` |
| `deploy/etc-boot-d/30-softvol-sync.sh` | `/data/etc/boot.d/30-softvol-sync.sh` | 把 `numid=41` 同步到真实 softvol `numid=86`（每 0.5s，失败自动重试） |
| `deploy/etc-boot-d/50-ledd.sh` | `/data/etc/boot.d/50-ledd.sh` | 后台启动灯环 daemon `ledd` |
| `deploy/etc-boot-d/60-keyd.sh` | `/data/etc/boot.d/60-keyd.sh` | 后台启动按键 daemon `keyd` |
| `deploy/data-opt/ledd`（源码 `tools/daemons/ledd.c`） | `/data/opt/ledd` | 灯环 daemon（静态 ARM64，预编译） |
| `deploy/data-opt/keyd`（源码 `tools/daemons/keyd.c`） | `/data/opt/keyd` | 物理按键 daemon（静态 ARM64，预编译） |
| `deploy/data-opt/logfilter`（源码 `tools/daemons/logfilter.c`） | `/data/opt/logfilter` | 过滤轮询产生的 `[GIN] /status`、`/xiaozhi` 访问日志，防止撑满 `/data` |
| `deploy/data-opt/aplay` | `/data/opt/aplay` | 既有 aplay 包装脚本（设置 softvol 后调用 `/usr/bin/aplay`） |
| `deploy/data-opt/asound.conf` | `/data/opt/asound.conf` | 既有 ALSA 配置（`softspk` = `Amp Soft Volume` softvol） |
| `tools/daemons/build.sh` | — | 交叉编译脚本（`aarch64-linux-gnu-gcc -static -Os -s`） |

> 说明：`alarm` 主程序（Go 闭源二进制）与 `workdayAlarmClock.json`（含网易云 cookie 等私密配置）**不入库**；请按 [docs/04](04-xiaozhi-alarm-builtin-v1.1.md) 从设备侧准备/保留。

---

## 2. 使用说明

### 2.1 物理按键

4 个实体按键均为“按下即触发”（不区分长短按），由 `/data/opt/keyd` 读取 evdev 后调用本地 alarm HTTP API：

| 物理按键 | 内核上报（实测） | 功能 | 具体行为 |
| :--- | :--- | :--- | :--- |
| **音量 +** | `event0` 键码 `115` (`KEY_VOLUMEUP`) | 增大音量 | `GET /volp`：`/status.volume` +5，alarm 同步调整硬件音量（`numid=41` → `numid=86`） |
| **音量 -** | `event0` 键码 `113` (`KEY_MUTE`) | 减小音量 | `GET /volm`：`/status.volume` -5（注意：mtk-kpd 把这颗键报成 `KEY_MUTE`，不是 `114`） |
| **O 键（圆圈图标）** | `event1` 键码 `237`（DT 标签 `Bluetooth`，GPIO51） | 小智对话 开 / 关 | `/xiaozhi` 状态为 `idle` → `GET /ai` 开始一轮；任何非 idle 状态（listening/thinking/speaking/……）→ `GET /aistop` 立即结束。正在放音乐时会由 alarm 自动暂停音乐让小智说话 |
| **月亮图标键** | `event1` 键码 `249`（DT 标签 `powerkey`，GPIO50） | 音乐 播放 / 暂停 | `/status` 显示正在播放（`isStop:false && isPaused:false`）→ `GET /pause`；否则 → `GET /resume` |

- 每次按键及动作结果都记录在 `/data/opt/keyd.log`（超过 64 KB 自动轮转为 `.old`），排查映射时直接 `adb shell cat /data/opt/keyd.log`。
- 兼容映射：`114`（`KEY_VOLUMEDOWN`）→ `/volm`；`248`（`KEY_MICMUTE`）→ 小智开关。未识别的键码只记日志为 `(unmapped)`。

### 2.2 灯环灯效

`ledd` 每 250 ms 轮询本地 `http://127.0.0.1:8080/status` 与 `/xiaozhi`，只在状态变化时写灯环：

| 状态 | 触发条件 | 灯效（颜色 / 动画） |
| :--- | :--- | :--- |
| **熄灭** | 开机 / 空闲 / 播放停止 / 小智回到 idle | 全灭并关闭 `leds_en`（Wi-Fi 连上后保持熄灭） |
| **音乐播放** | `isStop:false && isPaused:false` | 琥珀/橙色旋转彗星（12 帧 × 90 ms，约 1.08 s/圈） |
| **闹钟响铃** | `isAlarm:true` | 红色呼吸（12 帧 × 50 ms） |
| **小智连接中** | 小智状态 `connecting` / `handshaking` / 其它非 idle | 蓝色慢闪（8 帧 × 120 ms） |
| **小智聆听** | 小智状态 `listening` | 青色旋转彗星（12 帧 × 90 ms） |
| **小智思考** | 小智状态 `thinking` | 紫色反向快速彗星（12 帧 × 50 ms） |
| **小智播报** | 小智状态 `speaking` | 绿色呼吸（16 帧 × 80 ms） |

- 优先级：小智非 idle 状态覆盖音乐/闹钟显示；一旦停止播放/小智回到 idle，250 ms 内熄灭。
- 状态切换记录在 `/data/opt/ledd.log`。

### 2.3 常用 HTTP 接口（由 alarm 提供，端口 8080）

```sh
curl http://<设备IP>:8080/status          # 播放/音量/闹钟状态（volume、isStop、isPaused、isAlarm...）
curl http://<设备IP>:8080/xiaozhi         # 小智状态（state、running、lastText...）
curl http://<设备IP>:8080/ai              # 开始/触发一轮小智对话
curl http://<设备IP>:8080/aistop          # 停止小智对话
curl http://<设备IP>:8080/volp            # 音量 +5
curl http://<设备IP>:8080/volm            # 音量 -5
curl http://<设备IP>:8080/pause           # 暂停音乐
curl http://<设备IP>:8080/resume          # 恢复播放
curl http://<设备IP>:8080/next            # 下一曲
```

设备本机（adb shell）可用 BusyBox wget：`wget -q -T 3 -O - http://127.0.0.1:8080/status`。
Web 控制页：`http://<设备IP>:8080/`、小智页 `http://<设备IP>:8080/xiaozhi.html`。

---

## 3. 灯环驱动（内核协议与 `ledd`）

### 3.1 硬件节点与写入协议

- 设备节点：`/dev/leds_control`（字符设备，root 可写；应用/内核驱动接口）
- 使能 GPIO：`/sys/bus/i2c/devices/1-003f/leds_en`，写字符 `1` 开启灯环电源/输出，写 `0` 关闭
- 12 颗 RGB LED 环形排列

写入 `/dev/leds_control` 的数据格式（由内核驱动反汇编确认，**单次 `write()` 写完整动画**）：

```
偏移  0        1          2         3        4..11        12 ...
    [delay]  [repeat]  [nframes]  [mode]   (保留/未用)   frame0(36B) frame1(36B) ...
```

| 字段 | 含义 |
| :--- | :--- |
| `delay`（u8） | 每帧显示时长，单位 **10 ms**；`delay == 0` 会被拒绝（返回 -2） |
| `repeat`（u8） | 循环次数；**`0` = 无限循环** |
| `nframes`（u8） | 帧数；总长度必须等于 `12 + nframes * 36`，且 `<= 0x2000`（8192）字节，否则写入失败 |
| `mode`（u8） | **`1` = 停止动画**（驱动打印 `stop!!!`，不处理帧数据）；其他值 = 播放后续帧 |

- 每帧 36 字节 = 12 像素 × 3 字节，**灯珠字节序为 BGR（第一个字节是蓝 B）**。
  - 实测踩坑：按 RGB 写入时颜色红蓝互换——设计为琥珀色（255,150,30）显示成蓝色，设计为青色（0,190,255）显示成黄绿色。交换 R/B 后颜色正确。
- `write()` 返回值：驱动的写处理函数成功时返回 **0**（所以 `write()==0` 是成功，不是失败）；返回负数才是错误。
- 熄灭/关灯序列（同时会终止内核驱动开机自带动画）：
  1. 写一帧全黑：`delay=35, repeat=1, nframes=1, mode=0` + 36 字节 0；
  2. 写停止包：`delay=1, nframes=0, mode=1`（长度 12 字节）；
  3. 向 `leds_en` 写 `0`。

### 3.2 `ledd` 实现要点（`tools/daemons/ledd.c`）

- 启动即执行熄灭序列，然后等待 `wlan0` 拿到 IP（最长约 60 s，轮询 500 ms），再次熄灭，确保“联网后灯环熄灭”。
- 主循环每 250 ms 请求 `/status` 与 `/xiaozhi`，解析出 7 种状态之一：
  `ST_OFF / ST_MUSIC / ST_ALARM / ST_XZ_LISTEN / ST_XZ_THINK / ST_XZ_SPEAK / ST_XZ_CONNECT`。
- 仅在状态变化时写入新动画（`leds_en=1` + 一包多帧、`repeat=0` 循环）；写失败则不更新已应用状态，下一轮重试。
- 退出（SIGTERM/SIGINT）时自动熄灭。
- 颜色/亮度/速度都在 `apply_state()` 与 `comet()/breathe()/blink()` 中，改完重新交叉编译即可。

---

## 4. 按键驱动（evdev 与 `keyd`）

### 4.1 输入设备与实测键码

```
/dev/input/event0  mtk-kpd     (MTK 按键控制器)
/dev/input/event1  gpio-keys   (GPIO 直连按键)
```

实测 4 个物理按键对应的键码（见 `/data/opt/keyd.log`）：

| 物理按键 | 设备 | 键码 | 备注 |
| :--- | :--- | :--- | :--- |
| 音量 + | `event0` | `115` | `KEY_VOLUMEUP` |
| 音量 - | `event0` | **`113`** | 内核上报 `KEY_MUTE`，**不是** `KEY_VOLUMEDOWN(114)` |
| O（圆圈） | `event1` | `237` | DT 标签 `Bluetooth`（GPIO51），内核常量 `KEY_BLUETOOTH` |
| 月亮图标 | `event1` | `249` | DT 标签 `powerkey`（GPIO50），**不是** `KEY_POWER(116)` |

### 4.2 `keyd` 实现要点（`tools/daemons/keyd.c`）

- 打开 `/dev/input/event0..7`（`O_NONBLOCK`），`poll()` 监听。
- 仅处理 `EV_KEY` 且 `value == 1`（按下）；忽略抬起（`0`）与自动重复（`2`）；同一键码 100 ms 内跨设备去重（避免同一物理键被两个设备节点重复上报导致音量跳两次）。
- 动作全部通过 `127.0.0.1:8080` 的 alarm HTTP API（socket 超时 1 s），动作结果与所有按键事件写入 `/data/opt/keyd.log`。
- 改键：编辑 `handle_key()` 中的 `switch (code)`，用 `tools/daemons/build.sh` 重新编译后推送并重启 `keyd`。

---

## 5. 音量链路与 softvol 同步

```
物理按键 / 网页
   │ /volp /volm
   ▼
alarm  /status.volume ±5  ──► amixer numid=41 "Master Volume"（alarm 内部调用）
                                      │
                         30-softvol-sync.sh 每 0.5s 读取并写入
                                      ▼
                             amixer numid=86 "Amp Soft Volume"
                             （/data/opt/asound.conf 的 softspk 真实音量）
```

- 实测：`/status.volume` 40 → 45 → 50 时，`numid=41` 依次为 50 → 60 → 70；`numid=86` 随后跟随（41=30 时 86 在 0.5 s 内变为 30,30）。
- **必须用 `numid=86` 而不是名字**：按名字 `cset` 在该 alsa-lib 上会触发 TLV 读取 EPERM。
- `numid=86` 只有在 `softspk` PCM 首次被打开后才出现在 ctl 列表。`30-softvol-sync.sh` 已做处理：
  - 启动时 `last=` 置空，若 `cget numid=86` / `cset` 失败则每 0.5 s 持续重试，成功后记住；
  - 导出 `ALSA_CONFIG_PATH=/data/opt/asound.conf`，保证无需依赖外部环境变量。
- `deploy/data-opt/aplay` 在调用 `/usr/bin/aplay` 前也会把 `numid=41` 同步到 `numid=86`。
- 已知小现象：alarm 重启后 `/status.volume` 恢复为保存值，但 `numid=41` 保持重启前的值，首次按音量键或调用 `/volp`、`/volm` 后会重新对齐（不影响使用）。
- 安全提示：调试时保持小音量（默认 `DEFAULT_VOL=70` 在 `30-softvol-sync.sh` 中，可按需改小），不要直接满音量输出，避免损坏功放/扬声器。

---

## 6. 时间同步（修复“连不上网”）

### 6.1 根因

- 设备网络本身正常（Wi-Fi 获取 IP、DNS、HTTPS 均通）。
- 旧版 `00-time-sync.sh` 调用 `ntpd`，但该网络 UDP 123 不通且 `ntpd` 挂住不退出，脚本最终把时间硬编码回退成 `2026-12-11 22:00:00`（实际日期为 2026-12-18）。
- 时钟偏差导致 TLS 证书校验失败，小智 WebSocket 无法建立，表现就像“没联网”。

### 6.2 新版 v3 做法

1. 用 `curl -sI -m 3` 请求 `http://connect.rom.miui.com/generate_204`（备选百度、Apple），从响应头读取 `Date: Fri, 18 Dec 2026 11:14:55 GMT`；
2. 解析为 UTC 时间后用 BusyBox `date -u -s "YYYY-MM-DD HH:MM:SS"` 写入（已实测 BusyBox 1.24.1 支持，设备时区 CST 会自动显示 +8 小时）；
3. NTP 仅作为有界兜底：后台启动 + 最多等 5 秒 + `kill`，绝不把时钟覆盖成硬编码旧日期；
4. 最多尝试 3 轮（每轮间隔 1 s），整套启动钩子最坏耗时约 20 s，远小于阻塞风险。

验证：

```sh
sh /data/etc/boot.d/00-time-sync.sh   # 输出：time sync OK (http): ...
date; date -u
```

时间正确后：小智连接 `wss://api.tenclass.net/xiaozhi/v1/` 成功，`/ai` 可完成 `listening → thinking → speaking`（`hasToken:false` 时服务端仍接受默认 `test-token` 演示连接）；alarm 的在线检查/更新也恢复（实测自动升级到 v60.0）。

---

## 7. 日志治理（`logfilter`）

- `ledd` + `keyd` 每秒约产生 8 次 `/status`、`/xiaozhi` 请求，alarm 的 Gin 默认会为每条请求写一行 `[GIN]`；按 70 B/行估算约 **50 MB/天**，而 `/data` 分区仅剩约 13 MB，会很快写满。
- `deploy/data-opt/logfilter` 串接在 alarm 输出与 `alarm.log` 之间：
  - **丢弃**仅包含 `[GIN] ... GET "/status"` 或 `GET "/xiaozhi"` 的本地轮询行；
  - **保留**所有应用日志（小智状态、ECHO 文本等）以及其它 GIN 行（`/ai`、`/aistop`、`/volp`、`/volm`、Web UI 的 `/status?t=...`、错误请求等）。
- `20-alarm.sh` 启动方式：

```sh
PATH=/data/opt:$PATH ALSA_CONFIG_PATH=/data/opt/asound.conf \
    nohup sh -c './alarm 2>&1 | /data/opt/logfilter >> /data/opt/alarm.log' \
    >/dev/null 2>&1 &
```

- 若不用 `ledd`/`keyd`，也可把 `20-alarm.sh` 简化回 `nohup ./alarm >> /data/opt/alarm.log 2>&1 &`。
- 日志文件：
  - `/data/opt/alarm.log`：alarm 运行日志（已过滤轮询）
  - `/data/opt/ledd.log`：灯环状态切换
  - `/data/opt/keyd.log`：按键事件与动作（64 KB 轮转 `.old`）

---

## 8. 部署 / 刷写步骤（只写 `/data`）

### 8.1 前置条件

1. 已按 [docs/01](01-brom-and-backup.md) 完成只读全量备份，按 [docs/02](02-root-adb-ssh.md) 完成持久化 Root / ADB / SSH / RNDIS（`/data` 可写、boot.d 钩子机制可用）；
2. alarm 已部署并跑通（见 [docs/04](04-xiaozhi-alarm-builtin-v1.1.md)）；
3. 能通过 `adb shell` 执行 root 命令；`/data` 至少有 2 MB 空闲空间（`df -h /data`）。

> 再次强调：**不要刷写或修改任何签名分区**，以下仅是向 `/data/etc/boot.d` 与 `/data/opt` 推送文件。

### 8.2 推送文件（在仓库根目录执行）

```powershell
adb push deploy/etc-boot-d/00-time-sync.sh      /data/etc/boot.d/
adb push deploy/etc-boot-d/10-audio-path.sh     /data/etc/boot.d/
adb push deploy/etc-boot-d/20-alarm.sh          /data/etc/boot.d/
adb push deploy/etc-boot-d/30-softvol-sync.sh   /data/etc/boot.d/
adb push deploy/etc-boot-d/50-ledd.sh           /data/etc/boot.d/
adb push deploy/etc-boot-d/60-keyd.sh           /data/etc/boot.d/

adb push deploy/data-opt/aplay                  /data/opt/aplay
adb push deploy/data-opt/asound.conf            /data/opt/asound.conf
adb push deploy/data-opt/ledd                   /data/opt/ledd
adb push deploy/data-opt/keyd                   /data/opt/keyd
adb push deploy/data-opt/logfilter              /data/opt/logfilter

adb shell "chmod +x /data/etc/boot.d/*.sh /data/opt/aplay /data/opt/ledd /data/opt/keyd /data/opt/logfilter; sync"
```

核对文件大小与权限：

```powershell
adb shell "wc -c /data/etc/boot.d/*.sh /data/opt/ledd /data/opt/keyd /data/opt/logfilter; ls -la /data/etc/boot.d /data/opt; df -h /data"
```

预期（2026-12-18 版本）：`00-time-sync.sh` 2305 B、`20-alarm.sh` 999 B、`30-softvol-sync.sh` 1431 B、`50-ledd.sh` 276 B、`60-keyd.sh` 284 B、`ledd` 641096 B、`keyd` 641096 B、`logfilter` 542768 B（不同 GCC 版本重编译大小可能略有差异）。

### 8.3 不重启立即生效

```powershell
# 1) 校时（若时间已对可跳过）
adb shell "sh /data/etc/boot.d/00-time-sync.sh; date"

# 2) 软音量同步（脚本会自行 nohup 到后台）
adb shell "sh /data/etc/boot.d/30-softvol-sync.sh"

# 3) 启动/重启 alarm（若旧 alarm 由旧版 20-alarm.sh 启动，先 kill 让 logfilter 管道生效）
# 注意 PowerShell 下含 $(...) 的命令用单引号包裹
adb shell 'kill $(pidof alarm) 2>/dev/null; sleep 2; sh /data/etc/boot.d/20-alarm.sh; sleep 5; wget -q -T 3 -O - http://127.0.0.1:8080/status'

# 4) 启动灯环与按键 daemon
adb shell "sh /data/etc/boot.d/50-ledd.sh; sh /data/etc/boot.d/60-keyd.sh; sleep 2; ps | grep -E 'alarm|ledd|keyd|logfilter|softvol' | grep -v grep"
```

说明：
- `20-alarm.sh` 依赖 `/data/opt/logfilter` 与 `/data/opt/alarm`（设备原有）；先用 `adb push` 推好再执行。
- `30-softvol-sync.sh` 无参调用会后台化（`--daemon`）并立即返回，符合 boot 钩子串行执行约定。
- 若 `30-softvol-sync.sh` 已在运行，可先 `kill $(pidof 30-softvol-sync)` 再重新执行（`pidof` 找不到可 `ps | grep softvol` 查 pid）。

### 8.4 重启验证（开机自启）

```powershell
adb shell reboot
# 等待约 30–60 秒后
adb shell "date; ps | grep -E 'alarm|ledd|keyd|logfilter|softvol' | grep -v grep; tail -5 /data/opt/ledd.log; tail -5 /data/opt/keyd.log"
```

预期：时间正确；`alarm`、`logfilter`、`ledd`、`keyd` 以及 softvol 同步脚本均在运行；Wi-Fi 连上后灯环熄灭；播放音乐时出现琥珀色彗星灯效；按 4 个按键功能符合 §2.1。

### 8.5 修改源码后重新编译 / 更新 daemon

```bash
# WSL Ubuntu 22.04（一次安装交叉编译器）
sudo apt-get install -y gcc-aarch64-linux-gnu

# 仓库根目录下编译，输出到 deploy/data-opt/{ledd,keyd,logfilter}
tools/daemons/build.sh
```

推送并重启单个 daemon（以 `ledd` 为例）：

```powershell
adb push deploy/data-opt/ledd /data/opt/ledd
adb shell 'chmod +x /data/opt/ledd; kill $(pidof ledd); sleep 1; sh /data/etc/boot.d/50-ledd.sh; sleep 1; tail -5 /data/opt/ledd.log'
```

### 8.6 卸载 / 回滚

```powershell
# 停用灯环与按键 daemon（保留脚本可随时恢复）
adb shell 'kill $(pidof ledd) $(pidof keyd) 2>/dev/null; rm -f /data/etc/boot.d/50-ledd.sh /data/etc/boot.d/60-keyd.sh; sync'

# 完全移除新增程序
adb shell "rm -f /data/opt/ledd /data/opt/keyd /data/opt/logfilter /data/opt/ledd.log /data/opt/keyd.log; sync"
```

- 回滚时间同步：用 `git show 14c420f:deploy/etc-boot-d/00-time-sync.sh`（旧版依赖 NTP + 固定日期回退，不推荐）；
- 恢复日志直出：把 `20-alarm.sh` 改回 `nohup ./alarm >> /data/opt/alarm.log 2>&1 &` 并重启 alarm；
- 极端情况：按 docs/01 的只读备份 / docs/02 的 USRDATA 镜像重新刷回用户数据分区（不影响签名分区）。

---

## 9. 常见问题排查

| 现象 | 原因 | 处理 |
| :--- | :--- | :--- |
| 小智一直连接失败 / 网页提示证书错误 | 系统时间仍不对（旧脚本回退到旧日期） | 确认 `00-time-sync.sh` 为 v3（2305 B）；`sh /data/etc/boot.d/00-time-sync.sh; date` |
| 按“音量-”变成唤醒小智 | 旧 `keyd` 把 `113`（KEY_MUTE）映射到小智 | 更新 `keyd`（113→`/volm`）并重启 daemon |
| 按“月亮键”无效果 | 旧 `keyd` 用 `KEY_POWER(116)` 匹配不到 `249` | 更新 `keyd`（249→播放/暂停）并重启 |
| 音乐灯效发蓝、小智聆听发黄绿 | 灯珠是 BGR 字节序，旧版按 RGB 写 | 更新 `ledd` 并重启 |
| 灯环一直不灭 | `ledd` 未运行 / `wlan0` 尚未拿到 IP（最多等 60 s）/ 状态仍非 idle | `ps | grep ledd`、`cat /data/opt/ledd.log`、`wget -qO- http://127.0.0.1:8080/status` |
| 音量条变了但实际没变化；`numid=86` 找不到 | `softspk` 还没被打开过，softvol 控件未注册；或 `30-softvol-sync` 未运行 | 先播放一次声音；确认脚本在运行且已 `export ALSA_CONFIG_PATH`；`amixer -c 0 cget numid=86` |
| `/data/opt/alarm.log` 迅速增大 | `20-alarm.sh` 仍是旧版直出（未经过 `logfilter`） | 更新 `20-alarm.sh` 并重启 alarm；旧大日志可 `mv`/删除后 `sync` |
| `/ai` 后只显示 listening 没回复 | 麦克风采集/网络/时间问题 | 看 `/data/opt/alarm.log` 与小智日志；先确认 `date` 正确、麦克风通路正常 |
| `/xiaozhi` 显示 `hasToken:false` | 通用版默认使用 `test-token` 演示连接 | 实测仍可正常对话；无需额外激活 |
| `keyd.log` 只有 `started` | 还没按过键，或输入设备不存在 | `ls -la /dev/input/event*`，按一下键后再看日志 |

---

## 10. 实测记录（2026-12-18）

- **时间同步**：`time sync OK (http): Fri Dec 18 19:27:36 CST 2026`；随后 `/ai` → `/xiaozhi` 状态 `listening → thinking → speaking`，alarm.log 出现 `ECHO 你：...` 与小智状态流转，WebSocket 连上 `wss://api.tenclass.net/xiaozhi/v1/`，TTS 正常播报。
- **音量**：`/volp` 使 `/status.volume` 40→45→50、`numid=41` 50→60→70，`numid=86` 0.5 s 内同步跟随；`/volm` 反向一致。
- **按键**（`keyd.log`）：`event0 115` ×2、`event0 113` ×2、`event1 237` ×2、`event1 249` ×2 分别对应音量+、音量-、O 键、月亮键；修正映射后复测：音量加减、O 键开关小智、月亮键播放/暂停全部正常。
- **灯效**：`ledd.log` 状态切换 `off → xz-connecting → xz-listening → off`、`off → music` 等正常；修正 BGR 后用户确认真实灯效（音乐琥珀色旋转、小智聆听青色旋转等）符合预期。
- 用户最终验收：“现在非常完美了”。
