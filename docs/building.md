# Building on Windows x64

Install Visual Studio 2022 with **Desktop development with C++**, the Windows SDK and CMake tools, the [.NET 10 SDK](https://dotnet.microsoft.com/download/dotnet/10.0), and [WinFsp](https://github.com/winfsp/winfsp/releases/latest) with its developer files. For a nonstandard SDK location, set `SGFSCRYPT_WINFSP_ROOT` to the directory containing `inc` and `lib` before configuring CMake.

From the repository root in PowerShell 7:

```powershell
.\build.ps1 -Test -Publish
```

The CLI and GUI publish as self-contained NativeAOT executables. The GUI uses software rendering and statically links Skia and HarfBuzz. The C++ host links the MSVC runtime statically (`/MT` in Release and `/MTd` in Debug).

Use `build.ps1 -Publish` for a release. It restores [StaticLink.Avalonia](https://www.nuget.org/packages/StaticLink.Avalonia/3.119.4.1) and downloads a checksum-verified [LLVM toolchain](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215) under `build`. The tools are used only during GUI publishing. Ordinary development builds use Avalonia's NuGet runtime libraries and do not need LLVM.

The first build downloads pinned native headers and restores NuGet packages. The native tests generate their own images and open virtual disk files without attaching them. The managed tests check client behavior and render the GUI offscreen. None of these checks needs administrator rights, network shares or a private key file.

| Command | Output |
| --- | --- |
| `.\build.ps1` | Development binaries in `build\dev` |
| `.\build.ps1 -Test` | Development binaries, native and managed tests, and GUI renders in `build\screens` |
| `.\build.ps1 -Publish` | NativeAOT clients and host in `build\app`, plus `build\sgfscrypt-mount-win-x64.zip` |

Close running copies from the output directory before rebuilding. Distribute the ZIP rather than copying a working installation that might contain your own `keys.json`. The ZIP contains the three executables, two example JSON files, the project license and third-party notices. Install WinFsp separately.

## Reader only

The standalone image reader does not require WinFsp or .NET. In a Visual Studio developer prompt with CMake on `PATH`:

```powershell
cmake -S . -B build/core -A x64 -DSGFSCRYPT_MOUNTER=OFF
cmake --build build/core --config Release
ctest --test-dir build/core -C Release --output-on-failure
```

## Windows CI

The [Windows workflow](../.github/workflows/windows.yml) runs the tested publish build on pushes and pull requests. It extracts the developer files from a checksum-verified WinFsp installer. The job checks that the ZIP has no DLLs and starts the unpacked GUI, CLI and host before uploading the ZIP as a workflow artifact. It does not install a driver or attach disks.

[WinFsp - Windows File System Proxy, Copyright (C) Bill Zissimopoulos](https://github.com/winfsp/winfsp)
