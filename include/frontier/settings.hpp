#pragma once
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace rf::gfx {
enum class AntiAliasing { Off, FXAA, SMAA, MSAA, TAA };
enum class ToneMapper { ACES, Reinhard, Neutral, Filmic };
enum class Quality { Off, Low, Medium, High, Ultra };
// Existing serialized values remain unchanged; Lowest is appended.
enum class TextureQuality { Low, Medium, High, Ultra, Lowest };
enum class GlobalIllumination { Off, AmbientProbe, ScreenSpace, Hybrid, ProbeLite };
enum class TessellationBackend { Automatic, Mesh, Hardware };
enum class GraphicsPreset { Minimal, Low, Medium, High, Max };
// Spatial replaces the cubic reconstruction with edge-adaptive upsampling and contrast-adaptive sharpening.
enum class Upscaler { Off, Spatial, Temporal };
// ATrous adds variance-guided wavelet filtering to the temporally accumulated stochastic direct light.
enum class Denoiser { Basic, ATrous };

inline constexpr float minimumViewDistance=32.f;
inline constexpr float maximumViewDistance=6400.f;

struct GraphicsSettings {
    AntiAliasing antiAliasing = AntiAliasing::FXAA;
    int msaaSamples = 4;
    TextureQuality textureQuality = TextureQuality::High;
    int anisotropy = 8;
    Quality shadows = Quality::Medium;
    float viewDistance = 200;
    Quality ambientOcclusion = Quality::Medium;
    Quality depthOfField = Quality::Off;
    float focusDistance = 12, aperture = 2, maximumBlur = 8;
    GlobalIllumination globalIllumination = GlobalIllumination::AmbientProbe;
    Quality illuminationQuality = Quality::Medium;
    Quality reflections = Quality::Off;
    Quality edgeFusion = Quality::Low;
    Quality terrainTessellation = Quality::Medium;
    TessellationBackend tessellationBackend = TessellationBackend::Automatic;
    bool wireframe = false;
    float renderScale = 1, sharpening = .15f, temporalWeight = .9f;
    Quality bloom = Quality::Off;
    float bloomThreshold = 1, bloomStrength = .12f;
    bool autoExposure = false, gpuProfiling = false;
    float exposureCompensation = 0, exposureAdaptation = 3;
    ToneMapper toneMapper = ToneMapper::ACES;
    float contrast = 1, saturation = 1, temperature = 0, vignette = 0;
    Quality motionBlur = Quality::Off, volumetricFog = Quality::Off;
    float motionBlurStrength = .5f, fogDensity = .015f, fogHeightFalloff = .12f;
    bool stochasticLighting = false;
    int directLightSamples = 8;
    bool autoFocus = true;
    float focusAdaptation = 6;
    float minExposureEV = -4, maxExposureEV = 4;
    // Strength of edge-aware exposure compensation; zero leaves local contrast untouched.
    float localExposure = 0;
    // Zero keeps the selected sampling rates. A target tunes GPU effect samples only.
    int gpuTargetHz = 0;
    bool worldRayReflections = false;
    // Weighted blended accumulation for AlphaMode::Blend surfaces; needs per-attachment blending (GL 4.0).
    bool orderIndependentTransparency = false;
    Upscaler upscaler = Upscaler::Off;
    // Lets Renderer::presentInterpolated synthesise frames from motion vectors between rendered frames.
    bool frameInterpolation = false;
    Denoiser denoiser = Denoiser::Basic;
    // Separable depth-aware blur of lit surfaces whose Material::subsurface is nonzero; quality sets the tap count.
    Quality subsurfaceScattering = Quality::Off;
    // Reservoir resampling replaces per-pixel light sampling in crowded tiles. It needs stochastic lighting and no MSAA.
    bool reservoirLighting = false;
    // Culls opaque instances and builds their indirect draw commands in a compute shader (GL 4.3+).
    bool gpuDrivenRendering = false;
    // Splits large opaque meshes into clusters and culls them against the frustum and backface cones on the GPU.
    bool meshletCulling = false;
    // Binds material maps through resident 64-bit handles (ARB_bindless_texture) instead of texture units.
    bool bindlessTextures = false;
    // Traces the sun against ReflectionBox proxies so shadow-map-free geometry still casts shadows.
    bool worldRayShadows = false;
    // Feeds the previous frame's screen-space bounce back into the gather so indirect light accumulates over several
    // bounces. Needs ScreenSpace or Hybrid global illumination with a nonzero illuminationQuality.
    bool multiBounceIllumination = false;
    // Replaces the screen-space gather with rays marched through a camera-centred world radiance volume (64 voxels
    // a side) that screen pixels feed each frame and that keeps what left the view. Needs ScreenSpace or Hybrid GI.
    bool worldIllumination = false;
    // Blended glass (Material::glassIOR) bends the scene behind it: the lit opaque scene is copied and sampled at a
    // position shifted by the refracted ray. Material::roughness frosts it through the copy's mip chain.
    bool screenSpaceRefraction = false;
    // Writes opaque instance and triangle identifiers to an RGBA32UI target after the depth prepass, for exact picking
    // and analytic attribute reconstruction (Renderer::pick). Shading stays forward. Needs no MSAA.
    bool visibilityBuffer = false;
    // Sun cascades become camera-centred pages-aligned clipmaps. Pages whose casters did not change are kept, so a
    // moving camera or a few moving objects re-render only the pages they touch. Terrain and scatter always re-render.
    bool pagedShadows = false;
    bool operator==(const GraphicsSettings &) const = default;
    static GraphicsSettings legacy();
    static GraphicsSettings low();
    static GraphicsSettings balanced();
    static GraphicsSettings high();
    static GraphicsSettings ultra();
    static GraphicsSettings minimal();
    static GraphicsSettings medium();
    static GraphicsSettings max();
};

struct Capabilities {
    std::string renderer, version;
    int major = 3, minor = 3, maxSamples = 1, maxTextureSize = 2048, maxTessellationLevel = 1;
    // Fragment texture units; the scene shader already uses sixteen, so reservoir reuse needs at least eighteen.
    int maxFragmentTextureUnits = 16;
    float maxAnisotropy = 1;
    bool anisotropicFiltering = false, hardwareTessellation = false;
    bool temporalAA = true, imageBasedLighting = true, localLights = true;
    bool hardwareRayTracing = false, vulkanBackend = false, vendorUpscaling = false, frameGeneration = false;
    bool gpuVirtualTexturing = false;
    bool instanceStreaming = false;
    // Context prerequisites for the GPU-driven paths. A flag is true only when the entry points resolved.
    bool computeShaders = false, shaderStorage = false, indirectDraw = false, bindlessTextures = false,
         perAttachmentBlend = false;
    // Slices of a 3D texture can be rendered to individually (FramebufferTextureLayer).
    bool volumeTargets = false;
    // Extensions the driver advertises for hardware the engine does not drive; reported for diagnostics only.
    bool meshShaderExtension = false, rayTracingExtension = false;
    // The engine has no mesh-shader path; the culling/draw path uses compute and indirect draws instead.
    bool meshShaders = false;
    bool nativeDirect3D12 = false;
    bool nativeDirect3D11 = false;
    bool fsr2Available = false, hdr10Output = false, variableRefreshPresentation = false;
    bool enhancedBarriers = false, variableRateShading = false;
    unsigned shaderModel{};
    std::uint64_t dedicatedVideoMemoryBytes{};
    // Device support is distinct from features used by the current frame.
    unsigned rayTracingTier{}, maximumFrameLatency{};
    bool waveOps{}, nativeFloat16{}, nvidiaAdapter{}, shaderExecutionReordering{};
    bool lowLatencyPresentation{}, unifiedMemory{};
    std::uint64_t localVideoMemoryBudgetBytes{};
};
struct SettingsReport {
    GraphicsSettings requested, effective;
    std::vector<std::string> adjustments;
};
int textureEdgeLimit(TextureQuality);
SettingsReport resolveSettings(GraphicsSettings requested, const Capabilities &caps);
const char *name(AntiAliasing value);
const char *name(Quality value);
const char *name(TextureQuality value);
const char *name(GlobalIllumination value);
const char *name(TessellationBackend value);
const char *name(ToneMapper value);
const char *name(Upscaler value);
const char *name(Denoiser value);
const char *name(GraphicsPreset value);
GraphicsSettings graphicsPreset(GraphicsPreset);
bool parseGraphicsPreset(std::string_view, GraphicsPreset &);
void writeSettings(std::ostream &, const GraphicsSettings &);
bool readSettings(std::istream &, GraphicsSettings &, std::string &error);
bool saveSettings(const std::filesystem::path &, const GraphicsSettings &, std::string &error);
bool loadSettings(const std::filesystem::path &, GraphicsSettings &, std::string &error);
} // namespace rf::gfx
