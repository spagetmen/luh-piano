# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Luke Faez
# Luh Piano - Windows build script (PowerShell).
#
#   .\build.ps1                 configure + build Release, run all tests, install to your user VST3 folder
#   .\build.ps1 -Config Debug   debug build
#   .\build.ps1 -NoInstall      build and test only
#   .\build.ps1 -Sdk D:\sdk\vst3sdk
#
# Needs CMake >= 3.25 and Visual Studio 2022+ ("Desktop development with C++").

param(
    [string]$Config = "Release",
    [string]$Sdk = "",
    [string]$Generator = "",
    [string]$BuildDir = "build",
    [switch]$NoInstall,
    [switch]$NoTests
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot

# Follows symbolic links / junctions to the real folder (CMake does not treat a *file* symlink that points
# at a directory - mklink without /D - as a directory). Works in Windows PowerShell 5.1 and PowerShell 7.
function Resolve-RealPath([string]$p) {
    $item = Get-Item -LiteralPath $p -Force
    for ($i = 0; $i -lt 8 -and $item.LinkType -and $item.Target; $i++) {
        $t = @($item.Target)[0]
        if (-not [System.IO.Path]::IsPathRooted($t)) { $t = Join-Path (Split-Path $item.FullName -Parent) $t }
        $item = Get-Item -LiteralPath ([System.IO.Path]::GetFullPath($t)) -Force
    }
    return $item.FullName
}

if (-not $Sdk) {
    $candidates = @(
        $env:VST3_SDK_ROOT,
        (Join-Path $root "includes\vst3sdk"),
        (Join-Path $root "..\..\sdks\vst3sdk"),
        (Join-Path $env:USERPROFILE "dev\sdks\vst3sdk")
    ) | Where-Object { $_ -and (Test-Path (Join-Path $_ "pluginterfaces")) }
    if (-not $candidates) { throw "VST3 SDK not found. Pass -Sdk <path-to-vst3sdk> or set VST3_SDK_ROOT." }
    $Sdk = @($candidates)[0]
}
$Sdk = Resolve-RealPath $Sdk
$Sdk = $Sdk -replace '\\', '/'
Write-Host "VST3 SDK: $Sdk" -ForegroundColor Cyan

$cfgArgs = @("-S", $root, "-B", (Join-Path $root $BuildDir), "-A", "x64", "-DVST3_SDK_ROOT=$Sdk")
if ($Generator) { $cfgArgs += @("-G", $Generator) }
cmake @cfgArgs
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }

# Building the plug-in also runs Steinberg's validator on it (post-build step).
cmake --build (Join-Path $root $BuildDir) --config $Config --parallel
if ($LASTEXITCODE -ne 0) { throw "Build failed" }

$bin = Join-Path $root "$BuildDir\bin\$Config"
$bundle = Join-Path $root "$BuildDir\VST3\$Config\Luh Piano.vst3"

if (-not $NoTests) {
    Write-Host "`n== Engine / model tests" -ForegroundColor Cyan
    & (Join-Path $bin "sim_tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "sim_tests failed" }

    Write-Host "`n== Steinberg validator (extensive)" -ForegroundColor Cyan
    & (Join-Path $bin "validator.exe") -e $bundle
    if ($LASTEXITCODE -ne 0) { throw "validator failed" }

    Write-Host "`n== VST3 host smoke test (incl. editor in a hidden window)" -ForegroundColor Cyan
    & (Join-Path $bin "vst3_host_test.exe") $bundle
    if ($LASTEXITCODE -ne 0) { throw "host smoke test failed" }

    Write-Host "`n== Offline render" -ForegroundColor Cyan
    $out = Join-Path $root "$BuildDir\renders"
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    & (Join-Path $bin "sim_render.exe") --out (Join-Path $out "grand.wav") --pedal --notes "0:48:0.6:2,0:55:0.5:2,0:64:0.55:2,0.5:67:0.6:1.5,1:72:0.7:1,1.5:76:0.8:2,2.5:36:0.9:3,2.5:60:0.4:3" --seconds 7
    if ($LASTEXITCODE -ne 0) { throw "renderer failed" }
    & (Join-Path $bin "sim_render.exe") --out (Join-Path $out "prepared.wav") --preset "Prepared (Bolts & Screws)" --notes "0:50:0.8:1,0.4:57:0.7:1,0.8:62:0.9:1,1.2:69:0.8:1,1.6:74:0.9:2" --seconds 5
    if ($LASTEXITCODE -ne 0) { throw "renderer failed" }
}

if (-not $NoInstall) {
    $dest = Join-Path $env:LOCALAPPDATA "Programs\Common\VST3"
    New-Item -ItemType Directory -Force -Path $dest | Out-Null
    $target = Join-Path $dest "Luh Piano.vst3"
    if (Test-Path $target) { Remove-Item -Recurse -Force $target }
    # the bundle installed under the project's former name has the same class ids: two copies would clash in hosts
    $former = Join-Path $dest "ASE Piano.vst3"
    if (Test-Path $former) { Remove-Item -Recurse -Force $former; Write-Host "Removed the old 'ASE Piano.vst3' (same plug-in, renamed)" }
    Copy-Item -Recurse $bundle $target
    Write-Host "`nInstalled to $target" -ForegroundColor Green
    Write-Host "(Per-user VST3 folder - most hosts scan it; otherwise add it to your host's plug-in paths," -ForegroundColor Green
    Write-Host " or copy the bundle to C:\Program Files\Common Files\VST3 from an elevated prompt.)" -ForegroundColor Green
}
