# JSD Game Engine 0.5.180

The glTF loader exposes active `KHR_lights_punctual` instances in `SceneAsset::lights`. Each instance references a scene node. `GpuScene::draw` samples the light transforms with the animation pose. Rigid models expose chassis-space lights through `GpuRigidModel::lights()`. Call `drawLights(root, idBase)` once per instance, or submit the individual sources yourself for switched circuits. Apex Relay handles its own vehicle circuits.

The renderer accepts `LightFalloff::Punctual` for point and spot sources and `LightType::Directional` for parallel illumination. The optional range uses zero internally for unbounded emission. `frontier/punctual.hpp` provides the CPU transform, validation and attenuation helpers. Imported project objects carry the `khrPunctual` component. For these objects the serialized brightness field stores candela or lux directly.

Dense light grids store a single ordered index list for adjacent tiles in the same row and depth slice when their contributors match. Read each tile through its own offset and count. The statistic `lightTileReferences` counts logical references, while the uploaded index buffer can be smaller. Small or narrow light footprints still use the direct layout.

The driving shutter uses linear camera depth on all three backends. Nearby pavement and scenery receive speed blur. Blur fades from 12 to 40 metres, with a matching cutoff for individual samples and speed-sensitive material filtering. The optical focus control is independent.

The OpenGL frame coordinator lives in `src/pipeline.cpp`. Its render targets,
draw preparation, scene passes, resolve and readback are in `src/gl`. The
Direct3D 12 implementation under `src/dx12` has separate modules for frame
targets, scene passes, pipeline setup, lighting and resource streaming. Its
HLSL entry point includes the shader stages from `src/dx12/shaders`.

The image graph in `src/render_graph.hpp` compiles pass dependencies, rejects
cycles and reuses equal-format, equal-size images after their last read. It
orders the OpenGL scene, AO and post chains, the DX11 scene and the DX12
post chain. Resource histories, vendor SDK boundaries and cross-queue state
remain explicit. Ordered GL attachment writes have implicit visibility.
DX11 unbinds attachments before sampling and DX12 emits transitions.

The depth pass uses estimated solid coverage and vertex cost. Contact shadows
and other required depth consumers still take priority. GL shares packed
instances across passes and writes the temporal mask in built-in transparent
materials. DX11 uses a bounded group of large occluders. DX12 can reuse one
indirect argument stream for depth and color. The graphics queue still draws
triangles while compute can prepare particles, evaluate AO, integrate shadowed
fog and reduce near-cascade depth bounds. Set `JSD_D3D12_ASYNC_COMPUTE=0`,
`JSD_D3D12_INDIRECT=0` or `JSD_D3D12_BUNDLES=0` before device creation to
disable individual paths for profiling.

Use `ParticleStyle::PrelitRain` for inexpensive streaks with caller-supplied
linear color and opacity. The renderer still tests scene depth. Use
`ParticleStyle::Rain` when the material needs dynamic lighting.

Windows uses native Direct3D 12 for desktop windows and offscreen rendering.
The renderer prefers a discrete NVIDIA DXR adapter, then other discrete
DXR adapters, other discrete hardware and integrated devices. Set
`JSD_D3D12_ADAPTER_LUID` to an eligible adapter ID to override this choice. Its
minimum is feature level 12_0, Shader Model 6.6 and Resource Binding Tier 3.
It uses DXC-compiled HLSL, directly indexed resource descriptors, default-heap
geometry and textures, and a flip-discard swap chain. Enhanced barriers and
variable-rate sky shading depend on adapter and driver support. The optional
Agility SDK 1.621.0 enables a Shader Model 6.10 resolve on drivers that support it.
See [Windows builds](docs/WINDOWS.md) for toolchain setup.

The Windows pipeline shades into a linear HDR target using PBR materials,
automotive clear coat, image-based lighting and local lights with directional
shadow maps. The display resolve applies HDR bloom, tone mapping and FXAA.
It composites the HUD after the scene resolve, so scene capture can exclude it.
Native Direct3D 12 supports temporal anti-aliasing, velocity-based motion blur
and screen-space reflections. On DXR 1.1 adapters, supply the city's oriented
`ReflectionBox` array to `setReflectionGeometry` and set `useReflectionGeometry`
in the environment. World-ray shadows and reflections can be enabled separately.
Static instances share one bottom-level acceleration structure. Thin signs
contribute reflections without casting solid shadows. A wave32 kernel reduces
reversed depth at both 4×4 and 16×16 in one dispatch on eligible devices.
The optional NGX backend consumes HDR scene color, reversed depth and unjittered
motion before exposure and tone mapping. Set `JSD_DLSS_ROOT` and
`JSD_DLSS_PROJECT_ID` in the CMake cache for an x64 Windows SDK build.
When GPU timing is enabled on NVIDIA DXR 1.1 at Ultra texture quality and
a 30 Hz target, the renderer bounds reflection, shadow, fog and postprocessing
work by internal render scale. The full fixed reference uses a zero target.
An optional sky mask shares the diffuse irradiance atlas. Set `skyMaskSize`
to its edge length and pack the XZ slices horizontally above the mask. The
green channel stores coverage. Red stores coverage times the normalized
elevation above the volume origin, in units of vertical spacing times the
plane count. Alpha stores the soft obstruction from nearby building walls
and blue stores its premultiplied height in the same units. Zero these two
channels for deck-only data. The original vertical layout remains valid
with size zero.

The Direct3D 11 compatibility renderer uses
FXAA and HDR bloom. Graphics settings report the passes available on the
active renderer.

Linux desktop and offscreen rendering prefer OpenGL 4.6 Core. A failed
context request retries 4.5 Core, with the same required function checks.
The 4.5 path compiles the built-in shader catalogue as GLSL 4.50 before
caching it and skips SPIR-V specialization. Anisotropic filtering on 4.5
requires the ARB or EXT extension. The startup window uses GLSL 4.50
on both versions. The game reports the actual driver version.
Linux prefers the hardware driver and can retry through EGL on X11. Its HDR
scene resolves temporal history before metering, bloom and tone mapping.
`Platform::graphicsDriver()` reports the active renderer on either platform.
`Platform::graphicsAdapters()` also reports Windows DXGI adapter capabilities.
For the Godot and Bevy source references, see [renderer notices](licenses/Renderer-upstream-MIT.txt).

### Built-in shader artifacts

The Windows build embeds DXIL from DXC. The separate Direct3D 11 SDK build
embeds ten Shader Model 5 DXBC stages. A host executable invokes the Windows
SDK compiler. Cross builds without a Windows emulator use the system compiler
at runtime. Select this compatibility path with
`-DJSD_DX11_RUNTIME_COMPILER=ON`.

On Linux, CMake looks for a native shaderc shared library. With
`-DJSD_GL_SPIRV=AUTO` (the default), a host catalogue expands the same
source strings and common lighting fragments used by the renderer.
The build compiles them to OpenGL SPIR-V, matches interstage locations and
embeds the modules and uniform table. The GL driver still specializes and
links programs. Custom shaders, bindless vendor extensions and rejected
specializations use GLSL. Shaderc is only needed during the build.

* Use `-DJSD_GL_SPIRV=ON` to require offline compilation in CI.
* Use `-DJSD_SHADERC=/path/to/libshaderc.so.1` to select the host library.
* Use `-DJSD_GL_SPIRV=OFF` for a source-only build, or set the environment
  variable `JSD_GL_SPIRV=0` to compare the GLSL path on an existing build.

Mesa 25.0 can crash when exporting program binaries for SPIR-V shaders.
The engine uses cached GLSL on Mesa when program serialization is active.
For driver validation, set `JSD_SHADER_CACHE=0` to test direct SPIR-V
specialization on Mesa without saving a program binary.

The boost pass combines variable-length radial blur with a vignette and animated peripheral streaks.
A screen-space subject ellipse keeps the vehicle or cockpit sharp by sampling the resolved HDR
scene before depth of field and motion blur.

The OpenGL renderer supports a clipped horizontal reflection capture for nearby
water, half-resolution ambient occlusion with depth- and normal-guided filtering,
parallax room cards and shared particle trajectory sampling. Existing render
settings select the cost of the ambient occlusion and reflection passes.

An independent native C++20 engine for Linux and Windows. The source SDK contains the engine, bundled dependencies and optional regression tests.

Version 0.5.122 packs the four side frustum planes for simultaneous tests
on x64 and AArch64. Hierarchy traversal can still skip individual planes.
Parallel range jobs queue work in batches with one completion state and use
the same worker pool as standalone jobs.

Set `Environment::speedEffects` for radial zoom blur and animated peripheral streaks with variable width and length. The pass reads the HDR scene after temporal resolve and lens effects, before bloom and tone mapping. Both strengths default to zero.

Version 0.5.76 resolves residual edges at display resolution after temporal accumulation so a settled camera retains edge smoothing. `Renderer::captureRgba()` reads the finished scene before queued UI when called between `render()` and `end()`.

Version 0.5.74 holds temporal projection samples steady once the camera settles. Moving objects continue to use temporal reprojection. Virtual materials blend across mip boundaries when their fine pages are resident and retain the existing asynchronous feedback budget.

JSD 0.5.163 keeps an ordered mesh residency list on OpenGL. Submitting or
requesting a resident mesh pins it through the current frame. Interactive
retirement releases at most 48 meshes per frame on GL and D3D11. D3D12
skips pipeline warm-up on changes confined to internal render scale.
The shared projector distribution resolves nearby low-beam cores.
The driving shutter favors the lower viewport and bright moving highlights
with the same number of samples per pixel at maximum exposure.

JSD 0.5.162 separates the raster margin from the streaming guard. Camera draws
allow two internal pixels at the frame edge where temporal jitter is possible.
Off-camera shadow casters are tested against the lit view or the influence
of a local light. OpenGL keeps independent reflection, probe and paged shadow
coverage. Windows and Linux share speed-dependent motion-vector limits.
Driving startup can defer selected GL effects until the application is ready
to service load-screen events. Binary cache maintenance runs in batches.

JSD 0.5.161 groups opaque OpenGL instances by mesh level and camera visibility, and adds bounded reusable effect slots in frontier/object_pool.hpp.

JSD 0.5.160 gates scene work at the active inspection stage. Wireframe and solid use position transforms, vertex mode shows deformed normals, and surface mode reads materials without lighting. UI composition stays outside the scene graph.

JSD 0.5.159 adds filtered sun caustics for moving water, stabilizes waterfront reflections, improves shadow and atmospheric filtering, and updates the ACES display and bloom response.

JSD 0.5.158 splits oversized deferred rigid primitives at triangle boundaries before staging. Each upload fits 3 MiB including vertex and index data. Consecutive parts marked `continuation` share the preceding primitive's material, transform and motion identity. Request and draw every batch. The per-frame staging and residency budgets are unchanged.

Rigid glTF models can defer a named detail level through the optional node prefix passed to `GpuRigidModel`. `Renderer::stageIndexedMesh` retains the shared vertex and triangle buffers and uploads both under the mesh streaming budget. Request the detail meshes before drawing, and submit a complete resident detail level while they upload. Primitives shared with resident nodes stay resident from model load.

When the staged geometry cache approaches its memory limit, pending uploads can replace the least recently requested or drawn meshes. Meshes requested or submitted for the current frame stay resident. The cache retains CPU geometry for future requests.

**No compiled executables, libraries, object files, Gradle wrapper JARs or build caches are distributed.** All engine, SDL2 and Jolt code is built locally; cgltf/stb/SMAA source is compiled as part of the engine. Images, meshes and audio are runtime input data.

Windows builds stage the source-built SDL DLL beside the engine DLL and tests for the selected configuration. Incremental builds also restore a missing runtime DLL. The Windows OpenGL loader checks invalid function addresses before trying the driver DLL's exported functions.

Version 0.5.62 keeps compilation output to target progress and diagnostics. The per-configuration build log and summary remain available on Linux and Windows.

Version 0.5.59 converts authored render triangles to indexed, editable project meshes while retaining normals, UVs and vertex colors. Dense project meshes avoid temporary triangulation allocations in viewport uploads and ray picking. Picking follows assembly visibility and its animated state.

Version 0.5.58 fixes indexed and meshlet instance placement when a pass combines CPU fallback geometry with compute-driven draws. Both paths use the same instance indices in shadow, depth, and color rendering.

Version 0.5.57 reuses persistent instance data across depth, shadow, and color draws within a frame. Spotlight maps drop stale caster results when an update is deferred. Meshlet draws honor reflection and shadow participation, and clustered bounds account for shear. Sun proxy shadows fade in at the edge of mapped coverage. Volumetric fog uses the active cascades and each spotlight map's fade. Set a glass slab thickness of zero to retain ordinary blending and use `Renderer::presentLatest()` to restore the most recent real frame after interpolated presentation.

Version 0.5.56 adds opt-in modern rendering paths. Each one is a graphics setting that falls back, with a recorded reason, when the context cannot support it: weighted blended transparency, a spatial upscaler with motion-vector frame interpolation, an à-trous denoiser, filmic tone mapping, subsurface scattering, reservoir light sampling, compute-driven culling with meshlet clusters, bindless materials, ray-traced sun shadows, strand hair (`Renderer::hair`), multi-bounce and world-volume indirect light, screen-space glass refraction, a visibility buffer with `Renderer::pick`, and paged sun shadows. Mesh shaders, hardware ray tracing, DLSS/XeSS and neural radiance caching are reported by `Capabilities` but not implemented. The release also removes repeated work in the shadow, fog, particle, terrain and strand code. [Modern rendering](docs/MODERN-RENDERING.md)

Use `Renderer::createMeshPreviews()` between frames to render up to four groups of resident meshes into a two-column UI atlas. The renderer fits one camera to the mesh bounds so variants can be compared at the same scale. It renders directly to a texture using studio lighting and the supplied material maps. Render tiles with `imageRegion()` and release the atlas with `destroyTexture()` when it is no longer needed.

Register up to eight object-local impact marks with `Renderer::surfaceDamage()` after `begin()`. Reuse the returned frame-local handle on the affected mesh draws. The shared instance buffer selects the marks in the vertex shader. The color, depth and shadow passes use the same deformation, and the material pass adds paint abrasion or fractures. The physics contact view now includes contact normals and tangential velocity for scrape effects.

Use `QueryFilter::staticOnly` on a ray or a swept volume to test static geometry. The query skips moving bodies in the broad phase, so passing cars and loose props do not shorten a cinematic camera shot.

Version 0.5.49 adds signed 16-bit mono WAV loading, linear PCM voice playback and a one-pole filter in `jsd/pcm_audio.hpp`. Load assets before starting an audio device. Keep PCM buffers immutable during playback and use one voice per playback cursor. Hosts can use these primitives from a raw audio callback with no allocation or locking.

Use `repairLoopSeam` and `pcmRms` at loading time to prepare existing loop recordings. `PcmVoice::seekLoop` aligns a loop to a shared clock, and `nextLoopFiltered` reduces aliasing when the loop plays faster than its source rate.

Set `WorldSettings::collectContactMotion` to read the latest step's estimated normal contact impulses and tangential sliding speeds through `PhysicsWorld::contactMotion()`. The view belongs to the physics thread and stays valid until the next step.

Version 0.5.48 bounds linear opaque reflectance and adds directional diffuse wrap for thin foliage and skin. Low ambient occlusion samples four nearby depths in the ambient lighting pass. The same pass applies distance haze to the combined direct and indirect result. Grounded vehicle render bases can blend towards an existing support plane, while exponential damping uses elapsed time for movement and camera transitions.

Use the green channel of an existing ORM map for local roughness variation, red for material occlusion and blue for metalness. Alpha can carry retained water. Author diffuse wrap as `Material::diffuseWrap` or the optional `engine.diffuseWrap` value in a JSD project material. Zero selects Lambertian cosine weighting. A value around 0.3 works for thin leaf material with the light behind it.

Version 0.5.47 adds a Windows platform option for a Mesa OpenGL driver backed by Direct3D 12. Indexed and non-indexed mesh draws share instance buffer storage on drivers that support base-instance draws. Render profiles can track instance uploads and buffer allocations. Combined Apex Relay updates include a native Windows build and rollback verifier.

Version 0.5.46 adds authored mip chains and optional sparse virtual textures for opaque PBR materials. On desktop OpenGL 4.2 or newer, visible fragments report page demand to a small feedback image. The engine takes asynchronous readbacks, uploads up to six pages per frame, and uses a bounded physical cache with resident coarse mips. Page gutters respect repeating material coordinates. The same material pass supports world-space triplanar mapping and mesh UVs. Applications can supply ordinary maps for OpenGL 3.3 and the minimal renderer. Driving warmup prepares the virtual material shader and the lens now uses depth-aware sampling and optical-distance autofocus.

Version 0.5.45 adds `Draw::tireContact` for hub-centred wheel meshes. The radius and compression are measured in metres. The vertex shader flattens the loaded shoulder while the upper tread and sidewalls keep their shape. This uses the existing GPU instance buffer and shares its deformation with the color, depth, shadow, and motion-vector passes.

Version 0.5.44 adds an opaque material control for indirect specular. Dry surfaces can suppress environment, probe, and traced reflections while retaining the direct-light response. The reflection pass skips tracing when the weight is zero. The geometry buffer carries the weight in the existing surface channel. Local lights can also set their fog scattering weight independently of their direct illumination.

Version 0.5.43 adds optional water displacement in the mesh vertex shaders. Swells and shallow ripples use world-space phase and analytic normals. The depth pass and motion vectors use the same displacement as the color pass.

Version 0.5.42 separates opaque direct lighting from the ambient resolve. The renderer evaluates diffuse lighting once, traces one screen-space reflection intersection for both material lobes, and uses mapped or contact shadows according to each receiver. The optional world-space reflection fallback traces static oriented boxes on the GPU. Texture streaming uploads large mips in bounded slices and publishes complete mips. Driver-specific shader binaries are compressed when the saved size warrants it.

Version 0.5.41 adds `PhysicsWorld::staticTriangleMesh` for fixed collision geometry. It accepts world-space vertex triples with winding toward the colliding side. Dynamic bodies, ray casts, and sphere sweeps can use the resulting surface.

Version 0.5.40 lets each local light set its contact-shadow reach and confines mapped spotlight contact tracing to the caster's immediate surroundings. A moving mesh can restrict its projected shadow to one named spotlight. Frame captures can also stream binary PPM images directly into an offline encoder.

Version 0.5.39 filters sun shadows in metres across overlapping cascades. High and Ultra use one mapped solar penumbra. Local reflection probes support 64, 128, and 256 pixels per cubemap face. Applications can keep moving objects out of those captures and specify the normal-incidence reflectance of coated glass. Graphics settings can be written to and read from a profile stream.

Version 0.5.37 supports animated startup images and determinate shader progress in the game shell. Applications can opt into `RendererStartup::warmup = ShaderWarmup::Configured` to load the programs for the active graphics settings. Deferred programs use the same driver-specific cache on first use. Compatible 0.5.36 shader binaries can be restored. The batched UI renderer also supports antialiased rounded panels and meters.

Version 0.5.36 adds shutter-scaled motion blur with adaptive sampling, linear-depth rejection, and removal of temporal jitter from motion vectors. `Environment::motionBlurScale` controls the shutter contribution per frame.

Version 0.5.35 adds UI-only frames, batched atlas rectangles, query-only sphere sweeps, and tighter frustum culling for scene meshes. Glass uses its angle-dependent opacity in temporal reconstruction and blends from the first frame on the minimal path.

Version 0.5.34 adds an optical index for blended glass. The renderer uses Fresnel reflectance to balance the reflection and the transmitted color. Glass can reflect sky and local captures without requiring the opaque screen-space trace. [Glazing](docs/MODERN-LIGHTING.md#glazing)

Version 0.5.33 adds linear emitters to point lights and spotlights. The renderer uses the authored fixture length and orientation to shape glossy highlights. [Linear emitters](docs/MODERN-LIGHTING.md#linear-emitters)

Version 0.5.32 adds angle-dependent opacity for blended materials and lets each streamed atlas specify its coarse mip size. Architectural glazing can show modeled rooms through the front of a pane and increase the pane's contribution as the camera moves along the façade. [Glazing and façade atlases](docs/MODERN-LIGHTING.md#glazing)

Version 0.5.31 improves temporal reconstruction, edge sharpening and glossy material filtering. It adds depth-tested light sprites for distant fixtures and distance-weighted spotlight shadows. [Anti-aliasing](docs/GRAPHICS_PRESETS.md#anti-aliasing) · [Distant fixtures](docs/MODERN-LIGHTING.md#distant-fixtures)

Version 0.5.30 improves spotlight shadow caching for moving vehicles and streamed scenery. The Windows build launcher can sign and verify binaries before tests or installation. [Modern lighting](docs/MODERN-LIGHTING.md#shadows-for-moving-vehicles) · [Build output](docs/BUILDING.md#build-output)

Version 0.5.29 streams verbose build logs and reports binary and library sizes, version tags, and stage durations from the Linux and Windows launchers. [Build output](docs/BUILDING.md#build-output)

Version 0.5.28 decouples the photographic sky and image-based lighting, adds height-based aerial perspective, and keeps small authored fog volumes visible at coarse ray-march settings. Cached probes refresh as the sun and image lighting change. [Modern lighting](docs/MODERN-LIGHTING.md)

Version 0.5.27 adds filtered metre-scale material detail, water-retention masks, prioritized streaming for packed material textures, roughness-aware reflection history, and refined sun and spot shadows. [Modern lighting](docs/MODERN-LIGHTING.md)

Version 0.5.26 adds budgeted geometry and texture mip streaming, blended local reflection probes, separate temporal resolves for screen-space reflections and indirect light, per-pass GPU queries, and subject focus per camera. See [Modern lighting](docs/MODERN-LIGHTING.md).

Version 0.5.25 adds an engine-owned title menu and a startup splash that reports shader compilation and cache restores. New games can start from the [game starter](docs/GAME-STARTER.md).

Version 0.5.24 reuses the sun shadow atlas when the projection and shadow casters match. Shaders skip lighting work with zero contribution and the renderer skips unused reflection mipmaps and empty transparency passes.

Version 0.5.23 renders guide-line quads with shared corners and skips procedural material calculations whose contributions are zero.

Version 0.5.22 aligns Linux build/dependency launchers and the Windows build driver
with the current engine version. All project, cache and SDK checks remain active.

Version 0.5.20 adds a detailed, filtered corridor deck recipe (17) with plated
tiles, fasteners, grip tread and material response. See
[Corridor deck](docs/CORRIDOR-DECK-0.5.20.md).

Version 0.5.19 retains the object-mapped PhotovoltaicCells material (16), with filtered
cell seams, bus conductors and coated silicon response. The consumer provides
the collector basis so cell patterns follow motion. See [Photovoltaic surfaces](docs/MATERIALS-0.5.18.md).

Version 0.5.17 adds pressure plating and transparent solar-filter materials.
See [Pressure surfaces](docs/MATERIALS-0.5.17.md).

Version 0.5.16 adds optional persistent compiled-program caching, startup progress
callbacks and fullscreen-at-creation window options.
See [Shader startup cache](docs/SHADER-CACHE-0.5.16.md).

Version 0.5.15 adds GPU-instanced, depth-tested engineering guides with retained
segment buffers and parallel CPU preparation. See [Native guides](docs/GUIDES-0.5.15.md).

Version 0.5.14 adds thread-safe live audio voice updates with smoothed channel
gains, retaining clip position while the camera moves or sound presence changes.
See [Live audio](docs/LIVE-AUDIO-0.5.14.md).

Version 0.5.12 fixes Windows consumer definitions, executable paths and file-clock
cache portability. It retains the aperiodic materials from 0.5.11.
See [Windows changes](docs/WINDOWS-0.5.12.md).
See [SURFACES-0.5.11.md](docs/SURFACES-0.5.11.md) for API details.

Version 0.5.13 adds an optional directional sky sphere with filtered, stable
stars, atmospheric visibility and camera/FOV/aspect reprojection.
See [Sky sphere](docs/SKY-SPHERE-0.5.13.md).

### Sky and directional shadows in 0.5.137

The OpenGL, Direct3D 11 and Direct3D 12 backends share the sky equations in
`src/dx12/shaders/celestial_model.inc`. The solar and lunar directions are
world-space unit vectors. Use `rf::gfx::cloudTransmission` from
`frontier/detail/sky_clouds.hpp` once per sky update to estimate cloud
transmission toward a light from the camera. This samples the two largest
cloud scales. Smaller details affect only visible vapour. The client sets
the final directional intensity and star contrast. Cloud quality selects the
detail limit, and bloom controls the solar lens effects.

Sun maps use a common light-space basis and a nearby grid origin. Moving
the camera by a fraction of a texel no longer rotates the light projection
at large world coordinates. Geometry can supply dedicated opaque shadow
casters independently of the visible model.

## Editable engine projects

The separate editor and generic portable project APIs remain supported. The retired sample-specific terrain generators are no longer supported. See [Project format and workflow](docs/JSDPROJECT.md).

## Use

```bash
# From this jsd-game-engine directory:
./build.sh                         # source build + local shared/static SDK install
./build.sh debug                   # debug build
./test.sh                          # engine-only regression/render checks
```

There are no parent-level wrappers or required files. Engine tests use source fixtures; no sample scene is required.

The default build uses bundled dependency source and does not fetch code. If compiler/build tools or desktop development headers are missing, the scripts run `install_deps.sh`. OS package installation requires network/admin access; normal compilation/install stays inside the workspace. Set `JSD_AUTO_INSTALL_DEPS=0` if your toolchain/headers are already provisioned. The GPU driver, glibc and OS window/audio libraries are system prerequisites.

`JSD_BUILD_JOBS=8` selects parallelism and `CMAKE=/path/to/cmake` selects CMake 3.21+. `JSD_INSTALL_PREFIX=/your/sdk` selects an SDK destination. The engine is compiled once into PIC object files, reused by its shared/static outputs. Both variants use the same source-built SDL shared runtime. [Build details](docs/BUILDING.md).

See [Lunar-colony SDK cleanup](LUNAR-COLONY-SDK-0.5.22.md) for migration details.

## External game dependency

After `./build.sh`, headers and generated libraries/configuration are installed into this directory. These generated files are local build products; they are excluded from the source release.

```cmake
find_package(JSDGameEngine 0.4 CONFIG REQUIRED
    PATHS "${CMAKE_CURRENT_SOURCE_DIR}/../jsd-game-engine" NO_DEFAULT_PATH)
add_executable(my-game src/main.cpp)
target_link_libraries(my-game PRIVATE JSD::GameEngine)
```

Use JSD::GameEngineStatic for the static engine archive. It still links the source-built SDL shared runtime. Jolt is linked automatically. The source package has no game dependency; use the engine alone or keep games alongside it. Direct source-mode CMake also works before SDK installation. [Integration](docs/INTEGRATION.md).

## Features retained

- Off/FXAA/SMAA/MSAA/TAA, texture quality, anisotropy, directional shadows, view distance, SSAO, DOF, screen-space GI/SSR, edge fusion and CPU/GPU terrain tessellation.
- HDR PBR/IBL, bloom, exposure, tone mapping, grading, fog/clouds, motion vectors/blur, temporal reconstruction, wind, clearcoat, triplanar mapping and instancing.
- Dust, steam, sparks, sand and colliding mesh gravel; cinematic camera, textured UI and finite framebuffer diagnostics.
- Jolt physics, ECS/hierarchy, fixed-step simulation, input, jobs/task graph, glTF animation/CPU skinning, image/HDR/WAV loaders and stereo positional audio.
- Indexed static geometry, streaming mesh updates, shared per-frame preparation, cached uniforms and optimized post-processing from 0.4.1.

[Feature algorithms and limits](docs/FEATURES.md), [modern rendering extensions](docs/MODERN-RENDERING.md), [particle API](docs/PARTICLES.md), [performance](docs/PERFORMANCE.md). World reflection rays use the OpenGL fragment pipeline and a GPU buffer texture. [Lighting details](docs/MODERN-LIGHTING.md)

## Compatibility and requirements

Frontier/JSD public headers, original settings and Frontier::Engine / JSD::GameEngine shared/static CMake targets remain. Recompile consumers when updating the SDK. The RED FRONTIER 0.1 adapter remains included. Existing Platform constructors retain their old display defaults.

Validated on Linux x86-64, GCC14.2, CMake3.31.6 and Mesa EGL/OpenGL3.3/4.5. Desktop OpenGL3.3+ is required at runtime; GL4 enables hardware tessellation. Source builds use your own compiler/system ABI; the distribution imposes no prebuilt glibc/libstdc++ version floor. A C/C++20 toolchain and OS development headers are needed; see BUILDING.md. Other architectures/platforms are unvalidated.

Original code/assets use LICENSE.txt; dependencies retain their own licenses. SDL2 source provenance and its omitted precompiled Android helper are recorded in third_party/SDL2/SOURCE.json. See [engine third-party notices](docs/THIRD_PARTY.md). The package audit rejects compiled-code signatures and library/object suffixes before release.

The renderer exposes Minimal, Low, Medium, High and Max presets and supports autofocus for depth of field. See [presets and autofocus](docs/GRAPHICS_PRESETS.md).

Rover wheel direction, circumference-based rotation and ground contact are corrected in the [rover physics update](docs/ROVER_PHYSICS.md).

The [SI physics layer](docs/PHYSICS.md) now provides density-based mass/inertia, gravity, force/torque, stable damping/drag, fixed-step scheduling and swept cinematic motion. [Physical camera and photometry](docs/OPTICS.md) add metre-based lenses, shutter/ISO exposure and lumen/lux lighting without changing legacy defaults.

Minimal now uses a 320 m horizon and a 256 px Lowest world-texture tier, with compact forward rendering and coarse distant terrain. [Settings, diagnostics and trade-offs](docs/MINIMAL_RENDERING.md).
