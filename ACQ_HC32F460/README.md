# HC32F460KETA 采集单元验证固件

[2026-12-23 台架问题分析记录](F460_问题分析记录报告.md)

Keil 工程为 `MDK-ARM/ACQ_HC32F460.uvprojx`，沿用随板 KETA 启动模板，使用 Arm Compiler 6。应用、录波、H21E 帧处理和 PPS 时隙共用 `ACQ_F407` 的业务源码，板级实现位于 `port`。XHSC LL 取自 [hc32-f4-series 固定版本](https://github.com/RT-Thread-packages/hc32-f4-series/tree/e304d670dfe0a18f1ad06a5707b44ae6c8ad710c/hc32f460)，许可见 `ddl/LICENSE`。

| Keil 目标 | 宏 | 运行配置 |
| --- | --- | --- |
| ACQ_F460_Debug | `ACQ_LOW_POWER=0` | 采样与 H21E 业务、USART3 调试口、状态灯 |
| ACQ_F460_LowPower | `ACQ_LOW_POWER=1` | 采样与 H21E 业务，主循环空闲时执行 WFI |

低功耗目标不初始化 USART3 和状态灯 GPIO。USB、SDIO、CAN、SPI、I²C 及其他未使用外设保持时钟关闭。连续 ADC、DMA、定时器和业务 USART 保持运行，WFI 暂停 CPU。SysTick 保留 1 ms 调度节拍。

## 首轮验证接线

| 信号 | HC32 引脚 | 功能 |
| --- | --- | --- |
| 模拟输入 | PC0 | ADC1_IN10，单通道 12 位 |
| PPS 输入 | PA9 | Timer6_2 PWMA 硬件捕获。验证板此引脚同时接 USB VBUS 检测，PPS 联调时使用独立供电并断开板载 USB |
| 故障输入 | PB0 | Timer6_2 PWMB 上升沿捕获 |
| Server 接收 | PA2 | USART1_TX → Server GPIO20 |
| Server 发送 | PA3 | USART1_RX ← Server GPIO19 |
| WAKE | PC2 | 输出 → Server GPIO25 |
| READY | PC3 | 输入 ← Server GPIO26 |
| 模组复位 | PB10 | 低有效输出，模组复位脚接出时使用 |
| 调试串口 | PC7／PC8 | USART3 TX／RX，115200、8N1，调试目标启用。验证板不插 TF 卡 |
| 状态灯 | PA6 | 调试目标启用 |

无线串口为 1 Mbit/s、8N1。三端共地。模拟信号源接 AVSS，输入限制在实测 VREFL 至 VREFH 内。

## USART3 调试命令

调试目标在 PC7／PC8 启用 USART3，配置为 115200、8N1。发送文本命令并附加回车或换行。

| 命令 | 功能 |
| --- | --- |
| `help` | 显示命令帮助 |
| `status` | 读取 PPS、故障捕获、采样计数、H21E 链路和发送窗口状态 |
| `timing` | 读取相邻 PPS 原始 tick、拒绝边沿数和最近的 ADC 重启原因 |
| `version` | 查询固件及协议版本 |
| `h21e` | 提交一条 H21E 台架业务测试帧，返回本地提交状态 |

`rf`、`param` 和 `RFTEST` 在当前验证固件中返回服务未启用。低功耗目标关闭 USART3。

USART3 接收中断先缓存字节，由主循环解析命令。验证 `help` 时让程序连续运行，发送 `68 65 6C 70 0D`（十六进制）。Keil Watch 可读取 `s_debug_rx_bytes`、`s_debug_rx_eol`、`s_debug_rx_errors` 和 `s_debug_rx_dropped`，分别核对有效字节、行尾、硬件错误和缓冲溢出。

## 采样与时标

在 Keil 的 `Options for Target → C/C++ → Define` 增加 `ACQ_SYSCLK_MHZ=32`、`ACQ_SYSCLK_MHZ=16` 或 `ACQ_SYSCLK_MHZ=8` 后全量构建。默认值为 `64`，选择的是 CPU 的 HCLK，两个构建目标可分别配置。

| `ACQ_SYSCLK_MHZ` | HCLK | PCLK0 | PCLK1／PCLK2／PCLK3／PCLK4 | Timer6 分频 | ADC 标称采样率 |
| --- | --- | --- | --- | --- | --- |
| `64` | 64 MHz | 32 MHz | 32 MHz | ÷2 | 25.6 kS/s |
| `32` | 32 MHz | 16 MHz | 16 MHz | ÷1 | 25.6 kS/s |
| `16` | 16 MHz | 16 MHz | 16 MHz | ÷1 | 25.6 kS/s |
| `8` | 8 MHz | 16 MHz | 8 MHz | ÷1 | 25.6 kS/s |

两个目标均使用片内高速 RC 振荡器（HRC）。芯片的 16 或 20 MHz HRC 配置由启动模板读取，分别除以 4 或 5 后送入 PLL。四档均保持 PLL 运行。8 MHz 档使用 16 MHz SYSCLK，HCLK 再除以 2，PCLK0 为 Timer6 提供 16 MHz，PCLK2 先降到 8 MHz，ADC 转换时钟改由 MPLL/P 直接提供 16 MHz。USART1 在该档采用 8 倍过采样，保持 1 Mbit/s。采样率和串口波特率的实际偏差随 HRC 精度变化。

两路 Timer6 保持标称 16 MHz 计数。Timer6_1 每 625 tick 溢出一次，通过 AOS 触发 ADC1。ADC 转换完成后由 DMA1 CH0 写入 1,024 样本循环缓冲，可缓存约 40 ms。任务在一次 DMA 游标快照内按顺序提交全部已就绪的 256 样本块至 61,440 样本录波环，出现停滞或覆盖时重建采样纪元。

Timer6_2 负责 PPS 和故障硬件捕获，并用比较事件启动 Timer6_1。首次启动优先选择 PPS 后 10 ms，无 PPS 时使用本地时基。无线 USART1 通过 DMA1 CH1 接收、DMA2 CH0 发送。发送方由 DMA 完成中断撤销请求，SysTick 在 5 ms 超时时强制关闭通道。DMA 缓冲独立放在 SRAM1。

PA9 启用 Timer6 输入滤波。连续两次接受的 PPS 上升沿至少间隔 0.5 s，正常的整秒锁定窗口为标称值 ±8 ms。该门限覆盖片内 HRC 与 Client 软件 PPS 的误差，ADC 仍每 625 tick 采一次。`timing` 的 `period_ticks` 可换算实际 ADC 速率，PPS 周期接近 1 s 时约为 `period_ticks / 625` 样本每秒。`reason=poll_gap` 表示主循环错过一圈 DMA 游标的核对期限，`gap_us` 为重启时的服务间隔。

本工程为独立验证镜像，运行路径覆盖 ADC 采样、故障录波、PPS 时隙和 H21E 业务。CMT2300A、板载存储和量产 Bootloader 未接入。采样波形、首帧相位、无线握手及实际 MCU 功耗属于台架实测项目。
