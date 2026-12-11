# Automatic source build

The release contains source and runtime data. Engine executables, shared/static libraries, object files, compiled Java helpers and CMake caches are excluded. SDL2 2.32.4 and Jolt5.7.0 source are bundled; no binary SDL lookup, FetchContent download or precompiled SDK fallback is used by the default build. Non-Linux SDL renderer folders with embedded compiled shader blobs and both Gradle wrapper JARs are omitted.

## Engine workflow

The archive has exactly one top-level directory: `jsd-game-engine`. No parent-level build files or scripts are needed. The distribution contains no bundled sample project. Start in the engine directory:

```bash
cd jsd-game-engine
./build.sh                  # build and install the local SDK
./build.sh debug            # debug source build
./build.sh clean            # remove all build modes, prebuilds and installed SDK outputs
./test.sh                   # complete engine-only regression/render checks
```

The engine compiles SDL, Jolt, one PIC engine object set, shared/static engine libraries, and optionally regression executables. Tests use source fixtures in `tests/fixtures` and are not installed.

Generated output locations:

| Path | Content generated locally |
| --- | --- |
| jsd-game-engine/build/release or debug | CMake cache, dependency builds, engine objects/targets |
| jsd-game-engine/lib and bin | Installed local SDK libraries, SDL runtime |
| jsd-game-engine/include/SDL2 and include/Jolt | Installed third-party public headers |

These products are not in the release archive. Run `./build.sh clean` (also accepted as `--clean`) for a fully clean rebuild. It removes the complete `build` tree, local `prebuild`, `prebuilds`, `prebuilt` and `prebuilts` directories, generated `bin`, `lib`, `lib64` and `share` outputs, and installed SDL/Jolt headers. Engine source headers, bundled dependency source and source assets are preserved. The next normal build compiles the engine and dependencies again.

Cleaning runs without CMake, compilers or dependency installation and can be repeated on an already clean tree. It also removes the directory selected by `JSD_BUILD_DIR` and the engine/SDL/Jolt SDK files under `JSD_INSTALL_PREFIX`; use the same overrides used for the build. Unrelated files in an external install prefix are preserved. Project/source directories and their ancestors are rejected as custom build directories. `clean` is a standalone command and accepts no build mode or CMake arguments.

## Build output

The Linux and Windows launchers show compiler and linker commands as they run and save the output of each stage in the selected build directory. The final `build-summary-release.txt` or `build-summary-debug.txt` records the version tag, generator, configuration, and stage durations. It lists each executable and library with its exact size and identifies the targets that consume each linker input. Runtime imports are read from the binaries, including transitive dependencies. Install commands report the installed library sizes.

The report reads the files for the selected configuration, including up-to-date files in an incremental build. It labels dependencies whose paths could not be resolved. Libraries loaded dynamically by the application outside its import table may require runtime diagnostics to identify.

On Windows, `build.bat --sign` signs the build's executables and runtime DLLs before installation. `test.bat --sign` also signs the test executables before CTest launches them. Set `JSD_SIGN_CERT_SHA1` to the thumbprint of a trusted code-signing certificate in the current user's Personal store. The Windows SDK supplies SignTool. `JSD_SIGNTOOL` overrides its path and `JSD_SIGN_TIMESTAMP_URL` overrides the RFC 3161 timestamp service. The build reports signing and verification as a separate stage. [Microsoft code-signing guidance](https://learn.microsoft.com/en-us/windows/apps/develop/smart-app-control/code-signing-for-smart-app-control)

## OS prerequisites

Windows needs an x64 C++ toolchain, the Windows 11 SDK, Python 3.10+ and DXC
with Shader Model 6.6 support. DXC compiles the native HLSL shaders into the
engine at build time. Supply `-DJSD_DXC=<path to dxc.exe>` if the compiler
is outside the SDK and PATH. Applications built from engine source can opt
into Agility SDK 1.621.0 with `-DJSD_D3D12_AGILITY_ROOT=<extracted NuGet path>`
and `jsd_use_d3d12_runtime(target)`. This requires DXC with Shader Model 6.10
support. See [Windows builds](WINDOWS.md).

The scripts detect build tools and desktop headers, then invoke install_deps.sh when needed. This installs compiler/build tools and OS development packages, not a prebuilt engine/SDL/Jolt. Administrative privileges and network access are needed only for missing OS packages. CMake builds use bundled source without network access after prerequisites are installed.

Debian/Ubuntu packages: build-essential, cmake, ninja-build, python3, pkg-config, libgl-dev, libegl-dev, libx11-dev, libxext-dev, libxrandr-dev, libxcursor-dev, libxfixes-dev, libxi-dev, libxss-dev, libwayland-dev, libwayland-bin, wayland-protocols, libxkbcommon-dev, libasound2-dev, libpulse-dev and libudev-dev. Fedora/dnf and Arch/pacman equivalents are in install_deps.sh. The system graphics driver, glibc, X11/Wayland/audio libraries and build tools remain OS components; this project does not rebuild the OS/toolchain.

For pre-provisioned, offline or non-root environments:

```bash
JSD_AUTO_INSTALL_DEPS=0 ./build.sh
```

Do not set that override on a machine missing desktop headers unless supplying them yourself. Native SDL configuration fails clearly if OpenGL and an X11/Wayland backend cannot be built. For CI/EGL-only builds without desktop headers, use a separate build directory and `JSD_HEADLESS_ONLY=ON JSD_AUTO_INSTALL_DEPS=0`; interactive SDL windows are not supported in such a minimal configuration. EGL/OpenGL runtime drivers are still required for graphics checks.

## Controls

| Variable | Purpose |
| --- | --- |
| CMAKE | CMake executable, 3.21+ |
| CC / CXX | C/C++ compiler selection |
| JSD_BUILD_TYPE | Release or Debug |
| JSD_BUILD_JOBS | Parallel compile jobs; default 4 |
| JSD_BUILD_DIR | Engine build directory override |
| JSD_INSTALL_PREFIX | Generated engine SDK destination; default engine directory |
| JSD_AUTO_INSTALL_DEPS | 0 disables OS package installation |
| JSD_HEADLESS_ONLY | ON permits missing desktop headers for EGL-only builds |

## Direct CMake

Run from the parent containing `jsd-game-engine`:

```bash
cmake -S jsd-game-engine -B engine-build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_LIBDIR=lib
cmake --build engine-build --parallel 4
cmake --install engine-build --prefix "$PWD/jsd-game-engine"
```

Normal builds produce the full engine SDK only. `-DJSD_BUILD_TESTS=ON` enables optional regression tests in the build tree.

Building the engine once and installing it elsewhere creates a reusable dependency for multiple games. Its CMake exports resolve the adjacent, source-built SDL package automatically. Shared library RPATHs and pkg-config prefixes are relative so the generated SDK can be relocated with its consumers.

## Audit the source release

```bash
# From a pristine jsd-game-engine source tree:
python3 tools/audit_source_package.py .
```

The audit detects native executable/object/archive signatures, compiled-library suffixes, Java/WASM binaries and build caches. Text shell/Python scripts remain executable; glTF .bin buffers, images and audio are data, not prebuilt programs. Auditing a tree after building will intentionally report its generated binaries; audit the pristine source tree or release archive.

## Runtime quality presets

Games apply the engine's settings through the renderer API. See [presets and autofocus](GRAPHICS_PRESETS.md).
