$ErrorActionPreference='Stop'
& (Join-Path $PSScriptRoot 'build.ps1')
Push-Location (Join-Path $PSScriptRoot '../..')
try{
    $out=(Resolve-Path 'build/FaultViewer').Path
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -DACQ_OTA=1 -DACQ_ADC_RATE_HZ=1000000 -DOTA_TEST -Icommon/protocol -Icommon/wireless -Iwireless/client -Iwireless/server -Imcu/common/app -Imcu/common/protocol -Imcu/HC32F460/port -Imcu/common/middleware -Imcu/common tools/FaultViewer/bridge.c mcu/common/app/transfer.c mcu/HC32F460/port/update.c mcu/HC32F460/port/rescue.c mcu/HC32F460/port/settings.c mcu/common/protocol/business_frame.c common/protocol/h21e_wire.c common/wireless/h21e_link.c wireless/server/server.c wireless/client/client.c wireless/client/hd21e_client.c wireless/client/hd21e_pps.c -o "$out\bridge.exe"
    if($LASTEXITCODE){throw 'Bridge build failed'}
    $argsList=@('--test',"$out\bridge.exe")
    $app='mcu/HC32F460/MDK-ARM/output/OTA_App/OTA_App.bin'
    if(Test-Path -LiteralPath $app){$argsList+=(Resolve-Path $app).Path}else{throw 'Build OTA_App with build-ota.ps1 first'}
    $proc=Start-Process -FilePath "$out\J232Viewer.exe" -ArgumentList $argsList -WindowStyle Hidden -Wait -PassThru
    if($proc.ExitCode){if(Test-Path "$out\test-error.log"){Get-Content -LiteralPath "$out\test-error.log"};throw "Viewer integration test failed $($proc.ExitCode)"}
    Write-Output 'Boot UART rescue, SWDT trial policy, resume, A/B/C identity, interrupted writes, OTA retention, PM9817D replay, energy, reports, parameters, flash recovery, dual rates, monitor, 10000 post-OTA echoes, cancellation, percentiles, history, cursors, FFT, serial log, SLE echo, waveform, OTA and rollback tests passed'
}finally{Pop-Location}
