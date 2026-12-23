# Worst - build setup.exe from source (emulator -> module -> GUI/installer)
#
#   1. emulator\build.ps1                              -> emulator\build\RobloxPlayerBeta.dll
#   2. MSBuild module\Orion.vcxproj (Release x64 v143) -> module\build\bin\x64\Release\Module.dll + decompiler.exe
#   3. worst\build.ps1                                 -> worst\dist\executor.exe + worst\dist\setup.exe
#      (setup.exe embeds the runtime payload staged from steps 1-2)
#
# The finished setup.exe is also copied to %USERPROFILE%\Downloads\setup.exe
# unless -NoCopy is passed. Use -SkipEmulator / -SkipModule to reuse existing
# build outputs when only the GUI/installer changed.
param(
    [switch]$SkipEmulator,
    [switch]$SkipModule,
    [switch]$NoCopy
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

function Invoke-PsScript([string]$Title, [string]$Path) {
    Write-Host "`n=== $Title ===" -ForegroundColor Cyan
    & powershell -ExecutionPolicy Bypass -File $Path
    if ($LASTEXITCODE -ne 0) { throw "$Title failed (exit $LASTEXITCODE)" }
}

function Test-Built([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { throw "Expected build output missing: $Path" }
}

# --- 1. Emulator -------------------------------------------------------------
if (-not $SkipEmulator) {
    Invoke-PsScript 'Building emulator (puhh)' (Join-Path $root 'emulator\build.ps1')
    Test-Built (Join-Path $root 'emulator\build\RobloxPlayerBeta.dll')
} else {
    Write-Host "`n=== Emulator skipped (-SkipEmulator) ===" -ForegroundColor Cyan
}

# --- 2. Module ---------------------------------------------------------------
if (-not $SkipModule) {
    Write-Host "`n=== Building module (Orion) ===" -ForegroundColor Cyan

    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $msbuild = $null
    if (Test-Path -LiteralPath $vswhere) {
        $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($vs) {
            $candidate = Join-Path $vs.Trim() 'MSBuild\Current\Bin\MSBuild.exe'
            if (Test-Path -LiteralPath $candidate) { $msbuild = $candidate }
        }
    }
    if (-not $msbuild) { $msbuild = 'C:\BuildTools\MSBuild\Current\Bin\MSBuild.exe' }
    if (-not (Test-Path -LiteralPath $msbuild)) { throw "MSBuild not found (expected at $msbuild; install VS Build Tools or set up vswhere)" }

    & $msbuild (Join-Path $root 'module\Orion.vcxproj') /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v143 /m /nologo /v:m
    if ($LASTEXITCODE -ne 0) { throw "Module build failed (exit $LASTEXITCODE)" }

    Test-Built (Join-Path $root 'module\build\bin\x64\Release\Module.dll')
    Test-Built (Join-Path $root 'module\build\bin\x64\Release\decompiler.exe')
} else {
    Write-Host "`n=== Module skipped (-SkipModule) ===" -ForegroundColor Cyan
}

# --- 3. GUI executor + setup installer --------------------------------------
# A running executor locks dist\executor.exe and fails the link (LNK1104).
Get-Process -Name executor -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue

Invoke-PsScript 'Building executor + setup' (Join-Path $root 'worst\build.ps1')

$setup = Join-Path $root 'worst\dist\setup.exe'
Test-Built $setup

Write-Host "`nDone: $setup ($((Get-Item -LiteralPath $setup).Length) bytes)" -ForegroundColor Green

if (-not $NoCopy) {
    $dest = Join-Path $env:USERPROFILE 'Downloads\setup.exe'
    Copy-Item -LiteralPath $setup -Destination $dest -Force
    Write-Host "Copied to $dest" -ForegroundColor Green
}
