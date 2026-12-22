$ErrorActionPreference = "Stop"
$PSNativeCommandUseErrorActionPreference = $true
$out = Join-Path $PSScriptRoot "build"
New-Item -ItemType Directory -Force -Path $out | Out-Null

Push-Location (Join-Path $PSScriptRoot "../..")
try {
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I HRTD_J232_Common -I H21E_CLIENT -I H21E_SERVER HRTD_J232_Common/tests/test_transport.c HRTD_J232_Common/h21e_wire.c HRTD_J232_Common/h21e_link.c H21E_CLIENT/client.c H21E_SERVER/server.c -o "$out/test_transport.exe"
    if ($LASTEXITCODE) { throw "Host test compilation failed" }
    & "$out/test_transport.exe"
    if ($LASTEXITCODE) { throw "Host transport tests failed" }
    Write-Output "H21E transport tests passed"

    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I HRTD_J232_Common HRTD_J232_Common/tests/test_raw_wire.c HRTD_J232_Common/h21e_wire.c -o "$out/test_raw_wire.exe"
    if ($LASTEXITCODE) { throw "Raw-wire host test compilation failed" }
    & "$out/test_raw_wire.exe"
    if ($LASTEXITCODE) { throw "Raw-wire host tests failed" }
    Write-Output "H21E raw-wire tests passed"
}
finally {
    Pop-Location
}
