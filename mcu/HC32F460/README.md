# HC32F460KETA 采集单元验证固件

[2026-12-23 台架问题分析记录](F460_问题分析记录报告.md)

Keil 工程为 `MDK-ARM/ACQ_HC32F460.uvprojx`，沿用随板 KETA 启动模板，使用 Arm Compiler 6。应用、录波、H21E 帧处理和 PPS 时隙使用 [MCU 公共源码](../common/)，板级实现位于 `port`。XHSC LL 取自 [hc32-f4-series 固定版本](https://github.com/RT-Thread-packages/hc32-f4-series/tree/e304d670dfe0a18f1ad06a5707b44ae6c8ad710c/hc32f460)，许可见 `ddl/LICENSE`。

| Keil 目标（推荐配置） | 宏 | 运行配置 |
| --- | --- | --- |
| ACQ_F460_Debug | `ACQ_LOW_POWER=0` | 32 MHz、1 MS/s、Flash 缓存、空闲浅睡、H21E 业务与空闲段接收、USART3 调试口、状态灯 |
| ACQ_F460_LowPower | `ACQ_LOW_POWER=1` | 32 MHz、1 MS/s、Flash 缓存、空闲浅睡，无调试口和状态灯 |

实际功能以 Keil Define 为准。若 Debug 目标也设为 `ACQ_LOW_POWER=1`，需改为 `0` 并重新编译才能使用调试命令。低功耗目标不初始化 USART3 和状态灯 GPIO。USB、SDIO、CAN、SPI、I²C 及其他未使用外设保持时钟关闭。连续 ADC、DMA、定时器和业务 USART 保持运行，WFI 暂停 CPU。SysTick 保留 1 ms 调度节拍。

## 开发版接线

[接线表 Excel](../../接线资料/J232_HC32F460_H21E_接线表_v0.7.1_R1.xlsx) · [接线表 PDF](../../接线资料/J232_HC32F460_H21E_接线表_v0.7.1_R1.pdf)

v0.7.1 起三种采集应用均要求 X3 已焊接 8 MHz 无源晶体。PH0、PH1 不接跳线。请核对 C35、C36 与晶体负载是否匹配。详见[外部晶振与板级时钟](../../DESIGN.md#外部晶振与板级时钟)。

| 信号 | HC32 引脚 | 功能 |
| --- | --- | --- |
| 模拟输入 | PA1 | ADC1_IN1，单通道 12 位，默认 PGA1 ×2 |
| PPS 输入 | PA9 | Timer6_2 PWMA 硬件捕获。验证板此引脚同时接 USB VBUS 检测，PPS 联调时使用独立供电并断开板载 USB |
| 故障输入 | PB0 | Timer6_2 PWMB 上升沿捕获 |
| Server 接收 | PA2 | USART1_TX → Server GPIO20 |
| Server 发送 | PA3 | USART1_RX ← Server GPIO19 |
| WAKE | PC2 | 输出 → Server GPIO25 |
| READY | PC3 | 输入 ← Server GPIO26 |
| 模组复位 | PB10（H9-13） | 低有效推挽输出 → Server GPIO21（J2-4，模组 3 脚）。[Server v0.6.1 启用硬件复位](../../DESIGN.md#h21e-硬件复位)，直连时勿按模组复位键 |
| 调试串口 | PC7／PC8 | USART3 TX／RX，115200、8N1，调试目标和引导器救援窗口启用。验证板不插 TF 卡 |
| 电池电压、暂态电流、电场、工频电流 | PA4、PA5、PA6、PA7 | ADC2 CH0 至 CH3，12 位顺序扫描，每路 12.8 kS/s |
| 状态灯 | PC13 | 调试目标启用。采样前隔离 PA6 的 LED2 / R27 和 PA7 的 LED1 / R26 |

无线串口为 1 Mbit/s、8N1。三端共地。模拟信号源接 AVSS，输入限制在实测 VREFL 至 VREFH 内。

## USART3 调试命令

调试目标在 PC7／PC8 启用 USART3，配置为 115200、8N1。发送文本命令并附加回车或换行。

| 命令 | 功能 |
| --- | --- |
| `help` | 显示命令帮助 |
| `status` | 读取 PPS、故障捕获、采样计数、H21E 链路和发送窗口状态 |
| `record` | 查看记录号、状态、主窗点数、辅助窗、跳过次数与触发 tick |
| `record trigger` | 在调试串口用当前时刻软触发一次，替换 RAM 中最近的录波。真实 PB0 边沿、ADC 输入接线均不改变 |
| `rfdiag` | 读取[星闪窗口丢弃、回执和重试统计](../../DESIGN.md#默认运行档与星闪诊断)，不清零 |
| `timing` | 核对 `clock=XTAL8_PLL` 和 HCLK，读取相邻 PPS 原始 tick、拒绝边沿数和最近的 ADC 重启原因，以及 USART1 的轮询间隔、接收缺口和发送中止次数 |
| `version` | 查询固件及协议版本 |
| `h21e` | 提交一条 H21E 台架业务测试帧，返回本地提交状态 |

`rf`、`param` 和 `RFTEST` 在当前验证固件中返回服务未启用。低功耗目标关闭 USART3。v0.5.0 的参数配置通过汇集侧星闪单播完成，详见[采集参数](../../DESIGN.md#采集参数)。两个参数扇区占用 0x6A000 至 0x6DFFF。

v0.6.0 的 [设备身份](../../DESIGN.md#设备身份与三相配机) 单独占用 0x6E000 至 0x71FFF。MCU 启动时加载相别、组号和设备编号，并经 UART 下发给本机 H21E Server。A、B、C 共用固件。OTA 保留身份，整片擦除会丢失配置。新板默认组 1、A 相，初始编号由芯片 UID 生成。

USART3 接收中断先缓存字节，由主循环解析命令。验证 `help` 时让程序连续运行，发送 `68 65 6C 70 0D`（十六进制）。Keil Watch 可读取 `s_debug_rx_bytes`、`s_debug_rx_eol`、`s_debug_rx_errors` 和 `s_debug_rx_dropped`，分别核对有效字节、行尾、硬件错误和缓冲溢出。

## 采样与时标

在 Keil 的 `Options for Target → C/C++ → Define` 中设置 `ACQ_ADC_RATE_HZ` 后全量构建。降采样对照请使用 `build-clock-test.ps1`，手动改档需同时移除 `ACQ_IDLE_WFI` 和 `ACQ_DMA_FAST_RAM`。省略采样率宏时使用 [port/adc_config.h](port/adc_config.h) 的默认值。各档固定使用 PA1，PGA1 以 AVSS 为参考，默认增益为 `ADC_PGA_GAIN_2`。按芯片数据手册的 PGA 输入范围，AVCC 为 3.3 V 时，2 倍增益下建议将 PA1 信号控制在 0.165～1.485 V。

| Keil Define | 标称采样率 | 每点 Timer6 计数 | 录波环时长 | 故障前／后时长 |
| --- | --- | --- | --- | --- |
| `ACQ_ADC_RATE_HZ=1000000`（默认） | 1 MS/s | 16 | 61.44 ms | 2.56／5.12 ms |
| `ACQ_ADC_RATE_HZ=500000` | 500 kS/s | 32 | 122.88 ms | 5.12／10.24 ms |
| `ACQ_ADC_RATE_HZ=250000` | 250 kS/s | 64 | 245.76 ms | 10.24／20.48 ms |
| `ACQ_ADC_RATE_HZ=125000` | 125 kS/s | 128 | 491.52 ms | 20.48／40.96 ms |
| `ACQ_ADC_RATE_HZ=25600` | 25.6 kS/s | 625 | 2.4 s | 100／200 ms |
| `ACQ_ADC_RATE_HZ=12800` | 12.8 kS/s | 1250 | 4.8 s | 200／400 ms |

在工程根目录运行 `./mcu/HC32F460/build-clock-test.ps1` 分别生成 64、32、16、8 MHz 的 1 MS/s 直烧台架镜像，输出到 `MDK-ARM/output/Bench_*`。脚本只编译，不下载。加 `-MHz 16 -AdcHz 500000 -Cache` 生成降采样、开启 Flash 缓存的对照档。省略 `-Cache` 保持原有缓存设置。请勿在已部署引导器的板上直接写入这些从零地址开始的测试镜像。见[降频与录波上传测试](../../DESIGN.md#降频与录波上传测试)。8 MHz 档的 SYSCLK 为 16 MHz，HCLK 经二分频得到 8 MHz。各档均需上板验证，尤其要检查 DMA 环回绕时及无线收发期间有无丢点。

从 v0.7.10 起，Debug、LowPower 和派生 OTA_App 均已默认启用 32 MHz、1 MS/s、缓存和空闲浅睡。另做独立对照时，台架执行 `./mcu/HC32F460/build-clock-test.ps1 -Idle`，生成 `Bench_32_Cache_Idle`。固定 32 MHz，CPU 空闲时浅睡，采样时基及 DMA 连续运行。v0.7.9 该档将 SRAM1/2 读写等待设为 0。`-MHz 32 -Idle -ReferenceWait` 恢复 1 等待，`-MHz 32 -Idle -DmaStress` 将重装次数提高到 48 倍。可同时指定两项来复现请求溢出。`-MHz 64 -Idle` 生成独立的 64 MHz 缓存浅睡镜像。两档均使用外部 8 MHz 晶振，见[浅睡复测](../../DESIGN.md#缓存浅睡与上传复测)。用 `./tools/FaultViewer/bench-wave.ps1 -Trigger -ExpectedRate 1000000` 复测，需在下一次触发前保存上一轮数据。该直烧档不适用于已安装 Bootloader 的设备。16 MHz 对照档出现 ADC1 DMA 重启。见[1 MS/s 实测](../../DESIGN.md#1-mss-连续采集与空闲浅睡)。

动态档单独执行 `./mcu/HC32F460/build-clock-test.ps1 -Boost`，生成 `Bench_8_125000_Cache_Boost`。该直烧 Debug 档固定 ADC1 为 125 kS/s，8 MHz 下等故障后窗，32 MHz 下完成复制与上传。用 `./tools/FaultViewer/bench-wave.ps1 -Trigger -Boost` 测试完整往返。切换会短暂停采，每次分频切换都要建立新纪元，不能用于要求相邻故障无缝采集的场合。参见[动态升降频](../../DESIGN.md#动态升降频)。

三路 Timer6 均以标称 16 MHz 计数。Timer6_1 溢出后经 AOS 触发 ADC1。125 kS/s 至 1 MS/s 各档，MPLL/Q 为 ADC 提供 51.2 MHz 转换时钟，采样时间为 16 个 ADC 周期。DMA1 CH0 通过自循环链表直接写入 61,440 点录波环，每 256 点提交一次。当前采集帧号为 64 位。`timing` 输出完整计数，兼容旧监测报文的低 32 位约每 71.6 分钟回绕一次。

低速两档按 `ACQ_SYSCLK_MHZ` 选择 64、32、16 或 8 MHz HCLK，采样时间为 56 个 ADC 周期。DMA 先写入 1,024 点缓冲，再按 256 点复制到录波环。各档使用外部 8 MHz 晶体驱动 MPLL。救援引导器保留独立的片内 HRC。

Timer6_2 负责 PPS 和故障硬件捕获，并用同一个比较事件启动 Timer6_1 和 Timer6_3。首次启动优先选择 PPS 后 10 ms，无 PPS 时使用本地时基。无线 USART1 默认用 DMA1 CH1 接收，1 MS/s 且 HCLK 不高于 32 MHz 时用 DMA2 CH1 接收。ADC2 独占 DMA2 CH0。v0.7.7 起 USART1 发送由 INT005 推进，等 TC 后释放缓冲，保留 5 ms 超时保护。录波遵循[首条锁存与完整确认](../../DESIGN.md#首条故障锁存与上传确认)。串口 DMA 缓冲独立放在 SRAM1。v0.7.2 使用自循环链表，1 MS/s 档的串口接收环为 2,048 字节，其他档为 1,024 字节。见[台架联调记录](../../DESIGN.md#串口与无线联调)。

PA9 启用 Timer6 输入滤波。连续两次接受的 PPS 上升沿至少间隔 0.5 s，正常的整秒锁定窗口为标称值 ±8 ms。更换晶振后保留原门限，兼容 Client 软件 PPS 的抖动。PPS 周期接近 1 s 时，可用 `timing` 的 `period_ticks` 除以上表的每点计数，估算每秒触发次数。应同时检查帧计数和重启次数，确认 ADC 与 DMA 持续工作。`reason=poll_gap` 表示主循环错过一圈 DMA 游标的核对期限，`gap_us` 为重启时的服务间隔。

## 读回与升级

ADC2 原速环为 1024 帧。暂态电流和电池电压以 12,800 S/s 保存 40 ms。电场和工频电流经低通滤波后按 8 倍抽取，正常保存 320 ms。两组各保留触发前 128 点和触发后 384 点。慢环前窗不够时退回原速快照。运行上位机后，选择汇集端串口和相别，单击“读取故障”。[设计文档](../../DESIGN.md) 给出五路数据的时间轴、独占许可、故障样本格式和上板检查项。

Debug 与 LowPower 可独立直烧。需要无线升级时，运行 `pwsh -File mcu/HC32F460/build-ota.ps1`，首次部署及旧版迁移使用调试器写入 `MDK-ARM/output/OTA_Factory.hex`。按[分区表](../../DESIGN.md#mcu-ota)清空提交区与续传日志，勿整片擦除。升级后断电重上电。v0.7 引导器启用 SWDT，每次正常启动预留约 1.2 秒握手窗口。无线升级和[串口救援](../../DESIGN.md#bootloader-串口救援)只发送 `OTA_App.bin`。中断后重选原文件可续传。升级期间暂停录波。当前为未加密的开发方案，仅限隔离台架。
