# mt8516-speaker-firmware

面向 **MediaTek MT8516** 平台智能音箱的开源底层固件与工具集，聚焦**进入 BROM、严格只读 NAND 全量备份、免改签名分区的持久化提权（Root / ADB / SSH / RNDIS）**与**硬件资源释放**，让停服或受限的 MT8516 音箱恢复为可自由开发的标准 Linux 硬件平台。

---

## 支持设备

| 设备型号 | 主控与内存 | 闪存与系统 | 拾音与音频硬件 | 当前状态 |
| :--- | :--- | :--- | :--- | :--- |
| **京东叮咚 mini2（`LS-TOP2`）** | MediaTek **MT8516**（4×A35 `aarch64`）、256 MB DDR3L | 128 MB SLC NAND、Yocto Linux `4.4.22` | 双 X-Powers **AC108**（**6 麦环形阵列 + 2 路扬声器硬件参考回采，8ch TDM**）+ TI **TLV320AIC** DAC | ✅ 已完成只读全量备份、持久化 Root / ADB / SSH / RNDIS 与云端停用 |

更多参数与分区详情请查看 [硬件规格与分区笔记](docs/hardware-notes.md)。

---

## 快速开始

> **线材注意事项**：设备原装自带的 **Micro-USB 线仅用于供电，不具备数据传输能力**。进入 BROM、备份固件或连接 ADB/RNDIS 时，请务必**自备支持数据传输的 Micro-USB 数据线**。

请严格按以下顺序操作，**务必先完成只读全量备份再进行任何刷写**：

1. 阅读 [安全边界与硬件信息](docs/hardware-notes.md)
2. [进入 BROM 模式并完成 128 MB NAND 全量只读备份](docs/01-brom-and-backup.md)
3. [构建并刷入持久化 USRDATA，开启 ADB Shell / Root / SSH / RNDIS](docs/02-root-adb-ssh.md)

完成 Root 后，可按需部署以下用户态增强（全部只写 `/data`，不改签名分区）：

- [内置小智（alarm v58+）](docs/04-xiaozhi-alarm-builtin-v1.1.md)
- [时间同步、灯环驱动、物理按键与使用说明](docs/05-led-keys-timesync-v1.md)（含 `deploy/etc-boot-d/`、`deploy/data-opt/` 预编译程序与 `tools/daemons/` 源码）
- [小智 MCP 与阶段 0 验证（V1.2）](docs/06-xiaozhi-mcp-v1.2.md)（设备端 MCP 工具发现、语音控制音乐/音量实测与只读探测脚本 `tools/xiaozhi-mcp/probe.py`）

---

## 外部依赖说明

为保持仓库轻量与合规，本仓库**仅内置**自研的 `mt8516_nand_reader.bin`（5.6 KB）。其余第三方工具请按文档指引从官方渠道自行获取：

- [bkerler/mtkclient](https://github.com/bkerler/mtkclient)（用于 BootROM USB 握手通信）
- [Android SDK Platform-Tools](https://developer.android.com/tools/releases/platform-tools)（`adb`、`fastboot`）
- [Zadig](https://zadig.akeo.ie/)（Windows 下为 BROM 设备安装 WinUSB 驱动）
- MT8516 RAM-boot Fastboot 所需的 `lk.bin` 与（可选）静态编译 ARM64 `dropbearmulti`

---

## 免责声明

- 本项目仅供硬件学习、研究与个人旧设备再利用，与 MediaTek、京东、灵隆科技或任何音箱厂商无关联。
- MT8516 量产设备普遍启用安全启动（如叮咚 mini2 `SBC = True`），**严禁修改 `pgpt`、`UBOOT`、`NVRAM`、`BOOTIMG1`、`SEC_RO`、`TEE1`、`ROOTFS1`、`BMT_RSV` 等签名或关键系统分区**，否则可能导致设备永久无法启动。
- 刷机存在风险，请在充分理解每一步操作并完成黄金备份后自行承担操作风险。
