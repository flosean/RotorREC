param([ValidateSet('all', 'betaflight', 'dji', 'gopro', 'management')] [string]$Suite = 'all')

$ErrorActionPreference = 'Stop'
$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$install = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$install) { throw 'MSVC C build tools are required for native tests.' }
$vcvars = Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'

function New-RotorRecTestCommand([string]$Name, [string]$Options) {
    'cl /nologo /std:c11 /W4 /WX /Fe:{0}_test.exe {1} ../tests/{0}_test.c && .\{0}_test.exe' -f $Name, $Options
}

$all = $Suite -eq 'all'
$common = '/D_CRT_SECURE_NO_WARNINGS /I../main'
$control = "$common ../main/betaflight/bf_control.c ../main/management/settings.c"
$commands = @(
    if ($all -or $Suite -eq 'betaflight') {
        $feedback = "$control ../main/ui/status_indicator.c"
        New-RotorRecTestCommand betaflight "$feedback ../main/betaflight/msp_v2.c ../main/betaflight/osd_messages.c"
        New-RotorRecTestCommand uart_direction "$control /I../tests ../main/betaflight/msp_v2.c ../main/betaflight/osd_messages.c ../main/management/protocol.c"
        New-RotorRecTestCommand dashboard "$common /I../main/camera /I../tests/ui"
        New-RotorRecTestCommand recording_feedback "$feedback ../main/camera/recording_feedback.c"
        New-RotorRecTestCommand recording_automation $control
        New-RotorRecTestCommand camera_telemetry "$feedback ../main/camera/camera_telemetry.c"
    }
    if ($all -or $Suite -eq 'gopro') {
        New-RotorRecTestCommand gopro "$control ../main/camera/gopro/gopro_protocol.c"
    }
    if ($all -or $Suite -eq 'dji') {
        $sdk = '../components/dji_camera_sdk'
        $dji = "/utf-8 /I../tests /I$sdk/protocol /I$sdk/logic"
        $duml = '../main/camera/dji/dji_duml.c'
        New-RotorRecTestCommand dji_rs_sdk "$common /I../main/camera $dji"
        New-RotorRecTestCommand dji_duml "/utf-8 /I../main $duml"
        New-RotorRecTestCommand dji_scan '/utf-8'
        New-RotorRecTestCommand dji_wake '/utf-8 /experimental:c11atomics'
        New-RotorRecTestCommand camera_picker '/utf-8'
        New-RotorRecTestCommand dji_action2 "$common /utf-8 /experimental:c11atomics /I../main/camera /I../tests /I$sdk/logic $duml ../main/camera/dji/dji_action2_status.c"
        New-RotorRecTestCommand dji_nano "$common /utf-8 /I$sdk/ble /I../main/camera /I../tests /I$sdk/logic $duml"
        New-RotorRecTestCommand dji_connect "$dji /experimental:c11atomics"
        New-RotorRecTestCommand dji_wire "$dji /experimental:c11atomics /I$sdk/utils/crc /I$sdk/data $sdk/protocol/dji_protocol_parser.c $sdk/utils/crc/custom_crc16.c $sdk/utils/crc/custom_crc32.c"
        New-RotorRecTestCommand camera_controller "/utf-8 /experimental:c11atomics /I../main /I../tests /I$sdk/logic ../main/camera/recording_feedback.c ../main/camera/camera_telemetry.c /I$sdk/ble"
    }
    if ($all -or $Suite -eq 'management') {
        $management = "$common /I../tests"
        $protocol = "$management /experimental:c11atomics ../main/management/protocol.c"
        New-RotorRecTestCommand management "$protocol ../main/management/settings.c bcrypt.lib /I../components/dji_camera_sdk/ble"
        New-RotorRecTestCommand reset "$management ../main/management/settings.c"
        New-RotorRecTestCommand ground_wifi $protocol
        New-RotorRecTestCommand boot_button $management
    }
)

$build = Join-Path (Split-Path -Parent $PSScriptRoot) 'build-host-tests'
New-Item -ItemType Directory -Path $build -Force | Out-Null
Push-Location -LiteralPath $build
try {
    # One isolated MSVC environment. Stop on the first failed compile or test.
    $native = 'call "{0}" >nul && {1}' -f $vcvars, ($commands -join ' && ')
    & cmd.exe /d /s /c $native
    if ($LASTEXITCODE -ne 0) { throw "Native tests failed: $LASTEXITCODE" }
    if ($all -or $Suite -eq 'management') {
        & python -B ../tests/test_manager.py
        if ($LASTEXITCODE -ne 0) { throw 'Manager Python tests failed.' }
    }
} finally {
    Pop-Location
}
