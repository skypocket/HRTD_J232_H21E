
$ErrorActionPreference = 'Stop'

function Set-ProjectValue {
    param([System.Xml.XmlNode]$Parent, [string]$Name, [string]$Value)
    $element = $Parent.SelectSingleNode($Name)
    if (-not $element) {
        $element = $Parent.OwnerDocument.CreateElement($Name)
        [void]$Parent.AppendChild($element)
    }
    $element.InnerText = $Value
}

function Save-KeilXml {
    param([System.Xml.XmlDocument]$Document, [string]$Path)
    # CubeMX reads existing Keil XML through a text reader that rejects a leading BOM.
    $settings = [System.Xml.XmlWriterSettings]::new()
    $settings.Encoding = [System.Text.UTF8Encoding]::new($false)
    $settings.Indent = $true
    $settings.NewLineChars = "`r`n"
    $writer = [System.Xml.XmlWriter]::Create($Path, $settings)
    try {
        $Document.Save($writer)
    }
    finally {
        $writer.Dispose()
    }
}

$projectPath = Join-Path $PSScriptRoot 'MDK-ARM\ACQ_F407_MX.uvprojx'
$project = New-Object System.Xml.XmlDocument
$project.Load($projectPath)
$target = $project.SelectSingleNode('/Project/Targets/Target[TargetName="ACQ_F407_MX"]')
if (-not $target -or -not $target.SelectSingleNode('Groups/Group/Files/File[FilePath="../Core/Src/main.c"]')) {
    throw 'Generate ACQ_F407_MX with CubeMX MDK-ARM V5 before applying the application settings'
}

$toolset = $target.SelectSingleNode('ToolsetName')
$compilerField = $target.SelectSingleNode('pCCUsed')
if (-not $compilerField) {
    $compilerField = $project.CreateElement('pCCUsed')
    [void]$target.InsertAfter($compilerField, $toolset)
}
$compilerField.InnerText = '6160000::V6.16::.\ARMCLANG'
Set-ProjectValue $target 'uAC6' '1'

$option = $target.SelectSingleNode('TargetOption')
$common = $option.SelectSingleNode('TargetCommonOption')
$common.Cpu = $common.Cpu -replace 'CLOCK\(\d+\)', 'CLOCK(153600000)'
Set-ProjectValue $common 'OutputDirectory' '.\Objects\'
Set-ProjectValue $common 'OutputName' 'acq_f407'
Set-ProjectValue $common 'CreateHexFile' '1'

$cads = $option.SelectSingleNode('TargetArmAds/Cads')
Set-ProjectValue $cads 'wLevel' '1'
$controls = $cads.SelectSingleNode('VariousControls')
Set-ProjectValue $controls 'MiscControls' '-std=c11 -Wall -Wextra -Werror -DCONFIG_DEBUG_SHELL=1 -DCONFIG_TEST_WIRED_PPS=1'
$paths = @($controls.IncludePath -split ';') + @(
    '..', '../../common/app', '../bsp', '../../common', '../../common/bsp', '../../common/bsp/drivers', '../../common/bsp/os', '../../common/protocol', '../../common/middleware', '../../common/device', '../../common/debug',
    '../../../common/protocol'
)
Set-ProjectValue $controls 'IncludePath' (($paths | Where-Object { $_ -and $_ -notmatch 'third_party/mbedtls' } | Select-Object -Unique) -join ';')

$linker = $option.SelectSingleNode('TargetArmAds/LDads')
Set-ProjectValue $linker 'umfTarg' '0'
Set-ProjectValue $linker 'ScatterFile' '../bench.sct'
Set-ProjectValue ($option.SelectSingleNode('Utilities')) 'Flash2' 'BIN\CMSIS_AGDI.dll'

$appGroups = [ordered]@{
    'HRTD-J232/Application' = @('../../common/app/acq_app.c', '../../common/app/acq_business.c',
                                '../../common/app/bench_record.c', '../../common/app/status_led.c')
    'HRTD-J232/Device' = @('../../common/device/status.c', '../../common/device/radio.c')
    'HRTD-J232/BSP services' = @('../bsp/sampling.c', '../bsp/uart6_dma.c',
                               '../../common/bsp/os/os_f407.c', '../../common/bsp/hd21e_f407.c',
                               '../../common/bsp/drivers/hd21e.c')
    'HRTD-J232/Protocol' = @('../../common/protocol/slot.c', '../../common/protocol/wired_pps.c',
                           '../../common/protocol/business_frame.c',
                           '../../common/protocol/priv_ledger.c', '../../../common/protocol/h21e_wire.c')
    'HRTD-J232/Middleware' = @('../../common/middleware/message_queue.c', '../../common/middleware/pool.c',
                                '../../common/middleware/radio_io.c', '../../common/middleware/flash_map.c',
                                '../../common/middleware/store.c', '../../common/middleware/params.c')
    'HRTD-J232/Debug' = @('../../common/debug/debug_shell.c')
}
$groups = $target.SelectSingleNode('Groups')
foreach ($name in $appGroups.Keys) {
    $group = $groups.SelectSingleNode("Group[GroupName='$name']")
    if (-not $group) {
        $group = $project.CreateElement('Group')
        [void]$groups.AppendChild($group)
        Set-ProjectValue $group 'GroupName' $name
        [void]$group.AppendChild($project.CreateElement('Files'))
    }
    $files = $group.SelectSingleNode('Files')
    foreach ($source in $appGroups[$name]) {
        if (-not $files.SelectSingleNode("File[FilePath='$source']")) {
            $file = $project.CreateElement('File')
            [void]$files.AppendChild($file)
            Set-ProjectValue $file 'FileName' (Split-Path $source -Leaf)
            Set-ProjectValue $file 'FileType' '1'
            Set-ProjectValue $file 'FilePath' $source
        }
    }
}

$obsolete = @(
    '../bsp/cmt_bus.c', '../../common/protocol/cmt_frame.c', '../bsp/drivers/cmt2300a.c',
    '../../common/app/mcu_h21e.c', '../../common/protocol/auth.c', '../../common/protocol/auth_mbedtls.c',
    '../third_party/mbedtls/library/sha256.c', '../third_party/mbedtls/library/platform_util.c'
)
foreach ($group in @($groups.SelectNodes('Group'))) {
    foreach ($file in @($group.SelectNodes('Files/File'))) {
        if ($obsolete -contains $file.FilePath) {
            [void]$file.ParentNode.RemoveChild($file)
        }
    }
}

$optionPath = Join-Path $PSScriptRoot 'MDK-ARM\ACQ_F407_MX.uvoptx'
$debug = New-Object System.Xml.XmlDocument
$debug.Load($optionPath)
$userOptions = $debug.SelectSingleNode('/ProjectOpt/Target[TargetName="ACQ_F407_MX"]/TargetOption')
Set-ProjectValue ($userOptions.SelectSingleNode('DebugOpt')) 'pMon' 'BIN\CMSIS_AGDI.dll'
$registry = $userOptions.SelectSingleNode('TargetDriverDllRegistry')
$dap = $registry.SelectSingleNode('SetRegEntry[Key="CMSIS_AGDI"]')
if (-not $dap) {
    $dap = $debug.CreateElement('SetRegEntry')
    [void]$registry.AppendChild($dap)
    Set-ProjectValue $dap 'Number' '0'
    Set-ProjectValue $dap 'Key' 'CMSIS_AGDI'
    Set-ProjectValue $dap 'Name' '-X"" -U -O206 -S8 -C0 -P00000000 -N00("ARM CoreSight SW-DP") -D00(2BA01477) -L00(0) -TO65554 -TC10000000 -TT10000000 -TP20 -TDS8007 -TDT0 -TDC1F -TIEFFFFFFFF -TIP8 -FO15 -FD20000000 -FC1000 -FN1 -FF0STM32F4xx_1024.FLM -FS08000000 -FL0100000 -FP0($$Device:STM32F407VGTx$CMSIS\Flash\STM32F4xx_1024.FLM)'
}

Save-KeilXml $project $projectPath
Save-KeilXml $debug $optionPath
