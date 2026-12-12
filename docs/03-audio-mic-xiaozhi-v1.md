# 03 - 麦克风阵列与小智语音助手上线（V1.0）

> 日期：2026-12-12　设备：京东叮咚 mini2（LS-TOP2 / MT8516）
> 状态：**V1.0 已验证上线**——网页播放 ✅ / 网页音量 ✅ / 6 麦阵列 ✅ / 小智对话 ✅

## 1. 最终架构

```
播放（扬声器）:
  网页音量调节 (numid=41 假控件)
      │ 30-softvol-sync.sh 每 0.5s 同步
      ▼
  Amp Soft Volume (numid=86, ALSA softvol, -60~0dB)
      ▼
  plughw:0,0 ── mt8167 内部 Codec(DAC) ── HPOUT ── 外部功放(GPIO3, 低有效)
                                                  ▲
  功放使能: /sys/class/accdet/accdet/switch_attrs/switch_control = 1（开机由 10-audio-path.sh 设置）

录音（麦克风）:
  6 麦克风阵列 + 2 路扬声器回采参考 (Ref)
      ▼
  2× AC108 (i2c-0: 0-003b MicArray_0 / 0-0035 MicArray_1, 每颗 4 通道 ADC)
      ▼  8 通道 TDM
  hw:0,1 ── 只支持 8ch / S32_LE / 16k ──► pcm.mic8 (plug 固定 slave 格式)
      ▼ 转换: 32→16bit, 8ch→1ch 混音
  "mic8" 虚拟设备 ──► xiaozhi (capture_device)

自启动链: systemd → /data/usr/bin/custom-boot.sh → /data/etc/boot.d/*.sh
  00-time-sync.sh → 10-audio-path.sh(功放+播放路由) → 20-alarm.sh(闹钟网页)
  → 30-softvol-sync.sh(音量守护) → 40-xiaozhi.sh(小智)
```

## 2. 关键结论（排障实录）

| 问题 | 根因 | 解法 |
|------|------|------|
| 无声 | 功放 GPIO3 未使能（工厂静音档） | `echo 1 > switch_control` + 工厂 amixer 序列 |
| 音量失控 | `Master Volume`(numid=41) 是机器驱动假控件；`DAC Master Volume` 属 tas5751（芯片不在板）；PGA 系列写无效 | ALSA softvol（numid=86）+ 守护同步；**按名写入会 EPERM，必须 numid 直写** |
| 录音全零 | **TDM 采集只有 8ch/S32_LE/16k 有数据，16 位路径硬件级全零**（原厂也是 32 位采集后软件转 16 位） | pcm.mic8：plug + 固定 slave(hw:0,1, S32_LE, 8ch, 16k)，插件层转换 |
| 麦克风数量争议 | — | **6 麦确认**：官方固件含 iflyos `res_6mic_tv_1024.bin`；原厂 ELF `TDMAudioRecorder::Init` 以 8ch/16k 打开 hw:0,1；实测说话时 6 路麦 +16~18dB、ch1/ch2 为回采 |
| 小智收音 | capture_device=plughw:0,1 会以 16 位打开 → 全零 | capture_device 改 `mic8`；device_id 用真实 MAC |
| 句间噗声 | DAPM/功放每次流起止开关电源的上/下电瞬态 + TTS 句间隔 XRUN 切断 | **V1.0 未解决**（见 §5） |
| 重启后音量失控/不可调 | `Amp Soft Volume`(numid=86) 由 softvol 惰性创建（首次播放才出现，**初始=100 满音量**）；旧守护只在 41 变化时同步，错过补写 | 30-softvol-sync.sh v2：开机默认 20% + 检测"86 存在但≠41"时自动补同步 |
| 写 86 报 EPERM (element write error) | access 位串 `rw--lRW-` 的 `l`=LOCKED：softvol 插件在 PCM open 时锁控件，流异常挂起时不释放 | 40-xiaozhi.sh v2 在启动小智**前**用 aplay wrapper 播 0.1s 数字静音预热（创建控件并按 41 值设好），避免第一句满音量；守护 cset 失败不更新 last，自动重试 |

**麦克风数量取证**（原厂固件+刷机仓库双重验证）：
- `Firmware_1.0.1.038/rootfs_monitor.txt`：`usr/share/iflyos/ivw/res_6mic_tv_1024.bin`
- 原厂 `dingdong` ELF 0x835f3c：`MOVZ W1,#0x3e80(16000) / W2,#0x8(8通道) → u_alsa_set_hw_params`
- 内核 ac108 驱动按 `(8+3)/4=2` 颗芯片初始化，每颗 4 通道
- DT（2018 基线与实时一致）：ac108@3b / ac108@35 / tlv320aic@18

## 3. deploy/ 部署清单

| 本地（deploy/） | 设备路径 | 作用 |
|------|------|------|
| data-opt/asound.conf | /data/opt/asound.conf | ALSA 配置（softspk 软音量 + default 重定向 + mic8 采集） |
| data-opt/aplay | /data/opt/aplay | 播放包装器（同步音量到 softvol，原厂 aplay 在 /usr/bin/aplay.bak） |
| data-opt/xiaozhi.sh | /data/opt/xiaozhi.sh | 小智启动器（设 ALSA_CONFIG_PATH） |
| data-opt/xiaozhi_config.json | /data/opt/xiaozhi_config.json | 小智配置（capture=mic8, playback=default, 8192 周期） |
| etc-boot-d/*.sh | /data/etc/boot.d/ | 开机自启脚本 ×5 + README |
| data-opt/xiaozhi_linux_rs | /data/opt/（另传，3.7MB ELF） | 小智主程序（独立发布，见下） |

**全新部署步骤**（需先完成 docs/02 的 root/adb）：
1. 推送 boot.d 脚本到 `/data/etc/boot.d/` 并 `chmod +x`
2. 推送 data-opt 文件到 `/data/opt/`，xiaozhi 主程序 `chmod +x`
3. 首次运行 `xiaozhi.sh`，按日志验证码在 xiaozhi.me 绑定设备
4. 重启设备验证自启链

## 4. ac108 调试接口（排障利器）

```
# 读寄存器: echo 0<reg hex><count hex> > ac108   （结果打在 dmesg）
echo 02010 > /sys/bus/i2c/drivers/ac108/0-003b/ac108_debug/ac108
# 写寄存器: echo 4<reg hex><val hex> > ac108
echo 4903c > .../ac108_debug/ac108     # 写 reg 0x90 = 0x3c
```

## 5. 已知问题 / 遗留项

1. **TTS 句间噗声（未解决，V1.0 已知限制）**
   - 机理：每句话开始/结束，DAPM+功放做一次上/下电，瞬态被喇叭放出（"噗/哒"）；TTS 句间隔客户端停止喂数据还会 XRUN 硬切（第二个噗）。
   - 已尝试并放弃：dmix + 常驻静音流（keep-alive）——slave 参数与硬件不匹配时输出垃圾噪声（2026-12-12 已回滚）。
   - 调研结论（供后续）：业界标准为「功放常开」「keep-alive 静音流」「pmdown_time 调大」「codec soft-mute ramp」；本机内核签名锁死（RSA-2048），驱动级方案不可行。若继续：需示波器逐级定位，并先解决 dmix slave 参数与 hw 约束匹配（`cat /proc/asound/card0/pcm0p/sub0/hw_params`）。
2. **大音量播放与设备重启强相关**：满功率输出后出现整机重启（用户手动断电 + 疑似 PMIC 过流保护两种情况都有）。小智/音乐长时间大音量使用需观察。
3. 无回声消除（AEC）：TTS 外放时麦克风会拾到自己声音（混音含 2 路回采参考，未利用）。
4. 音箱实体按键未接入（用户暂缓，将来与小智唤醒键一起做）。
5. adb push 偶发假成功（0 字节）——**推送后必须 `wc -c` 校验**；设备突然断电会丢最近写入（UBIFS 异步落盘），关键写入后 `sync`。
6. **默认音量 20%**（30-softvol-sync.sh `DEFAULT_VOL=20`，2026-12-12 用户要求——开机满音量吓人）。网页调音量即改 numid=41，守护同步到 86。
7. 小智进程名 15 字符截断（`xiaozhi_linux_r`）——脚本判活必须用 `ps | grep '[x]iaozhi_linux_rs'`，`pidof xiaozhi_linux_rs` 永远匹配不到（40-xiaozhi.sh v2 已修）。

## 6. V1.0 标签内容

- deploy/：设备侧全部部署文件（本文档 §3）
- docs/03-audio-mic-xiaozhi-v1.md：本文档
- tools/：内核反编译与排障脚本（详见 tools/ 下各文件头注释）
- 分析文档：`叮咚mini2-音频驱动机制分析-基于新机备份.md`（第七/八节：出声方案、音量方案）
