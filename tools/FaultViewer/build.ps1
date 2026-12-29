$ErrorActionPreference='Stop'
$out=Join-Path $PSScriptRoot '../../build/FaultViewer'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$out=(Resolve-Path -LiteralPath $out).Path
$cc=Join-Path $env:WINDIR 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
& $cc /nologo /codepage:65001 /optimize+ /warnaserror+ /target:winexe "/out:$out\J232Viewer.exe" "$PSScriptRoot\Protocol.cs" "$PSScriptRoot\Viewer.cs" "$PSScriptRoot\Diagnostics.cs" "$PSScriptRoot\ConsolePanel.cs"
if($LASTEXITCODE){throw 'J232Viewer build failed'}
Get-Item -LiteralPath "$out\J232Viewer.exe" | Select-Object FullName,Length
