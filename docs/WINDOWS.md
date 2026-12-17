# Windows engine build

Use the **batch scripts from Command Prompt** with an x64 Visual Studio C++ toolchain, Python 3.10+ and a current Windows SDK. Bundled SDL2 and Jolt compile from source.

```bat
cd /d D:\jsd_win\3d-project\3d-engine
install_deps.bat --check
build.bat
test.bat
install.bat
```

`install.bat` configures, builds and installs the engine and bundled runtime DLLs into the engine directory.

```bat
install.bat Debug --test --jobs 8
install.bat --configuration Release --test
build.bat --configuration Release
```

`build.bat` configures/builds without installation unless `--install` is supplied. `--test` runs CTest before installation; a failed configure/build/test immediately stops later stages. `--check` performs preflight only, without creating build directories or logs. The SDK contains libraries and headers; launch the game from its own workspace. Tests run from the build directory and are not installed.

`test.bat Debug` builds and tests the Debug configuration. `clean.bat` performs the same guarded cleanup as `build.bat clean`. The batch launchers also read `JSD_BUILD_TYPE`, `JSD_BUILD_JOBS`, `JSD_BUILD_DIR`, `JSD_INSTALL_PREFIX`, and `CMAKE`.

## Tool detection

The batch entry points try `py -3`, `python`, then `python3` and verify Python 3.10+ instead of trusting an executable name. The exact running interpreter is passed to CMake's project/version guards. Bytecode generation is disabled.

The driver uses Microsoft's `vswhere` to discover Visual Studio or Build Tools installations with x64 C++ tools. It supports the Visual Studio 2022 and 2026 generators advertised by the selected CMake. Install the Desktop development with C++ workload, a current Windows SDK, and CMake 3.21 or newer. The renderer compiles HLSL during the build with DXC and embeds the resulting DXIL. CMake looks for DXC in the Windows SDK and on PATH. Set the CMake cache entry `JSD_DXC` to select a specific compiler.

Run `install_deps.bat --install` to install missing Python and Visual Studio 2022 Build Tools with WinGet. Open a new Command Prompt after installation and run `install_deps.bat --check`. To add components to an existing Visual Studio installation, use Visual Studio Installer. [Microsoft Visual Studio installer options](https://learn.microsoft.com/en-us/visualstudio/install/use-command-line-parameters-to-install-visual-studio)

The build can use a specific CMake executable and Visual Studio generator.

```bat
install.bat --cmake "C:\Program Files\CMake\bin\cmake.exe" --generator "Visual Studio 17 2022"
```

The driver keeps `build/windows-vs2022` and `build/windows-vs2026` separate. Existing build caches must match the source project, architecture, generator and Visual Studio instance. Incompatible caches are refused rather than deleted or reused. Source identities, versions, installation-prefix guards and operation locks remain enforced.

## Build logs and summary

The build prints its selected toolchain and streams the output of each stage, including compiler and linker commands. The selected Windows build directory contains the following files.

- `configure.log`
- `build-release.log` or `build-debug.log`
- `test-release.log` or `test-debug.log`
- `install-release.log` or `install-debug.log`
- `build-summary-release.txt` or `build-summary-debug.txt`

The summary includes the version tag, stage durations and the sizes of binaries, linker inputs, and resolved runtime libraries. Visual Studio link tracking logs identify library files when available. A failed stage keeps its diagnostics and propagates its exit code to the batch caller. Paths containing spaces are passed as separate arguments.

## Native Direct3D 12

The default Windows build uses the native Direct3D 12 runtime. The engine selects a hardware adapter through DXGI. It requires feature level `12_0` or later, Shader Model `6.6` or later, and Resource Binding Tier 3. Install a current driver from your GPU vendor. The renderer enables enhanced barriers and variable-rate shading where supported. Windowed and borderless fullscreen modes render at the physical pixel dimensions reported by Windows.

Windows 10 and 11 x64 builds target the Windows 10 API level. Use Windows 10 build 18363.1350 or later. Builds 19041 and 19042 require revision 789 or later for the Agility loader. DXGI selects a high-performance adapter when the preference interface is available and otherwise enumerates adapters through the base factory. Present tearing, enhanced barriers, and variable-rate shading depend on runtime support. [Microsoft Agility SDK requirements](https://devblogs.microsoft.com/directx/gettingstarted-dx12agility/)

`run.bat --gpu-info` shows the selected GPU, Windows build, active driver path, shader model, and supported features. `run.bat --verify-renderer` checks the native renderer using a hardware-backed offscreen target. The offscreen target has no SDL window or swap chain.

For a Windows 10 release, configure Agility SDK 1.621.0 and DXC with Shader Model `6.10` support. Set `JSD_D3D12_AGILITY_ROOT` to the extracted SDK or install it in the Windows NuGet package cache before configuring. CMake stages the runtime beside executables when Agility is configured. The Windows system runtime is used when the SDK is absent. [DirectX Agility SDK](https://devblogs.microsoft.com/directx/directx12agility/)

## Native Direct3D 11

Configure a separate build directory with `-DJSD_NATIVE_D3D11=ON` for hardware that supports Direct3D 11 feature level `11_0` or higher. Within Apex Relay use `build.bat --dx11`. The engine uses system Direct3D 11, DXGI and the Shader Model 5 compiler. Its compatibility renderer uses a linear HDR scene, one sun shadow map, tiled lights, FXAA and a native-resolution UI.

Run `ctest -C Release --test-dir BUILD_DIR` with `JSD_BUILD_TESTS` enabled. The `graphics` test uses a hardware offscreen device and checks texture uploads, depth stability and GPU timing.

## Apex Relay release verification

Run `verify-windows.bat GAME_DIR ENGINE_DIR` from the extracted update package with the game and engine at the starting versions specified by the package. The verifier uses temporary source copies, checks both rollback launchers, builds Debug and Release, validates the x64 binaries, and runs the game simulation tests. Each configuration must report native hardware-accelerated Direct3D 12 and pass the renderer and loading checks.

## Runtime

Release deployments require the Visual C++ x64 runtime. Run `install.bat --test` on a Windows machine with a supported GPU for native validation.

See [Microsoft vswhere](https://github.com/microsoft/vswhere/wiki/Find-VC) and the [CMake Visual Studio generators](https://cmake.org/cmake/help/latest/manual/cmake-generators.7.html) for toolchain details.
