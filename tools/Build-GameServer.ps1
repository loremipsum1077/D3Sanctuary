# Builds the game server from your own NSDiablo3Decomp checkout. The result holds
# recovered game code, so it stays on this computer and is never part of a release.
# Works in Windows PowerShell 5.1 and later.
param(
    [string]$Decomp = '',
    [string]$Simde = '',   # Optional folder of SIMDe 0.8.2, instead of a download.
    [string]$Llvm = '',    # Optional folder of llvm-mingw. Visual Studio is not needed then.
    [switch]$CheckOnly     # Only look for the tools.
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$simdeUrl = 'https://github.com/simd-everywhere/simde/archive/refs/tags/v0.8.2.zip'
$simdeHash = '05B905858FA2FE318A13936FB3854038FF3A0830C643CD4E1E488A5359C6FB78'

function Stop-Build([string]$text) {
    Write-Host $text -ForegroundColor Yellow
    exit 1
}

if (!$Decomp) { $Decomp = Join-Path (Split-Path -Parent $root) 'NSDiablo3Decomp' }
if (!(Test-Path -LiteralPath (Join-Path $Decomp 'src/X/Server/Timers.cpp'))) {
    Stop-Build "NSDiablo3Decomp was not found. Put its checkout beside this folder, or pass -Decomp <folder>."
}
$Decomp = (Resolve-Path -LiteralPath $Decomp).Path

if ($Llvm) {
    if (!(Test-Path -LiteralPath (Join-Path $Llvm 'bin/clang++.exe'))) { Stop-Build 'llvm-mingw was not found. Pass its unpacked folder, the one that holds bin.' }
}
else {
    # Visual Studio with the C++ tools, then its x64 developer environment.
    $finder = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    $studio = if (Test-Path -LiteralPath $finder) {
        & $finder -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath |
            Select-Object -First 1
    }
    if (!$studio) { Stop-Build 'Install Visual Studio 2022 or its Build Tools with "Desktop development with C++".' }
    # A stray quote in PATH breaks vcvars64.bat, which also expects vswhere.exe on it.
    $env:PATH = $env:PATH.Replace('"', '') + ';' + (Split-Path -Parent $finder)
    $setup = Join-Path $studio 'VC\Auxiliary\Build\vcvars64.bat'
    foreach ($line in cmd /d /c "`"$setup`" >nul && set") {
        $name, $value = $line -split '=', 2
        if ($name -and $null -ne $value) { [Environment]::SetEnvironmentVariable($name, $value) }
    }
    $extra = @(
        (Join-Path $studio 'VC\Tools\Llvm\x64\bin'),
        (Join-Path $env:ProgramFiles 'LLVM\bin'),
        (Join-Path $studio 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin')
    ) | Where-Object { Test-Path -LiteralPath $_ }
    $env:PATH = (@($env:PATH) + $extra) -join ';'
    if (!(Get-Command link.exe -ErrorAction SilentlyContinue)) { Stop-Build 'The Visual Studio C++ tools did not start. Repair Visual Studio and retry.' }
    if (!(Get-Command clang-cl.exe -ErrorAction SilentlyContinue)) {
        Stop-Build 'clang-cl was not found. Add "C++ Clang tools for Windows" in the Visual Studio Installer, or install LLVM.'
    }
    if (!(Get-Command cmake.exe -ErrorAction SilentlyContinue)) { Stop-Build 'CMake was not found. Add "C++ CMake tools for Windows" in the Visual Studio Installer.' }
}

# Without Python, Windows may have a python.exe that only opens the Store.
$python = $false
if (Get-Command python.exe -ErrorAction SilentlyContinue) {
    & python.exe -c "import sys; sys.exit(sys.version_info < (3, 10))"
    $python = $LASTEXITCODE -eq 0
}
if (!$python) { Stop-Build 'Install Python 3.10 or newer from python.org and select "Add python.exe to PATH".' }
Write-Host 'Found the compiler, Python and NSDiablo3Decomp.'
if ($CheckOnly) { exit 0 }

if (!$Simde) {
    $Simde = Join-Path $root 'build/simde-0.8.2'
    if (!(Test-Path -LiteralPath (Join-Path $Simde 'simde/arm/neon.h'))) {
        Write-Host 'Downloading SIMDe 0.8.2'
        New-Item -ItemType Directory -Force -Path (Join-Path $root 'build') | Out-Null
        $archive = Join-Path $root 'build/simde.zip'
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -UseBasicParsing -Uri $simdeUrl -OutFile $archive
        if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $simdeHash) {
            Remove-Item -LiteralPath $archive
            Stop-Build 'The SIMDe download does not match its expected hash. Nothing was built.'
        }
        Expand-Archive -LiteralPath $archive -DestinationPath (Join-Path $root 'build') -Force
        Remove-Item -LiteralPath $archive
    }
}

# A release package has the launcher in bin. A clone builds its own.
if (!(Test-Path -LiteralPath (Join-Path $root 'bin/d3-local-launch.exe'))) {
    Write-Host 'Building the launcher'
    & cmake.exe -S (Join-Path $root 'tools/d3-local-launch') -B (Join-Path $root 'build/local-launch') -A x64
    if (!$LASTEXITCODE) { & cmake.exe --build (Join-Path $root 'build/local-launch') --config Release }
    if ($LASTEXITCODE) { Stop-Build 'The launcher was not built. The error is above.' }
}

$compiler = if ($Llvm) { '--llvm', $Llvm } else { @() }
Write-Host 'Building the game server. The first build takes several minutes.'
& python.exe (Join-Path $root 'game/link_server.py') $Decomp $Simde --full @compiler
if ($LASTEXITCODE) { Stop-Build 'The game server was not built. The error is above.' }
$server = Join-Path $root 'build/desktop/full/d3_full_server.exe'
if (!(Test-Path -LiteralPath $server)) { Stop-Build 'The game server was not built.' }
Write-Host "Done. Use this folder as Checkout in play.json, or in TownPortal under Use my own server folders:"
Write-Host "  $root"
