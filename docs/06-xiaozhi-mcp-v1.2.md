# 06 - 小智 MCP 与阶段 0 验证（V1.2）

> 日期：2026-12-18 晚　设备：京东叮咚 mini2（LS-TOP2 / MT8516，aarch64，Yocto Linux 4.4.22）
> 固件：alarm v60.0（内置小智）+ 用户态 daemon（见 [docs/05](05-led-keys-timesync-v1.md)）
> 状态：**阶段 0 已验证通过**——小智官方云端已正常调用设备端 MCP 工具，语音控制本机音乐切歌与音量生效
> 安全边界：只使用 `/data` 内既有配置与只读查询；不改动任何签名分区，也不改 `workdayAlarmClock.json`。MCP 接入点 token 属敏感凭据，**不入库、不写进文档/日志**。

---

## 1. 结论摘要

1. **“小智控制网页里的音乐播放”不需要飞牛 OS，也不需要另写 MCP。**
   本机 alarm v60.0 固件（`workdayAlarmClockGo`）已经内置**设备端 MCP Server**，向云端暴露两个工具：
   - `self.player.command`：控制播放器与闹钟（播放/暂停/切歌/搜歌/歌单/音量/闹钟…）；
   - `self.get_device_status`：查询设备实时状态（音量、是否在播、IP、内存/存储/CPU、时间、版本…）。

   这两个工具与网页按钮调用的是**同一个播放器单例**，所以只要云端下发工具调用，就能控制网页里的音乐。
2. **之前控制不了，不是能力缺失。**
   早期设备处于未绑定/公共测试通道阶段，云端没有真正调用设备端工具；绑定到自己的小智账号和智能体后，OTA 下发已绑定通道，云端正常完成 `initialize → notifications/initialized → tools/list`，语音实测调用了 `self.player.command`。
3. **阶段 0 实测通过**（2026-12-18 约 21:50，官方云端）：
   - “把音量调到 10” → 音量变小；
   - “把音量调到 50” → 音量变大（`/status` 确认 `volume=50`）；
   - “播放下一首” → 切歌并开始播放（`nowPlaying` 变为 `房东的猫 - 下一站茶山刘`，`isPaused=false`，小智回复“好啦，已经切到下一首了！”）。
4. **飞牛 OS 的角色是“可选扩展”，不是本机音乐控制的前提。**
   将来若需要电台、资讯查询、飞牛 NAS 状态、智能家居等固件没有的能力，再按方案 A 在飞牛上用 Docker 跑外部 MCP，通过官方 MCP 接入点（出站 WebSocket）接入；该接入点 token 只应放在飞牛本地的 `.env`/密钥文件中。本版（V1.2）**不包含**方案 A 的实现。

---

## 2. 小智的两条 MCP 路线

MCP（Model Context Protocol）用 JSON-RPC 2.0 让模型“发现工具清单 → 调用工具 → 拿到文本结果」，可以理解为 AI 调用外部能力的标准接口。小智生态里有两条独立路线：

| | 路线 A：设备端 MCP（本次验证） | 路线 B：外部 MCP（可选，未实施） |
|---|---|---|
| 谁是 MCP Server | **音箱固件**（alarm v60.0 内置） | 飞牛 OS / 其它主机上的自建程序 |
| 谁是 MCP Client | 小智官方云端（LLM/网关） | 小智官方云端（通过“MCP 接入点”） |
| 传输通道 | 小智设备 WebSocket 连接里的 `type:"mcp"` 消息（与语音/音频复用同一条连接） | 云端提供的 MCP 接入点 WebSocket 地址，如 `wss://api.xiaozhi.me/mcp/?token=...`；自建程序**主动出站**连接 |
| 需要飞牛 OS | 否 | 是（或任意 24h 在线的 Docker/Linux 主机） |
| 需要公网 IP / 端口映射 | 否 | 否（出站连接） |
| 解决什么 | 本机音乐、切歌、音量、闹钟、设备状态 | 电台、天气/新闻、飞牛 NAS、Home Assistant 智能家居等扩展工具 |
| 现状 | ✅ 已上机验证 | 预留，不在 V1.2 范围；token 不入库 |

设备端 MCP 的报文信封（在小智设备 WebSocket 之上）：

```json
{
  "session_id": "538a2f6d",
  "type": "mcp",
  "payload": { "jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {} }
}
```

云端收到结果后决定下一句回复或继续调用工具；全程不需要设备暴露任何监听端口。

---

## 3. 固件内置的设备端 MCP（alarm v60.0）

以下能力来自设备当前运行的 alarm v60.0（与上游 `zanjie1999/workdayAlarmClockGo` 的 `xiaozhi/core`、`xiaozhi/tools.go`、`command/command.go` 实现一致），并经本机握手探测与语音实测确认。

### 3.1 协议握手与能力声明

- 连接握手 `hello` 声明 `features: {"mcp": true, "mcp_20260728": true}`。
- 同时兼容两版 MCP：
  - 旧版 `2024-11-05`：`initialize` → `notifications/initialized` → `tools/list` → `tools/call`；
  - 新版 `2026-07-28`：`server/discover` → `tools/list`（带 `ttlMs: 60000`、`cacheScope: "private"`）→ `tools/call`，回包带 `resultType: "complete"` 与 `_meta["io.modelcontextprotocol/serverInfo"]`。
- 支持方法：`initialize`、`server/discover`、`tools/list`、`tools/call`、`ping`；忽略 `notifications/*`；未知方法回 JSON-RPC `-32601 Method not found`。
- 服务名上报为 `workday-alarm-clock`，工具目录缓存 TTL 60 秒。
- 工具调用返回 `{"content":[{"type":"text","text":"..."}],"isError":false}`；开始播放类命令会让本轮对话在播报后结束（`EndTurn`），把声卡交还给音乐。

### 3.2 暴露的工具

#### `self.player.command`

参数：`{"command": "<完整命令原文>"}`。固件对命令做**白名单解析**（`command.Parse`），模型编造的其他内容（如 `rm`、`exit`、任意 shell）一律拒绝。支持的原文命令：

| 命令 | 说明 |
|---|---|
| `1key` | 播放默认歌单（一键播放） |
| `playmusic {歌曲id}` | 按歌曲 id 播放（id 只允许字母数字 `_ -`，≤64 字符） |
| `search {关键词}` | 搜索并自动播放（关键词 ≤64 字符，挡控制字符） |
| `playlist {歌单id}` | 播放歌单 |
| `play {音频url}` | 播放指定 http(s) 音频地址（≤2048 字符） |
| `pause` / `resume` | 暂停 / 继续 |
| `next` / `prev` | 下一首 / 上一首 |
| `stop` / `stop {分钟}` | 停止播放 / 定时停止（1–1440 分钟） |
| `volp` / `volm` | 音量 + / 音量 − |
| `vol {1-100}` | 设置音量 |
| `alarmlist` | 查询闹钟，返回一行 JSON |
| `alarmadd {HHmm} {类型,...}` | 添加闹钟，时间 4 位 24 小时制，如 `0730` |
| `alarmdel {HHmm} {类型,...}` | 删除匹配时间与类型的闹钟 |
| `nowplay` | 查询正在播放，返回 `{"nowPlaying":"..."}` |
| `like` | 收藏当前歌曲到“我喜欢” |
| `ai` / `aistop` | 唤醒或打断 / 停止小智 |

闹钟类型编码：`1` 法定工作日、`2` 法定休息日、`3` 仅一次、`4` 每天、`5` 周日、`6` 周一 … `11` 周六；4 位数字表示某月某日（如 `0101`）。

示例：`vol 30`、`next`、`search 晴天`、`alarmadd 0730 1,6`、`aistop`。

#### `self.get_device_status`

无参数。返回一行 JSON，包含 `battery`、`charging`、`volume`、`screen`、`brightness`、`ip`、`storageFreeMB`、`memFreeMB`、`cpuCores`、`cpuLoadPercent`、`cpuMaxFreqMHz`、`time`、`playing`、`version` 等字段（读不到的字段为 `-1`）。

### 3.3 与本机网页控制的关系

`self.player.command` 最终调用 `command.Run` → 与网页按钮相同的 `player` 单例：

- 网页“暂停/继续/切歌/音量”走 HTTP（`/pause`、`/resume`、`/next`、`/vol` 等）；
- 小智语音走设备端 MCP 的 `self.player.command`；
- 两者操作同一个播放队列与同一个音量链路（`numid=41 → 86` softvol 同步，见 docs/05）。

因此语音说“下一首”“把音量调到 50”与在网页点按钮效果一致。

---

## 4. 问题复盘：为什么早期“小智控制不了音乐”？

| 观察 | 解释 |
|---|---|
| `/xiaozhi` 里 `hasToken:false`、`token:""` | 只表示**没有在网页里手动填 token**；设备用 OTA 自动获取通道凭据，这是网页字段语义，不是故障 |
| 早期 `wsUrl=wss://api.tenclass.net/xiaozhi/v1/` 且 `hasToken:false`，未绑定时 OTA 会下发 `test-token` 公共通道与配对码 | 公共测试通道/未绑定阶段不会调用设备端工具；需要把设备绑定到自己的小智账号/智能体 |
| 绑定后 `/xiaozhiactivate` 返回 `activated:true`；OTA 返回 36 位通道 token（非 `test-token`） | 设备进入自己的智能体通道，云端下发 `initialize → notifications/initialized → tools/list` 并实际调用 `tools/call` |
| 小智一开口音乐就暂停 | `pauseMedia:true` 的设计行为：对话期间自动暂停音乐，结束恢复，不是控制失败 |
| 把“暂停播放”当验收口令 | 会和小智开口自动暂停混淆；验收应改用“把音量调到 X”“下一首”“播放 XX”等可观察变化 |
| 切换瞬间日志偶发 `aplay: audio open error: Device or resource busy` | 小智 TTS 收尾与音乐起播短暂争用声卡，最终状态正常；后续可按需微调收场时序 |

补充：`wakeEnabled:false` 时语音唤醒词关闭，需要按音箱 **O 键（圆圈图标）** 或 `GET /ai` 开始一轮；`talkInterrupt:false`（无 AEC，避免 TTS 自打断），打断/闭嘴用 `/aistop` 或 O 键。

> 说明：早期失败的确切服务端原因没有抓包逐帧证实，但“固件缺 MCP / 需要飞牛自建 MCP”已被排除——绑定后的官方云端确实下发并执行了设备端工具调用。

---

## 5. 阶段 0 实测记录（2026-12-18 晚）

### 5.1 验证前设备配置（只读查询）

```text
GET http://192.168.31.24:8080/xiaozhi
  available=true
  cfg.wsUrl=wss://api.tenclass.net/xiaozhi/v1/
  cfg.hasToken=false（未手填 token；实际 OTA 通道有效）
  cfg.wakeEnabled=false, cfg.pauseMedia=true, cfg.talkInterrupt=false
  cfg.autoContinue=true, cfg.smartTrigger=true, cfg.silenceTimeoutMs=30000
  status.state=idle

GET http://192.168.31.24:8080/xiaozhiactivate
  {"activated":true,"code":"","message":"","ok":true}
```

### 5.2 只读 MCP 握手探测

用设备自身身份（OTA 下发的通道凭据，不涉及网页手填 token；也不使用用户提供的 `api.xiaozhi.me/mcp/` 接入点）从局域网电脑发起只读探测：发送 `hello` 但不发送音频、不触发对话、不调用任何工具，只应答 MCP 握手。观察到的报文序列（`tools/xiaozhi-mcp/probe.py`）：

```text
[device] xiaozhi state=idle alarm=60.0
[ota] ws=wss://api.tenclass.net/xiaozhi/v1/ token_len=36 (token 不显示)
[ws] hello: session_id=ddcc1353 transport=websocket
[mcp] <- initialize id=1 modern=False params=['capabilities', 'clientInfo', 'protocolVersion']
[mcp] -> initialize result sent
[mcp] <- notifications/initialized (no reply)
[mcp] <- tools/list id=2 modern=False params=[]
[mcp] -> tools/list result sent
[summary] methods=initialize,notifications/initialized,tools/list
[result] PASS: cloud completed MCP handshake and requested tools/list
```

结论：设备绑定到自己的智能体后，官方云端**已启用设备端 MCP 工具发现**，会主动向设备请求工具清单。本次走的是旧版 `2024-11-05` 流程；设备同时声明支持新版 `2026-07-28`。

### 5.3 语音验收（用户实机操作）

1. 按 O 键唤醒小智（`wakeEnabled:false`，无唤醒词）；
2. 说“**把音量调到 10**” → 音量明显变小；
3. 说“**把音量调到 50**” → 音量明显变大；
4. 说“**播放下一首**” → 切到下一首并开始播放。

验收后设备状态：

```text
GET /status
  volume=50, isPaused=false, isStop=false, isAlarm=false
  nowPlaying="房东的猫 - 下一站茶山刘"（验收前为《房东的猫 - 所念皆星河》）
GET /xiaozhi
  state=idle, lastText="好啦，已经切到下一首了！"
alarm.log
  出现小智 speaking → idle 与切歌后的 ECHO 文本；切歌瞬间有少量 aplay busy 日志，最终恢复正常
```

由此确认大模型实际调用了 `self.player.command`（`vol 10`、`vol 50`、`next`），阶段 0 通过。

---

## 6. 复现与自检

### 6.1 只读查询

```sh
curl http://192.168.31.24:8080/status
curl http://192.168.31.24:8080/xiaozhi
curl http://192.168.31.24:8080/xiaozhiactivate
```

### 6.2 握手探测脚本

仓库新增 `tools/xiaozhi-mcp/probe.py`，依赖 Python 3.8+ 与 `websockets`：

```sh
python -m pip install websockets
python tools/xiaozhi-mcp/probe.py --device 192.168.31.24
# WSL 示例（依赖装在 WSL 的 python3 中）：
# wsl -d Ubuntu-22.04 -- python3 tools/xiaozhi-mcp/probe.py --device 192.168.31.24
```

脚本行为：

- 从 `http://<device>:8080/xiaozhi` 读取 `cfg.deviceMac`/`cfg.clientId`，从 `/sysinfo` 读取版本；
- 以设备身份 `POST https://api.tenclass.net/xiaozhi/ota/`（携带 `Device-Id`、`Client-Id`、MCP features；未绑定时返回配对码并直接退出，**不会用 `test-token` 连接**）；
- 连接 OTA 返回的 WSS 地址，发送带 `features: {"mcp":true,"mcp_20260728":true}` 的 `hello`；
- 应答 `initialize`/`server/discover`/`tools/list`/`ping`，观察到 `tools/list` 即判定 PASS；
- **不发送音频、不触发对话、不执行 `self.player.command`**；收到的 `tools/call` 只回 `isError:true` 的诊断文本；
- 脚本不保存、不打印通道 token（最多打印长度）。

注意事项：

- 探测使用与音箱相同的设备身份连接云端，建议在小智 `idle` 且无人对话时运行；可能被云端视为同一设备重连，不要在日常使用中反复运行。
- 探测应答的 `tools/list` 是**诊断用精简工具目录**（同名 `self.player.command`、`self.get_device_status`），网关有 60 秒缓存。探测完请等待约 1 分钟或让音箱重连小智后再做语音验收；若在缓存期内说话且模型调用工具，调用只会到达探测端并得到“未执行”错误，不会改动音箱。
- 依赖梯子/网络能访问 `api.tenclass.net`；不需要公网暴露任何端口。

### 6.3 语音验收建议

- 唤醒：按 O 键（或网页 `/xiaozhi.html`、`GET /ai`）。
- 先看基线：`curl /status` 记录 `volume`、`nowPlaying`、`isPaused`。
- 测试口令：“把音量调到 30”“把音量调到 60”“下一首”“播放 晴天”“暂停播放”“继续播放”。
- 复查 `/status`、`/xiaozhi`（`lastText`）与 `/data/opt/alarm.log`。
- 不要用“暂停/继续”作为第一步验收（会被 `pauseMedia` 自动暂停干扰）。

---

## 7. 限制与注意事项

1. 本验证基于 **alarm v60.0**；更早版本是否完整包含设备端 MCP 未逐一验证，建议保持 v60.0 或更新版本。
2. 无语音唤醒词（通用 Linux 版限制）：按 O 键或 `/ai`；`wakeEnabled:false`。
3. 无 AEC，`talkInterrupt` 保持 `false`；打断用 O 键或 `/aistop`。网页“小智设置”保存（`/xiaozhiset`）会整体覆盖表单字段，注意别把 `talkInterrupt` 改回 `true`（见 docs/04）。
4. 设备端 MCP 的命令白名单只覆盖播放器/闹钟/状态，不支持任意 shell、文件或 NAS 操作——这是刻意的安全边界。
5. 大音量 PMIC 重启风险同 docs/03/04，长时大音量仍需观察。
6. 设备端工具能否被正确调用还取决于云端模型对用户指令的意图判断；口令尽量直接明确（如“下一首”“音量调到 50”）。
7. 方案 A（飞牛 OS 外部 MCP）与设备端 MCP 并存时，外部工具不要重复暴露同名/同义的音乐控制，避免模型选错；本版未实施，也不需要在音箱上安装任何东西。

---

## 8. 回滚

阶段 0 只验证了既有功能与文档，没有改动设备上的 `xiaozhi` 配置、启动脚本或签名分区，**无需回滚**。若探测后想立即恢复小智最佳状态，可在网页“小智”页点击重连/保存，或重启 alarm（`kill` 后由 `/data/etc/boot.d/20-alarm.sh` 启动的守护进程拉起，见 docs/05 §8），等待小智重新连接即可。

---

## 9. 后续可选：方案 A 外部 MCP（未纳入 V1.2）

如后续需要固件之外的语音能力，可在飞牛 OS 上以 Docker 部署外部 MCP Server（FastMCP + WebSocket 桥接，或直接实现 MCP 客户端桥），**主动出站**连接小智官方控制台为智能体提供的 MCP 接入点：

- 工具方向：网络电台（名称 → 流 URL → 音箱 `/play?url=`）、天气/新闻/RSS、飞牛 NAS 状态与下载任务、Home Assistant 智能家居、通知等；
- 安全：token 只写入飞牛本地 `.env`（权限最小化、不进 git、不写文档）；工具参数白名单，不暴露任意 shell/文件操作；不向公网暴露端口；
- 部署位置：飞牛 7×24 在线、与音箱同局域网（`http://192.168.31.24:8080`，建议路由器 DHCP 固定 IP）；电脑常开也可运行，但飞牛更合适。

本版仓库只记录阶段 0 成果与只读探测脚本，不包含方案 A 的代码与 token。
