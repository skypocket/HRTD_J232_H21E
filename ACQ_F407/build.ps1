param(
    [string]$Keil = 'C:\Keil_v5',
    [switch]$Rebuild
)

$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'configure-keil.ps1')
$output = Join-Path $PSScriptRoot 'build'
New-Item -Path $output -ItemType Directory -Force | Out-Null
$project = Join-Path $PSScriptRoot 'MDK-ARM\ACQ_F407_MX.uvprojx'
$log = Join-Path $output 'keil-hal-build.log'
$started = Get-Date
$operation = if ($Rebuild) { '-r' } else { '-b' }
$arguments = @($operation, ('"' + $project + '"'), '-o', ('"' + $log + '"'))
$process = Start-Process -FilePath (Join-Path $Keil 'UV4\UV4.exe') -ArgumentList $arguments -WorkingDirectory (Split-Path $project) -WindowStyle Hidden -Wait -PassThru
if ((Test-Path -LiteralPath $log) -and (Get-Item -LiteralPath $log).LastWriteTime -ge $started) {
    Get-Content -LiteralPath $log
} else {
    throw "Keil did not write a new log (exit code $($process.ExitCode))"
}
if ($process.ExitCode) {
    exit $process.ExitCode
}
