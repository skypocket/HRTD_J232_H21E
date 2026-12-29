# 从任意目录运行采集、无线两端和公共协议的离线测试，不连接串口或下载固件。
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
foreach ($suite in 'mcu', 'wireless/server', 'wireless/client', 'common') {
    & (Join-Path $root "$suite/tests/run.ps1")
}
& (Join-Path $PSScriptRoot 'HostTools/client_uart_test.ps1') -SelfTest
