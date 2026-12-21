# SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
# Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE): the packaging steps follow sdk/Build.ps1 in M-VAVE's SMK-37 Open.
# Modified for this project in 2026. See THIRD_PARTY_NOTICES.md.
#
# Packages an ELF built for the SMK-37 into an M-Flasher .fwsc package. It never runs a JieLi vendor program.
# The packer is M-VAVE's MIT-licensed Package.cs (third_party\smk37_open\sdk), loaded the same way their Build.ps1 loads it.
# Usage: pwsh -NoProfile -File tools\package-fw.ps1 [-Selftest | -Raw] [-Ble] [-Elite] [-Elf <sdk.elf>] [-Output <file.fwsc>] [-Product 'SMK-37 Pro_8999001']
# Without -Elf it packages fw\build-scan\sdk.elf (fw\build-selftest with -Selftest, fw\build-scan-raw with -Raw, and
# "-ble" on the end of the directory with -Ble). -Elite takes "-elite" on the end as well and, unless -Product is
# given, names the package for the SMK-37 Elite ('SMK-37 Elite_8999001'), which M-Flasher checks against the unit.
param(
    [switch]$Selftest,
    [switch]$Raw,
    [switch]$Ble,
    [switch]$Elite,
    [string]$Elf,
    [string]$Output,
    [string]$Product = 'SMK-37 Pro_8999001',
    [int]$UserBytes = 536576
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$variant = if ($Selftest) { 'selftest' } elseif ($Raw) { 'scan-raw' } else { 'scan' }
if ($Ble) { $variant += '-ble' }
if ($Elite) {
    $variant += '-elite'
    if (-not $PSBoundParameters.ContainsKey('Product')) { $Product = 'SMK-37 Elite_8999001' }
}
if (-not $Elf) { $Elf = Join-Path $root "fw\build-$variant\sdk.elf" }
if (-not $Output) { $Output = Join-Path $root "fw\build-$variant\generated\SMK37_MIDI2_$($variant.ToUpper().Replace('-', '_')).fwsc" }
$Elf = (Resolve-Path -LiteralPath $Elf).Path
$Output = [IO.Path]::GetFullPath($Output)

$sdk = Join-Path $root 'third_party\smk37_open\sdk'
$objcopy = Join-Path $root 'toolchain\jl-extract\C\JL\pi32\bin\llvm-objcopy.exe'
foreach ($p in @($objcopy, (Join-Path $sdk 'Package.cs'), (Join-Path $sdk 'tools\pack\ota.bin'))) {
    if (-not (Test-Path -LiteralPath $p)) { throw "Missing $p" }
}

$bytes = [IO.File]::ReadAllBytes($Elf)
if ([BitConverter]::ToUInt32($bytes, 24) -ne 0x02000120) { throw 'The ELF entry point is not 0x02000120.' }

$work = Join-Path ([IO.Path]::GetTempPath()) ('smk37pkg-' + [Guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($work) | Out-Null
try {
    $image = New-Object IO.MemoryStream
    $sizes = [ordered]@{}
    foreach ($section in 'text', 'data', 'ram0_data', 'cache_ram_data') {
        $part = Join-Path $work "$section.bin"
        & $objcopy -O binary -j ".$section" $Elf $part
        if ($LASTEXITCODE -ne 0) { throw "llvm-objcopy failed for .$section" }
        $b = [IO.File]::ReadAllBytes($part)
        $image.Write($b, 0, $b.Length)
        $sizes[$section] = $b.Length
    }
    [IO.Directory]::CreateDirectory((Split-Path -Parent $Output)) | Out-Null
    Add-Type -Path (Join-Path $sdk 'Package.cs')
    $layout = [FM1.Package]::Create($image.ToArray(), (Join-Path $sdk 'tools\pack'), $Output, $UserBytes, $Product)
    $image.Dispose()
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}

$hash = (Get-FileHash -LiteralPath $Output -Algorithm SHA256).Hash
"Sections: " + (($sizes.GetEnumerator() | ForEach-Object { "$($_.Key)=$($_.Value)" }) -join ' ')
"Package: $Output ($((Get-Item -LiteralPath $Output).Length) bytes)"
"SHA-256: $hash"
"Image $($layout.FLASH_BIN_SIZE) bytes, VM $($layout.VM_REAL_SIZE) bytes, user $($layout.user_bytes) bytes"
