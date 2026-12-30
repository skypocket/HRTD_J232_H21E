# 同一启动周期循环触发和完整读回。失败不复位也不清除记录，下轮优先补读。
[CmdletBinding()]
param(
    [string]$Mcu = 'COM4', [string]$Client = 'COM14',
    [ValidateSet(1,2,3)][int]$Node = 1,
    [ValidateSet(32,64)][int]$ExpectedMHz = 32,
    [ValidateRange(1,10000)][int]$Rounds = 76,
    [ValidateRange(15,3600)][int]$IntervalSec = 60,
    [switch]$RadioDiagnostics,
    [Parameter(Mandatory)][string]$Output
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
if (Test-Path -LiteralPath $Output) { throw '请指定新的长测目录，避免混入上次记录。' }
$root = (New-Item -ItemType Directory -Path $Output).FullName
$clock = [Diagnostics.Stopwatch]::StartNew()
$failed = 0
$last = $null
function Read-SoakLine([string]$Command) {
    $p = [IO.Ports.SerialPort]::new($Mcu,115200,'None',8,'One')
    try {
        $p.ReadTimeout = 6000
        $p.WriteTimeout = 1000
        $p.Open()
        $p.DiscardInBuffer()
        $p.Write($Command + [char]13)
        return $p.ReadLine().Trim()
    } finally { $p.Dispose() }
}
function Get-Field([string]$Text,[string]$Key) {
    if ($Text -notmatch "(?:^| )$Key=(\d+)(?: |$)") { throw "缺少 $Key" }
    return [uint64]$Matches[1]
}
for ($i=1; $i -le $Rounds; ++$i) {
    $delay = ($i-1) * $IntervalSec - $clock.Elapsed.TotalSeconds
    if ($delay -gt 0) { Start-Sleep -Milliseconds ([int]($delay * 1000)) }
    $dir = Join-Path $root ('run_{0:000}' -f $i)
    New-Item -ItemType Directory -Path $dir | Out-Null
    $start = Get-Date -Format o
    $ok = $false
    $why = ''
    $trigger = $false
    try {
        if ($RadioDiagnostics) {
            $diag = Read-SoakLine 'rfdiag'
            if ($diag -notmatch '^rf .*\bmatch=\d+') { throw '需要支持 rfdiag 的 MCU 调试固件' }
            $diag | Set-Content -LiteralPath "$dir/rf-before.txt" -Encoding utf8
        }
        $s = Read-SoakLine 'timing'
        $s | Set-Content -LiteralPath "$dir/start.txt" -Encoding utf8
        if ((Get-Field $s 'adc_hz') -ne 1000000 -or (Get-Field $s 'hclk_mhz') -ne $ExpectedMHz) { throw '目标配置不匹配' }
        $trigger = (Get-Field $s 'unread') -eq 0
        if ($trigger -and (Get-Field $s 'dead_ms') -gt 0) { throw '仍处于死区' }
        $flags = @()
        if ($trigger) { $flags += '-Trigger' }
        & pwsh -NoProfile -File "$PSScriptRoot/bench-wave.ps1" -Mcu $Mcu -Client $Client -Node $Node -Output $dir -ExpectedRate 1000000 @flags *> "$dir/bench.log"
        $uploadExit = $LASTEXITCODE
        if ($RadioDiagnostics) {
            $diag = Read-SoakLine 'rfdiag'
            $diag | Set-Content -LiteralPath "$dir/rf-after.txt" -Encoding utf8
            if ($diag -notmatch '^rf .*\bmatch=\d+') { throw '未读到无线诊断' }
        }
        if ($uploadExit) { throw "录波脚本返回 $uploadExit" }
        $path = @(Get-ChildItem -LiteralPath $dir -Recurse -Filter result.json)
        if ($path.Count -ne 1) { throw '缺少唯一录波结果' }
        $r = Get-Content -LiteralPath $path[0].FullName -Raw | ConvertFrom-Json
        if (!$r.Continuous -or !$r.CloseReply -or $r.Bytes -ne 19456 -or $r.Blocks -ne 152 -or $r.Rate -ne 1000000 -or (Get-Field $r.After 'unread') -ne 0) { throw '上传或确认异常' }
        if ((Get-Field $r.After 'epoch') -ne 1 -or (Get-Field $r.After 'restarts') -ne 0 -or
            (Get-Field $r.After 'uart_late') -ne 0 -or (Get-Field $r.After 'dma_src') -ne 0 -or
            (Get-Field $r.After 'frames') -le (Get-Field $s 'frames')) { throw '采样或串口连续性异常' }
        if ($last -and ($r.Id -le $last.Id -or $r.Tick -le $last.Tick -or (Get-Field $s 'frames') -le (Get-Field $last.After 'frames'))) { throw '记录或帧计数未推进' }
        $last = $r
        $ok = $true
    } catch {
        $why = $_.Exception.Message
        $failed++
    }
    [pscustomobject]@{Round=$i;Start=$start;End=(Get-Date -Format o);Trigger=$trigger;Pass=$ok;Error=$why} |
        Export-Csv -LiteralPath "$root/rounds.csv" -Encoding utf8BOM -Append
    if (!$ok -or $i % 5 -eq 0 -or $i -eq 1) { Write-Output "$i/$Rounds ok=$ok failures=$failed $why" }
}
if ($failed) { throw "共 $failed 轮未通过，检查 rounds.csv 及各轮 bench.log。" }
