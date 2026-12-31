# HRTD-J232 采集单元固件

主控采用 **HC32F460**，星闪采用 **H21E**。采集侧 MCU 通过串口连接 H21E Server，汇集侧运行 H21E Client。开发从 [HC32F460 接线、参数和调试命令](mcu/HC32F460/README.md) 开始。

[接线表 Excel](接线资料/J232_HC32F460_H21E_接线表_v0.7.1_R1.xlsx) · [接线表 PDF](接线资料/J232_HC32F460_H21E_接线表_v0.7.1_R1.pdf)

HC32F460 应用 v0.7.12 默认采用 32 MHz、Flash 缓存、空闲浅睡和行波 1 MS/s，需要板载 X3 外部 8 MHz 无源晶体。调试串口发送 `timing` 可核对时钟源、主频与 ADC1 标称采样率。详见[外部晶振与板级时钟](DESIGN.md#外部晶振与板级时钟)、[降频与录波上传测试](DESIGN.md#降频与录波上传测试)及[1 MS/s 连续采集与空闲浅睡](DESIGN.md#1-mss-连续采集与空闲浅睡)。

采集侧 [Server v0.6.1 整包](wireless/server/sdk/tools/pkg/fwpkg/bs21e/bs21e_all.fwpkg) 已启用 GPIO21 硬件复位。原 Client v0.6.0 已具备此功能。接线和上电限制见 [H21E 硬件复位](DESIGN.md#h21e-硬件复位)。

[降频与录波上传测试](DESIGN.md#降频与录波上传测试) 记录了 8～64 MHz 实测结果。[动态升降频](DESIGN.md#动态升降频)说明 8 MHz 采集、32 MHz 处理与上传的试验档和切换间隙。调试口可用 `record` 查询当前录波，用 `record trigger` 触发测试。上一条未完成确认或尚在死区时保留原录波。使用 `rfdiag` 查看[星闪窗口和发送回执统计](DESIGN.md#默认运行档与星闪诊断)。

## 三相安装

三相共用同一份 HC32F460 应用和同一份采集侧 H21E Server 固件。首次从固定地址版迁移时同步更新 MCU、Server、Client 和工作台。新板默认组 1、A 相，设备编号由芯片 UID 生成。逐台上电，在工作台“设备配置”页读取并设置三项身份。具体步骤见[三相配机与改组](DESIGN.md#设备身份与三相配机)。

## 升级与救援

HC32F460 应用 v0.7.12、工作台 v0.7.4、引导器 v0.7.0 配套 H21E Server v0.6.1、Client v0.6.0。请配套更新工作台，旧版关闭会话后无法解除[首条录波锁存](DESIGN.md#首条故障锁存与上传确认)。首次安装或从旧引导器迁移，先备份配置，再用调试器写入 `OTA_Factory.hex`。按[分区说明](DESIGN.md#mcu-ota)清理升级元数据和续传日志，保留参数与身份区。

后续无线升级和“设备配置”页的串口救援均选 `OTA_App.bin`。中断后重选同一文件即可续传。新应用未通过试运行时，看门狗复位后由引导器恢复可用备份。串口救援使用 PC7、PC8，详见[接线和操作](DESIGN.md#bootloader-串口救援)。

## 工程入口

[采样、授权上传、Windows 上位机和 MCU OTA 设计](DESIGN.md) 记录当前协议、引脚与分区。同步录波提醒仅完成设计。PA6 已改为电场输入，状态灯移至 PC13。


| 任务 | 入口 | 说明 |
| --- | --- | --- |
| 编译采集固件 | [Keil 工程](mcu/HC32F460/MDK-ARM/ACQ_HC32F460.uvprojx) | Arm Compiler 6，目标为 `ACQ_F460_Debug` 和 `ACQ_F460_LowPower` |
| 使用 VS Code 和 EIDE | [ACQ_HC32F460.code-workspace](ACQ_HC32F460.code-workspace) | 从仓库根目录打开，工程配置位于 `.eide/` |
| 编译星闪采集侧 | [wireless/server](wireless/server/sdk/H21E_SERVER.hiproj) | HiSpark 目标 `standard-bs21e-1100e` |
| 编译星闪汇集侧 | [wireless/client](wireless/client/sdk/H21E_CLIENT.hiproj) | 同上，两端各自使用配套 SDK |
| Windows 星闪联调工作台 | [Visual Studio 工程](tools/FaultViewer/J232Viewer.sln) 和 [操作说明](DESIGN.md#windows-上位机) | 运行 `pwsh -File tools/FaultViewer/build.ps1`。支持五路监测、串口透传、压力测试、双速录波、频谱、[采集参数](DESIGN.md#采集参数)、[PM9817D 功耗报表](DESIGN.md#功耗测试)和 MCU 升级 |
| 编译可升级固件 | [OTA 构建脚本](mcu/HC32F460/build-ota.ps1) | 首次有线写入合并镜像，后续无线升级仅选 `OTA_App.bin` |
| 默认 MCU 运行档 | [32 MHz 缓存浅睡与星闪复测](DESIGN.md#默认运行档与星闪诊断) | v0.7.12 行波 1 MS/s，30 轮完整确认，[主动通知补发与回执](DESIGN.md#v0712-主动通知补发与线缆复测)见专项复测。v0.7.11 另通过 76 轮内存比对，关闭 SWD 会话后仅 MCU 持续采集 7.004 mA，每分钟上传一条 7.089 mA |
| 对照历史运行档 | [v0.7.9 长测](DESIGN.md#缓存浅睡与上传复测) · [无调试会话功耗](DESIGN.md#关闭-swd-会话后的电流) · [分项对照](DESIGN.md#调试连接的影响与建议) | 32 和 64 MHz 缓存浅睡各通过 76 轮，每分钟上传一条平均 7.083 和 8.783 mA |
| 查看本机资料 | [资料索引](docs/README.md) | 接线表、手册、测试报告、原始记录与历史交接，仅本机保留 |

Keil 固件输出到 `mcu/HC32F460/MDK-ARM/output/<目标名>/`，EIDE 输出到 `build/eide/`。构建前核对目标宏，尤其是 `ACQ_LOW_POWER`、`ACQ_SYSCLK_MHZ` 和 `ACQ_ADC_RATE_HZ`。历史记录中的参数只适用于对应测试。新检出后需要从同版 HiSpark SDK 补齐两端各自的 `sdk/tools/bin/compiler/`。

## 修改代码时去哪找

| 目录 | 职责 |
| --- | --- |
| [mcu/HC32F460/port](mcu/HC32F460/port/) | 板级初始化、采样、DMA、串口和应用入口。芯片驱动与启动模板在相邻的 `ddl/` 和 `hc32f460keta_template/` |
| [mcu/common](mcu/common/) | 两款 MCU 共用的采集业务、录波、时隙、协议、中间件、设备及调试代码。部分适配文件沿用早期文件名 |
| [common/protocol](common/protocol/) | MCU 与两个 H21E 工程共享的帧编解码、版本标识和协议相关类型 |
| [common/wireless](common/wireless/) | H21E 两端共用的分段重组、PHY、台架地址、固件服务和 RISC-V 工具链配置 |
| [common/tests](common/tests/) | 两端传输、UART 裸帧和 CRC 测试 |
| [wireless/server](wireless/server/) 和 [wireless/client](wireless/client/) | 分别存放采集侧和汇集侧应用及各自的 SDK。两端直接编译公共源码 |
| [mcu/STM32F407](mcu/STM32F407/) | 兼容工程，保留 CubeMX、Keil、STM32 驱动及旧板测试支持。HC32F460 固件不依赖此目录 |
| [tools](tools/) | 串口自检、功耗采集工具和离线测试入口 |
| [firmware-baseline](firmware-baseline/) | 建库基线 `baseline/server-idle-sleep-20261222`，含 F407 及 H21E 两端的历史固件与 SHA-256 清单。此处没有 HC32F460 固件 |

## 测试报告

新报告使用 [Word 模板](tools/TestReport/测试报告模板.dotx)。也可用 Python 3 新建，参数和排版约定见[测试报告模板](DESIGN.md#测试报告模板)。

```powershell
python tools/TestReport/new_report.py "J232 采集测试报告" -o data/采集测试报告.docx
```

## 离线验证

在仓库根目录运行 `pwsh -File .\tools\test.ps1`，需要 GCC。脚本依次执行 MCU、Server、Client、公共协议测试和串口帧自检，不会烧录或打开串口。MCU 录波测试沿用 F407 的采样参数，HC32F460 的实际采样与功耗仍需台架验证。

运行 `pwsh -File .\tools\replay\replay.ps1` 可用真实的 H21E 角色和串口代码测试模式切换、DMA 拒绝后的重试及缺口恢复。硬件接口由主机替身提供。脚本另读 `build/1437_tx.bin` 和 `build/1555_test.bin`，缺少采样文件时会明确跳过对应的回放。

`docs/`、`data/`、`build/`、`History/` 和 `bearpi-pico_h2821e/` 仅在本机保存。旧模板、固件快照、日志和迁移备份可在 [2026-12-29 归档](History/20261229/README.md) 中查找。`build/` 还包含调试工具、回放输入和报告数据，请保留这些文件。
