[CmdletBinding()]
param([switch]$Test, [switch]$Publish)

$ErrorActionPreference = 'Stop'
$env:DOTNET_GENERATE_ASPNET_CERTIFICATE = 'false'
$env:DOTNET_NOLOGO = '1'
$cmake = (Get-Command cmake.exe -ErrorAction SilentlyContinue).Source
if (!$cmake) {
    $locator = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $cmake = & $locator -latest -products * -find '**/CMake/bin/cmake.exe' | Select-Object -First 1
}
if (!$cmake) { throw 'Install CMake or the Visual Studio CMake tools.' }

function Run([string]$Tool, [string[]]$Arguments) {
    & $Tool @Arguments
    if ($LASTEXITCODE) { throw "$Tool exited with code $LASTEXITCODE" }
}

Push-Location $PSScriptRoot
try {
    $tests = if ($Test) { 'ON' } else { 'OFF' }
    $out = Join-Path $PSScriptRoot $(if ($Publish) { 'build\app' } else { 'build\dev' })
    Run $cmake @('-S', '.', '-B', 'build/native', '-A', 'x64', "-DBUILD_TESTING=$tests")
    Run $cmake @('--build', 'build/native', '--config', 'Release', '--parallel', '3')
    Run $cmake @('--install', 'build/native', '--config', 'Release', '--prefix', $out)
    if ($Test) {
        $ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
        Run $ctest @('--test-dir', 'build/native', '-C', 'Release', '--output-on-failure', '--no-tests=error')
        Run dotnet @('test', 'tests/client', '-c', 'Release', '--nologo')
        Run dotnet @('run', '--project', 'tests/gui', '-c', 'Release', '--', (Join-Path $PSScriptRoot 'build\screens'))
    }
    $verb = if ($Publish) { 'publish' } else { 'build' }
    foreach ($app in 'cli', 'gui') {
        $target = if ($Publish) { Join-Path $PSScriptRoot "build\publish\$app" } else { $out }
        Run dotnet @($verb, "src/$app", '-c', 'Release', '-r', 'win-x64', '-o', $target, '--nologo')
        if ($Publish) {
            Copy-Item "$target\*.exe", "$target\*.dll" -Destination $out
        }
    }
} finally {
    Pop-Location
}
