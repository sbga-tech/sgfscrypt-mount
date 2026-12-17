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

function Write-Notices([string]$Target) {
    $assets = Get-Content src/gui/obj/project.assets.json -Raw | ConvertFrom-Json
    $roots = $assets.packageFolders.PSObject.Properties.Name
    $notices = [Collections.Generic.List[string]]::new()
    $notices.Add([IO.File]::ReadAllText((Resolve-Path src/NOTICE.txt)))
    $included = @{}
    foreach ($package in 'Avalonia.Angle.Windows.Natives', 'HarfBuzzSharp.NativeAssets.Win32', 'SkiaSharp.NativeAssets.Win32', 'Microsoft.NETCore.App.Runtime.win-x64', 'runtime.win-x64.Microsoft.DotNet.ILCompiler') {
        $dep = $assets.libraries.PSObject.Properties | Where-Object Name -Like "$package/*" | Select-Object -First 1
        if ($dep) {
            $relative = $dep.Value.path
        } else {
            $runtime = $assets.project.frameworks.PSObject.Properties.Value.downloadDependencies | Where-Object name -EQ $package | Select-Object -First 1
            if (!$runtime) { throw "Cannot determine the version of $package" }
            $version = ($runtime.version -split ',')[0].Trim('[', ' ')
            $relative = "$package/$version"
        }
        $folder = $roots | ForEach-Object { Join-Path $_ $relative } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
        if (!$folder) { throw "Package not found: $relative" }
        $files = Get-ChildItem -LiteralPath $folder -File | Where-Object Name -Match '^(license(\.txt)?|third-party-notices\.txt)$'
        if (!$files) { throw "Missing notices for $relative" }
        $notices.Add($relative)
        foreach ($file in $files) {
            $hash = (Get-FileHash $file.FullName).Hash
            if ($included[$hash]) {
                $notices.Add("$($file.Name): see $($included[$hash]) above.")
            } else {
                $included[$hash] = $relative
                $notices.Add([IO.File]::ReadAllText($file.FullName))
            }
        }
    }
    [IO.File]::WriteAllText((Join-Path $Target 'THIRD-PARTY-NOTICES.txt'), ($notices -join "`r`n`r`n"))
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
    if ($Publish) { Write-Notices $out }
} finally {
    Pop-Location
}
