# Build script for Super Mario Beginnings.
#   .\build.ps1            configure + build (RelWithDebInfo) + run unit tests
#   .\build.ps1 -Release   optimized build
#   .\build.ps1 -Clean     wipe the build folder first
param(
    [switch]$Release,
    [switch]$Clean,
    [switch]$NoTests
)
$ErrorActionPreference = 'Stop'
$root  = $PSScriptRoot
$build = Join-Path $root 'build'
$type  = if ($Release) { 'Release' } else { 'RelWithDebInfo' }

if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }

cmake -S $root -B $build -G Ninja -DCMAKE_BUILD_TYPE=$type -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }

cmake --build $build
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }

if (-not $NoTests) {
    ctest --test-dir $build --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
}

Write-Host ""
Write-Host "Built: $build\SuperMarioBeginnings.exe"
