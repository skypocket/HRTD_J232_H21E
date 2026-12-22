# HRTD-J232 采集单元固件

本仓库从 H21E Server 空闲休眠版建立基线。`baseline/server-idle-sleep-20261222` 标记该轮源码、工程配置和构建交付物。

| 目录 | 用途 |
| --- | --- |
| `ACQ_F407` | STM32F407 主控，入口为 `ACQ_F407_MX.ioc` 和 `MDK-ARM/ACQ_F407_MX.uvprojx` |
| `H21E_SERVER` | H21E 采集侧，基线版本接入空闲休眠、GPIO25 唤醒及 UART RX DMA 恢复 |
| `H21E_CLIENT` | H21E 汇集侧 |
| `HRTD_J232_Common` | H21E 公共协议、定时及固件适配 |
| `firmware-baseline` | 建库时三个工程已有的构建产物及 SHA-256 清单 |

F407 使用 STM32CubeMX 与 Keil MDK，工程的器件支持包为 `Keil.STM32F4xx_DFP.3.1.1`。两套 H21E 工程分别使用各自 SDK 目录中的 HiSpark 工程，构建目标均为 `standard-bs21e-1100e`。新检出工作区时，需从同版 HiSpark SDK 补齐各自的 `sdk/tools/bin/compiler` 目录。供应商的板级源码、配置、预编译协议库和打包脚本随仓库保留。

基线中的 Server 休眠版已通过 HiSpark 构建与打包，以及 Server、Client 和公共协议主机测试。实际休眠深度、保持连接和唤醒首帧待台架验证。F407 和 Client 固件是建库时已有的构建产物。
