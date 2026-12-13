# Compiled shader startup cache

`Renderer(Platform&, GraphicsSettings, RendererStartup)` and the Context overload
accept optional startup settings. Existing source calls remain valid.
`RendererStartup` controls `cacheShaders`, an optional `cacheDirectory` root and
an optional progress callback. `ShaderBuildProgress` reports phase, completed,
cached and compiled counts. Its callback is detached when constructor startup
finishes, so application splash objects may then be destroyed safely.
`Renderer::shaderCacheStatistics()` exposes cumulative supported/enabled status,
loaded/compiled/stored/rejected counts and load/compile timings.

Linux uses OpenGL 4.6. A driver-supplied binary format and program binary entry
points are required for cache use. Source linking requests PROGRAM_BINARY_RETRIEVABLE_HINT;
restoration verifies GL_LINK_STATUS. Exact source/stage and engine/driver/device
fingerprints isolate entries. Headers, lengths, formats and payload checksums
are validated before calling the driver. Rejected binaries compile from source.
Uniform values and bindings are initialized by normal rendering code after load.

Writes use closed temporary files and atomic rename. Concurrent app instances
may reuse an existing winner. Cache errors do not make renderer startup fail.
The driver namespace is bounded to 256 entries / 256 MiB; individual binaries
are bounded to 64 MiB. Cache location follows XDG_CACHE_HOME/HOME.

Windows packages DXC-compiled DXIL at build time. Renderer startup creates the
scene mesh, foliage, transparency, particle and display pipelines. Full warmup
also prepares the shadow pipelines. Debug wireframe variants are created when
used or when wireframe is selected at startup.

`deferOptionalWarmup` prepares the configured render paths before restoring any
unused variants. Call `warmupDeferredShaders` from the loading screen to finish
optional work. The caller can stop between driver operations through its progress
callback. A later call considers only the programs or pipelines still missing.
Configured opaque, cutout and glazing materials remain ready for the first draw.

Drivers with single-PSO cache support can restore compiled pipeline blobs from
LOCALAPPDATA. Each adapter family has a fixed set of filenames. Root signature
and bytecode fingerprints, payload checksums and Direct3D's compatibility
validation guard reuse. If a shader or driver changes, the affected pipeline is
created again from the embedded DXIL. Each pipeline blob is limited to 8 MiB.

JSD_SHADER_CACHE_DIR overrides the root and JSD_SHADER_CACHE=0 disables disk
caching on both platforms.

`Platform(headless, width, height, fullscreen, title)` can create a desktop window
in fullscreen before GL initialization. Existing constructor source calls retain
their windowed default. A loading callback must preserve GL state if it draws;
the colony splash does so, including framebuffer, viewport, texture/sampler,
program, VAO/buffer, blend and enable state. GL calls stay on the context thread.

Rebuild SDK consumers after this C++ API update. Program caches are local derived
data, not portable game assets. Reference: Khronos OpenGL program binary API,
https://registry.khronos.org/OpenGL-Refpages/gl4/html/glProgramBinary.xhtml
