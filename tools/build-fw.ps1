# SPDX-License-Identifier: MIT
# Builds the firmware at low priority with JieLi's pi32v2 toolchain from this workspace (never the C:\JL install).
# Usage: pwsh -NoProfile -File tools\build-fw.ps1 [-Selftest | -Raw] [-Ble] [-Elite] [-Clean] [-Verbose1] [-Jobs 4]
# Without a variant switch it builds the keyboard firmware (fw\build-scan\sdk.elf). -Raw adds the wheels' raw readings
# as controllers, for tuning (fw\build-scan-raw\sdk.elf). -Selftest builds the traffic generator that only checks
# enumeration (fw\build-selftest\sdk.elf). -Ble adds Bluetooth LE MIDI to the chosen variant (fw\build-scan-ble\sdk.elf).
# -Elite names the device for the SMK-37 Elite (fw\build-scan-ble-elite\sdk.elf with -Ble).
# -Clean removes just that variant's output.
param(
    [switch]$Clean,
    [switch]$Verbose1,
    [switch]$Selftest,
    [switch]$Raw,
    [switch]$Ble,
    [switch]$Elite,
    [int]$Jobs = 4
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$sdk = Join-Path $root 'third_party\fw-AC79_AIoT_SDK'
$tool = Join-Path $root 'toolchain\jl-extract\C\JL\pi32\bin'
$make = Join-Path $sdk 'tools\utils\make.exe'
$fw = Join-Path $root 'fw'

foreach ($p in @($make, (Join-Path $tool 'clang.exe'))) {
    if (-not (Test-Path $p)) { throw "Missing $p" }
}

$toolFwd = $tool -replace '\\', '/'
$env:PATH = "$tool;$(Join-Path $sdk 'tools\utils');$env:PATH"

$me = [System.Diagnostics.Process]::GetCurrentProcess()
$me.PriorityClass = 'BelowNormal'

$targets = @()
if ($Clean) { $targets += 'clean' }
$makeArgs = @('-C', $fw, "TOOL_DIR=$toolFwd", "-j$Jobs") + $targets
if ($Selftest) { $makeArgs += 'SELFTEST=1' }
if ($Raw) { $makeArgs += 'DEBUG_RAW=1' }
if ($Ble) { $makeArgs += 'BLE=1' }
if ($Elite) { $makeArgs += 'ELITE=1' }
if ($Verbose1) { $makeArgs += 'VERBOSE=1' }

& $make @makeArgs
exit $LASTEXITCODE
