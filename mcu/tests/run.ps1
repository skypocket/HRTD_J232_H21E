$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$out = Join-Path $PSScriptRoot '../../build/mcu/test_acq.exe'
New-Item -ItemType Directory -Force -Path (Split-Path $out) | Out-Null
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $txOut = Join-Path $PSScriptRoot '../../build/mcu/test_uart_tx_dma.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I HC32F460/port tests/test_uart_tx_dma.c -o $txOut
    if ($LASTEXITCODE) { throw 'USART1 TX DMA test compilation failed' }
    & $txOut
    if ($LASTEXITCODE) { throw 'USART1 TX DMA test failed' }
    $auxOut = Join-Path $PSScriptRoot '../../build/mcu/test_aux_window.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I HC32F460/port -I ../common/protocol -I common -I common/protocol tests/test_aux_window.c -o $auxOut
    if ($LASTEXITCODE) { throw 'ADC2 timing test compilation failed' }
    & $auxOut
    if ($LASTEXITCODE) { throw 'ADC2 timing test failed' }
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I ../common/protocol -I common -I common/app -I common/bsp -I STM32F407/bsp -I common/protocol -I common/middleware -I common/device tests/test_acq.c tests/fakes/os_host.c common/app/bench_record.c common/app/status_led.c common/protocol/cmt_frame.c common/protocol/slot.c common/protocol/wired_pps.c common/middleware/message_queue.c common/middleware/pool.c -o $out
    if ($LASTEXITCODE) { throw 'Host test compilation failed' }
    & $out
    if ($LASTEXITCODE) { throw 'Host acquisition tests failed' }
    foreach ($rate in 1000000, 500000, 250000, 125000) {
        $fastOut = Join-Path $PSScriptRoot "../../build/mcu/test_f460_acq_$rate.exe"
        gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I ../common/protocol -I common -I common/app -I common/bsp -DHC32F460 "-DACQ_ADC_RATE_HZ=$rate" -I HC32F460/port -I common/protocol -I common/middleware -I common/device tests/test_acq.c tests/fakes/os_host.c common/app/bench_record.c common/app/status_led.c common/protocol/cmt_frame.c common/protocol/slot.c common/protocol/wired_pps.c common/middleware/message_queue.c common/middleware/pool.c -o $fastOut
        if ($LASTEXITCODE) { throw "F460 $rate Hz compilation failed" }
        & $fastOut
        if ($LASTEXITCODE) { throw "F460 $rate Hz block capture test failed" }
    }
    $frameOut = Join-Path $PSScriptRoot '../../build/mcu/test_business_frame.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I ../common/protocol -I common/protocol tests/test_business_frame.c common/protocol/business_frame.c -o $frameOut
    if ($LASTEXITCODE) { throw 'Host business frame test compilation failed' }
    & $frameOut
    if ($LASTEXITCODE) { throw 'Host business frame tests failed' }
    $linkOut = Join-Path $PSScriptRoot '../../build/mcu/test_mcu_h21e.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I common -I tests/fakes -I common/bsp -I common/bsp/drivers -I common/device -I common/protocol -I STM32F407/bsp -I ../common/protocol tests/test_mcu_h21e.c common/bsp/hd21e_f407.c common/bsp/drivers/hd21e.c common/device/status.c common/device/radio.c ../common/protocol/h21e_wire.c -o $linkOut
    if ($LASTEXITCODE) { throw 'Host MCU H21E link test compilation failed' }
    & $linkOut
    if ($LASTEXITCODE) { throw 'Host MCU H21E link tests failed' }
    $radioOut = Join-Path $PSScriptRoot '../../build/mcu/test_radio.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I common -I common/device -I common/bsp -I STM32F407/bsp -I STM32F407/bsp/drivers -I common/middleware -I tests/fakes tests/test_radio.c tests/fakes/os_host.c tests/fakes/cmt_bus_fake.c common/device/status.c common/device/radio.c common/middleware/radio_io.c common/middleware/message_queue.c common/middleware/pool.c STM32F407/bsp/drivers/cmt2300a.c -o $radioOut
    if ($LASTEXITCODE) { throw 'Host radio tests compilation failed' }
    & $radioOut
    if ($LASTEXITCODE) { throw 'Host radio tests failed' }
    $shellOut = Join-Path $PSScriptRoot '../../build/mcu/test_shell.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I common -I common/debug -I common/device -I ../common/protocol tests/test_shell.c common/debug/debug_shell.c -o $shellOut
    if ($LASTEXITCODE) { throw 'Host shell test compilation failed' }
    & $shellOut
    if ($LASTEXITCODE) { throw 'Host shell tests failed' }
    $deviceOut = Join-Path $PSScriptRoot '../../build/mcu/test_hd21e_device.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I common -I common/device -I common/bsp -I common/bsp/drivers -I ../common/protocol tests/test_hd21e_device.c common/device/status.c common/device/radio.c common/bsp/drivers/hd21e.c ../common/protocol/h21e_wire.c -o $deviceOut
    if ($LASTEXITCODE) { throw 'Host H21E common/device test compilation failed' }
    & $deviceOut
    if ($LASTEXITCODE) { throw 'Host H21E common/device tests failed' }
    $ledgerOut = Join-Path $PSScriptRoot '../../build/mcu/test_priv_ledger.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I ../common/protocol -I common -I common/protocol -I common/device tests/test_priv_ledger.c common/protocol/priv_ledger.c common/protocol/business_frame.c -o $ledgerOut
    if ($LASTEXITCODE) { throw 'Host private ledger test compilation failed' }
    & $ledgerOut
    if ($LASTEXITCODE) { throw 'Host private ledger tests failed' }
    $storeOut = Join-Path $PSScriptRoot '../../build/mcu/test_store.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I ../common/protocol -I common -I common/middleware -I common/device tests/test_store.c common/middleware/store.c common/middleware/flash_map.c -o $storeOut
    if ($LASTEXITCODE) { throw 'Host store test compilation failed' }
    & $storeOut
    if ($LASTEXITCODE) { throw 'Host store tests failed' }
    $paramsOut = Join-Path $PSScriptRoot '../../build/mcu/test_params.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I ../common/protocol -I common -I common/middleware -I common/device tests/test_params.c common/middleware/params.c common/middleware/store.c common/middleware/flash_map.c -o $paramsOut
    if ($LASTEXITCODE) { throw 'Host params test compilation failed' }
    & $paramsOut
    if ($LASTEXITCODE) { throw 'Host params tests failed' }
    $businessOut = Join-Path $PSScriptRoot '../../build/mcu/test_acq_business.exe'
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -I common -I common/app -I common/protocol -I common/middleware -I common/device -I ../common/protocol tests/test_acq_business.c common/app/acq_business.c common/protocol/priv_ledger.c common/protocol/business_frame.c -o $businessOut
    if ($LASTEXITCODE) { throw 'Host business test compilation failed' }
    & $businessOut
    if ($LASTEXITCODE) { throw 'Host business tests failed' }
    Write-Output 'MCU acquisition tests passed'
}
finally {
    Pop-Location
}
