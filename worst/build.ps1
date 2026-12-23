# Worst - build executor.exe and the self-contained setup.exe
#
# Prerequisites (built first, from the repo root):
#   emulator\build.ps1                                   -> build\RobloxPlayerBeta.dll (+ emu.ini in that folder's parent)
#   MSBuild Orion.sln Release x64 (module)               -> build\bin\x64\Release\Module.dll + decompiler.exe
#
# Output: dist\executor.exe, dist\setup.exe (setup embeds executor + runtime)
param(
    [switch]$SkipSetup
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$dist = Join-Path $root 'dist'
$payload = Join-Path $root 'build\payload'

function Get-VsInstallPath {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $p = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($p) { return $p.Trim() }
    }
    if (Test-Path -LiteralPath 'C:\BuildTools\VC\Auxiliary\Build\vcvars64.bat') {
        return 'C:\BuildTools'
    }
    throw 'Visual Studio Build Tools not found (vswhere returned nothing and C:\BuildTools is missing).'
}

function New-WorstIcon {
    # Transparent-background "W" in a red -> dark-red vertical gradient.
    param([string]$Path)
    Add-Type -AssemblyName System.Drawing
    $sizes = @(16, 20, 24, 32, 48, 64, 128, 256)
    $images = @()
    foreach ($size in $sizes) {
        $bmp = New-Object System.Drawing.Bitmap $size, $size
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
        $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAlias
        $top = [System.Drawing.Color]::FromArgb(255, 0xF0, 0x5A, 0x5F)
        $bottom = [System.Drawing.Color]::FromArgb(255, 0x8C, 0x1D, 0x18)
        $rectF = New-Object System.Drawing.RectangleF 0, 0, $size, $size
        $grad = New-Object System.Drawing.Drawing2D.LinearGradientBrush $rectF, $top, $bottom, ([System.Drawing.Drawing2D.LinearGradientMode]::Vertical)
        # Bold italic Segoe UI reads sleek at small sizes; size tightly to the canvas.
        $fontSize = [float]($size * 0.78)
        $font = New-Object System.Drawing.Font 'Segoe UI', $fontSize, ([System.Drawing.FontStyle]::Bold -bor [System.Drawing.FontStyle]::Italic), ([System.Drawing.GraphicsUnit]::Pixel)
        $sf = New-Object System.Drawing.StringFormat
        $sf.Alignment = [System.Drawing.StringAlignment]::Center
        $sf.LineAlignment = [System.Drawing.StringAlignment]::Center
        $g.DrawString('W', $font, $grad, $rectF, $sf)
        $ms = New-Object System.IO.MemoryStream
        $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
        $images += ,$ms.ToArray()
        $ms.Dispose(); $grad.Dispose(); $font.Dispose(); $sf.Dispose(); $g.Dispose(); $bmp.Dispose()
    }
    $out = New-Object System.IO.MemoryStream
    $bw = New-Object System.IO.BinaryWriter $out
    $bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$sizes.Count)
    $offset = 6 + 16 * $sizes.Count
    for ($i = 0; $i -lt $sizes.Count; $i++) {
        $s = $sizes[$i]
        $dim = if ($s -ge 256) { [byte]0 } else { [byte]$s }
        $bw.Write($dim); $bw.Write($dim); $bw.Write([byte]0); $bw.Write([byte]0)
        $bw.Write([uint16]1); $bw.Write([uint16]32)
        $bw.Write([uint32]$images[$i].Length); $bw.Write([uint32]$offset)
        $offset += $images[$i].Length
    }
    foreach ($img in $images) { $bw.Write($img) }
    $bw.Dispose()
    [System.IO.File]::WriteAllBytes($Path, $out.ToArray())
    $out.Dispose()
}

$icon = Join-Path $root 'worst.ico'
if (-not (Test-Path -LiteralPath $icon)) {
    New-WorstIcon -Path $icon
    Write-Host "Generated $icon"
}

$vs = Get-VsInstallPath
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars)) { throw "vcvars64.bat not found at $vcvars" }

New-Item -ItemType Directory -Force -Path $dist, $payload | Out-Null
$distEsc = $dist
$payloadEsc = $payload

# --- executor.exe -----------------------------------------------------------
Write-Host 'Building dist\executor.exe ...'
$bat = Join-Path $env:TEMP ("worst_build_" + [System.Diagnostics.Process]::GetCurrentProcess().Id + ".bat")

# setup.rc embeds payload files that must exist before rc runs; stage them first
# using the executor we are about to build is impossible in the same bat pass, so
# stage after the executor build below by splitting: first run executor-only bat.
$batExec = $bat + '.exec.bat'
Set-Content -LiteralPath $batExec -Value @(
    '@echo off',
    ('call "' + $vcvars + '" >nul'),
    ('cd /d "' + $root + '"'),
    'if not exist build\obj mkdir build\obj',
    'cl /nologo /c /TC /O2 /W3 /MT /DUNICODE /D_UNICODE /utf-8 /Fo:build\obj\ executor.c ui_common.c ui_shell.c complete_catalog.c',
    'if errorlevel 1 exit /b 1',
    'rc /nologo /fo build\obj\executor.res executor.rc',
    'if errorlevel 1 exit /b 1',
    ('link /nologo /OUT:"' + $distEsc + '\executor.exe" build\obj\executor.obj build\obj\ui_common.obj build\obj\ui_shell.obj build\obj\complete_catalog.obj build\obj\executor.res')
) -Encoding ASCII

cmd.exe /c "`"$batExec`""
if ($LASTEXITCODE -ne 0) { throw "executor.exe build failed (exit $LASTEXITCODE)" }
Remove-Item -LiteralPath $batExec -Force -ErrorAction SilentlyContinue

if (-not $SkipSetup) {
    $puhhBuild = Join-Path $root '..\emulator\build\RobloxPlayerBeta.dll'
    $puhhIni = Join-Path $root '..\emulator\emu.ini'
    $modDir = Join-Path $root '..\module\build\bin\x64\Release'
    $moduleDll = Join-Path $modDir 'Module.dll'
    $decompiler = Join-Path $modDir 'decompiler.exe'
    foreach ($f in @($puhhBuild, $puhhIni, $moduleDll, $decompiler)) {
        if (-not (Test-Path -LiteralPath $f)) { throw "Required runtime file missing: $f (build puhh and the Orion module first)" }
    }
    Copy-Item -LiteralPath (Join-Path $dist 'executor.exe') -Destination (Join-Path $payload 'executor.exe') -Force
    Copy-Item -LiteralPath $puhhBuild -Destination (Join-Path $payload 'RobloxPlayerBeta.dll') -Force
    Copy-Item -LiteralPath $moduleDll -Destination (Join-Path $payload 'module.dll') -Force
    Copy-Item -LiteralPath $puhhIni -Destination (Join-Path $payload 'emu.ini') -Force
    Copy-Item -LiteralPath $decompiler -Destination (Join-Path $payload 'decompiler.exe') -Force
    # --- HTTP cache seed (Roblox API dump) -----------------------------------
    # sUNC's loadstring[complicated] downloads a ~4MB API dump inside an
    # 8-second budget; on a slow network path a cold cache misses that budget
    # even though the download completes right after and is cached (so the
    # NEXT run passes). Pre-seed that one cache entry (body + meta, exactly
    # as the module writes them) into setup.exe so fresh installs pass on
    # the first run. Best effort: reuse the freshest API-dump entry found in
    # any local install's httpcache, else re-download it; on any failure ship
    # empty seed files and setup simply skips seeding.
    $seedBin = Join-Path $payload 'httpcache-seed.bin'
    $seedMeta = Join-Path $payload 'httpcache-seed.meta'
    $seeded = $false
    $seedDirs = @((Join-Path $dist '.worst\httpcache'), (Join-Path $dist 'exec_temp\httpcache'),
                  (Join-Path $env:LOCALAPPDATA 'Worst\.worst\httpcache'), (Join-Path $env:LOCALAPPDATA 'Worst\exec_temp\httpcache'))
    $nowUnix = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
    $best = $null
    foreach ($d in $seedDirs) {
        if (-not (Test-Path -LiteralPath $d)) { continue }
        foreach ($metaFile in (Get-ChildItem -LiteralPath $d -Filter '*.meta' -ErrorAction SilentlyContinue)) {
            try {
                $lines = Get-Content -LiteralPath $metaFile.FullName -ErrorAction Stop
                if ($lines.Count -lt 1) { continue }
                $u = $lines[0].Trim()
                if ($u -notmatch 'API-Dump\.json$') { continue }
                $exp = [long]0
                if ($lines.Count -ge 2) { [void][long]::TryParse($lines[1].Trim(), [ref]$exp) }
                $binFile = $metaFile.FullName -replace '\.meta$', '.bin'
                if (-not (Test-Path -LiteralPath $binFile)) { continue }
                $cand = @{ Url = $u; Expiry = $exp; Bin = $binFile }
                if (-not $best -or $cand.Expiry -gt $best.Expiry) { $best = $cand }
            } catch { }
        }
    }
    if ($best -and $best.Expiry -gt $nowUnix) {
        Copy-Item -LiteralPath $best.Bin -Destination $seedBin -Force
        Set-Content -LiteralPath $seedMeta -Value @($best.Url, [string]$best.Expiry) -Encoding ASCII
        $seeded = $true
        Write-Host "Seeded HTTP cache from $($best.Bin) (expires $($best.Expiry))"
    } elseif ($best) {
        try {
            Invoke-WebRequest -Uri $best.Url -OutFile $seedBin -TimeoutSec 180 -UseBasicParsing
            Set-Content -LiteralPath $seedMeta -Value @($best.Url, [string]($nowUnix + 31536000)) -Encoding ASCII
            $seeded = $true
            Write-Host "Seeded HTTP cache by downloading $($best.Url)"
        } catch {
            Write-Host "HTTP cache seed download failed ($($_.Exception.Message)); shipping without a seed."
        }
    }
    if (-not $seeded) {
        [System.IO.File]::WriteAllBytes($seedBin, [byte[]]@())
        [System.IO.File]::WriteAllBytes($seedMeta, [byte[]]@())
        Write-Host 'No HTTP cache seed available; setup will skip seeding.'
    }
    Write-Host 'Staged payload into build\payload\'
    Write-Host 'Building dist\setup.exe ...'
    $batSetup = $bat + '.setup.bat'
    Set-Content -LiteralPath $batSetup -Value @(
        '@echo off',
        ('call "' + $vcvars + '" >nul'),
        ('cd /d "' + $root + '"'),
        'if not exist build\obj mkdir build\obj',
        'cl /nologo /c /TC /O2 /W3 /MT /DUNICODE /D_UNICODE /utf-8 /Fo:build\obj\ setup.c ui_common.c ui_shell.c',
        'if errorlevel 1 exit /b 1',
        'rc /nologo /fo build\obj\setup.res setup.rc',
        'if errorlevel 1 exit /b 1',
        ('link /nologo /OUT:"' + $distEsc + '\setup.exe" build\obj\setup.obj build\obj\ui_common.obj build\obj\ui_shell.obj build\obj\setup.res')
    ) -Encoding ASCII
    cmd.exe /c "`"$batSetup`""
    $code = $LASTEXITCODE
    Remove-Item -LiteralPath $batSetup -Force -ErrorAction SilentlyContinue
    if ($code -ne 0) { throw "setup.exe build failed (exit $code)" }
}
Remove-Item -LiteralPath $bat -Force -ErrorAction SilentlyContinue

Get-ChildItem -LiteralPath $dist -File | Select-Object Name, Length | Format-Table -AutoSize
Write-Host 'Done.'
