# Build helper for Windows (auto-detects Visual Studio 2022 BuildTools / VS / Ninja / NMake)
param(
    [string]$Config = "Release",
    [switch]$RunTests
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $Root "build"

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$cmake = Get-Command cmake -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source

if (-not $cmake -and (Test-Path $vswhere)) {
    $vsPath = & $vswhere -latest -products * -property installationPath
    if ($vsPath) {
        $candidate = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
        if (Test-Path $candidate) { $cmake = $candidate }
        $vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
    }
}

if (-not $cmake) {
    Write-Error "CMake not found. Please install CMake or Visual Studio Build Tools."
}

Write-Host "Using CMake: $cmake" -ForegroundColor Cyan

if ($vcvars -and (Test-Path $vcvars)) {
    $cmd = "`"$vcvars`" >nul && `"$cmake`" -S `"$Root`" -B `"$BuildDir`" -G `"Visual Studio 17 2022`" -A x64 && `"$cmake`" --build `"$BuildDir`" --config $Config --parallel"
    cmd.exe /c $cmd
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $BinDir = Join-Path $BuildDir $Config
} else {
    & $cmake -S $Root -B $BuildDir -DCMAKE_BUILD_TYPE=$Config
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --build $BuildDir --config $Config --parallel
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $BinDir = $BuildDir
}

Write-Host "`nBuild succeeded! Binaries in: $BinDir" -ForegroundColor Green

if ($RunTests) {
    $testBin = Join-Path $BinDir "mini-make-tests.exe"
    if (-not (Test-Path $testBin)) { $testBin = Join-Path $BinDir "mini-make-tests" }
    Write-Host "`nRunning test suite..." -ForegroundColor Cyan
    & $testBin
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
