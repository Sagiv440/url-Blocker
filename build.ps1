param(
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $scriptDir "build"

function Test-CommandExists($name) {
    return [bool](Get-Command $name -ErrorAction SilentlyContinue)
}

if (-not (Test-CommandExists "cmake")) {
    Write-Host "ERROR: cmake was not found on PATH." -ForegroundColor Red
    Write-Host "Install it from https://cmake.org/download/ (or run: winget install Kitware.CMake)" -ForegroundColor Yellow
    Write-Host "then close this window, open a new one, and run build.bat again." -ForegroundColor Yellow
    exit 1
}

function Invoke-Configure {
    & cmake -S $scriptDir -B $buildDir -DCMAKE_BUILD_TYPE=$Config | Out-Host
    return $LASTEXITCODE
}

Write-Host "Configuring..." -ForegroundColor Cyan
$exitCode = Invoke-Configure

if ($exitCode -ne 0) {
    # Most common cause: build/ was configured for a Visual Studio version
    # that isn't installed anymore. A fresh configure fixes this.
    Write-Host "Configure failed - retrying with a clean build folder..." -ForegroundColor Yellow
    Remove-Item -Recurse -Force $buildDir -ErrorAction SilentlyContinue
    $exitCode = Invoke-Configure
}

if ($exitCode -ne 0) {
    Write-Host ""
    Write-Host "ERROR: CMake could not configure the project." -ForegroundColor Red
    Write-Host "Make sure Visual Studio or the Visual Studio Build Tools are installed" -ForegroundColor Yellow
    Write-Host "with the 'Desktop development with C++' workload:" -ForegroundColor Yellow
    Write-Host "  https://visualstudio.microsoft.com/downloads/" -ForegroundColor Yellow
    exit 1
}

Write-Host "Building ($Config)..." -ForegroundColor Cyan
& cmake --build $buildDir --config $Config
if ($LASTEXITCODE -ne 0) {
    Write-Host ""
    Write-Host "ERROR: Build failed. See the compiler output above for details." -ForegroundColor Red
    exit 1
}

$exePath = Join-Path $buildDir "$Config\url-block.exe"
Write-Host ""
Write-Host "Build succeeded: $exePath" -ForegroundColor Green
Write-Host "Right-click it and 'Run as administrator' to start blocking." -ForegroundColor Green
