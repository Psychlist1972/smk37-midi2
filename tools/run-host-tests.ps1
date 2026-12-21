# SPDX-License-Identifier: MIT
# Builds and runs the host tests for the portable core with the clang that ships with Visual Studio.
# Usage: pwsh -NoProfile -File tools\run-host-tests.ps1 [-Sanitize]
param([switch]$Sanitize)

$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'

$root = Split-Path $PSScriptRoot -Parent
$vcvars = & (Join-Path $PSScriptRoot 'vcvars.ps1')
$build = Join-Path $root 'build'
New-Item -ItemType Directory -Force $build | Out-Null

$sources = @('test\core_tests.c') + (Get-ChildItem (Join-Path $root 'src\core') -Filter *.c | ForEach-Object { 'src\core\' + $_.Name })
$flags = '-std=c11 -Wall -Wextra -Werror -Wconversion -Wno-sign-conversion -Wno-unused-function -O1 -g'
if ($Sanitize) { $flags += ' -fsanitize=undefined' }

$exe = Join-Path $build 'core_tests.exe'
$command = "call `"$vcvars`" >nul && cd /d `"$root`" && clang $flags -o `"$exe`" $($sources -join ' ') && `"$exe`""
cmd /c $command
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# The firmware's wheel filter on its own, for tools\wheel-replay.py to replay captures through.
$filter = Join-Path $build 'wheel-filter-host.exe'
$command = "call `"$vcvars`" >nul && cd /d `"$root`" && clang $flags -D_CRT_SECURE_NO_WARNINGS -o `"$filter`" tools\wheel-filter-host.c src\core\smk37_scan.c"
cmd /c $command
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# The firmware's pad code on its own, for tools\pad-analyze.py.
$pads = Join-Path $build 'pad-filter-host.exe'
$command = "call `"$vcvars`" >nul && cd /d `"$root`" && clang $flags -D_CRT_SECURE_NO_WARNINGS -o `"$pads`" tools\pad-filter-host.c src\core\smk37_scan.c"
cmd /c $command
exit $LASTEXITCODE
