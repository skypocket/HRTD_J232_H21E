$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
Push-Location (Join-Path $PSScriptRoot '../..')
try {
    $out = 'build/replay'
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    $flags = @('-std=c11', '-Wall', '-Wextra', '-Werror', '-Wpedantic', '-Wconversion',
        '-Itools/replay/fakes', '-Icommon/protocol', '-Icommon/wireless', '-Icommon/wireless/firmware',
        '-DCONFIG_HRTD_J232_UART_BAUD=115200')
    $wire = 'common/protocol/h21e_wire.c'
    $link = 'common/wireless/h21e_link.c'
    gcc @flags -Iwireless/client tools/replay/test_client_data_log.c wireless/client/client_firmware.c wireless/client/client.c wireless/client/hd21e_pps.c wireless/client/hd21e_client.c $wire $link -o "$out/test_client_data_log.exe"
    if ($LASTEXITCODE) { throw 'Client compilation failed' }
    & "$out/test_client_data_log.exe"
    if ($LASTEXITCODE) { throw 'Client mode test failed' }

    gcc @flags -DCONFIG_HRTD_J232_ROLE_SERVER=1 tools/replay/1555_irq_test.c common/wireless/firmware/h21e_fw_uart.c $wire -o "$out/1555_irq_test.exe"
    if ($LASTEXITCODE) { throw 'UART compilation failed' }
    foreach ($id in '1437','1555') {
        gcc @flags -Iwireless/server "tools/replay/${id}_replay.c" wireless/server/server.c $wire $link -o "$out/${id}_replay.exe"
        if ($LASTEXITCODE) { throw "Replay compilation failed for $id" }
    }
    foreach ($name in '1437_replay','1555_replay','1555_irq_test') {
        $inputFile = if ($name -eq '1437_replay') {'build/1437_tx.bin'} else {'build/1555_test.bin'}
        if (!(Test-Path -LiteralPath $inputFile -PathType Leaf)) {
            if ($name -eq '1555_irq_test') {
                & "$out/$name.exe" --no-capture
                if ($LASTEXITCODE) { throw 'UART DMA test failed' }
            }
            Write-Warning "Skipped capture for $name because $inputFile is missing"
            continue
        }
        & "$out/$name.exe"
        if ($LASTEXITCODE) { throw "Replay failed for $name" }
    }
}
finally {
    Pop-Location
}
