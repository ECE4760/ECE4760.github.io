$ErrorActionPreference = 'Stop'
$projectDir = Split-Path $PSScriptRoot -Parent
$cmakeExe = Join-Path $env:USERPROFILE '.pico-sdk/cmake/v4.3.4/bin/cmake.exe'
$ninjaExe = Join-Path $env:USERPROFILE '.pico-sdk/ninja/v1.13.2/ninja.exe'
$env:PICO_SDK_PATH = Join-Path $env:USERPROFILE '.pico-sdk/sdk/2.3.1'
$env:PICO_TOOLCHAIN_PATH = Join-Path $env:USERPROFILE '.pico-sdk/toolchain/15_2_Rel1'
$env:picotool_DIR = Join-Path $env:USERPROFILE '.pico-sdk/picotool/2.3.1/picotool'
& $cmakeExe -S (Join-Path $PSScriptRoot 'audio_tone') -B (Join-Path $projectDir 'build_audio_tone') -G Ninja -DPICO_BOARD=pico_w "-DCMAKE_MAKE_PROGRAM=$ninjaExe"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $ninjaExe -C (Join-Path $projectDir 'build_audio_tone') AUDIO_800HZ
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host 'Flash build_audio_tone/AUDIO_800HZ.uf2 to the ground station only.'
