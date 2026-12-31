# 实板台架。默认下载并确认已有录波。-Trigger 请求新录波，未读或死区内会被拒绝。
[CmdletBinding()]
param(
    [string]$Mcu = 'COM4', [string]$Client = 'COM14',
    [ValidateSet(1,2,3)][int]$Node = 1, [switch]$Trigger,
    [string]$Output = (Join-Path $PSScriptRoot '../../build/bench-wave'),
    [ValidateSet(125000,250000,500000,1000000)][int]$ExpectedRate = 1000000,
    [switch]$Boost,
    [switch]$WirelessOnly,
    [uint64]$ExpectedTick,
    [ValidateRange(1,4294967295)][uint32]$ExpectedId = 1
)
$ErrorActionPreference = 'Stop'
if ($WirelessOnly -and ($Boost -or $Trigger -or !$ExpectedTick)) {
    throw '关闭 USART3 的对照台架要求提供快照时标 -ExpectedTick，不能使用 -Boost 或 -Trigger'
}
if ($Boost) {
    if (!$PSBoundParameters.ContainsKey('ExpectedRate')) { $ExpectedRate = 125000 }
    if ($ExpectedRate -ne 125000) { throw '动态台架要求 125000 Hz' }
}
if ($Mcu -eq $Client) { throw 'MCU 和 Client 必须使用不同串口' }
$lib = [Reflection.Assembly]::LoadFrom((Resolve-Path "$PSScriptRoot/../../build/FaultViewer/J232Viewer.exe").Path)
$wire = $lib.GetType('J232.Wire', $true)
$archive = $lib.GetType('J232.Archive', $true)
$tr = $lib.GetType('J232.TraceBook', $true)
$log = [Activator]::CreateInstance($tr, $true)
New-Item -ItemType Directory -Force -Path $Output | Out-Null
$tr.GetMethod('Start',[Reflection.BindingFlags]'Instance,NonPublic').Invoke($log,@([string](Resolve-Path $Output).Path))
$path = $tr.GetProperty('Folder',[Reflection.BindingFlags]'Instance,NonPublic').GetValue($log)
Write-Output $path
$debug = [IO.Ports.SerialPort]::new($Mcu,115200,'None',8,'One')
$port = [IO.Ports.SerialPort]::new($Client,115200,'None',8,'One')
function Read-BenchLine([string]$Command) {
    $debug.Write($Command+[char]13)
    $line = $debug.ReadLine().Trim()
    Add-Content -LiteralPath (Join-Path $path 'mcu.txt') -Value "$Command  $line" -Encoding utf8
    Write-Host $line
    return $line
}
function Assert-ClockStep([string]$Line, [int]$MHz, [int]$Step) {
    if ($Line -notmatch "hclk_mhz=$MHz .*dma_src=0 adc_hz=125000 switches=$($initialSwitches + $Step)$" -or
        $Line -notmatch "frames=[1-9]\d* epoch=$($initialEpoch + $Step) restarts=$($initialRestarts + $Step) reason=clock ") {
        throw "未观察到预期的第 $Step 次切换或出现额外重启"
    }
}
function Read-BenchState {
    $debug.ReadTimeout = 12000
    $debug.WriteTimeout = 800
    $debug.Open()
    $debug.DiscardInBuffer()
    $timing = Read-BenchLine 'timing'
    if ($timing -match 'adc_hz=(\d+)' -and [int]$Matches[1] -ne $ExpectedRate) { throw 'ADC1 采样率不符，未触发' }
    if ($timing -notmatch 'frames=([1-9]\d*) epoch=(\d+) restarts=(\d+)') { throw '采样未运行' }
    $epoch = $Matches[2]
    $restart = $Matches[3]
    $start = $timing
    $idle = $null
    if ($Boost) {
        $initialEpoch = [long]$epoch
        $initialRestarts = [long]$restart
        if ($timing -notmatch 'hclk_mhz=8 .*dma_src=0 adc_hz=125000 switches=(\d+)$') { throw '未处于 8 MHz 动态待机档' }
        $initialSwitches = [long]$Matches[1]
    }
    if ($Trigger) {
        $reply = Read-BenchLine 'record trigger'
        if ($reply -notmatch '^OK test_fault=(\d+)$') { throw '软触发未受理' }
        $expected = [uint32]$Matches[1]
        Start-Sleep -Milliseconds 550
    }
    $record = Read-BenchLine 'record'
    if ($record -notmatch '^record=(\d+) state=2 saved=7680 aux=1 skipped=\d+ tick=(\d+)$') { throw '主通道或辅助窗不完整' }
    $id = [uint32]$Matches[1]
    $tick = [uint64]$Matches[2]
    if ($Trigger -and $id -ne $expected) { throw '触发记录已被替换' }
    if ($Boost) {
        # 延后读回时由无线 OFFER 触发升频，结束时按完整切换次数核对。
        $start = $null
        if ($Trigger) {
            $start = Read-BenchLine 'timing'
            Assert-ClockStep $start 32 1
        }
        $epoch = $initialEpoch + 1
        $restart = $initialRestarts + 1
    }
}
try {
    if ($WirelessOnly) {
        # 旧台架反复上传第 1 条，新台架每轮从 SRAM 快照取得记录号和时标。
        $id = $ExpectedId
        $tick = $ExpectedTick
        $timing = $start = $idle = $null
    } else {
        . Read-BenchState
    }
    $port.ReadTimeout = 70
    $port.WriteTimeout = 800
    $port.Open()
    $link = $wire.GetConstructors()[0].Invoke([object[]]@($Client,115200,[byte]$Node,[Threading.CancellationToken]::None,$null,$log,$port,$false))
    $show = [Action[int,string]]{param($n,$msg) if ($n -eq 100) { Write-Host $msg }}
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $wave = $wire.GetMethod('Fetch').Invoke($link,@($show))
    $watch.Stop()
    if ($wave.Rate -ne $ExpectedRate -or $wave.Id -ne $id -or $wave.Tick -ne $tick -or $wave.Count -ne 7680 -or $wave.Pre -ne 2560 -or
        $wave.Samples.Length -ne 19456 -or $wave.AuxCount -ne 512 -or $wave.AuxPre -ne 128 -or $wave.AuxRate -ne 12800 -or $wave.SlowRate -ne 1600) {
        throw '无线读回的记录身份、触发时标或采样参数不匹配'
    }
    $name = "J232_$([char](64+$Node))_$($id)_$tick"
    $dest = [string](Join-Path $path "$name.j232")
    $archive.GetMethod('Save',[Reflection.BindingFlags]'NonPublic,Static').Invoke($null,@($wave,[string]$dest))
    $copy = $archive.GetMethod('Load',[Reflection.BindingFlags]'NonPublic,Static').Invoke($null,@([string]$dest))
    if ([Convert]::ToBase64String($copy.Samples) -ne [Convert]::ToBase64String($wave.Samples)) { throw '文件回读不一致' }
    $wave.Export((Join-Path $path "$name.csv"))
    [IO.File]::WriteAllBytes((Join-Path $path 'payload.bin'),$wave.Samples)
    $end = $continuous = $null
    if (!$WirelessOnly) {
        $end = Read-BenchLine 'timing'
        $continuous = $end -match "epoch=$epoch restarts=$restart "
    }
    $tr.GetMethod('Stop',[Reflection.BindingFlags]'NonPublic,Instance').Invoke($log,@())
    $rows = Import-Csv -LiteralPath (Join-Path $path 'traffic.csv')
    $reads = @($rows | Where-Object { $_.方向 -eq 'TX' -and $_.指令及字段 -like 'READ *' }).Count
    $closed = @($rows | Where-Object { $_.方向 -eq 'RX' -and $_.指令及字段 -like 'CLOSE *应答*' }).Count -gt 0
    if ($Boost) {
        Start-Sleep -Milliseconds 1800
        $idle = Read-BenchLine 'timing'
    }
    $report = [ordered]@{Node=$Node; Id=$id; Tick=$tick; TestTrigger=$Trigger.IsPresent; Rate=$wave.Rate
        Bytes=$wave.Samples.Length; Blocks=152; ReadRequests=$reads; CloseReply=$closed; DurationMs=$watch.ElapsedMilliseconds
        Continuous=$continuous; Before=$timing; UploadStart=$start; After=$end; Idle=$idle; File=$dest}
    $report | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $path 'result.json') -Encoding utf8
    "id=$id hz=$($wave.Rate) bytes=$($wave.Samples.Length) read=$reads close=$closed ms=$($watch.ElapsedMilliseconds)"
    if ($Boost) {
        Assert-ClockStep $end 32 1
        Assert-ClockStep $idle 8 2
    }
    if (!$WirelessOnly -and !$continuous) { throw '传输期间采样纪元改变' }
    if ($wave.ConfirmWarning) { throw $wave.ConfirmWarning }
    if (!$closed) { throw '录波已保存，未观察到关闭应答' }
} finally {
    try {
        if ($port.IsOpen) {
            $port.Write('+++')
            Start-Sleep -Milliseconds 180
            $port.Write("AT+MODE?"+[char]13)
            Start-Sleep -Milliseconds 300
            if ($port.ReadExisting() -notmatch 'MODE:CMD') { Write-Warning '未确认 Client 已回到命令模式' }
        }
    } finally {
        $port.Dispose()
        $debug.Dispose()
        $log.Dispose()
    }
}
