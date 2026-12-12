param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]] $IdfArguments = @('build')
)

# Compatibility entry point for existing C3-Zero build and flash commands.
& "$PSScriptRoot/passthrough.ps1" -Board c3 -IdfArguments $IdfArguments
exit $LASTEXITCODE
