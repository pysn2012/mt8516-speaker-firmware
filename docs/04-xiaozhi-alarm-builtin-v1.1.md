# 04 - alarm 内置小智上线（V1.1）

> 日期：2026-12-12 晚　设备：京东叮咚 mini2（LS-TOP2 / MT8516）
> 状态：**V1.1 已验证上线**——网页唤醒 ✅ / 语音识别 ✅ / TTS 播报完整 ✅ / 连续对话 ✅
> V1.0（独立 xiaozhi_linux_rs 方案）见 docs/03，其历史与资产保留。

## 1. 方案变更：为什么放弃独立小智

| | V1.0 独立方案（xiaozhi_linux_rs） | V1.1 内置方案（alarm v58.0 内置小智） |
|---|---|---|
| 进程模型 | 独立进程，与 alarm 抢独占播放设备（plughw）→ busy/broken pipe | 同进程同管线，错时使用声卡，无跨进程冲突 |
| 音乐共存 | 无法协调 | `pauseMedia`：唤醒自动暂停音乐、说完恢复；放音乐时 `endRound` 自动结束小智 |
| 语音唤醒 | 无（官方协议无本地唤醒词） | 无（通用版；RNS 专用版才有） |
| 音量控制 | 走 softspk 软音量 | 同（TTS 走 sysdefault→softspk） |

## 2. 配置修改（设备 /data/opt/workdayAlarmClock.json，sed 完成）

```
sed -i 's/"xiaozhi":{"enabled":false/"xiaozhi":{"enabled":true/' ...
sed -i 's/"deviceMac":"9e:3e:56:ae:c2:4d"/"deviceMac":"3c:42:7e:15:dd:60"/' ...  # 当前 MAC
sed -i 's/"smartTrigger":false/"smartTrigger":true/' ...
sed -i 's/"silenceTimeoutMs":8000/"silenceTimeoutMs":30000/' ...                 # 30s 监听窗口
sed -i 's/"talkInterrupt":true/"talkInterrupt":false/' ...                       # 关键，见 §3
# pauseMedia/autoContinue 保持 true；clientId 保留（复用 xiaozhi.me 绑定）
```

⚠️ **网页"小智设置"保存（/xiaozhiset）会以表单参数整体覆盖此文件**——网页里不要勾选"说话打断"，
否则 talkInterrupt 会被改回 true 重新引发自打断。

## 3. 关键坑与修复（排障实录）

| 问题 | 根因 | 修复 |
|------|------|------|
| `arecord default` 打开失败 (No such file) | V1.0 把 default 覆盖为纯播放定义（softspk），无采集方向 | `pcm.!default` 改 **type asym**：playback=plug→softspk，capture=mic8 |
| alarm fork 的 arecord 找不到 default | 内置小智直接 fork 系统_arecord_（不经 wrapper），无 ALSA_CONFIG_PATH，rootfs 无 /etc/asound.conf | 20-alarm.sh v3：启动环境注入 `ALSA_CONFIG_PATH=/data/opt/asound.conf`（子进程统一继承） |
| **TTS 开口即自打断**（音量突增 3/4 帧超阈） | 无 AEC：hw:0,1 的 ch1/ch2 是扬声器回采参考（docs/03 §2 取证），加上麦克风物理耦合拾到外放；alarm 本地"音量突增打断"必然误触发 | ① mic8 加 **route 剔除通道 0/1**（保留 2..7 六路麦，降低回声能量）；② **talkInterrupt=false**，打断改用 /aistop（网页停止按钮） |
| route 配置报 `Unknown field rate` | ALSA 1.1.2 route 插件 slave 块不支持 rate 字段 | route slave 只保留 pcm/format/channels（hw:0,1 本身固定 16k） |
| 播放中会话突然失效 | xiaozhi.me 服务端 ~70s 超时关闭长挂 listening 会话 | 正常行为，重新唤醒即可 |

## 4. 触发与打断方式

- **唤醒**：网页 `http://IP:8080/xiaozhi.html` 按钮、`HTTP GET /ai`
- **打断/闭嘴**：网页停止按钮（/aistop）；`stop` 命令在无音乐播放时等价唤醒/结束
- **音乐共存**：唤醒自动暂停音乐（PauseMedia），说完自动恢复；点播放音乐时小智自动收场（endRound）
- /ai 在不同状态按 smartTrigger 动作：待机=唤醒、聆听=结束本轮、播报=打断

## 5. 遗留项

1. TTS 句间噗声/XRUN（docs/03 §5.1）在内置方案同样存在（aplay 子进程起停瞬态），未解决。
2. 独立方案资产保留未删：设备 `/data/opt/xiaozhi.sh`、`xiaozhi_config.json`、`xiaozhi_linux_rs`；
   仓库 deploy/data-opt/ 中 xiaozhi.sh/xiaozhi_config.json 保留（可随时回退 V1.0 方案）。
3. 无语音唤醒词（通用版限制）；将来可做实体按键映射到 /ai。
4. 大音量 PMIC 重启风险同 V1.0，长时大音量使用需观察。