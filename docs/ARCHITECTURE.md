# Engine architecture

This workspace builds a native C++20 game-engine SDK for Linux and Windows.
It contains the reusable engine and its bundled build dependencies; a consuming
game remains responsible for its own application loop, gameplay, assets, and
saves. The public API is exposed through `<jsd/engine.hpp>` and the lower-level
`<frontier/...>` headers.

## System overview

The [rendered architecture overview](engine-architecture.png) combines the
build, component and frame-processing views. Its editable
[PlantUML source](engine-architecture.puml) contains those three diagrams;
render it with PlantUML to generate a separate image for each view.

![Engine build and runtime architecture](engine-architecture.png)

```mermaid
flowchart LR
    Game["Game / host application<br/>game loop, gameplay, saves"]
    Facade["Public SDK facade<br/>&lt;jsd/engine.hpp&gt;<br/>JSD API + Frontier compatibility"]
    Platform["Platform services<br/>SDL window and graphics context,<br/>capabilities, presentation"]

    subgraph Runtime["Engine runtime (jsd)"]
        ECS["ECS and scene graph"]
        Sim["Fixed-step timing<br/>and task scheduling"]
        Physics["Physics<br/>Jolt-backed, SI units"]
        Assets["Assets and project data<br/>glTF, images, .jsdproject"]
        Audio["Audio<br/>mixing and SDL device"]
        Shell["Game shell<br/>input, startup UI and menus"]
    end

    subgraph Graphics["Graphics API (rf::gfx)"]
        Renderer["Renderer API<br/>scene, materials, lights, UI"]
        Prep["Frame preparation<br/>geometry, visibility,<br/>streaming and pass setup"]
        Shaders["Shader programs<br/>GLSL / HLSL"]
    end

    subgraph Backends["Platform renderer implementations"]
        GL["Linux / non-Windows<br/>OpenGL 4.6 Core<br/>EGL offscreen fallback"]
        DX12["Windows default<br/>Direct3D 12"]
        DX11["Optional Windows build<br/>Direct3D 11 compatibility"]
    end
    GPU["GPU and display / offscreen target"]

    Game --> Facade
    Facade --> Platform
    Facade --> Runtime
    Facade --> Renderer
    Game -->|owns simulation and gameplay decisions| Runtime
    Assets -->|load or author scene data| Renderer
    Physics -->|body state and queries| Game
    Game -->|submits draws and environment| Renderer
    Renderer --> Prep
    Prep --> Shaders
    Shaders --> GL
    Shaders --> DX12
    Shaders --> DX11
    Platform --> GL
    Platform --> DX12
    Platform --> DX11
    GL --> GPU
    DX12 --> GPU
    DX11 --> GPU
```

The diagram shows logical relationships, not a requirement that every game use
every runtime service. In particular, the project document/runtime APIs are
engine facilities and do not imply that an editor or project player is part
of a game executable.

## Main layers

### Public API and host integration

- `<jsd/engine.hpp>` is the convenience include for game-facing runtime
  features and the renderer API. It exposes selected `rf` types in `jsd`
  while retaining the original `rf`/`frontier` source interfaces.
- `rf::Platform` in `include/frontier/platform.hpp` owns or wraps the window
  and graphics context, reports graphics capabilities, and presents frames.
  It supports desktop and offscreen configurations. Input polling is exposed
  through runtime input and game-shell APIs.
- `rf::gfx::Renderer` is the renderer-facing API. Games create meshes and
  textures, describe materials, environment and camera state, then submit
  scene and UI work. GPU-facing operations belong on the owning graphics
  context thread.
- The game owns the top-level loop and decides how input, simulation, asset
  loading, and rendering fit together. The starter in `starter/` demonstrates
  the intended setup and menu integration.

### Runtime services

The `include/jsd/` API and `src/runtime/` implementation provide optional
services around the renderer:

- **Simulation support:** ECS, scene graph, fixed-step timing, frame timing,
  and CPU jobs. These are building blocks; gameplay policy remains in the
  host application.
- **Physics:** `PhysicsWorld` wraps Jolt with bodies, contacts, force
  application, ray/sweep queries, fixed-step advancement, and interpolation.
  Public physical quantities use SI units.
- **Assets:** glTF/GLB and image loading, compiled textures, asset packaging,
  and project resource IO.
- **Project data:** document, mesh, terrain, simulation, capture, and
  `ProjectRenderer` APIs support engine project content. They do not contain
  arbitrary game logic.
- **Audio and effects:** audio mixing/device support, particles, strands,
  cinematics, and vehicle helpers are available independently of a specific
  game.
- **Game shell:** startup progress and a reusable menu UI can be used by a
  game; the host still handles its own page transitions and gameplay actions.

These services are not a mandatory monolithic runtime. Applications can use
the renderer alone, combine selected services, or provide their own systems.

### Graphics pipeline and backends

The `rf::gfx` API is implemented by platform-specific source sets selected in
`CMakeLists.txt`:

- **Non-Windows:** the OpenGL renderer in `src/` and `src/gl/` targets OpenGL
  4.6 Core. EGL is available for offscreen use and as a context fallback.
- **Windows default:** `src/dx12/` implements the native Direct3D 12 renderer,
  including resource management, scene passes, pipelines, lighting, and
  streaming.
- **Windows option:** configuring `JSD_NATIVE_D3D11` selects the Direct3D 11
  compatibility renderer in `src/dx11/`.

The renderer prepares scene data and executes backend-specific passes. The
implemented pipelines include geometry/depth and shadow work, opaque lighting,
transparency and particles, temporal and post-processing effects, and UI
composition. Exact passes and fallbacks depend on the backend, device
capabilities, and `GraphicsSettings`; see
[implemented features](FEATURES.md) and [modern rendering](MODERN-RENDERING.md).

Shaders are maintained alongside the backend implementations (`src/*.hpp`,
`src/gl/`, and `src/dx12/shaders/`, with a generated HLSL source for the
Direct3D 11 path). Build-time selection and shader compilation are handled by
the CMake configuration and its helper modules.

## Typical frame and data flow

```mermaid
sequenceDiagram
    participant App as Game application
    participant Platform as Platform
    participant Sim as Game/runtime simulation
    participant Physics as PhysicsWorld
    participant Renderer as gfx::Renderer
    participant Backend as Active graphics backend

    App->>Platform: Poll events / read dimensions
    App->>Sim: Update input and gameplay
    Sim->>Physics: Advance fixed simulation ticks
    Physics-->>Sim: Body states, contacts, query results
    Sim-->>App: Interpolated state for presentation
    App->>Renderer: begin(camera, environment)
    App->>Renderer: Submit scene draws, lights, particles and UI
    App->>Renderer: end()
    Renderer->>Backend: Execute configured render passes
    Backend-->>Renderer: Completed frame
    App->>Platform: present()
```

The exact loop is application-owned. `docs/INTEGRATION.md` describes renderer
and resource lifetimes, while `docs/PHYSICS.md` documents the simulation
contract.

## Build and packaging

The top-level CMake project gathers shared runtime sources and one selected
renderer source set into `jsd-engine-objects`. The same compiled objects feed
the shared `JSD::GameEngine` and static `JSD::GameEngineStatic` targets.
Standalone SDK builds install public headers, CMake package metadata, runtime
dependencies, and the game starter. Regression tests are opt-in through
`JSD_BUILD_TESTS`; platform-specific graphics tests are selected with the
renderer configuration.

Build dependencies and platform setup are described in [BUILDING.md](BUILDING.md);
consumer setup and API lifetime constraints are in [INTEGRATION.md](INTEGRATION.md).
