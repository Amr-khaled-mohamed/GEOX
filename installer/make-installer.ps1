# Builds Release, stages a clean copy of the runtime files in dist\GEOX and compiles the
# Inno Setup installer to dist\GEOXSetup-<version>.exe.
#   powershell -File installer\make-installer.ps1
#   powershell -File installer\make-installer.ps1 -QtDir D:\dev\Qt\6.8.3\msvc2022_64 -VcpkgRoot D:\dev\vcpkg
param([string]$QtDir = 'E:\dev\Qt\6.8.3\msvc2022_64', [string]$VcpkgRoot = 'E:\dev\vcpkg')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
& (Join-Path $root 'build.ps1') -Config Release -QtDir $QtDir -VcpkgRoot $VcpkgRoot
$ErrorActionPreference = 'Continue'

$build = Join-Path $root 'build\Release'
$dist = Join-Path $root 'dist'
$stage = Join-Path $dist 'GEOX'
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $stage | Out-Null

# Runtime files only (no build intermediates).
Copy-Item (Join-Path $build 'GEOX.exe') $stage
Get-ChildItem $build -Filter *.dll | Copy-Item -Destination $stage
foreach ($dir in 'platforms', 'styles', 'imageformats', 'iconengines', 'generic', 'networkinformation', 'tls', 'share', 'plugin-examples') {
    $src = Join-Path $build $dir
    if (Test-Path $src) { Copy-Item $src (Join-Path $stage $dir) -Recurse }
}
# Licences of bundled components (Qt LGPL, GDAL MIT, Lucide ISC...).
# PostgreSQL client tools for Backup / Restore Database (pg_dump / pg_restore, PostgreSQL licence).
$pgBin = Get-ChildItem 'C:\Program Files\PostgreSQL' -Directory -ErrorAction SilentlyContinue |
    Sort-Object { [double]$_.Name } -Descending | Select-Object -First 1
if ($pgBin) {
    $pgStage = Join-Path $stage 'pg'
    New-Item -ItemType Directory -Force $pgStage | Out-Null
    # pg_dump / pg_restore and every DLL beside them (the set changes between PostgreSQL versions).
    foreach ($f in 'pg_dump.exe','pg_restore.exe') { Copy-Item (Join-Path $pgBin.FullName "bin\$f") $pgStage }
    Copy-Item (Join-Path $pgBin.FullName 'bin\*.dll') $pgStage
    Write-Host "PostgreSQL $($pgBin.Name) client tools bundled from $($pgBin.FullName)\bin"
} else { Write-Warning 'PostgreSQL not found: the installer ships without pg_dump / pg_restore.' }
New-Item -ItemType Directory -Force (Join-Path $stage 'licenses') | Out-Null
Copy-Item (Join-Path $root 'docs\licenses\THIRD_PARTY.md') (Join-Path $stage 'licenses')
Copy-Item (Join-Path $root 'resources\icons\LICENSE-lucide.txt') (Join-Path $stage 'licenses')

# Visual C++ runtime redistributable.
$vsPath = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -all -products * -property installationPath | Select-Object -First 1
$redist = Get-ChildItem (Join-Path $vsPath 'VC\Redist\MSVC') -Recurse -Filter 'vc_redist.x64.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $redist) { throw 'vc_redist.x64.exe not found: add the "C++ Redistributable Update" component (Microsoft.VisualStudio.Component.VC.Redist.14.Latest) to the Build Tools.' }
Copy-Item $redist.FullName (Join-Path $dist 'vc_redist.x64.exe')

$version = (Select-String (Join-Path $root 'CMakeLists.txt') -Pattern 'project\(GEOX VERSION ([0-9.]+)').Matches[0].Groups[1].Value
$iscc = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
& $iscc "/DAppVersion=$version" (Join-Path $PSScriptRoot 'geox.iss')
if ($LASTEXITCODE) { throw 'Inno Setup failed.' }
Write-Host "Installer: $(Join-Path $dist "GEOXSetup-$version.exe")"
