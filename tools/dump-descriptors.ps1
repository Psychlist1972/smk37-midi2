# SPDX-License-Identifier: MIT
# Builds and runs tools\dump-descriptors.c with the clang that ships with Visual Studio. Output goes to the console.
# Usage: pwsh -NoProfile -File tools\dump-descriptors.ps1
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'

$root = Split-Path $PSScriptRoot -Parent
$vcvars = & (Join-Path $PSScriptRoot 'vcvars.ps1')
$build = Join-Path $root 'build'
New-Item -ItemType Directory -Force $build | Out-Null

$exe = Join-Path $build 'dump_descriptors.exe'
$command = "call `"$vcvars`" >nul && cd /d `"$root`" && clang -std=c11 -Wall -Wextra -Werror -O1 -o `"$exe`" tools\dump-descriptors.c src\core\usb_midi2_descriptors.c && `"$exe`""
cmd /c $command
exit $LASTEXITCODE
