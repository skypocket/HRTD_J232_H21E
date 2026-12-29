$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$out = Join-Path $PSScriptRoot '../../../build/test_hd21e_client.exe'
New-Item -ItemType Directory -Force -Path (Split-Path $out) | Out-Null
Push-Location (Join-Path $PSScriptRoot '..')
try {
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I ../../common/protocol -I ../../common/wireless tests/test_hd21e_client.c hd21e_client.c hd21e_pps.c client.c ../../common/protocol/h21e_wire.c ../../common/wireless/h21e_link.c -o $out
    if ($LASTEXITCODE) { throw 'Host HD-21E Client test compilation failed' }
    & $out
    if ($LASTEXITCODE) { throw 'Host HD-21E Client tests failed' }
    $ppsOut = Join-Path $PSScriptRoot '../../../build/test_hd21e_pps.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I ../../common/protocol -I ../../common/wireless tests/test_hd21e_pps.c hd21e_pps.c -o $ppsOut
    if ($LASTEXITCODE) { throw 'Host HD-21E PPS test compilation failed' }
    & $ppsOut
    if ($LASTEXITCODE) { throw 'Host HD-21E PPS tests failed' }
    Write-Output 'H21E Client tests passed'
}
finally {
    Pop-Location
}
