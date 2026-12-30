# 从现有 Debug 工程派生引导器和偏移应用。只编译，不下载。
param([string]$KeilRoot='C:\Keil_v5')
$ErrorActionPreference='Stop'
$dir=Join-Path $PSScriptRoot 'MDK-ARM'
$project=Join-Path $dir 'GeneratedOTA.uvprojx'
[xml]$xml=Get-Content -Raw -Encoding UTF8 -LiteralPath (Join-Path $dir 'ACQ_HC32F460.uvprojx')
$targets=$xml.Project.Targets
$base=$targets.Target[0]
foreach($target in @($targets.Target)){[void]$targets.RemoveChild($target)}
foreach($name in 'OTA_Boot','OTA_App'){
    $target=$base.CloneNode($true)
    $target.TargetName=$name
    $common=$target.TargetOption.TargetCommonOption
    $common.OutputName=$name
    $common.OutputDirectory=".\output\$name\"
    $common.ListingPath=$common.OutputDirectory
    $arm=$target.TargetOption.TargetArmAds
    $arm.LDads.ScatterFile=$name.ToLowerInvariant()+'.sct'
    $cc=$arm.Cads.VariousControls
    $cc.Define+=',ACQ_OTA=1'
    if($name -eq 'OTA_Boot'){
        $cc.Define = $cc.Define -replace ',ACQ_(FLASH_CACHE|IDLE_WFI|DMA_FAST_RAM)=1\b',''
        $cc.Define+=',ACQ_BOOT=1'
        $entry=$target.SelectSingleNode("Groups/Group/Files/File[FileName='entry.c']")
        $rescue=$entry.CloneNode($true)
        $rescue.FileName='rescue.c'
        $rescue.FilePath='..\port\rescue.c'
        [void]$entry.ParentNode.AppendChild($rescue)
        foreach($file in @($target.SelectNodes('Groups/Group/Files/File'))){
            if($file.FileName -notin 'entry.c','update.c','rescue.c','h21e_wire.c','hc32_ll_clk.c','hc32_ll_usart.c','hc32_ll_gpio.c','hc32_ll_fcg.c','startup_hc32f460keta.s','system_hc32f460keta.c','hc32_ll_efm.c','hc32_ll.c','hc32_ll_utility.c'){
                [void]$file.ParentNode.RemoveChild($file)
            }
        }
    }else{
        $cc.Define+=',VECT_TAB_OFFSET=0x8000'
    }
    [void]$targets.AppendChild($target)
}
[IO.File]::WriteAllText($project,$xml.OuterXml,[Text.UTF8Encoding]::new($false))
foreach($name in 'OTA_Boot','OTA_App'){
    $out=Join-Path $dir "output\$name"
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    $log=Join-Path $out 'rebuild.log'
    if(Test-Path -LiteralPath $log){Clear-Content -LiteralPath $log}
    $proc=Start-Process -FilePath (Join-Path $KeilRoot 'UV4\UV4.exe') -WorkingDirectory $dir -ArgumentList @('-r',"`"$project`"",'-t',$name,'-o',"`"$log`"") -WindowStyle Hidden -PassThru -Wait
    if(!(Test-Path -LiteralPath $log)){throw "Keil $name exited with code $($proc.ExitCode) before logging"}
    Get-Content $log | Select-String 'error|warning|Program Size'
    if($proc.ExitCode -notin 0,1 -or !(Select-String -LiteralPath $log -SimpleMatch "0 Error(s)" -Quiet)){throw "$name build failed"}
    $bin=Join-Path $out "$name.bin"
    & (Join-Path $KeilRoot 'ARM\ARMCLANG\bin\fromelf.exe') --bincombined --bincombined_padding=1,0xff --output $bin "$out\$name.axf"
    if($LASTEXITCODE){throw "fromelf failed for $name"}
    if($name -eq 'OTA_Boot'){
        $bytes=[IO.File]::ReadAllBytes($bin)
        if($bytes.Length -gt 32768 -or [BitConverter]::ToUInt32($bytes,1024) -ne 4294962958L){throw 'Invalid Boot size or SWDT ICG'}
    }
    if($name -eq 'OTA_App'){
        $bytes=[IO.File]::ReadAllBytes($bin)
        if($bytes.Length -gt 131072 -or [BitConverter]::ToUInt32($bytes,1024) -ne 0x4a324634 -or [BitConverter]::ToUInt32($bytes,1028) -ne 0x8000 -or [BitConverter]::ToUInt32($bytes,1032) -ne 0x4a423037){throw 'Invalid app layout'}
        if($bytes.Length%4){
            $pad=4-($bytes.Length%4)
            [IO.File]::WriteAllBytes($bin,[byte[]]($bytes+(@(255)*$pad)))
        }
    }
    Get-Item -LiteralPath $bin | Select-Object FullName,Length
}

# 首装包保留两个地址段和 Boot 入口，每条数据记录的校验和不变。
$boot=Get-Content -LiteralPath (Join-Path $dir 'output/OTA_Boot/OTA_Boot.hex')
$app=Get-Content -LiteralPath (Join-Path $dir 'output/OTA_App/OTA_App.hex')
if($boot[0] -ne ':020000040000FA' -or $app[0] -ne ':020000040000FA' -or
   $boot[1] -notmatch '^:10000000' -or $app[1] -notmatch '^:10800000'){
    throw 'Unexpected load addresses in HEX files'
}
$rows=@($boot | Where-Object { $_.Substring(7,2) -in '00','04' })
$rows+=@($app | Where-Object { $_.Substring(7,2) -in '00','04' })
$rows+=@($boot | Where-Object { $_.Substring(7,2) -eq '05' })
$rows+=':00000001FF'
[IO.File]::WriteAllLines((Join-Path $dir 'output/OTA_Factory.hex'),[string[]]$rows,[Text.Encoding]::ASCII)
