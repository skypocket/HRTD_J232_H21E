$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$out = Join-Path $PSScriptRoot '../build/test_acq.exe'
New-Item -ItemType Directory -Force -Path (Split-Path $out) | Out-Null
Push-Location (Join-Path $PSScriptRoot '..')
try {
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I app -I bsp -I protocol -I middleware -I device tests/test_acq.c tests/fakes/os_host.c app/bench_record.c app/status_led.c protocol/cmt_frame.c protocol/slot.c protocol/wired_pps.c middleware/message_queue.c middleware/pool.c -o $out
    if ($LASTEXITCODE) { throw 'Host test compilation failed' }
    & $out
    if ($LASTEXITCODE) { throw 'Host acquisition tests failed' }
    $authOut = Join-Path $PSScriptRoot '../build/test_auth.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I protocol -I third_party/mbedtls/include tests/test_auth.c protocol/auth.c protocol/auth_mbedtls.c third_party/mbedtls/library/sha256.c third_party/mbedtls/library/platform_util.c -lbcrypt -o $authOut
    if ($LASTEXITCODE) { throw 'Host authentication test compilation failed' }
    & $authOut
    if ($LASTEXITCODE) { throw 'Host authentication tests failed' }
    $linkOut = Join-Path $PSScriptRoot '../build/test_mcu_h21e.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I tests/fakes -I app -I bsp -I device -I ../HRTD_J232_Common tests/test_mcu_h21e.c app/mcu_h21e.c ../HRTD_J232_Common/h21e_wire.c -o $linkOut
    if ($LASTEXITCODE) { throw 'Host MCU H21E link test compilation failed' }
    & $linkOut
    if ($LASTEXITCODE) { throw 'Host MCU H21E link tests failed' }
    $radioOut = Join-Path $PSScriptRoot '../build/test_radio.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I device -I bsp -I bsp/drivers -I middleware -I tests/fakes tests/test_radio.c tests/fakes/os_host.c tests/fakes/cmt_bus_fake.c device/status.c device/radio.c middleware/radio_io.c middleware/message_queue.c middleware/pool.c bsp/drivers/cmt2300a.c -o $radioOut
    if ($LASTEXITCODE) { throw 'Host radio tests compilation failed' }
    & $radioOut
    if ($LASTEXITCODE) { throw 'Host radio tests failed' }
    $shellOut = Join-Path $PSScriptRoot '../build/test_shell.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I debug -I device -I ../HRTD_J232_Common tests/test_shell.c debug/debug_shell.c -o $shellOut
    if ($LASTEXITCODE) { throw 'Host shell test compilation failed' }
    & $shellOut
    if ($LASTEXITCODE) { throw 'Host shell tests failed' }
    $deviceOut = Join-Path $PSScriptRoot '../build/test_hd21e_device.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I device -I bsp -I bsp/drivers -I ../HRTD_J232_Common tests/test_hd21e_device.c device/status.c device/radio.c bsp/drivers/hd21e.c ../HRTD_J232_Common/h21e_wire.c -o $deviceOut
    if ($LASTEXITCODE) { throw 'Host H21E device test compilation failed' }
    & $deviceOut
    if ($LASTEXITCODE) { throw 'Host H21E device tests failed' }
    $ledgerOut = Join-Path $PSScriptRoot '../build/test_priv_ledger.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I protocol -I device tests/test_priv_ledger.c protocol/priv_ledger.c protocol/auth.c -o $ledgerOut
    if ($LASTEXITCODE) { throw 'Host private ledger test compilation failed' }
    & $ledgerOut
    if ($LASTEXITCODE) { throw 'Host private ledger tests failed' }
    $storeOut = Join-Path $PSScriptRoot '../build/test_store.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I middleware -I device tests/test_store.c middleware/store.c middleware/flash_map.c -o $storeOut
    if ($LASTEXITCODE) { throw 'Host store test compilation failed' }
    & $storeOut
    if ($LASTEXITCODE) { throw 'Host store tests failed' }
    $paramsOut = Join-Path $PSScriptRoot '../build/test_params.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I middleware -I device tests/test_params.c middleware/params.c middleware/store.c middleware/flash_map.c -o $paramsOut
    if ($LASTEXITCODE) { throw 'Host params test compilation failed' }
    & $paramsOut
    if ($LASTEXITCODE) { throw 'Host params tests failed' }
    $businessOut = Join-Path $PSScriptRoot '../build/test_acq_business.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I . -I app -I protocol -I middleware -I device -I ../HRTD_J232_Common tests/test_acq_business.c app/acq_business.c protocol/priv_ledger.c protocol/auth.c -o $businessOut
    if ($LASTEXITCODE) { throw 'Host business test compilation failed' }
    & $businessOut
    if ($LASTEXITCODE) { throw 'Host business tests failed' }
    Write-Output 'F407 acquisition tests passed'
}
finally {
    Pop-Location
}
