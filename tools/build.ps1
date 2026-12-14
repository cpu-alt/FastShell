# Builds, tests and packages FastShell in one command, from Windows PowerShell.
#
#   .\tools\build.ps1                  # install the MSYS2 packages if needed, build, test, package
#   .\tools\build.ps1 -SkipTests       # without the tests
#   .\tools\build.ps1 -NoPackage       # build (and test) only
#   .\tools\build.ps1 -Clean           # start again from an empty build folder
#   .\tools\build.ps1 -Install         # then install the package for the current user
#
# Needs MSYS2 (https://www.msys2.org, or: winget install MSYS2.MSYS2) in C:\msys64,
# or in the folder given by -Msys2. The result is package\FastShell-<version>-windows-x64.zip
# and its .sha256, the same as the release workflow. Details: docs/development.md.
param(
    [string]$Msys2 = $(if ($env:MSYS2_ROOT) { $env:MSYS2_ROOT } else { 'C:\msys64' }),
    [switch]$SkipTests,
    [switch]$NoPackage,
    [switch]$Clean,
    [switch]$Install
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bash = Join-Path $Msys2 'usr\bin\bash.exe'

function Write-Step($text) { Write-Host "==> $text" -ForegroundColor Cyan }

if (-not (Test-Path $bash)) {
    Write-Host "MSYS2 was not found in $Msys2." -ForegroundColor Red
    Write-Host 'Install it with:  winget install MSYS2.MSYS2   (or from https://www.msys2.org), then run this script again.'
    exit 1
}

# Runs a command in the MSYS2 UCRT64 environment, from the root of the repository.
function Invoke-Ucrt64([string]$command) {
    $env:MSYSTEM = 'UCRT64'
    $env:CHERE_INVOKING = '1'
    Push-Location $root
    try {
        & $bash -lc "export PATH=/ucrt64/bin:`$PATH; $command"
        if ($LASTEXITCODE -ne 0) { throw "Failed (exit code $LASTEXITCODE): $command" }
    } finally {
        Pop-Location
    }
}

$packages = 'gcc cmake ninja qt6-base qt6-serialport qt6-activeqt libssh openssl gtest' -split ' ' |
    ForEach-Object { "mingw-w64-ucrt-x86_64-$_" }

Write-Step 'MSYS2 packages'
Invoke-Ucrt64 "pacman -S --needed --noconfirm $($packages -join ' ')"

if ($Clean -and (Test-Path (Join-Path $root 'build'))) {
    Write-Step 'Removing the build folder'
    Remove-Item -Recurse -Force (Join-Path $root 'build')
}

Write-Step 'Configure'
Invoke-Ucrt64 'cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release'

Write-Step 'Build'
Invoke-Ucrt64 'cmake --build build'

if (-not $SkipTests) {
    Write-Step 'Tests'
    Invoke-Ucrt64 './build/tests/fastshell_tests.exe --gtest_brief=1'
    Invoke-Ucrt64 './build/tests/fastshell_session_tests.exe --gtest_brief=1'
}

if ($NoPackage) { exit 0 }

Write-Step 'Package'
Invoke-Ucrt64 'bash tools/package.sh build package'
$zip = Get-ChildItem (Join-Path $root 'package') -Filter 'FastShell-*-windows-x64.zip' | Select-Object -First 1
Write-Host ''
Write-Host "Package: $($zip.FullName)" -ForegroundColor Green

if ($Install) {
    Write-Step 'Install'
    & (Join-Path $root 'install.ps1') -Package $zip.FullName
}
