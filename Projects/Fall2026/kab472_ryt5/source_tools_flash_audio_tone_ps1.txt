# Connect only the ground station; builds and loads the standalone DAC test.
$ErrorActionPreference = 'Stop'
$projectDir = Split-Path $PSScriptRoot -Parent
& (Join-Path $PSScriptRoot 'build_audio_tone.ps1')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$picotoolExe = Join-Path $env:USERPROFILE '.pico-sdk/picotool/2.3.1/picotool/picotool.exe'
& $picotoolExe load (Join-Path $projectDir 'build_audio_tone/AUDIO_800HZ.uf2') -fx
if ($LASTEXITCODE -ne 0) {
    Write-Host 'If the device was not found, reconnect the ground station while holding BOOTSEL, then rerun this command.'
    exit $LASTEXITCODE
}
Write-Host 'Ground station is running the continuous 800 Hz tone. Restore SPORTS_GROUND.uf2 to return to the game.'
