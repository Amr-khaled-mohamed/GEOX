# Cartova build script (Windows, MSVC 2022 + Ninja + Qt 6.8 LTS).
#   .\build.ps1            -> configure + build Release
#   .\build.ps1 -Run       -> build, then start the app
#   .\build.ps1 -Config Debug
param(
    [ValidateSet('Debug', 'Release', 'RelWithDebInfo')] [string]$Config = 'Release',
    [string]$QtDir = 'E:\dev\Qt\6.8.3\msvc2022_64',
    [string]$VcpkgRoot = 'E:\dev\vcpkg',
    [switch]$Run
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$buildDir = Join-Path $root "build\$Config"

# Load the MSVC x64 developer environment into this PowerShell session.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw 'Visual Studio Build Tools not found (vswhere.exe missing).' }
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    # vswhere hides instances whose installation is still in progress; fall back to any instance with vcvars64.
    $vsPath = & $vswhere -all -products * -property installationPath |
        Where-Object { Test-Path (Join-Path $_ 'VC\Auxiliary\Build\vcvars64.bat') } | Select-Object -First 1
}
if (-not $vsPath) { throw 'MSVC C++ x64 tools are not installed.' }
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
cmd /c "`"$vcvars`" >nul 2>nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
}

# Tools installed by winget may not be on PATH in older shells.
foreach ($p in "$env:ProgramFiles\CMake\bin", "$env:LOCALAPPDATA\Microsoft\WinGet\Links") {
    if ((Test-Path $p) -and ($env:PATH -notlike "*$p*")) { $env:PATH = "$p;$env:PATH" }
}

# Native tools print warnings on stderr; rely on exit codes instead of PowerShell error records.
$ErrorActionPreference = 'Continue'
cmake -S $root -B $buildDir -G Ninja "-DCMAKE_BUILD_TYPE=$Config" "-DCMAKE_PREFIX_PATH=$QtDir" `
    "-DCMAKE_TOOLCHAIN_FILE=$VcpkgRoot\scripts\buildsystems\vcpkg.cmake" `
    "-DVCPKG_TARGET_TRIPLET=x64-windows-release" `
    "-DVCPKG_INSTALLED_DIR=$root\vcpkg_installed" `
    "-DVCPKG_MANIFEST_INSTALL=OFF"
if ($LASTEXITCODE) { throw 'CMake configure failed.' }
cmake --build $buildDir
if ($LASTEXITCODE) { throw 'Build failed.' }

# Copy the Qt runtime next to the executable so it runs outside this shell.
$exe = Join-Path $buildDir 'GEOX.exe'
& (Join-Path $QtDir 'bin\windeployqt.exe') --no-translations --no-system-d3d-compiler --no-opengl-sw $exe | Out-Null

Write-Host "Built: $exe"
if ($Run) { Start-Process $exe }
