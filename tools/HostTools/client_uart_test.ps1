param(
    [string]$Port,
    [int]$Baud = 1000000,
    [ValidateSet('Monitor', 'Boot', 'Status', 'Start', 'Stop')]
    [string]$Action = 'Monitor',
    [int]$Seconds = 3,
    [int]$TimeDomain = 2,
    [uint32]$FirstSecond = 100,
    [uint16]$WidthUs = 10000,
    [uint32]$Token = 1,
    [switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

function Get-Crc32C([byte[]]$Data) {
    [uint32]$crc = [uint32]::MaxValue
    foreach ($value in $Data) {
        $crc = [uint32]($crc -bxor [uint32]$value)
        for ($bit = 0; $bit -lt 8; $bit++) {
            if (($crc -band 1) -ne 0) {
                $crc = [uint32](($crc -shr 1) -bxor [uint32]2197175160)
            }
            else {
                $crc = [uint32]($crc -shr 1)
            }
        }
    }
    return [uint32]($crc -bxor [uint32]::MaxValue)
}

function New-H21eRecord([byte]$Type, [uint32]$Tok, [byte[]]$Payload) {
    $raw = [System.Collections.Generic.List[byte]]::new()
    $raw.Add(1)
    $raw.Add($Type)
    $raw.AddRange([BitConverter]::GetBytes([uint32]$Tok))
    $raw.AddRange([BitConverter]::GetBytes([uint16]$Payload.Length))
    if ($Payload.Length -gt 0) { $raw.AddRange($Payload) }
    $crc = Get-Crc32C $raw.ToArray()
    $raw.AddRange([BitConverter]::GetBytes([uint32]$crc))
    return $raw.ToArray()
}

function ConvertTo-Hex([byte[]]$Data) {
    return ($Data | ForEach-Object { $_.ToString('X2') }) -join ' '
}

function Show-H21eRecord([byte[]]$Raw) {
    if ($Raw.Length -lt 12) { Write-Host "  [无效] 过短: $(ConvertTo-Hex $Raw)"; return }
    [int]$version = $Raw[0]
    [int]$type = $Raw[1]
    [uint32]$tok = [BitConverter]::ToUInt32($Raw, 2)
    [int]$length = [BitConverter]::ToUInt16($Raw, 6)
    if ($Raw.Length -ne 8 + $length + 4) {
        Write-Host "  [无效] 长度不符: $(ConvertTo-Hex $Raw)"
        return
    }
    [uint32]$given = [BitConverter]::ToUInt32($Raw, 8 + $length)
    [uint32]$computed = Get-Crc32C ([byte[]]$Raw[0..(7 + $length)])
    if ($given -ne $computed) {
        Write-Host "  [CRC 错] type=0x$($type.ToString('X2')) token=$tok len=$length"
        return
    }
    $name = switch ($type) {
        0x90 { 'DATA_RX' }
        0x91 { 'TX_RESULT' }
        0x92 { 'LINK_STATE' }
        0x93 { 'BOOT' }
        0x94 { 'RX_OVERRUN' }
        0x95 { 'PPS_INFO' }
        0x96 { 'COMPACT_RX' }
        0x97 { 'PPS_RESULT' }
        default { 'UNKNOWN' }
    }
    [byte[]]$payload = if ($length -gt 0) { [byte[]]$Raw[8..(7 + $length)] } else { [byte[]]@() }
    Write-Host ("  {0} type=0x{1:X2} token={2} len={3} payload={4}" -f $name, $type, $tok, $length, (ConvertTo-Hex ([byte[]]$payload)))
    if ($type -eq 0x93 -and $length -eq 1) {
        Write-Host ("    BOOT uart_version={0}" -f $payload[0])
    }
    elseif ($type -eq 0x95 -and $length -eq 11) {
        [int]$state = $payload[0]
        [int]$domain = [BitConverter]::ToUInt16($payload, 1)
        [uint32]$second = [BitConverter]::ToUInt32($payload, 3)
        [uint32]$count = [BitConverter]::ToUInt32($payload, 7)
        Write-Host ("    PPS state={0} domain={1} last_second={2} pulse_count={3}" -f $state, $domain, $second, $count)
    }
    elseif ($type -eq 0x97 -and $length -eq 2) {
        Write-Host ("    PPS_RESULT request=0x{0:X2} status={1}" -f $payload[0], $payload[1])
    }
    elseif ($type -eq 0x92 -and $length -eq 6) {
        [uint32]$generation = [BitConverter]::ToUInt32($payload, 2)
        Write-Host ("    LINK_STATE state={0} reason={1} generation={2}" -f $payload[0], $payload[1], $generation)
    }
    elseif ($type -eq 0x91 -and $length -eq 2) {
        Write-Host ("    TX_RESULT status={0} stage={1}" -f $payload[0], $payload[1])
    }
}

function Show-RawPending([System.Collections.Generic.List[byte]]$Pending) {
    while ($Pending.Count -ge 12) {
        if ($Pending[0] -ne 1) {
            $Pending.RemoveAt(0)
            continue
        }
        [byte[]]$raw = $Pending.ToArray()
        [int]$length = [BitConverter]::ToUInt16($raw, 6)
        if ($length -gt 268) {
            $Pending.RemoveAt(0)
            continue
        }
        $total = 8 + $length + 4
        if ($Pending.Count -lt $total) { return }
        [byte[]]$frame = [byte[]]$raw[0..($total - 1)]
        [uint32]$given = [BitConverter]::ToUInt32($frame, 8 + $length)
        [uint32]$computed = Get-Crc32C ([byte[]]$frame[0..(7 + $length)])
        if ($given -ne $computed) {
            $Pending.RemoveAt(0)
            continue
        }
        Show-H21eRecord $frame
        $Pending.RemoveRange(0, $total)
    }
}

function Test-SelfTest {
    [uint32]$crc = Get-Crc32C ([Text.Encoding]::ASCII.GetBytes('123456789'))
    if ($crc -ne [uint32]3808858755) { throw ("CRC32C 自检失败: 0x{0:X8}" -f $crc) }
    [byte[]]$raw = New-H21eRecord 0x15 1 ([byte[]]@())
    Write-Host ("CRC32C 自检通过: 0x{0:X8}" -f $crc)
    Write-Host ("PPS_STATUS 裸帧: {0}" -f (ConvertTo-Hex $raw))
    [byte[]]$boot = New-H21eRecord 0x93 0 ([byte[]]@(1))
    Show-H21eRecord $boot
    $info = [System.Collections.Generic.List[byte]]::new()
    $info.Add(2)
    $info.AddRange([BitConverter]::GetBytes([uint16]2))
    $info.AddRange([BitConverter]::GetBytes([uint32]100))
    $info.AddRange([BitConverter]::GetBytes([uint32]5))
    Show-H21eRecord (New-H21eRecord 0x95 7 $info.ToArray())
    Show-H21eRecord (New-H21eRecord 0x97 7 ([byte[]]@(0x13, 0x00)))
    $pending = [System.Collections.Generic.List[byte]]::new()
    $pending.AddRange([byte[]](New-H21eRecord 0x93 0 ([byte[]]@(1))))
    Show-RawPending $pending
    if ($pending.Count -ne 0) { throw '裸帧解析未消费完整记录' }
    Write-Host '裸帧解析自检通过'
}

if ($SelfTest) {
    Test-SelfTest
    return
}

if (-not $Port) {
    throw '请指定 -Port COMx；例如 -Port COM5 -Action Status'
}

Add-Type -AssemblyName System.IO.Ports
$serial = [System.IO.Ports.SerialPort]::new($Port, $Baud, [System.IO.Ports.Parity]::None, 8, [System.IO.Ports.StopBits]::One)
$serial.Handshake = [System.IO.Ports.Handshake]::None
$serial.DtrEnable = $false
$serial.RtsEnable = $false
$serial.ReadTimeout = 50
$serial.WriteTimeout = 1000

function Send-H21e([byte]$Type, [byte[]]$Payload) {
    $record = New-H21eRecord $Type $Token $Payload
    $wire = $record
    $serial.Write($wire, 0, $wire.Length)
    Write-Host ("TX type=0x{0:X2} token={1} raw={2}" -f $Type, $Token, (ConvertTo-Hex $record))
}

try {
    $serial.Open()
    Write-Host ("已打开 {0} @ {1} 8N1" -f $Port, $Baud)
    $pending = [System.Collections.Generic.List[byte]]::new()
    $until = (Get-Date).AddSeconds($Seconds)

    switch ($Action) {
        'Status' {
            Send-H21e 0x15 ([byte[]]@())
        }
        'Stop' {
            Send-H21e 0x14 ([byte[]]@())
        }
        'Start' {
            $payload = [System.Collections.Generic.List[byte]]::new()
            $payload.AddRange([BitConverter]::GetBytes([uint16]$TimeDomain))
            $payload.AddRange([BitConverter]::GetBytes([uint32]$FirstSecond))
            $payload.AddRange([BitConverter]::GetBytes([uint16]$WidthUs))
            Send-H21e 0x13 $payload.ToArray()
            $until = (Get-Date).AddSeconds([Math]::Max($Seconds, 4))
        }
        default {
            # Monitor/Boot 只监听，不发送
        }
    }

    while ((Get-Date) -lt $until) {
        $count = $serial.BytesToRead
        if ($count -gt 0) {
            $buffer = [byte[]]::new($count)
            $read = $serial.Read($buffer, 0, $count)
            for ($i = 0; $i -lt $read; $i++) {
                $pending.Add($buffer[$i])
            }
            Show-RawPending $pending
        }
        Start-Sleep -Milliseconds 10
    }

    if ($Action -eq 'Start') {
        # 再查一次，便于看到 ARMED → RUNNING 及脉冲计数
        Send-H21e 0x15 ([byte[]]@())
        $until2 = (Get-Date).AddSeconds(2)
        while ((Get-Date) -lt $until2) {
            $count = $serial.BytesToRead
            if ($count -gt 0) {
                $buffer = [byte[]]::new($count)
                $read = $serial.Read($buffer, 0, $count)
                for ($i = 0; $i -lt $read; $i++) {
                    $pending.Add($buffer[$i])
                }
                Show-RawPending $pending
            }
            Start-Sleep -Milliseconds 10
        }
    }
}
finally {
    if ($serial.IsOpen) { $serial.Close() }
    $serial.Dispose()
}
