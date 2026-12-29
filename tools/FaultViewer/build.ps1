$ErrorActionPreference='Stop'
$out=Join-Path $PSScriptRoot '../../build/FaultViewer'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$out=(Resolve-Path -LiteralPath $out).Path
$cc=Join-Path $env:WINDIR 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
[xml]$project=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'J232Viewer.csproj') -Raw
$sources=foreach($entry in $project.Project.ItemGroup.Compile){if($entry.Include){Join-Path $PSScriptRoot $entry.Include}}
& $cc /nologo /codepage:65001 "/define:$($project.Project.PropertyGroup.DefineConstants)" /optimize+ /warnaserror+ /target:winexe "/out:$out\J232Viewer.exe" @sources
if($LASTEXITCODE){throw 'J232Viewer build failed'}
Get-Item -LiteralPath "$out\J232Viewer.exe" | Select-Object FullName,Length
