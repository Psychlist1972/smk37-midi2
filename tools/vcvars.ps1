# SPDX-License-Identifier: MIT
# Returns the path of vcvars64.bat for the newest Visual Studio (or Build Tools) that has Visual Studio's clang, the
# "C++ Clang Compiler for Windows" component. The host tests and tools build with it.
# Usage: $vcvars = & (Join-Path $PSScriptRoot 'vcvars.ps1')
$ErrorActionPreference = 'Stop'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) {
    throw 'Visual Studio was not found. Install Visual Studio or its Build Tools with the "C++ Clang Compiler for Windows" component.'
}

$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath
if (-not $vs) {
    throw 'Visual Studio was found, but not its clang. Add the "C++ Clang Compiler for Windows" component in the Visual Studio Installer.'
}

$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat isn't where it should be: $vcvars"
}
$vcvars
