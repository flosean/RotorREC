param(
    [ValidateSet('c3', 'c6', 'r4')][string]$Board = 'c3',
    [string[]]$IdfArguments = @('build')
)
$ErrorActionPreference = 'Stop'
if ($IdfArguments -contains 'set-target' -or $IdfArguments -contains 'fullclean') {
    throw 'Use build, flash, monitor or size; this wrapper owns the board selection.'
}
$rrRoot = Split-Path -Parent $PSScriptRoot
$rrBuild = Join-Path $rrRoot "build-passthrough-$Board"
$rrTarget = if ($Board -eq 'c6') { 'esp32c6' } else { 'esp32c3' }
$rrDefaults = @{
    c3 = 'config/sdkconfig.c3-zero.defaults'
    c6 = 'sdkconfig.defaults'
    r4 = 'config/sdkconfig.c3-mini-r4.defaults'
}[$Board]
$boardFlags = @()
if ($Board -eq 'r4') { $boardFlags += '-DROTORREC_C3_MINI_R4=ON' }
Push-Location $rrRoot
try {
    & "$PSScriptRoot/idf.ps1" -IdfArguments (@('-B', $rrBuild, "-DIDF_TARGET=$rrTarget",
        "-DSDKCONFIG=$rrBuild/sdkconfig", "-DSDKCONFIG_DEFAULTS=$rrDefaults") + $boardFlags + $IdfArguments)
    exit $LASTEXITCODE
} finally { Pop-Location }
