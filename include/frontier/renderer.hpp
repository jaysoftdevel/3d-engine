#pragma once
#include <array>
#include <iosfwd>
#include "math.hpp"
#include "optics.hpp"
#include "platform.hpp"
#include "settings.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace rf { class Jobs; }

namespace rf::gfx {
inline constexpr const char *Version = "0.5.175";
struct MeshId {
    unsigned value = 0;
    bool operator==(const MeshId &) const = default;
};
struct TextureId {
    unsigned value = 0;
    bool operator==(const TextureId &) const = default;
};
struct VirtualTextureId {
    unsigned value = 0;
    bool operator==(const VirtualTextureId &) const = default;
};
using PreparedMipChain = std::vector<std::vector<unsigned char>>;
enum class TextureBlocks { None, BC1, BC5Normal, BC7 };
enum class TexturePriority { Visible, LookAhead };
std::vector<unsigned char> compressBc1(int width,int height,std::span<const unsigned char> rgba);
std::vector<unsigned char> compressTextureBlocks(TextureBlocks,int width,int height,std::span<const unsigned char> rgba);
// BC5 stores tangent X and Y. Use it only when Z can be reconstructed in the positive hemisphere.
bool supportsTwoChannelNormals(std::span<const unsigned char> rgba);
struct ImageRegion { float u0=0.f,v0=0.f,u1=1.f,v1=1.f; };
struct EnvironmentId {
    unsigned value = 0;
    bool operator==(const EnvironmentId &) const = default;
};
struct Vertex {
    V3 p, n;
    Color c{};
    float u = 0, v = 0;
};
struct IndexedTriangles {
    std::vector<Vertex> vertices;
    std::vector<unsigned> indices;
};
// Reuses recent identical vertices without changing triangle order or crossing attribute seams.
IndexedTriangles indexTriangleSoup(std::span<const Vertex> vertices);
struct Transform {
    V3 position{}, scale{1, 1, 1};
    float yaw = 0;
    float pitch = 0, roll = 0;
};
// Pavement uses world metres in XZ. WeatheredUV keeps the authored coordinates
// of fitted surfaces such as bridge castings and sidewalk joints. Both add
// world-anchored variation to color, roughness and moisture on opaque surfaces.
enum class TextureProjection { UV, Triplanar, Pavement, WeatheredUV };
enum class AlphaMode { Opaque, Mask, Blend, Additive };
enum class SurfaceKind { Textured, Rock, Soil, Concrete, PaintedMetal, BareMetal, Rubber, Regolith, HullPanels, InteriorPanels, RobotArmor, DeckPlating, FabricWeave, Console, PressureDoor, SolarShield, PhotovoltaicCells, CorridorDeck };
enum class WaterMotion { Still, Swell, Ripple };
struct MaterialDetail {
    // Independent of the base texture scale. Zero disables the detail layer.
    // Coordinates follow surfaceWorld and surfaceUV, including object-space detail on moving meshes.
    float cellsPerMetre = 0;
    float color = 0, relief = 0, roughness = 0;
};
struct Material {
    Color albedo{};
    TextureId albedoTexture{};
    float roughness = .8f, metallic = 0;
    Color emissive{0, 0, 0, 1};
    bool castShadow = true, receiveShadow = true;
    TextureId normalTexture{}, ormTexture{}, emissiveTexture{};
    float normalScale = 1, alphaCutoff = .5f;
    AlphaMode alphaMode = AlphaMode::Opaque;
    bool doubleSided = false;
    bool temporalReactive = false;
    TextureProjection projection = TextureProjection::UV;
    float textureScale = 1, macroVariation = 0, clearcoat = 0, clearcoatRoughness = .18f, windStrength = 0,
          occlusionStrength = 1;
    SurfaceKind surface = SurfaceKind::Textured;
    unsigned surfaceSeed = 0;
    bool surfaceWorld = true;
    float wetness = 0, dust = 0, sheen = 0, anisotropy = 0;
    // Use metre-scaled mesh UVs for detail on world-batched or animated objects.
    bool surfaceUV = false;
    MaterialDetail detail{};
    // Weight of the optional water-retention mask in the alpha channel of the ORM map.
    float wetnessVariation = 0;
    bool surfaceWaterFilm = false;
    // Moving props can keep sun and contact shadows without invalidating cached spot shadows.
    bool castLocalShadow = true;
    // Blended glass can grow more reflective and opaque at grazing angles.
    float grazingOpacity = 0;
    // Thin dielectric panes use separate reflected and transmitted energy. Zero disables it.
    float glassIOR = 0;
    // Additional normal-incidence reflectance of a coated pane. Zero retains the dielectric value.
    // With opaque surfaces, a coated window atlas uses ORM alpha as the pane mask.
    // Leave wetnessVariation at zero on these atlases. Frames retain the standard BRDF.
    float glassReflectance = 0;
    // Slab thickness in metres for GraphicsSettings::screenSpaceRefraction. Zero keeps ordinary blending.
    float glassThickness = .04f;
    // World-space displacement for horizontal water meshes. Strength scales built-in wave height.
    WaterMotion waterMotion = WaterMotion::Still;
    float waveStrength = 0;
    // Indirect specular weight for opaque surfaces. Direct lights keep their BRDF.
    float indirectSpecular = 1;
    // Optional sparse, repeating opaque material. Ordinary maps can provide a coarse fallback.
    VirtualTextureId virtualTexture{};
    // Normalized diffuse wrap for thin foliage and skin under the directional light.
    float diffuseWrap = 0;
    // Subsurface scattering for skin, wax and leaves. Strength is 0 to 1, radius is the mean scattering distance in
    // metres (up to 0.25) and the colour tints light that wraps past the terminator and passes through thin parts.
    float subsurface = 0, subsurfaceRadius = .04f;
    Color subsurfaceColor{.9f, .35f, .25f, 1};
    // UV-mapped room cards have a virtual interior behind the textured opening. Zero disables it.
    float interiorDepthMetres = 0;
    // Sample the frame's horizontal planar reflection on this opaque surface.
    bool planarReflection = false;
    // Pull a thin surface overlay forward by a few depth-buffer units. Regular surfaces use zero.
    float depthBias = 0.f;
    // Resolve the complete indirect specular lobe from prefiltered probes and sky at native scene resolution.
    // Useful on moving polished surfaces, where screen tracing and half-resolution reconstruction can split a highlight.
    bool probeReflectionsOnly = false;
    // Close-range UV parallax for shallow surface relief. Zero leaves the maps unshifted.
    float parallaxDepthMetres = 0;
    // A local diffusion lobe for thin translucent materials, such as tinted lamp plastic.
    // Uses subsurfaceRadius and subsurfaceColor independently of the screen-space blur.
    float thinTransmission = 0;
    bool receivesTireDecals = false;
    // Let baked plant meshes store bend weight separately from atlas UV. The tint alpha is then kept opaque.
    bool windWeightFromAlpha = false;
    // Broaden the texture footprint of small emitters such as distant rooms.
    bool filterDistantEmission = false;
    // Quantized diffuse shading and an ink silhouette for character meshes.
    bool celShaded = false;
    // Optional per-pixel replacement for a baked pigment. One float4 carries
    // four exact integer payloads (up to 24 bits each) through all backends.
    // RGB8 reference and target use sqrt(linear). The next RGB8 holds
    // roughness/metal/coat. Last byte is coat roughness, high bits are
    // effect (1 standard, 2 pearl, 3 shift), 4 match reference, 8 keep dye.
    std::array<float,4> refinish{};
};
// Result of Renderer::pick: what the visibility buffer holds at one pixel, with the triangle's attributes rebuilt
// analytically from the pixel ray. Displacement applied by the vertex shader (wind, water, tires, panel damage) is not
// reproduced, so positions on displaced meshes are approximate.
struct VisibilityHit {
    std::uint64_t objectId = 0;
    // Index into the frame's submitted draws.
    unsigned drawIndex = 0;
    MeshId mesh;
    // 0 for the full-detail mesh, n for the nth generated LOD that was drawn; triangle indexes into that level.
    unsigned meshLevel = 0, triangle = 0;
    V3 barycentric{}, position{}, normal{};
    float u = 0, v = 0;
    Color color{};
    float distance = 0;
};
// Strand hair or fur: independent curves drawn as camera-facing ribbons and shaded with Marschner-style
// R/TT/TRT lobes by the sun and tiled local lights. Strands are lit, shadowed and temporally resolved with the
// scene, and indirect light arrives through the deferred ambient pass.
struct HairStrands {
    // Every strand's points in one array, root to tip, in the local space of the model matrix.
    std::span<const V3> points;
    // Index of each strand's first point; a strand ends where the next begins and the last ends at points.size().
    std::span<const unsigned> starts;
    float rootWidth = .0015f, tipWidth = .0004f; // metres; ribbons never draw thinner than a pixel
    Color rootColor{.16f, .09f, .05f, 1}, tipColor{.26f, .16f, .08f, 1};
    float roughness = .35f;    // longitudinal width of the three highlights
    float cuticleShift = .07f; // radians of cuticle tilt that offsets the highlights along the strand
    float specular = 1.f;      // scales highlight energy
    float scatter = .6f;       // 0 to 1 diffuse fill standing in for multiple scattering
};
// Screen-width, depth-tested engineering guides, composited after temporal AA.
struct LineSegment { V3 a{},b{}; Color color{}; float width=1; };
// A round tire mesh is centered on its hub and rotates around local X.
// Radius and compression are world-space metres. Zero compression is rigid.
struct TireContact { float radius{}, compression{}; };
// Metre-scale damage in the mesh's undeformed local coordinates.
struct SurfaceMark {
    V3 center{}, offset{}, travel{};
    float radius{}, abrasion{};
    float crumple{}; // 0 for a contact dent, 1 for the wider structural bend.
};
// Fit attachments to the same undeformed coordinates and marks as the mesh.
V3 deformSurfacePoint(V3 point, std::span<const SurfaceMark> marks);
// A world-space rubber deposit between tread contact samples. Widths are half widths in metres.
struct TireDecal {
    V3 from{}, to{};
    float fromWidth{}, toWidth{}, fromOpacity{}, toOpacity{}, phase{};
};
struct SurfaceDamageId { unsigned value{}; };
struct SurfaceDamage {
    SurfaceDamageId marks{};
    bool brittle=false; // Glass and lenses form radial fractures.
};
struct Draw {
    MeshId mesh;
    Transform transform;
    Material material;
    uint64_t objectId = 0;
    std::optional<Mat4> modelMatrix{};
    bool captureInReflections = true;
    // Restrict this draw's shadow to one local light's persistent ID.
    uint64_t shadowLightId = 0;
    TireContact tireContact{};
    SurfaceDamage surfaceDamage{};
    // Opt into meshlet backface cones when the mesh is a closed, consistently outward-wound shell.
    bool closedMesh = false;
    // Keep an off-camera draw available to its shadow and reflection passes.
    bool drawInCamera = true;
    // A baked placement uses the same model for motion history. Camera motion still applies.
    bool staticTransform = false;
    // Cubemap faces accumulate over several frames. Moving meshes can opt out without losing planar reflections.
    bool captureInProbes = true;
    // Optional distance for the main camera. Reflections and shadows retain their own limits.
    float viewDistanceOverride = 0.f;
    // Transient coverage over the opaque receiver. A blended contact uses
    // vertex alpha times instance alpha and never samples lights or textures.
    bool contactOcclusion = false;
    [[nodiscard]] unsigned fragmentMode() const {
        // Mode 4 is private to the fragment shader. The blend state, authored
        // material and serialized AlphaMode retain their original semantics.
        return contactOcclusion && material.alphaMode==AlphaMode::Blend ? 4u : unsigned(material.alphaMode);
    }
};
struct MeshPreview { std::span<const Draw> parts; };
enum class Primitive { Box, Rock, Cylinder };
struct WindshieldRain {
    float coverage{},flowPhase{},crosswind{},airSpeed{};
    float wiperPhase=-1.f; // Negative means parked.
    // Left and right projected glass corners, in top-left-origin display UV.
    std::array<float,4> upper{},lower{};
};
struct Camera {
    V3 position{12, 6, -20}, direction{-.3f, -.15f, 1};
    float fovDegrees = 70, nearPlane = .08f;
    std::optional<CameraOptics> optics{};
    // Zero uses the view distance. A longer clip plane can keep distant light sprites visible.
    float farPlane = 0;
    WindshieldRain windshield{};
};
struct Atmosphere {
    bool enabled = false;
    Quality clouds = Quality::Off;
    float time = 0, turbidity = 2, cloudCoverage = .48f, cloudDensity = .8f;
    float cloudBase = 95, cloudThickness = 90;
    V3 wind{3, 0, 1};
};
// Infinite, world-oriented sky sphere. Directional sampling avoids camera
// translation/parallax and automatically respects aspect ratio and vertical FOV.
struct Starfield {
    bool enabled=false;
    float intensity=1.0f;
    unsigned seed=73021;
    Mat4 orientation=Mat4::identity();
};
struct MoonDisc {
    V3 direction{};
    float angularRadius=.0052f;
    float intensity{};
};
// Extinction at a reference elevation with exponential decay above it.
struct AerialPerspective {
    float extinctionPerMetre = 0, referenceHeightMetres = 0, scaleHeightMetres = 48;
    Color albedo{.88f,.92f,.98f,1};
    float skyInfluence = 1;
};
struct SpeedEffects {
    float radialBlur{},peripheralStreaks{};
    float stretch{}; // -1 squashes the streaks, +1 stretches them along the direction of travel.
    float phase{}; // Animation phase in cycles.
    float vignette{};
    // Centre and radii of the sharp subject ellipse in bottom-left-origin screen UV.
    // Zero radii keep the default lower-centre protection.
    std::array<float,4> subject{};
    // Normalized travel for the directional shutter. Zero disables the
    // driving lens and preserves native material filtering.
    float travel{};
};
// XYZ grid of linear diffuse irradiance. Each horizontal XZ plane occupies
// consecutive rows in the texture, from the lowest plane upwards.
struct IrradianceVolume {
    TextureId image{};
    V3 origin{}, spacing{1,1,1};
    std::array<unsigned,3> cells{};
    float strength{};
    // Optional square sky mask below one horizontal strip of XZ planes.
    // Zero retains the original vertical strip without a sky mask.
    unsigned skyMaskSize{};
    bool skyMaskEnabled{true};
    float packedWidth() const {
        return skyMaskEnabled?float(skyMaskSize):-float(skyMaskSize);
    }
    bool active() const {
        return image.value && strength>0.f && cells[0]>=2u && cells[1]>=2u && cells[2]>=2u &&
            spacing.x>0.f && spacing.y>0.f && spacing.z>0.f;
    }
};
enum class InspectionStage : unsigned {
    Wireframe=1, Solid, Vertex, Surface, Lighting, Effects, Screen, Grade, Full
};

struct Environment {
    V3 sunDirection{-.45f, .8f, .3f};
    Color sunColor{1, .91f, .79f, 1};
    Color skyColor{.31f, .39f, .48f, 1}, groundColor{.15f, .12f, .09f, 1};
    float sunIntensity = 1.4f, ambientIntensity = .28f, fogDensity = 1, storm = 0;
    EnvironmentId image{};
    float deltaSeconds = 1.f / 60;
    Atmosphere atmosphere;
    // Zero selects the legacy distance-based shadow extent. Nonzero improves local texel density.
    float shadowDistance = 0;
    float imageRotation = 0;
    std::optional<float> sunIlluminanceLux;
    Starfield stars;
    float bloomScale = 1;
    float sunAngularRadius = .00465f;
    float imageLightingWeight = 1, imageBackgroundWeight = 1;
    AerialPerspective aerial{};
    // Multiplies the camera shutter exposure used for motion blur in this frame.
    float motionBlurScale = 1;
    bool useReflectionGeometry = false;
    // Elevation of the visible horizontal reflector for this frame, in metres.
    std::optional<float> reflectionPlaneHeight;
    SpeedEffects speedEffects{};
    bool contactShadows = true;
    // Sky-only bodies. The moon's lit phase is determined by the sun direction.
    MoonDisc moon;
    bool explicitSunDisc=false;
    IrradianceVolume diffuseIrradiance;
    // Broad directional illumination scattered by the lower atmosphere.
    V3 horizonGlowDirection{0,0,1};
    Color horizonGlow{0,0,0,1};
    float rainIntensity{};
    float exposureKey=.17f;
    // Scene compensation in stops, applied after metering. Zero leaves the
    // player's calibration and the existing exposure controls unchanged.
    float exposureBiasEV{};
    // Scene look, evaluated on exposed linear light before display encoding.
    // The zero default is neutral for tools, menus and other JSD clients.
    struct DaylightGrade {
        float strength{}, wetness{}, lowSun{};
        // Additional scene finish. Strength selects daylight vs night, and
        // finish controls the final palette in both, independently of UI.
        float finish{};
        constexpr bool valid() const {
            return strength>=0.f && strength<=1.f && wetness>=0.f && wetness<=1.f &&
                   lowSun>=0.f && lowSun<=1.f && finish>=0.f && finish<=1.f;
        }
    } daylightGrade{};
    // Draw-time pass boundary. Never written to the user's graphics preset.
    InspectionStage inspectionStage=InspectionStage::Full;
    // Retain the native resolution cap across inspection cuts without
    // allocating or drawing the original reflection pass.
    bool inspectionReflectionExtent=false;
};
// A static, yaw-oriented proxy for off-screen reflection rays. Colors are linear.
struct ReflectionBox {
    V3 center{}, halfExtent{};
    float yaw{};
    Color color{};
    float litWindows{};
    Color nightEmission{0,0,0,1};
};
// Scene-rasterized radiance, box projected inside a bounded region.
struct ReflectionProbe {
    uint64_t id = 1;
    V3 position{}, halfExtent{20, 12, 20};
    unsigned revision = 0, refreshFrames = 60;
    float blendDistance = 2;
    unsigned resolution = 128;
};
struct FogVolume {
    V3 position{}, halfExtent{4, 3, 4};
    Color albedo{.6f, .66f, .7f, 1}, emission{0, 0, 0, 1};
    float density = .04f, noiseScale = .6f, anisotropy = .35f;
    V3 velocity{.1f, .2f, 0};
};
enum class LightType { Point, Spot, Directional };
enum class LightFalloff { Legacy, InverseSquare, Punctual };
enum class SpotPattern { Circular, LowBeam, TrafficLowBeam, Roadway };
// Punctual uses linear RGB and unscaled cd (point/spot) or lux (directional).
// Radius zero means unbounded only in this mode. Angles are half-angles in radians.
struct Light {
    V3 position;
    float radius = 10;
    Color color{};
    float intensity = 10;
    V3 direction{0, -1, 0};
    float innerCone = .3f, outerCone = .6f;
    LightType type = LightType::Point;
    LightFalloff falloff = LightFalloff::Legacy;
    float sourceRadiusMetres = .05f;
    // Stable light identity for temporal reuse and spotlight shadows (outerCone < pi/2).
    bool castShadow = false;
    uint64_t shadowId = 0;
    unsigned shadowRevision = 0;
    // Frames to fade in a newly selected map. Zero applies it as soon as it is ready.
    unsigned shadowBlendFrames = 0;
    float shadowStrength = 1;
    // Vector from the center to one end of an elongated emitter, in world metres.
    V3 sourceSpan{};
    // Maximum world-space reach of screen-space contact occlusion. Zero makes a fill light.
    float contactShadowReach = 5.f;
    // Fraction of the light that contributes to volumetric fog.
    float fogScattering = 1.f;
    // Camera flare gain for a visible, powered spot emitter. Zero disables it.
    float lensFlare = 0.f;
    // Optional perpendicular half-span of a rectangular emitter, in world metres.
    // A single span forms a line emitter. Both zero spans retain the point source.
    V3 sourceCrossSpan{};
    SpotPattern spotPattern = SpotPattern::Circular;
    bool stableDirectLighting = false;
};
// Helpers accept luminous flux in lumens; returned intensity is candela.
Light pointLightLumens(V3 position,float lumens,float rangeMetres,Color color={});
Light spotLightLumens(V3 position,V3 direction,float lumens,float rangeMetres,
                      float innerHalfAngleRadians,float outerHalfAngleRadians,Color color={});
// Direction is the optical axis. Both patterns cut off above it and favour the right shoulder.
Light lowBeamLightCandela(V3 position,V3 direction,float candela,float rangeMetres,Color color={},
                         SpotPattern pattern=SpotPattern::LowBeam);
// Convert a selected vehicle projector at submission only. The fitted
// aperture, authored origin, range and photometry stay intact. The direction
// of some authored spots aims at the brightest patch on the ground, while
// the asymmetric optic below expects the axis of its upper cutoff.
// Full horizontal spread of 76.5 degrees. Also bounds the traffic culler.
inline constexpr float lowBeamHalfAngle=pi*(38.25f/180.f);
inline void applyVehicleLowBeam(Light& light,bool traffic,const Mat4& chassis) {
    const auto forward=normalized(transformVector(chassis,{0,0,1}));
    const auto lateral=normalized(transformVector(chassis,{1,0,0}));
    const auto up=normalized(transformVector(chassis,{0,1,0}));
    const auto axis=light.type==LightType::Spot?normalized(light.direction):forward;
    const auto toe=clamp(dot(axis,lateral),-.04f,.04f);
    const auto dip=clamp(-dot(axis,up),.008f,.012f);
    auto direction=normalized(forward+lateral*toe-up*dip);
    // The azimuth of a vertical forward vector is undefined during a roll.
    if (direction.x*direction.x+direction.z*direction.z<1.e-8f) {
        light.intensity=0.f;
        return;
    }
    light.type=LightType::Spot;
    light.direction=direction;
    light.innerCone=.04f;
    light.outerCone=lowBeamHalfAngle;
    light.spotPattern=traffic?SpotPattern::TrafficLowBeam:SpotPattern::LowBeam;
    light.stableDirectLighting=true;
}
// Planckian emitter chromaticity in linear sRGB, normalized to unit luminance.
Color lightColorTemperature(float kelvin);
struct Terrain {
    bool enabled = true;
    unsigned seed = 101;
    Material material{Color{.5f, .29f, .18f, 1}};
    std::function<float(float, float)> height;
    // Increment revision after changing height generation while retaining the seed.
    unsigned revision = 0;
    std::function<Color(float, float)> color;
};
struct ShaderBuildProgress {
    std::string phase;
    unsigned completed{},cached{},compiled{};
    bool caching{};
    unsigned planned{};
};
enum class ShaderWarmup { All, Configured, Driving };
struct RendererStartup {
    bool cacheShaders=true;
    std::filesystem::path cacheDirectory;
    std::function<void(const ShaderBuildProgress&)> progress;
    ShaderWarmup warmup=ShaderWarmup::All;
    // Defer unused variants until the application has a responsive loading screen.
    bool deferOptionalWarmup=false;
};
struct ShaderCacheStatistics {
    bool supported{},enabled{};
    unsigned loaded{},compiled{},stored{},rejected{};
    double loadMilliseconds{},compileMilliseconds{};
    unsigned compressedPrograms{};
    std::size_t binaryBytes{},cacheBytes{};
};
struct Context {
    std::function<void *(const char *)> resolve;
    std::function<std::pair<int, int>()> dimensions;
    bool offscreen = false;
    // Optional application-owned output FBO; zero/default retains window output.
    std::function<unsigned()> outputFramebuffer;
};
struct ProceduralScatter {
    uint64_t id=1;
    MeshId mesh;
    Material material;
    V3 center{},halfExtent{20,0,20};
    unsigned count=1000,seed=1,revision=0;
    float minScale=.08f,maxScale=.3f,maxSlope=.7f,heightOffset=.2f;
    std::function<float(float,float)> height;
    std::array<AABB,2> exclusions{};
};

// PrelitRain uses Rain's streak shape with caller-provided radiance. It
// needs no light grid lookup, volumetric scattering or ballistic state.
// LensFlare is additive and tested at the lens centre as well as each pixel.
// A LightCone uses position as the aperture, velocity as the vector to the
// far cap, size as its radius and softness as the aperture radius in metres.
enum class ParticleStyle { Dust, Steam, Spark, Sand, Light, Chip, WaterDrop, WaterMist, Smoke, Rain, PrelitRain, InkSmoke, InkFlame, InkTrail, LensFlare, LightCone };
// Ballistic motion from the submitted position and velocity, sampled once for visibility and drawing.
struct ParticleFlight {
    V3 wind{}, surfaceNormal{};
    float time=0, gravity=0, drag=0, surfaceHeight=0;
};
struct ParticleSprite {
    V3 position{}, velocity{};
    Color color{};
    float size = .1f, rotation = 0, stretch = 0, softness = .3f, age = 0;
    ParticleStyle style = ParticleStyle::Dust;
    std::optional<ParticleFlight> flight;
};
struct ResourceFootprint {
    // Payload sizes. Driver residency, padding and heap overhead are reported separately.
    std::size_t readyBytes{}, targetBytes{};
};
struct Statistics {
    // Beam-aligned sources submitted to the optical pass before depth rejection.
    unsigned lensFlareSources = 0;
    unsigned lineSegments=0,linePreparationWorkers=1;
    std::size_t lineUploadBytes=0;
    unsigned drawCalls = 0, triangles = 0, visibleTerrainTiles = 0, residentTerrainTiles = 0;
    // Compatible render-target storage reused within this frame, before driver padding.
    unsigned graphPasses = 0, graphTransitions = 0, graphAliases = 0;
    std::uint64_t graphReusedBytes = 0;
    unsigned instanceBufferAllocations = 0, instanceUploads = 0;
    std::size_t instanceUploadBytes = 0;
    unsigned pendingTerrainJobs = 0, terrainWorkers = 0, postPasses = 0, textureBytes = 0;
    unsigned shadowResolution = 0, msaaSamples = 1, terrainSubdivisions = 1;
    bool hardwareTessellation = false;
    unsigned renderWidth = 0, renderHeight = 0, outputWidth = 0, outputHeight = 0, localLights = 0,
             lightTileOverflows = 0, lightTileReferences = 0;
    unsigned lightClusterDepthSlices=1, lightClusters=0, maxLightsPerCluster=0;
    double cpuMilliseconds = 0, gpuMilliseconds = 0;
    // GPU queries complete asynchronously. Timings refer to gpuTimingFrameId, not frameId.
    // An ID of zero means no scene or timing sample is available, respectively.
    std::uint64_t frameId = 0, gpuTimingFrameId = 0;
    double gpuQueueWaitMilliseconds = 0;
    double meshStreamingCpuMilliseconds = 0;
    double resourceStreamingCpuMilliseconds = 0, uploadFenceWaitMilliseconds = 0;
    double lightGridCpuMilliseconds = 0, instanceStreamCpuMilliseconds = 0;
    std::uint64_t gpuMemoryUsageBytes = 0, gpuMemoryBudgetBytes = 0;
    bool temporalHistoryValid = false;
    bool speedEffectsApplied = false;
    bool opaqueDepthPrepass = false, autoExposureApplied = false, directLightFiltered = false;
    unsigned asyncComputeDispatches = 0, asyncParticleSprites = 0, asyncShadowTiles = 0;
    bool asyncOcclusion = false, asyncShadowedFog = false;
    unsigned opaqueDepthCopies = 0, bloomPasses = 0;
    unsigned particleSprites = 0, particleDrawCalls = 0;
    unsigned sceneDraws=0, culledDraws=0, culledSprites=0;
    unsigned ballisticParticleSprites = 0;
    unsigned lightSprites = 0;
    float farthestLightSpriteMetres = 0;
    unsigned preparationWorkers = 1;
    double preparationMilliseconds = 0;
    bool lightweightRendering = false;
    unsigned sceneColorAttachments = 4;
    unsigned reflectionProbeFilters = 0, reflectionProbeFaces = 0, activeReflectionProbes = 0, shadowCascades = 0;
    unsigned screenReflectionPasses = 0;
    unsigned planarReflectionCaptures = 0;
    unsigned stochasticLightSamples = 0, fogVolumes = 0, lodInstances = 0, lodTrianglesSaved = 0;
    unsigned froxelCells = 0;
    unsigned proceduralInstances = 0;
    unsigned localShadowMaps = 0, localShadowUpdates = 0;
    std::size_t streamedMeshBytes = 0, meshUploadBytes = 0, mipUploadBytes = 0, compressedTextureBytes = 0;
    unsigned streamedMeshes = 0, pendingStreamedMeshes = 0;
    std::size_t lookAheadMipUploadBytes = 0;
    std::size_t texturePreparedRamBytes = 0, texturePreparedUploadBytes = 0;
    unsigned texturePreparedPending = 0;
    std::size_t streamMeshLimitBytes = 0, streamMipLimitBytes = 0, refinedMipBytes = 0;
    std::size_t copyMipUploadBytes = 0, copyMipInFlightBytes = 0;
    unsigned copyMipInFlightTextures = 0, copyMipPublished = 0;
    bool textureCopyQueueReady = false;
    unsigned pendingVisibleTextures = 0, pendingLookAheadTextures = 0, oldestTextureRequestFrames = 0;
    unsigned virtualPages = 0, virtualPageRequests = 0, virtualPageUploads = 0;
    std::size_t virtualTextureBytes = 0;
    double reflectionMilliseconds = 0, indirectMilliseconds = 0, probeMilliseconds = 0;
    double geometryMilliseconds = 0, shadowMilliseconds = 0, baseLightingMilliseconds = 0, postMilliseconds = 0;
    double gpuUploadMilliseconds = 0, volumetricMilliseconds = 0, transparentMilliseconds = 0;
    double particleMilliseconds = 0;
    unsigned gpuBudgetLevel = 0;
    bool worldReflectionTracing = false;
    // Weighted blended transparency: whether the frame used it and how many blended draws it accumulated.
    bool orderIndependentTransparency = false;
    unsigned orderIndependentDraws = 0;
    // Spatial upscaling ran this frame; interpolatedFrames counts presentInterpolated calls since begin().
    bool spatialUpscaling = false;
    bool temporalUpscaling = false;
    unsigned interpolatedFrames = 0;
    bool atrousDenoiser = false;
    bool subsurfaceScattering = false;
    bool reservoirLighting = false;
    unsigned reservoirLightsRemapped = 0;
    // GPU-driven submission: culling batches and instances this frame, culling passes run, and indirect draws issued.
    unsigned gpuDrivenBatches = 0, gpuDrivenInstances = 0, gpuDrivenPasses = 0, indirectDraws = 0;
    // Hair grooms, strand segments and ribbons drawn this frame.
    unsigned hairGrooms = 0, hairSegments = 0;
    // Material batches drawn with 64-bit texture handles instead of bound texture units.
    unsigned bindlessBatches = 0;
    // DX12 records physical ExecuteIndirect calls in indirectDraws and the
    // logical draws they contain here. Lanes include the caller.
    unsigned indirectCommands = 0, workerCommandLists = 0, commandRecordingLanes = 0;
    // The sun was traced against the reflection proxies this frame.
    bool rayTracedShadows = false;
    // True when the screen-space gather fed last frame's bounce back this frame.
    bool multiBounceIllumination = false;
    // The indirect gather marched the world radiance volume; voxels holding light at the end of the frame.
    bool worldIllumination = false;
    // Glass batches that sampled a refracted snapshot of the scene behind them.
    unsigned refractedGlassBatches = 0;
    // Camera-centred clipmap pages the sun shadow redrew and kept this frame (terrain and scatter redraw everything).
    unsigned shadowPagesRendered = 0, shadowPagesReused = 0;
    bool pagedShadows = false;
    // Opaque draws written to the visibility buffer this frame, in how many batches.
    unsigned visibilityDraws = 0, visibilityBatches = 0;
    // Meshlet batches, instance-meshlet pairs tested, and (with gpuProfiling) pairs the GPU culled.
    unsigned meshletBatches = 0, meshletsTested = 0, meshletsCulled = 0;
    unsigned dxrInstances{};
    std::uint64_t dxrBytes{};
    bool dxrReflections{}, dxrShadows{}, dlssActive{}, fsr2Active{};
};

struct SceneObserver {
    virtual ~SceneObserver()=default;
    bool recordOnly=false;
    virtual void meshCreated(MeshId,std::span<const Vertex>) {}
    virtual void textureCreated(TextureId,int,int,std::span<const unsigned char>,bool) {}
    virtual void submitted(const Draw &) {}
    virtual void lightSubmitted(const Light &) {}
};
struct FramePixels {
    int width{}, height{};
    std::vector<unsigned char> rgba;
};
namespace detail { class MeshArchive; }

// Holds a render-thread staging reservation until the end of one city
// update. Don't retain a reservation beyond the renderer's lifetime.
class MeshStagingScope {
    friend class detail::MeshArchive;
    bool* active_;
    explicit MeshStagingScope(bool* active):active_(active) { if (active_) *active_=true; }
public:
    MeshStagingScope(const MeshStagingScope&)=delete;
    MeshStagingScope& operator=(const MeshStagingScope&)=delete;
    ~MeshStagingScope() { if (active_) *active_=false; }
    explicit operator bool() const noexcept { return active_!=nullptr; }
};

#include "render_inspection.inl"

class Renderer {
    struct Impl;
    std::unique_ptr<Impl> impl;
    RenderInspection inspection_{};
    void beginScene(const Camera&,const Environment&);
    void submitScene(const Draw&);
    void terrainScene(const Terrain&);
    void scatterScene(const ProceduralScatter&);

  public:
    explicit Renderer(Platform &, GraphicsSettings settings = {}, RendererStartup startup = {});
    explicit Renderer(Context, GraphicsSettings settings = {}, RendererStartup startup = {});
    ~Renderer();
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;
    // Shared CPU pool. Submit only context-independent work and join before
    // mutating borrowed input or destroying the renderer.
    Jobs &preparationJobs();
    const Capabilities &capabilities() const;
    const ShaderCacheStatistics& shaderCacheStatistics() const;
    void warmupDeferredShaders(const std::function<void(const ShaderBuildProgress&)>& progress={});
    const SettingsReport &settings() const;
    SettingsReport setSettings(GraphicsSettings);
    // Between frames only. Recompute from the original settings on every
    // change so switching back to Full restores the exact active preset.
    InspectionStage inspectionStage() const noexcept { return inspection_.stage; }
    void inspect(InspectionStage stage,const GraphicsSettings& original) {
        if (inspection_.stage==stage) return;
        RenderInspection next{stage,original.reflections!=Quality::Off && !original.wireframe};
        setSettings(next.settings(original));
        inspection_=next;
        resetHistory(true);
    }
    const Statistics &statistics() const;
    MeshId createMesh(std::span<const Vertex> vertices);
    // Retains source vertex sharing, split normals and material boundaries.
    MeshId createIndexedMesh(std::span<const Vertex> vertices, std::span<const unsigned> triangles);
    // Register up to eight marks once per object after begin(). Reuse the returned handle across its panels.
    SurfaceDamageId surfaceDamage(std::span<const SurfaceMark>);
    void tireDecals(std::span<const TireDecal>);
    // Staged meshes keep their handles when evicted. Request before submit and
    // draw a coarse mesh until the requested detail is resident.
    // Defer compression and storage of new geometry for one live update.
    // Retry a declined scope next frame. Explicit loading stays synchronous.
    [[nodiscard]] MeshStagingScope tryBackgroundMeshStaging();
    MeshId stageMesh(std::vector<Vertex> vertices);
    MeshId stageIndexedMesh(std::vector<Vertex> vertices,std::vector<unsigned> triangles);
    bool requestMesh(MeshId mesh,float distanceMetres);
    // Checks whether the mesh can be drawn without changing its upload priority.
    bool meshResident(MeshId mesh) const;
    ResourceFootprint meshFootprint(MeshId) const;
    ResourceFootprint textureFootprint(TextureId) const;
    // Prime the requested meshes at a loading boundary, within the normal residency limit.
    // Call after begin() and before submitting the scene that will use them.
    void preloadMeshes(std::span<const MeshId> meshes);
    void updateMesh(MeshId, std::span<const Vertex> vertices);
    void destroyMesh(MeshId);
    TextureId createTexture(int width, int height, std::span<const unsigned char> rgba, bool srgb = true);
    // Single-level RGBA8 screen atlas, independent of world texture quality.
    // Upload each region before it is first used by an image command.
    TextureId createUiAtlas(int width,int height);
    void uploadUiRegion(TextureId,int x,int y,int width,int height,std::span<const unsigned char> rgba);
    // Render up to four studio views into a two-column UI atlas between frames.
    // All tiles use the same orthographic framing. No scene or temporal history is recorded.
    TextureId createMeshPreviews(int tileWidth,int tileHeight,V3 viewFrom,std::span<const MeshPreview>);
    // Coarse-to-fine streaming. Opaque color uses BC1 where available.
    // Disable compression for alpha-bearing textures and independent packed material channels.
    // A larger coarse edge keeps atlas tiles legible before higher mips arrive.
    TextureId stageTexture(int width,int height,std::span<const unsigned char> rgba,bool srgb=true,bool compress=true,
                           int coarseEdge=32);
    TextureId stageTexture(int width,int height,std::span<const unsigned char> rgba,bool srgb,TextureBlocks,
                           int coarseEdge=32);
    // Stage an authored RGBA8 mip chain from full size through 1x1.
    // Each level halves the previous dimensions, rounding down with a minimum of one texel.
    TextureId stageTextureMips(int width,int height,PreparedMipChain rgbaLevels,
                               bool srgb=true,bool compress=true,int coarseEdge=32,PreparedMipChain compressed={});
    // Omit rgbaLevels for a complete JSD-authored BC7 chain. The renderer expands it
    // on demand when hardware cannot consume it or project capture requires pixels.
    TextureId stageTextureMips(int width,int height,PreparedMipChain rgbaLevels,
                               bool srgb,TextureBlocks,int coarseEdge=32,PreparedMipChain compressed={});
    // Same staging rules, but move only the levels the renderer consumes.
    // A worker lending its chains for a synchronous render-thread call can
    // then reclaim any unused raw or compressed storage on that worker.
    TextureId consumeTextureMips(int width,int height,PreparedMipChain& rgbaLevels,
                                 bool srgb,TextureBlocks,int coarseEdge,PreparedMipChain& compressed);
    // Power-of-two maps in albedo (sRGB), normal (linear), and ORM/retention (linear) order.
    // A zero handle means the context lacks GPU feedback support.
    VirtualTextureId stageVirtualTexture(int edge,std::array<PreparedMipChain,3>&& maps);
    void destroyVirtualTexture(VirtualTextureId);
    // Visible requests retain the quality needed by this frame. Look-ahead requests
    // share a bounded part of the upload budget and yield to unmet visible targets.
    // Incomplete forecasts can continue for up to six unrequested driving frames.
    void requestTexture(TextureId texture,int edgePixels,float distanceMetres=0);
    void requestTexture(TextureId texture,int edgePixels,float distanceMetres,TexturePriority priority);
    // Prepare CPU-side upload data. Fine mips become resident through requestTexture.
    // Hardware that can upload authored blocks directly may need no CPU preparation.
    void prepareTexture(TextureId texture,int edgePixels,float distanceMetres,TexturePriority priority);
    // Test the same resolved mip as requestTexture, including the source and device limits.
    bool textureMipReady(TextureId texture,int edgePixels) const;
    void destroyTexture(TextureId);
    std::pair<int, int> textureDimensions(TextureId) const;
    EnvironmentId createEnvironment(int width, int height, std::span<const float> rgb);
    EnvironmentId createEnvironment(int width, int height, std::span<const float> rgb,
                                    float lightingHighlightLimit);
    void destroyEnvironment(EnvironmentId);
    void light(const Light &);
    void reflectionProbe(const ReflectionProbe &);
    void setReflectionGeometry(std::span<const ReflectionBox>);
    void fogVolume(const FogVolume &);
    // Candidate placement, slope checks and wind run in the vertex shader.
    void scatter(const ProceduralScatter &source) {
        if (inspection_.stage==InspectionStage::Full) return scatterScene(source);
        auto copy=source;
        if (inspection_.material(copy.material)) scatterScene(copy);
    }
    // Opt-in resident scenery LODs using an estimated screen-space error.
    MeshId createLodMesh(std::span<const Vertex> vertices, float pixelError = 1.5f);
    // Instanced, depth-faded HDR billboards. Positions/sizes use world units; color is linear.
    void particles(std::span<const ParticleSprite>);
    // Draws strand hair this frame. Give moving or deforming grooms a stable objectId so motion vectors follow them.
    void hair(const HairStrands &, const Mat4 &model = Mat4::identity(), std::uint64_t objectId = 0);

    void observe(SceneObserver *);
    void resetHistory();
    void resetHistory(bool invalidateProbes);
    bool reloadMaterialShaders(const std::string &vertex, const std::string &fragment, std::string &error);
    void begin(const Camera &camera, const Environment &environment = {}) {
        if (inspection_.stage==InspectionStage::Full) beginScene(camera,environment);
        else beginScene(camera,inspection_.environment(environment));
    }
    // Service the queued scene's visible mip and mesh requests in a loading
    // slice. Does not draw, present, or advance temporal rendering history.
    // Animated loaders can yield between upload slices. Diagnostics and
    // offline captures keep the full throughput of the unpaced path.
    void preloadSceneResources(bool paced=false);
    // Start a screen UI frame with a display-space clear color and skip the 3D pipeline.
    void beginUi(Color background);
    // A requested staged mesh can be submitted before its upload. A draw
    // whose mesh is still absent after streaming is skipped for this frame.
    void submit(const Draw &draw) { submitGrouped(draw,{}); }
    // The logical mesh affects only the solid inspection tint. Always use
    // the real mesh for visibility, streaming, submission and motion history.
    void submitGrouped(const Draw &draw,MeshId surface) {
        if (inspection_.stage==InspectionStage::Full) return submitScene(draw);
        auto copy=draw;
        if (inspection_.filter(copy,surface)) submitScene(copy);
    }
    void lines(std::span<const LineSegment> segments,const Mat4& transform=Mat4::identity());
    void primitive(Primitive, const Transform &, const Material &material = {});
    void terrain(const Terrain &source) {
        if (inspection_.stage==InspectionStage::Full) return terrainScene(source);
        auto copy=source;
        if (inspection_.material(copy.material)) terrainScene(copy);
    }
    void render();
    // Complete submitted scene work without presenting or painting the queued overlay.
    void waitForGpu();
    void image(TextureId, float x, float y, float width, float height, Color tint = {});
    // Normalized, top-left texture coordinates. Consecutive images from the same atlas are instanced in order.
    void imageRegion(TextureId, float x, float y, float width, float height, ImageRegion, Color tint = {});
    void rect(float x, float y, float width, float height, Color color);
    void convexPolygon(std::span<const std::array<float,2>> points, Color color);
    void roundedRect(float x,float y,float width,float height,float radius,Color color);
    void line(float x1, float y1, float x2, float y2, Color color, float thickness = 1);
    // Clockwise screen-space arc. Angles are in radians, measured from the right.
    void arc(float x,float y,float radius,float first,float last,float thickness,Color from,Color to);
    void text(float x, float y, std::string_view, float scale = 2, Color color = {.86f, .91f, .93f, 1});
    // UI uses a stable 1280x720 logical canvas and is drawn after all effects.
    void end();
    // Presents a frame synthesised between the two most recent rendered frames at fraction t (0 to 1 exclusive)
    // from their motion vectors, then redraws the queued UI. Returns false until two consecutive frames with
    // GraphicsSettings::frameInterpolation exist. The synthesised frame lacks new-surface information, so
    // surfaces revealed this frame fall back to the latest image.
    bool presentInterpolated(float t);
    // Restores the latest real scene and its UI after presenting an interpolated frame.
    bool presentLatest();
    // Reads the visibility buffer at a pixel of the last finished frame (origin top-left, output resolution) and
    // rebuilds the hit triangle. Returns nothing over sky, terrain, scatter, hair, blended or alpha-masked surfaces.
    // Needs GraphicsSettings::visibilityBuffer; the buffer covers opaque submitted draws only.
    std::optional<VisibilityHit> pick(int x, int y);
    // Read the current display buffer in top-down RGBA order. Call after render() for the scene alone,
    // or after end() for the composited scene and UI, before swapping buffers.
    FramePixels captureRgba();
    void screenshot(std::ostream &ppm);
    void screenshot(const std::string &ppmPath);
    void screenshot(const std::filesystem::path &ppmPath);
    void screenshot(const char *ppmPath) { screenshot(std::string(ppmPath)); }
    void validateFrame();
    void captureBuffers(const std::filesystem::path &directory);
    void check();
};
std::vector<Vertex> makeBox();
std::vector<Vertex> makeBeveledBox(float bevel = .08f, unsigned segments = 3);
std::vector<Vertex> makeSphere(unsigned segments = 32, unsigned rings = 16);
std::vector<Vertex> makeTorus(float majorRadius = .4f, float minorRadius = .1f, unsigned segments = 40,
                              unsigned sides = 12);
std::vector<Vertex> makeDetailedRock(unsigned seed = 101, unsigned divisions = 12);
std::vector<Vertex> makeTube(std::span<const V3> path, float radius, unsigned sides = 10);
void appendMesh(std::vector<Vertex> &, std::span<const Vertex>, const Mat4 & = Mat4::identity());

std::vector<Vertex> makeRock();
std::vector<Vertex> makeCylinder(unsigned sides = 16);
} // namespace rf::gfx
extern "C" const char *frontier_engine_version();
