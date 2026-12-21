# Makes the Windows release package in dist: the tagged source with the three
# programs built from it. Nothing from the game goes in, and the check at the end
# refuses any file that is neither tracked nor one of those programs.
param([string]$Python = 'python')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Push-Location $root
try {
    if (git status --porcelain) { throw 'Commit your changes first. The package holds the committed source.' }
    $version = [regex]::Match((Get-Content CMakeLists.txt -Raw), 'project\(D3Sanctuary VERSION (\d+\.\d+\.\d+) ').Groups[1].Value
    if (!$version) { throw 'Missing version in CMakeLists.txt.' }

    # The static runtime keeps the programs free of the Visual C++ redistributable.
    $runtime = '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded'
    cmake -S . -B build/package -A x64 -DBUILD_TESTING=OFF $runtime
    if ($LASTEXITCODE) { throw 'Configuration failed.' }
    cmake --build build/package --config Release --target d3sanctuary
    if ($LASTEXITCODE) { throw 'Server build failed.' }
    cmake -S tools/d3-local-launch -B build/package-launch -A x64 $runtime
    if ($LASTEXITCODE) { throw 'Launcher configuration failed.' }
    cmake --build build/package-launch --config Release
    if ($LASTEXITCODE) { throw 'Launcher build failed.' }
    $programs = 'build/package/Release/d3sanctuary.exe', 'build/package-launch/Release/d3-local-launch.exe',
        'build/package-launch/Release/loopback_guard.dll'

    New-Item -ItemType Directory -Force -Path dist | Out-Null
    $name = "D3Sanctuary-$version"
    $zip = "dist/$name-win-x64.zip"
    Remove-Item -LiteralPath $zip -ErrorAction SilentlyContinue
    $add = foreach ($program in $programs) { "--add-file=$program" }
    git -c core.autocrlf=false archive --format=zip "--output=$zip" "--prefix=$name/bin/" @add "--prefix=$name/" HEAD
    if ($LASTEXITCODE) { throw 'Packaging failed.' }
    & $Python tools/check_package.py $zip
    if ($LASTEXITCODE) { throw 'The package check failed.' }

    $hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    [IO.File]::WriteAllText((Join-Path $root 'dist/SHA256SUMS'), "$hash  $name-win-x64.zip`n", [Text.Encoding]::ASCII)
    Write-Host "$hash  $zip"
}
finally { Pop-Location }
