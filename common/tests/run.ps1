$ErrorActionPreference = "Stop"
$PSNativeCommandUseErrorActionPreference = $true
$out = Join-Path $PSScriptRoot "build"
New-Item -ItemType Directory -Force -Path $out | Out-Null

Push-Location (Join-Path $PSScriptRoot "../..")
try {
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I common/protocol -I common/wireless -I wireless/client -I wireless/server common/tests/test_transport.c common/protocol/h21e_wire.c common/wireless/h21e_link.c wireless/client/client.c wireless/server/server.c -o "$out/test_transport.exe"
    if ($LASTEXITCODE) { throw "Host test compilation failed" }
    & "$out/test_transport.exe"
    if ($LASTEXITCODE) { throw "Host transport tests failed" }
    Write-Output "H21E transport tests passed"

    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I common/protocol common/tests/test_raw_wire.c common/protocol/h21e_wire.c -o "$out/test_raw_wire.exe"
    if ($LASTEXITCODE) { throw "Raw-wire host test compilation failed" }
    & "$out/test_raw_wire.exe"
    if ($LASTEXITCODE) { throw "Raw-wire host tests failed" }
    Write-Output "H21E raw-wire tests passed"
}
finally {
    Pop-Location
}
