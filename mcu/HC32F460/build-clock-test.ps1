# 派生独立的台架目标，保持原工程和默认频率不变。此脚本不执行下载。
param(
    [ValidateSet(8,16,32,64)][int[]]$MHz = @(64,32,16,8),
    [ValidateSet(12800,25600,125000,250000,500000,1000000)][int]$AdcHz = 1000000,
    [string]$KeilRoot = 'C:\Keil_v5',
    [switch]$Cache,
    [switch]$Boost,
    [switch]$Idle,
    [switch]$DmaStress,
    [switch]$ReferenceWait,
    [switch]$PowerMatrix,
    [switch]$TxCompare,
    [switch]$RenewOnRead
)
$ErrorActionPreference = 'Stop'
if ($RenewOnRead -and !$TxCompare) { throw 'RenewOnRead requires -TxCompare' }
if ($TxCompare) {
    if (!$PSBoundParameters.ContainsKey('MHz')) { $MHz = @(32) }
    if ($PowerMatrix -or $Boost -or $Idle -or $Cache -or $DmaStress -or $ReferenceWait -or $AdcHz -ne 1000000 -or $MHz.Count -ne 1 -or $MHz[0] -ne 32) {
        throw 'TxCompare requires the standalone 32 MHz LowPower target at 1 MHz ADC1'
    }
    $Idle = $true
}
if (($DmaStress -or $ReferenceWait) -and (!$Idle -or $MHz.Count -ne 1 -or $MHz[0] -ne 32)) {
    throw 'DMA comparison requires -MHz 32 -Idle'
}
if ($PowerMatrix) {
    if ($Idle -or $Boost -or $Cache -or $MHz.Count -ne 1 -or $MHz[0] -notin 32,64 -or ($MHz[0] -eq 32 -and $AdcHz -ne 1000000)) {
        throw 'PowerMatrix requires -MHz 64 or -MHz 32 (1 MS/s), no other clock options'
    }
}
if ($Idle) {
    if (!$PSBoundParameters.ContainsKey('MHz')) { $MHz = @(32) }
    if ($Boost -or $AdcHz -ne 1000000 -or ($MHz | Where-Object { $_ -notin 16,32,64 })) {
        throw 'Idle requires 16/32/64 MHz, 1 MS/s and no clock switching'
    }
    $Cache = $true
}
if ($Boost) {
    if (!$PSBoundParameters.ContainsKey('MHz')) { $MHz = @(8) }
    if (!$PSBoundParameters.ContainsKey('AdcHz')) { $AdcHz = 125000 }
    if ($MHz.Count -ne 1 -or $MHz[0] -ne 8 -or $AdcHz -ne 125000) { throw 'Boost requires 8 MHz and 125 kS/s' }
    $Cache = $true
}
$dir = Join-Path $PSScriptRoot 'MDK-ARM'
$project = Join-Path $dir 'GeneratedClockTest.uvprojx'
[xml]$xml = Get-Content -Raw -Encoding UTF8 -LiteralPath (Join-Path $dir 'ACQ_HC32F460.uvprojx')
$targets = $xml.Project.Targets
$base = $targets.Target | Where-Object TargetName -eq 'ACQ_F460_Debug'
if ($TxCompare) { $base = $targets.Target | Where-Object TargetName -eq 'ACQ_F460_LowPower' }
foreach ($target in @($targets.Target)) { [void]$targets.RemoveChild($target) }
foreach ($rate in $MHz) {
    $name = "Bench_$rate"
    if ($AdcHz -ne 1000000) { $name += "_$AdcHz" }
    if ($Cache) { $name += "_Cache" }
    if ($Boost) { $name += "_Boost" }
    if ($Idle) { $name += "_Idle" }
    if ($DmaStress) { $name += "_Stress" }
    if ($ReferenceWait) { $name += "_ReferenceWait" }
    if ($PowerMatrix) { $name += "_Matrix" }
    if ($TxCompare) { $name = 'Bench_32_TxCompare' }
    if ($RenewOnRead) { $name = 'Bench_32_TxRenew' }
    $target = $base.CloneNode($true)
    $target.TargetName = $name
    $common = $target.TargetOption.TargetCommonOption
    $common.OutputName = $name
    $common.OutputDirectory = ".\output\$name\"
    $common.ListingPath = $common.OutputDirectory
    $cc = $target.TargetOption.TargetArmAds.Cads.VariousControls
    if ($cc.Define -notmatch 'ACQ_SYSCLK_MHZ=\d+' -or $cc.Define -notmatch 'ACQ_ADC_RATE_HZ=1000000') { throw 'Check Debug defines' }
    # 清除应用默认策略，避免污染独立对照档。
    $cc.Define = $cc.Define -replace ',ACQ_(FLASH_CACHE|IDLE_WFI|DMA_FAST_RAM)=1\b',''
    $cc.Define = $cc.Define -replace 'ACQ_SYSCLK_MHZ=\d+', "ACQ_SYSCLK_MHZ=$rate"
    $cc.Define = $cc.Define -replace 'ACQ_ADC_RATE_HZ=1000000', "ACQ_ADC_RATE_HZ=$AdcHz"
    if ($Cache) { $cc.Define += ",ACQ_FLASH_CACHE=1" }
    if ($Boost) { $cc.Define += ",ACQ_BENCH_BOOST=1" }
    if ($Idle) { $cc.Define += ",ACQ_IDLE_WFI=1" }
    if ($DmaStress) { $cc.Define += ",ACQ_DMA_STRESS=1" }
    if ($Idle -and $rate -eq 32 -and !$ReferenceWait) { $cc.Define += ",ACQ_DMA_FAST_RAM=1" }
    if ($PowerMatrix) { $cc.Define += ",ACQ_POWER_MATRIX=1" }
    if ($TxCompare) { $cc.Define += ",ACQ_UART_TX_COMPARE=1" }
    if ($RenewOnRead) { $cc.Define += ",ACQ_RENEW_ON_READ=1" }
    [void]$targets.AppendChild($target)
}
if (@($targets.Target).Count -ne $MHz.Count) { throw "Unexpected target count" }
[IO.File]::WriteAllText($project, $xml.OuterXml, [Text.UTF8Encoding]::new($false))
foreach ($target in $targets.Target) {
    $name = $target.TargetName
    $out = Join-Path $dir "output\$name"
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    $log = Join-Path $out 'rebuild.log'
    $p = Start-Process -FilePath (Join-Path $KeilRoot 'UV4\UV4.exe') -WorkingDirectory $dir -ArgumentList @('-r',"`"$project`"",'-t',$name,'-o',"`"$log`"") -WindowStyle Hidden -PassThru -Wait
    Get-Content $log | Select-String 'error|warning|Program Size'
    if ($p.ExitCode -or !(Test-Path "$out\$name.hex")) { throw "$name build failed" }
}
