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

function Get-GraphicsTools {
    $release = '20261215'
    $name = "llvm-mingw-$release-ucrt-x86_64"
    $tools = Join-Path $PSScriptRoot "build\$name"
    $archive = "$tools.zip"
    $hash = '3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797'
    if (!(Test-Path -LiteralPath $archive)) {
        $url = "https://github.com/mstorsjo/llvm-mingw/releases/download/$release/$name.zip"
        Invoke-WebRequest $url -OutFile "$archive.download"
        Move-Item -LiteralPath "$archive.download" -Destination $archive
    }
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $hash) {
        throw "LLVM checksum mismatch. Remove $archive before retrying."
    }
    $null = New-Item -ItemType Directory -Force -Path $tools
    $zip = [IO.Compression.ZipFile]::OpenRead($archive)
    try {
        foreach ($file in 'llvm-ar.exe', 'ld.lld.exe', 'libLLVM-23.dll', 'libc++.dll', 'libunwind.dll') {
            $target = Join-Path $tools ($file.Replace('ld.lld.exe', 'lld-link.exe'))
            [IO.Compression.ZipFileExtensions]::ExtractToFile($zip.GetEntry("$name/bin/$file"), $target, $true)
        }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($zip.GetEntry("$name/LICENSE.TXT"), "$tools\LICENSE.TXT", $true)
    } finally {
        $zip.Dispose()
    }
    return $tools
}

function Write-Package([string]$Folder, [string[]]$Files) {
    $target = Join-Path $PSScriptRoot 'build\sgfscrypt-mount-win-x64.zip'
    $temporary = Join-Path $PSScriptRoot "build\$([IO.Path]::GetRandomFileName())"
    $timestamp = [DateTimeOffset]::new(1980, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
    $archive = [IO.Compression.ZipFile]::Open($temporary, [IO.Compression.ZipArchiveMode]::Create)
    try {
        try {
            foreach ($name in $Files) {
                $file = Join-Path $Folder $name
                $entry = $archive.CreateEntry($name)
                $entry.LastWriteTime = $timestamp
                $source = [IO.File]::OpenRead($file)
                try {
                    $destination = $entry.Open()
                    try { $source.CopyTo($destination) } finally { $destination.Dispose() }
                } finally {
                    $source.Dispose()
                }
            }
        } finally {
            $archive.Dispose()
        }
        [IO.File]::Move($temporary, $target, $true)
    } finally {
        [IO.File]::Delete($temporary)
    }
    Write-Host "Created $target"
}

function Write-Notices([string]$Target, [string]$Tools) {
    $assets = Get-Content src/gui/obj/project.assets.json -Raw | ConvertFrom-Json
    $roots = $assets.packageFolders.PSObject.Properties.Name
    $notices = [Collections.Generic.List[string]]::new()
    $notices.Add([IO.File]::ReadAllText((Resolve-Path src/NOTICE.txt)))
    $notices.Add([IO.File]::ReadAllText((Join-Path $Tools 'LICENSE.TXT')))
    $included = @{}
    foreach ($package in 'HarfBuzzSharp.NativeAssets.Win32', 'SkiaSharp.NativeAssets.Win32', 'Microsoft.NETCore.App.Runtime.win-x64', 'runtime.win-x64.Microsoft.DotNet.ILCompiler') {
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
    $clients = [ordered]@{ cli = 'sgfscrypt.exe'; gui = 'sgfscryptgui.exe' }
    foreach ($app in $clients.Keys) {
        $target = if ($Publish) { Join-Path $PSScriptRoot "build\publish\$app" } else { $out }
        $originalPath = $env:PATH
        try {
            if ($Publish -and $app -eq 'gui') {
                $tools = Get-GraphicsTools
                $env:PATH = "$tools;$originalPath"
            }
            Run dotnet @($verb, "src/$app", '-c', 'Release', '-r', 'win-x64', '-o', $target, '--nologo')
        } finally {
            $env:PATH = $originalPath
        }
        if ($Publish) {
            if (Get-ChildItem -LiteralPath $target -Filter '*.dll' -File) {
                throw "Unexpected DLL in $target. Expected a standalone NativeAOT publish."
            }
            Copy-Item -LiteralPath (Join-Path $target $clients[$app]) -Destination $out
        }
    }
    if ($Publish) {
        foreach ($obsolete in 'libSkiaSharp.dll', 'libHarfBuzzSharp.dll', 'av_libglesv2.dll') {
            [IO.File]::Delete((Join-Path $out $obsolete))
        }
        Write-Notices $out $tools
        $extras = 'LICENSE', 'examples\keys.example.json', 'examples\mounts.example.json'
        Copy-Item -LiteralPath $extras -Destination $out
        $files = @($clients.Values) + @('sgfscrypthost.exe', 'THIRD-PARTY-NOTICES.txt')
        Write-Package $out ($files + ($extras | Split-Path -Leaf))
    }
} finally {
    Pop-Location
}
