$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$out = Join-Path $PSScriptRoot '../../../build/test_hd21e_server.exe'
New-Item -ItemType Directory -Force -Path (Split-Path $out) | Out-Null
Push-Location (Join-Path $PSScriptRoot '..')
try {
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I ../../common/protocol -I ../../common/wireless tests/test_hd21e_server.c hd21e_server.c server.c ../../common/protocol/h21e_wire.c ../../common/wireless/h21e_link.c -o $out
    if ($LASTEXITCODE) { throw 'Host HD-21E Server test compilation failed' }
    & $out
    if ($LASTEXITCODE) { throw 'Host HD-21E Server tests failed' }
    Write-Output 'H21E Server tests passed'
}
finally {
    Pop-Location
}
